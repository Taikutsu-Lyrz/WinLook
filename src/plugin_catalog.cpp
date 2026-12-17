#include "plugin_catalog.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QSet>
#include <QTimer>
#include <QVersionNumber>
#include <utility>

namespace {
const auto repo = QStringLiteral("Taikutsu-Lyrz/WinLook-Plugins");
const auto manifestName = QStringLiteral("plugins.json");
constexpr qint64 maxManifest = 64 * 1024;
constexpr qint64 maxPackage = 256 * 1024 * 1024;

QUrl releaseAsset(const QString &tag, const QString &asset)
{
    return QUrl(QStringLiteral("https://github.com/") + repo + QStringLiteral("/releases/download/") + tag + u'/' + asset);
}

QNetworkRequest githubRequest(const QUrl &url)
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "WinLook Plugins");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(20000);
    return request;
}

}

QList<PluginEntry> PluginCatalog::parsePlugins(const QByteArray &manifest, const QString &tag,
                                const QHash<QString, qint64> &assets)
{
    static const QRegularExpression idPattern(QStringLiteral("^[a-z][a-z0-9-]{0,39}$"));
    static const QRegularExpression assetPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9_.-]{0,99}\\.zip$"));
    static const QRegularExpression hashPattern(QStringLiteral("^[a-fA-F0-9]{64}$"));
    const auto catalog = QJsonDocument::fromJson(manifest).object();
    const auto plugins = catalog.value(QStringLiteral("plugins")).toArray();
    if (manifest.size() > maxManifest || catalog.value(QStringLiteral("schema")).toInt() != 1 || plugins.size() > 64)
        return {};
    QSet<QString> seen;
    QList<PluginEntry> entries;
    for (const auto &item : plugins) {
        const auto row = item.toObject();
        const auto id = row.value(QStringLiteral("id")).toString();
        const auto name = row.value(QStringLiteral("name")).toString().simplified();
        const auto description = row.value(QStringLiteral("description")).toString().simplified();
        const auto version = row.value(QStringLiteral("version")).toString().simplified();
        const auto asset = row.value(QStringLiteral("asset")).toString();
        const auto checksum = row.value(QStringLiteral("sha256")).toString();
        const auto size = assets.value(asset);
        const bool bundledComponent = (id == QStringLiteral("desktop-lyrics") || id == QStringLiteral("agent-status")) &&
            row.value(QStringLiteral("bundled")).toBool() && asset.isEmpty() && checksum.isEmpty();
        const auto provider = row.value(QStringLiteral("provider")).toString();
        const bool externalConverter = id == QStringLiteral("file-converter") &&
            (provider == QStringLiteral("imagemagick") || provider == QStringLiteral("filee")) &&
            asset.isEmpty() && checksum.isEmpty() && !row.value(QStringLiteral("bundled")).toBool();
        const bool optionalModule =
            (id == QStringLiteral("youtube-downloader") && asset == QStringLiteral("WinLookDownloader.dll")) ||
            (id == QStringLiteral("video-bookmarks") && asset == QStringLiteral("WinLookVideoBookmarks.dll")) ||
            (id == QStringLiteral("network-meter") && asset == QStringLiteral("WinLookNetworkMeter.dll")) ||
            (id == QStringLiteral("screen-tools") && asset == QStringLiteral("WinLookScreenTools.dll")) ||
            (id == QStringLiteral("peripheral-battery") && asset == QStringLiteral("WinLookPeripheralBattery.dll")) ||
            (id == QStringLiteral("desktop-widgets") && asset == QStringLiteral("WinLookDesktopWidgets.dll"));
        const bool validDownload = (assetPattern.match(asset).hasMatch() || optionalModule) && hashPattern.match(checksum).hasMatch() &&
            size > 0 && size <= maxPackage;
        if (!idPattern.match(id).hasMatch() || seen.contains(id) || name.isEmpty() || name.size() > 64 ||
            version.isEmpty() || version.size() > 40 || description.size() > 240 ||
            (!validDownload && !bundledComponent && !externalConverter))
            continue;
        seen.insert(id);
        PluginEntry entry{id, name, description, version, asset, tag, checksum.toLower().toLatin1(), size};
        if (row.contains(QStringLiteral("winlookVersion"))) {
            entry.winlookVersion = row.value(QStringLiteral("winlookVersion")).toString();
            static const QRegularExpression format(QStringLiteral(R"(\A[0-9]{1,8}(?:\.[0-9]{1,8}){1,2}\z)"));
            if (!format.match(entry.winlookVersion).hasMatch()) {
                entry.winlookVersion.clear();
                entry.compatibilityIssue = QStringLiteral("Invalid WinLook version requirement");
            } else if (QVersionNumber::fromString(entry.winlookVersion).normalized() >
                       QVersionNumber::fromString(QStringLiteral(WINLOOK_VERSION)).normalized()) {
                entry.compatibilityIssue = QStringLiteral("Requires WinLook %1 or later").arg(entry.winlookVersion);
            }
            if (!entry.compatibilityIssue.isEmpty())
                entry.asset.clear();
        }
        entries.append(std::move(entry));
    }
    return entries;
}

