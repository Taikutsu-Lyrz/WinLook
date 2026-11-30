#include "update_installer.h"
#include "release_updates.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QProcess>
#include <QPromise>
#include <QTemporaryDir>
#include <QThreadPool>
#include <QTimer>
#include <memory>
#include <utility>
#include <windows.h>
#include <imagehlp.h>
#include <softpub.h>
#include <wincrypt.h>
#include <wintrust.h>

namespace {
constexpr qint64 maxInstallerSize = 512 * 1024 * 1024;

bool httpsHost(const QUrl &url, const QString &host)
{
    return url.isValid() && url.scheme() == QStringLiteral("https") && url.host() == host &&
        url.port() == -1 && url.userInfo().isEmpty() && !url.hasFragment();
}

struct Download {
    QTemporaryDir directory;
    QFile file{directory.filePath(QStringLiteral("WinLook-setup.exe"))};
    QCryptographicHash hash{QCryptographicHash::Sha256};
    qint64 bytesWritten = 0;
    int percent = 0;
    bool failed = false;
};

std::shared_ptr<void> verifiedInstaller(const QString &path, const QByteArray &expectedSigner,
                                        const QByteArray &expectedHash, bool allowUnsigned = false)
{
    const auto nativePath = QDir::toNativeSeparators(path).toStdWString();
    const auto handle = CreateFileW(nativePath.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
        return {};
    const std::shared_ptr<void> readLock(handle, &CloseHandle);
    LARGE_INTEGER length{};
    if (!GetFileSizeEx(handle, &length) || length.QuadPart <= 0 || length.QuadPart > maxInstallerSize)
        return {};
    QCryptographicHash fileHash(QCryptographicHash::Sha256);
    QByteArray buffer(64 * 1024, Qt::Uninitialized);
    while (true) {
        DWORD bytes = 0;
        if (!ReadFile(handle, buffer.data(), DWORD(buffer.size()), &bytes, nullptr))
            return {};
        if (!bytes)
            break;
        fileHash.addData(QByteArrayView(buffer.constData(), bytes));
    }
    if (fileHash.result() != expectedHash)
        return {};

    LARGE_INTEGER start{};
    if (!SetFilePointerEx(handle, start, nullptr, FILE_BEGIN))
        return {};
    WINTRUST_FILE_INFO file{};
    file.cbStruct = sizeof(file);
    file.pcwszFilePath = nativePath.c_str();
    file.hFile = handle;

    WINTRUST_DATA trust{};
    trust.cbStruct = sizeof(trust);
    trust.dwUIChoice = WTD_UI_NONE;
    trust.fdwRevocationChecks = WTD_REVOKE_WHOLECHAIN;
    trust.dwProvFlags = WTD_REVOCATION_CHECK_CHAIN_EXCLUDE_ROOT;
    trust.dwUnionChoice = WTD_CHOICE_FILE;
    trust.pFile = &file;
    trust.dwStateAction = WTD_STATEACTION_VERIFY;
    GUID policy = WINTRUST_ACTION_GENERIC_VERIFY_V2;
    const auto noUi = reinterpret_cast<HWND>(INVALID_HANDLE_VALUE);
    bool verified = false;
    const LONG result = WinVerifyTrust(noUi, &policy, &trust);
    if (result == ERROR_SUCCESS) {
        auto *provider = WTHelperProvDataFromStateData(trust.hWVTStateData);
        auto *signature = provider ? WTHelperGetProvSignerFromChain(provider, 0, FALSE, 0) : nullptr;
        auto *cert = signature ? WTHelperGetProvCertFromChain(signature, 0) : nullptr;
        BYTE fingerprint[32]{};
        DWORD size = sizeof(fingerprint);
        verified = cert && CertGetCertificateContextProperty(cert->pCert, CERT_SHA256_HASH_PROP_ID, fingerprint, &size)
            && size == sizeof(fingerprint) && QByteArrayView(reinterpret_cast<const char *>(fingerprint), size) == expectedSigner;
    }
    trust.dwStateAction = WTD_STATEACTION_CLOSE;
    WinVerifyTrust(noUi, &policy, &trust);
    if (allowUnsigned && result == TRUST_E_NOSIGNATURE) {
        DWORD certificates = 0;
        verified = ImageEnumerateCertificates(handle, CERT_SECTION_TYPE_ANY, &certificates, nullptr, 0) &&
            certificates == 0;
    }
    return verified ? readLock : std::shared_ptr<void>();
}
}

UpdateInstaller::UpdateInstaller(QObject *parent, Status notify, Prepare beforeInstall, Progress onProgress)
    : QObject(parent), network(new QNetworkAccessManager(this)), status(std::move(notify)),
      prepare(std::move(beforeInstall)), progress(std::move(onProgress)), signer(QByteArray::fromHex(QByteArrayLiteral(WINLOOK_UPDATE_SIGNER_SHA256)))
{
}

bool UpdateInstaller::canInstall(const ReleaseUpdate &release, bool allowUnsigned) const
{
    return (allowUnsigned || signer.size() == 32) && release.sha256.size() == 32 && release.bytes > 0 &&
        release.bytes <= maxInstallerSize && httpsHost(release.installer, QStringLiteral("github.com"));
}

bool UpdateInstaller::downloading() const
{
    return activeDownload && !activeDownload->isFinished();
}

void UpdateInstaller::cancelDownload()
{
    if (downloading()) {
        canceled = true;
        activeDownload->abort();
    }
}

void UpdateInstaller::install(const ReleaseUpdate &release, bool allowUnsigned)
{
    if (!canInstall(release, allowUnsigned) || busy)
        return;
    auto download = std::make_shared<Download>();
    if (!download->directory.isValid() || !download->file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
        status(QStringLiteral("Couldn’t create the update download file"), false);
        return;
    }
    busy = true;
    canceled = false;
    QNetworkRequest request(release.installer);
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::UserVerifiedRedirectPolicy);
    request.setMaximumRedirectsAllowed(3);
    request.setTransferTimeout(20000);
    auto *reply = network->get(request);
    activeDownload = reply;
    reply->setReadBufferSize(256 * 1024);
    QTimer::singleShot(4 * 60 * 1000, reply, &QNetworkReply::abort);
    connect(reply, &QNetworkReply::redirected, reply, [reply](const QUrl &url) {
        if (httpsHost(url, QStringLiteral("github.com")) ||
            httpsHost(url, QStringLiteral("release-assets.githubusercontent.com"))) {
            emit reply->redirectAllowed();
        } else {
            reply->abort();
        }
    });
    const auto receive = [this, reply, download, bytes = release.bytes] {
        const auto chunk = reply->readAll();
        if (download->failed || chunk.size() > bytes - download->bytesWritten ||
            download->file.write(chunk) != chunk.size()) {
            download->failed = true;
            reply->abort();
            return;
        }
        download->bytesWritten += chunk.size();
        download->hash.addData(chunk);
        const auto percent = int(download->bytesWritten * 100 / bytes);
        if (percent != download->percent) {
            download->percent = percent;
            if (progress)
                progress(percent);
        }
    };
    connect(reply, &QNetworkReply::readyRead, this, receive);
    connect(reply, &QNetworkReply::finished, this, [this, reply, receive, download, release, allowUnsigned] {
        activeDownload.clear();
        reply->deleteLater();
        if (canceled) {
            download->file.close();
            busy = false;
            status(QStringLiteral("Update download canceled"), false);
            return;
        }
        if (reply->bytesAvailable())
            receive();
        const bool written = download->file.flush();
        download->file.close();
        if (!written || download->failed || reply->error() != QNetworkReply::NoError ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200 ||
            download->bytesWritten != release.bytes || download->hash.result() != release.sha256) {
            busy = false;
            status(QStringLiteral("The WinLook update download could not be verified"), false);
            return;
        }

        status(QStringLiteral("Verifying WinLook %1…").arg(release.version), true);
        auto *check = new QFutureWatcher<std::shared_ptr<void>>(this);
        connect(check, &QFutureWatcherBase::finished, this, [this, check, download, version = release.version] {
            const auto lock = check->result();
            check->deleteLater();
            if (!lock) {
                busy = false;
                status(QStringLiteral("Couldn’t verify the WinLook installer"), false);
                return;
            }
            prepare([this, download, lock, version](QString error) {
                if (!error.isEmpty()) {
                    busy = false;
                    status(error, false);
                    return;
                }
                status(QStringLiteral("Installing WinLook %1…").arg(version), true);
                const QStringList arguments{QStringLiteral("/SILENT"), QStringLiteral("/SP-"),
                    QStringLiteral("/NORESTART"), QStringLiteral("/NORESTARTAPPLICATIONS"),
                    QStringLiteral("/WINLOOKUPDATE=1")};
                if (!QProcess::startDetached(download->file.fileName(), arguments, download->directory.path())) {
                    busy = false;
                    status(QStringLiteral("Couldn’t open the WinLook installer"), false);
                    return;
                }
                download->directory.setAutoRemove(false);
                QCoreApplication::quit();
            });
        });
        auto verification = std::make_shared<QPromise<std::shared_ptr<void>>>();
        verification->start();
        check->setFuture(verification->future());
        QThreadPool::globalInstance()->start([verification, download, signer = signer, hash = release.sha256, allowUnsigned] {
            verification->addResult(verifiedInstaller(download->file.fileName(), signer, hash, allowUnsigned));
            verification->finish();
        });
    });
    status(QStringLiteral("Downloading WinLook %1…").arg(release.version), true);
    if (downloading() && progress)
        progress(0);
}
