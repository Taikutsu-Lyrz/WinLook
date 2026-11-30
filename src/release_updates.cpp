#include "release_updates.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSettings>
#include <QVersionNumber>
#include <memory>
#include <utility>

namespace {
constexpr int startupDelay = 1500;
constexpr int checkInterval = 24 * 60 * 60 * 1000;
constexpr int requestTimeout = 12'000;
constexpr qsizetype maxResponseBytes = 256 * 1024;
constexpr qint64 maxInstallerBytes = 512 * 1024 * 1024;
const auto repository = QStringLiteral(WINLOOK_UPDATE_REPOSITORY);
const auto automaticSetting = QStringLiteral("Updates/Automatic");
const auto startupSetting = QStringLiteral("Updates/CheckAtStartup");
const auto lastCheckSetting = QStringLiteral("Updates/LastCheck/") + repository.toLower();

QVersionNumber stableVersion(const QString &tag)
{
    static const QRegularExpression pattern(QStringLiteral(R"(\Av?(?:0|[1-9][0-9]{0,8})(?:\.(?:0|[1-9][0-9]{0,8})){1,2}\z)"));
    return pattern.match(tag).hasMatch() ? QVersionNumber::fromString(tag.startsWith(u'v') ? tag.mid(1) : tag)
                                         : QVersionNumber();
}

std::pair<UpdateCheckResult, ReleaseUpdate> inspectRelease(const QByteArray &json, const QString &installedVersion,
                                                          const QString &pinnedRepository)
{
    const auto release = QJsonDocument::fromJson(json).object();
    const auto tag = release.value(QStringLiteral("tag_name")).toString();
    const auto version = stableVersion(tag);
    const auto current = stableVersion(installedVersion);
    if (version.isNull() || current.isNull() || release.value(QStringLiteral("draft")).toBool(true) ||
        release.value(QStringLiteral("prerelease")).toBool(true))
        return {UpdateCheckResult::Unavailable, {}};
    if (version.normalized() <= current.normalized())
        return {UpdateCheckResult::Current, {}};

    ReleaseUpdate update;
    update.version = version.toString();
    update.notes = release.value(QStringLiteral("body")).toString().left(12000);
    const auto expectedName = QStringLiteral("WinLook_%1_x64-setup.exe").arg(update.version);
    for (const auto &value : release.value(QStringLiteral("assets")).toArray()) {
        const auto asset = value.toObject();
        if (asset.value(QStringLiteral("name")).toString() != expectedName)
            continue;
        const auto size = asset.value(QStringLiteral("size")).toInteger();
        if (update.bytes != 0 || size <= 0 || size > maxInstallerBytes ||
            asset.value(QStringLiteral("state")).toString() != QStringLiteral("uploaded"))
            return {UpdateCheckResult::Unavailable, {}};
        update.bytes = size;
        const auto digest = asset.value(QStringLiteral("digest")).toString();
        static const QRegularExpression sha256(QStringLiteral(R"(\Asha256:([0-9a-fA-F]{64})\z)"));
        const auto match = sha256.match(digest);
        if (match.hasMatch())
            update.sha256 = QByteArray::fromHex(match.captured(1).toLatin1());
    }
    if (!update.bytes)
        return {UpdateCheckResult::Unavailable, {}};

    const auto releases = QStringLiteral("https://github.com/%1/releases/").arg(pinnedRepository);
    update.page = QUrl(releases + QStringLiteral("tag/") + tag);
    update.installer = QUrl(releases + QStringLiteral("download/") + tag + u'/' + expectedName);
    return {UpdateCheckResult::Available, update};
}
}

ReleaseUpdates::ReleaseUpdates(QSettings &settings) : settings(settings)
{
    nextCheck.setInterval(checkInterval);
    connect(&nextCheck, &QTimer::timeout, this, &ReleaseUpdates::checkAutomatically);
    if (configured() && automaticChecksEnabled())
        nextCheck.start();
    if (configured() && startupCheckEnabled())
        QTimer::singleShot(startupDelay, this, [this] { if (startupCheckEnabled()) check(false); });
}

bool ReleaseUpdates::configured() const { return !repository.isEmpty(); }

bool ReleaseUpdates::automaticChecksEnabled() const
{
    return settings.value(automaticSetting, true).toBool();
}