void PluginCatalog::fetch(const QUrl &url, qint64 limit, Response callback)
{
    auto *reply = network.get(githubRequest(url));
    auto data = std::make_shared<QByteArray>();
    reply->setReadBufferSize(64 * 1024);
    const auto read = [reply, data, limit] {
        if (reply->bytesAvailable() > limit - data->size())
            return false;
        data->append(reply->readAll());
        return true;
    };
    connect(reply, &QNetworkReply::readyRead, this, [reply, read] {
        if (!read())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this, [reply, data, read, callback = std::move(callback)] {
        const auto status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        QString error;
        if (status == 403 || status == 429)
            error = QStringLiteral("GitHub is limiting catalog requests. Try again later.");
        else if (reply->error() != QNetworkReply::NoError || !read())
            error = QStringLiteral("Couldn’t load the GitHub plugin catalog. Try Refresh.");
        reply->deleteLater();
        callback(std::move(*data), std::move(error));
    });
}

void PluginCatalog::refresh()
{
    if (refreshing)
        return;
    refreshing = true;
    lastError.clear();
    if (changed)
        changed();
    fetch(QUrl(QStringLiteral("https://api.github.com/repos/") + repo + QStringLiteral("/releases/latest")),
          1024 * 1024, [this](QByteArray output, QString error) {
        if (!error.isEmpty()) {
            finishRefresh({}, std::move(error));
            return;
        }
        const auto release = QJsonDocument::fromJson(output).object();
        const auto tag = release.value(QStringLiteral("tag_name")).toString();
        static const QRegularExpression tagPattern(QStringLiteral("^[A-Za-z0-9][A-Za-z0-9._-]{0,100}$"));
        QHash<QString, qint64> sizes;
        for (const auto &entry : release.value(QStringLiteral("assets")).toArray()) {
            const auto asset = entry.toObject();
            if (asset.value(QStringLiteral("state")).toString() == QStringLiteral("uploaded"))
                sizes.insert(asset.value(QStringLiteral("name")).toString(), asset.value(QStringLiteral("size")).toInteger());
        }
        if (!tagPattern.match(tag).hasMatch() || sizes.value(manifestName) <= 0 || sizes.value(manifestName) > maxManifest) {
            finishRefresh({}, QStringLiteral("The GitHub release doesn’t have a valid plugin catalog."));
            return;
        }
        fetch(releaseAsset(tag, manifestName), maxManifest,
                  [this, tag, sizes = std::move(sizes)](QByteArray manifest, QString error) {
            if (!error.isEmpty()) {
                finishRefresh({}, std::move(error));
                return;
            }
            auto plugins = parsePlugins(manifest, tag, sizes);
            error = plugins.isEmpty() ? QStringLiteral("The GitHub release has no downloadable plugins.") : QString{};
            finishRefresh(std::move(plugins), std::move(error));
        });
    });
}

void PluginCatalog::finishRefresh(QList<PluginEntry> entries, QString error)
{
    refreshing = false;
    if (error.isEmpty())
        available = std::move(entries);
    lastError = std::move(error);
    if (changed)
        changed();
}

void PluginCatalog::download(const PluginEntry &plugin, std::function<void(QString, QString)> finished,
                             std::function<void(int)> progress)
{
    if (!plugin.compatibilityIssue.isEmpty()) {
        finished({}, plugin.compatibilityIssue);
        return;
    }
    if (downloadingArchive || plugin.asset.isEmpty())
        return;
    if (plugin.size <= 0) {
        finished({}, QStringLiteral("The plugin has an invalid package size."));
        return;
    }
    downloadFolder = std::make_unique<QTemporaryDir>();
    if (!downloadFolder->isValid()) {
        finished({}, QStringLiteral("Couldn’t prepare the plugin download."));
        return;
    }
    const auto target = downloadFolder->filePath(plugin.asset);
    auto archive = std::make_shared<QFile>(target);
    if (!archive->open(QIODevice::WriteOnly)) {
        finished({}, QStringLiteral("Couldn’t prepare the plugin download."));
        return;
    }
    downloadingArchive = true;
    auto hash = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
    auto *reply = network.get(githubRequest(releaseAsset(plugin.release, plugin.asset)));
    reply->setReadBufferSize(64 * 1024);
    if (progress) {
        connect(reply, &QNetworkReply::downloadProgress, this,
                [size = plugin.size, progress](qint64 received, qint64) {
            progress(qMin(99, int(qBound<qint64>(0, received, size) * 100 / size)));
        });
    }
    const auto save = [reply, archive, hash, size = plugin.size] {
        if (reply->bytesAvailable() > size - archive->pos())
            return false;
        const auto bytes = reply->readAll();
        hash->addData(bytes);
        return archive->write(bytes) == bytes.size();
    };
    connect(reply, &QNetworkReply::readyRead, this, [reply, save] {
        if (!save())
            reply->abort();
    });
    connect(reply, &QNetworkReply::finished, this,
            [this, target, plugin, reply, archive, hash, save, finished = std::move(finished),
             progress = std::move(progress)] {
        downloadingArchive = false;
        QString error;
        if (reply->error() != QNetworkReply::NoError)
            error = QStringLiteral("Couldn’t download the plugin from GitHub.");
        else if (!save() || !archive->flush() || archive->size() != plugin.size ||
                 hash->result().toHex() != plugin.checksum)
            error = QStringLiteral("The plugin download didn’t match the release checksum.");
        archive->close();
        reply->deleteLater();
        const auto path = error.isEmpty() ? target : QString{};
        if (!path.isEmpty() && progress)
            progress(100);
        finished(path, std::move(error));
    });
}