void ReleaseUpdates::setAutomaticChecksEnabled(bool enabled)
{
    settings.setValue(automaticSetting, enabled);
    if (enabled && configured()) {
        nextCheck.start();
        checkAutomatically();
    } else {
        nextCheck.stop();
    }
}

bool ReleaseUpdates::startupCheckEnabled() const { return settings.value(startupSetting, true).toBool(); }

void ReleaseUpdates::setStartupCheckEnabled(bool enabled) { settings.setValue(startupSetting, enabled); }

void ReleaseUpdates::checkAutomatically()
{
    if (!automaticChecksEnabled())
        return;
    const auto elapsed = QDateTime::currentMSecsSinceEpoch() - settings.value(lastCheckSetting, 0).toLongLong();
    if (elapsed >= checkInterval || elapsed < 0)
        check(false);
    else
        nextCheck.start(int(checkInterval - elapsed));
}

void ReleaseUpdates::check(bool userInitiated)
{
    userRequestedResult |= userInitiated;
    if (requestPending)
        return;
    if (!configured()) {
        report(UpdateCheckResult::Unavailable);
        return;
    }

    requestPending = true;
    const auto endpoint = QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/latest").arg(repository));
    fetchRelease(endpoint, [this](QByteArray payload) {
        requestPending = false;
        if (automaticChecksEnabled()) {
            settings.setValue(lastCheckSetting, QDateTime::currentMSecsSinceEpoch());
            nextCheck.start(checkInterval);
        }
        const auto [result, release] = inspectRelease(payload, QCoreApplication::applicationVersion(), repository);
        report(result, release);
    });
}

void ReleaseUpdates::loadInstalledNotes(const QString &version, std::function<void(QString)> received)
{
    if (!configured() || stableVersion(version).isNull())
        return;
    const auto endpoint = QUrl(QStringLiteral("https://api.github.com/repos/%1/releases/tags/v%2").arg(repository, version));
    fetchRelease(endpoint, [version, received = std::move(received)](const QByteArray &payload) {
        const auto release = QJsonDocument::fromJson(payload).object();
        if (release.value(QStringLiteral("tag_name")).toString() == QStringLiteral("v") + version &&
            !release.value(QStringLiteral("draft")).toBool(true) && !release.value(QStringLiteral("prerelease")).toBool(true))
            received(release.value(QStringLiteral("body")).toString().left(12000));
    });
}

void ReleaseUpdates::fetchRelease(const QUrl &endpoint, std::function<void(QByteArray)> received)
{
    QNetworkRequest request(endpoint);
    request.setRawHeader("Accept", "application/vnd.github+json");
    request.setRawHeader("X-GitHub-Api-Version", "2026-03-10");
    request.setRawHeader("User-Agent", "WinLook/" + QCoreApplication::applicationVersion().toLatin1());
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::ManualRedirectPolicy);
    request.setAttribute(QNetworkRequest::CookieLoadControlAttribute, QNetworkRequest::Manual);
    request.setAttribute(QNetworkRequest::CookieSaveControlAttribute, QNetworkRequest::Manual);
    auto *reply = network.get(request);
    reply->setReadBufferSize(maxResponseBytes + 1);
    QTimer::singleShot(requestTimeout, reply, [reply] {
        if (!reply->isFinished())
            reply->abort();
    });
    const auto payload = std::make_shared<QByteArray>();
    const auto read = [reply, payload] { payload->append(reply->read(maxResponseBytes + 1 - payload->size())); };
    connect(reply, &QIODevice::readyRead, this, [reply, payload, read] {
        read();
        if (payload->size() > maxResponseBytes)
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this,
            [reply, endpoint, payload, read, received = std::move(received)] {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError || reply->url() != endpoint ||
            reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt() != 200) {
            received({});
            return;
        }
        read();
        received(payload->size() <= maxResponseBytes ? *payload : QByteArray());
    });
}

void ReleaseUpdates::report(UpdateCheckResult result, const ReleaseUpdate &release)
{
    const bool manual = std::exchange(userRequestedResult, false);
    if (result != UpdateCheckResult::Available && !manual)
        return;
    const auto normalized = stableVersion(release.version).normalized().toString();
    if (!manual && notifiedVersion == normalized)
        return;
    if (result == UpdateCheckResult::Available)
        notifiedVersion = normalized;
    emit resultReady(result, release, manual);
}
