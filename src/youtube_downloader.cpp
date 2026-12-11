#include "youtube_downloader.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QDirIterator>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QTimer>
#include <QUrl>
#include <algorithm>
#include <utility>

namespace {
constexpr auto pluginPrefix = "Plugins/youtube-downloader/";
constexpr qint64 maxYtDlpBytes = 128 * 1024 * 1024;
constexpr qint64 maxFfmpegZipBytes = 320 * 1024 * 1024;
constexpr int maxHistoryItems = 20;

QString prefKey(const QString &field)
{
    return QString::fromLatin1(pluginPrefix) + field;
}

QNetworkRequest githubRequest(const QUrl &url, int timeoutMs = 30000)
{
    QNetworkRequest request(url);
    request.setRawHeader("User-Agent", "WinLook YouTube Downloader");
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setTransferTimeout(timeoutMs);
    return request;
}

QString cleanYtDlpField(QString value)
{
    value = value.trimmed();
    if (value == QStringLiteral("NA") || value == QStringLiteral("N/A") || value == QStringLiteral("Unknown"))
        return {};
    return value;
}

QString decodeProcessText(const QByteArray &bytes)
{
    const auto utf8 = QString::fromUtf8(bytes);
    return utf8.contains(QChar(0xFFFD)) ? QString::fromLocal8Bit(bytes) : utf8;
}

QString sanitizeCookiesBrowser(const QString &browser)
{
    const auto normalized = browser.trimmed().toLower();
    static const QStringList allowed{
        QStringLiteral("firefox"), QStringLiteral("chrome"), QStringLiteral("edge"),
        QStringLiteral("brave"), QStringLiteral("opera"), QStringLiteral("vivaldi")
    };
    return allowed.contains(normalized) ? normalized : QString();
}

QString friendlyYtDlpError(const QString &stderrText, int exitCode)
{
    const auto lines = stderrText.split(u'\n', Qt::SkipEmptyParts);
    for (qsizetype i = lines.size() - 1; i >= 0; --i) {
        auto line = lines.at(i).trimmed();
        if (line.startsWith(QStringLiteral("ERROR:"), Qt::CaseInsensitive)) {
            line = line.mid(6).trimmed();
            if (line.contains(QStringLiteral("Sign in to confirm"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("not a bot"), Qt::CaseInsensitive))
                return QStringLiteral("YouTube requires sign-in for this video. Select a browser or cookies.txt in Settings.");
            if (line.contains(QStringLiteral("Could not copy"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("Failed to decrypt"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("cookie database"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("DPAPI"), Qt::CaseInsensitive))
                return QStringLiteral("Browser cookies are locked while Chrome/Edge is open. Try Firefox or a cookies.txt file in Settings.");
            if (line.contains(QStringLiteral("ffmpeg"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("ffprobe"), Qt::CaseInsensitive))
                return QStringLiteral("ffmpeg is required for this format. Install ffmpeg in Plugin details.");
            if (line.contains(QStringLiteral("Requested format is not available"), Qt::CaseInsensitive)) {
                return YouTubeDownloader::findJsRuntime().isEmpty()
                    ? QStringLiteral("YouTube formats couldn’t be unlocked because Node.js or Deno wasn’t found. Install Node.js or Deno and try again.")
                    : QStringLiteral("Requested format isn’t available for this video. Try ‘Best MP4’ or update yt-dlp in Settings.");
            }
            if (line.contains(QStringLiteral("JavaScript runtime"), Qt::CaseInsensitive) ||
                line.contains(QStringLiteral("n challenge"), Qt::CaseInsensitive))
                return QStringLiteral("Install Node.js or Deno so yt-dlp can decode YouTube formats.");
            if (line.contains(QStringLiteral("Private video"), Qt::CaseInsensitive))
                return QStringLiteral("This video is private and cannot be downloaded.");
            if (line.contains(QStringLiteral("Video unavailable"), Qt::CaseInsensitive))
                return QStringLiteral("This video is unavailable.");
            if (line.size() > 160)
                line = line.left(157) + QStringLiteral("…");
            return line;
        }
    }
    return exitCode == 0 ? QString()
                         : QStringLiteral("Download failed (exit code %1). Check the URL or update yt-dlp.").arg(exitCode);
}
} // namespace

struct YouTubeDownloader::State {
    YouTubeDownloader *owner;
    QSettings &settings;
    // Lazy-allocated only during tool installation and released once idle to save RAM.
    std::unique_ptr<QNetworkAccessManager> network;
    QPointer<QNetworkReply> toolReply;
    QPointer<QProcess> downloadProcess;
    QPointer<QProcess> extractProcess;

    bool toolInstalling = false;
    QString toolName;
    QString toolMessage;
    int toolPercent = -1;

    MediaDownloadRequest activeRequest;
    MediaDownloadProgress currentProgress;
    QString errorText;
    QString stdoutBuffer;
    QString stderrBuffer;
    QString completedFilePath;
    QString completedTitle;
    bool downloadActive = false;
    bool canceledByUser = false;

    State(YouTubeDownloader *owner, QSettings &settings) : owner(owner), settings(settings) {}

    QList<MediaDownloadRecord> loadHistory() const
    {
        QList<MediaDownloadRecord> items;
        const auto doc = QJsonDocument::fromJson(settings.value(prefKey(QStringLiteral("History"))).toByteArray());
        for (const auto &val : doc.array()) {
            const auto obj = val.toObject();
            MediaDownloadRecord rec;
            rec.title = obj.value(QStringLiteral("title")).toString();
            rec.filePath = obj.value(QStringLiteral("filePath")).toString();
            rec.url = obj.value(QStringLiteral("url")).toString();
            rec.format = obj.value(QStringLiteral("format")).toInt() == int(MediaDownloadFormat::AudioMp3)
                ? MediaDownloadFormat::AudioMp3 : MediaDownloadFormat::VideoMp4;
            rec.completedAtMs = obj.value(QStringLiteral("completedAtMs")).toInteger();
            if (!rec.filePath.isEmpty() || !rec.title.isEmpty())
                items.append(std::move(rec));
        }
        return items;
    }

    void saveHistory(const QList<MediaDownloadRecord> &items)
    {
        QJsonArray arr;
        const qsizetype limit = qMin<qsizetype>(items.size(), maxHistoryItems);
        for (qsizetype i = 0; i < limit; ++i) {
            const auto &rec = items.at(i);
            arr.append(QJsonObject{
                {QStringLiteral("title"), rec.title},
                {QStringLiteral("filePath"), rec.filePath},
                {QStringLiteral("url"), rec.url},
                {QStringLiteral("format"), int(rec.format)},
                {QStringLiteral("completedAtMs"), rec.completedAtMs}
            });
        }
        settings.setValue(prefKey(QStringLiteral("History")), QJsonDocument(arr).toJson(QJsonDocument::Compact));
    }

    void appendHistory(const MediaDownloadRecord &record)
    {
        auto items = loadHistory();
        items.removeIf([&](const MediaDownloadRecord &existing) {
            return !record.filePath.isEmpty() && existing.filePath.compare(record.filePath, Qt::CaseInsensitive) == 0;
        });
        items.prepend(record);
        while (items.size() > maxHistoryItems)
            items.removeLast();
        saveHistory(items);
    }

    QNetworkAccessManager &ensureNetwork()
    {
        if (!network)
            network = std::make_unique<QNetworkAccessManager>(owner);
        return *network;
    }

    void releaseNetwork()
    {
        if (toolReply) {
            toolReply->abort();
            toolReply->deleteLater();
            toolReply.clear();
        }
        if (network) {
            network.release()->deleteLater();
        }
    }

    void finishToolInstall(bool ok, const QString &message)
    {
        const QString name = toolName;
        toolInstalling = false;
        toolPercent = -1;
        toolMessage = message;
        releaseNetwork();
        emit owner->stateChanged();
        emit owner->toolInstallFinished(ok, name, message);
    }

    void fetchJson(const QUrl &url, std::function<void(QJsonObject, QString)> done)
    {
        auto *reply = ensureNetwork().get(githubRequest(url, 25000));
        toolReply = reply;
        QObject::connect(reply, &QNetworkReply::finished, owner, [this, reply, done = std::move(done)] {
            if (toolReply == reply)
                toolReply.clear();
            const auto data = reply->readAll();
            const auto err = reply->error() == QNetworkReply::NoError
                ? QString() : QStringLiteral("Couldn’t reach GitHub (%1).").arg(reply->errorString());
            reply->deleteLater();
            if (!toolInstalling)
                return;
            if (!err.isEmpty()) {
                done({}, err);
                return;
            }
            const auto doc = QJsonDocument::fromJson(data);
            if (!doc.isObject()) {
                done({}, QStringLiteral("Unexpected GitHub release response."));
                return;
            }
            done(doc.object(), {});
        });
    }

    void fetchBytes(const QUrl &url, qint64 limit, std::function<void(QByteArray, QString)> done)
    {
        auto *reply = ensureNetwork().get(githubRequest(url, 30000));
        toolReply = reply;
        QObject::connect(reply, &QNetworkReply::finished, owner, [this, reply, limit, done = std::move(done)] {
            if (toolReply == reply)
                toolReply.clear();
            const auto data = reply->readAll();
            const auto err = reply->error() != QNetworkReply::NoError
                ? QStringLiteral("Couldn’t download checksum file.")
                : data.size() > limit ? QStringLiteral("Checksum file too large.") : QString();
            reply->deleteLater();
            if (!toolInstalling)
                return;
            done(err.isEmpty() ? data : QByteArray{}, err);
        });
    }

    void downloadVerifiedFile(const QUrl &url, const QString &destPath, const QByteArray &expectedSha256,
                              qint64 maxBytes, std::function<void(QString)> done)
    {
        QDir().mkpath(QFileInfo(destPath).absolutePath());
        auto saver = std::make_shared<QSaveFile>(destPath);
        if (!saver->open(QIODevice::WriteOnly)) {
            done(QStringLiteral("Couldn’t create destination file."));
            return;
        }
        auto hasher = std::make_shared<QCryptographicHash>(QCryptographicHash::Sha256);
        auto written = std::make_shared<qint64>(0);
        auto failed = std::make_shared<QString>();

        auto *reply = ensureNetwork().get(githubRequest(url, 180000));
        toolReply = reply;
        reply->setReadBufferSize(256 * 1024);

        const auto drain = [reply, saver, hasher, written, failed, maxBytes] {
            if (!failed->isEmpty())
                return;
            while (reply->bytesAvailable() > 0) {
                const QByteArray chunk = reply->read(64 * 1024);
                if (chunk.isEmpty())
                    break;
                *written += chunk.size();
                if (*written > maxBytes) {
                    *failed = QStringLiteral("Downloaded file exceeded expected size.");
                    reply->abort();
                    return;
                }
                if (saver->write(chunk) != chunk.size()) {
                    *failed = QStringLiteral("Disk write failed while saving tool.");
                    reply->abort();
                    return;
                }
                hasher->addData(chunk);
            }
        };

        QObject::connect(reply, &QNetworkReply::readyRead, owner, drain);
        QObject::connect(reply, &QNetworkReply::downloadProgress, owner, [this](qint64 received, qint64 total) {
            if (!toolInstalling)
                return;
            const int pct = total > 0 ? qBound(0, int(received * 100 / total), 100) : -1;
            if (pct != toolPercent) {
                toolPercent = pct;
                toolMessage = pct >= 0
                    ? QStringLiteral("Downloading %1 · %2%").arg(toolName).arg(pct)
                    : QStringLiteral("Downloading %1…").arg(toolName);
                emit owner->stateChanged();
            }
        });
        QObject::connect(reply, &QNetworkReply::finished, owner,
                         [this, reply, saver, hasher, failed, expectedSha256, done = std::move(done), drain] {
            if (toolReply == reply)
                toolReply.clear();
            drain();
            const auto netErr = reply->error();
            const auto netErrText = reply->errorString();
            reply->deleteLater();
            if (!toolInstalling) {
                saver->cancelWriting();
                return;
            }
            if (!failed->isEmpty()) {
                saver->cancelWriting();
                done(*failed);
                return;
            }
            if (netErr != QNetworkReply::NoError) {
                saver->cancelWriting();
                done(QStringLiteral("Download failed: %1").arg(netErrText));
                return;
            }
            const QByteArray actual = hasher->result().toHex().toLower();
            if (!expectedSha256.isEmpty() && actual != expectedSha256.toLower()) {
                saver->cancelWriting();
                done(QStringLiteral("SHA-256 verification failed. Try again."));
                return;
            }
            if (!saver->commit()) {
                done(QStringLiteral("Couldn’t save %1 (close any running download first).").arg(toolName));
                return;
            }
            done({});
        });
    }

    void processStdoutChunk(const QByteArray &bytes)
    {
        stdoutBuffer += decodeProcessText(bytes);
        stdoutBuffer.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
        stdoutBuffer.replace(u'\r', u'\n');
        int nl = -1;
        while ((nl = stdoutBuffer.indexOf(u'\n')) >= 0) {
            const QString line = stdoutBuffer.left(nl).trimmed();
            stdoutBuffer.remove(0, nl + 1);
            handleOutputLine(line);
        }
    }

    void handleOutputLine(const QString &line)
    {
        if (line.isEmpty())
            return;
        if (line.startsWith(QStringLiteral("WLDONE|"))) {
            const auto parts = line.split(u'|');
            if (parts.size() >= 2 && !parts.at(1).trimmed().isEmpty())
                completedFilePath = QDir::toNativeSeparators(parts.at(1).trimmed());
            if (parts.size() >= 3 && !parts.at(2).trimmed().isEmpty())
                completedTitle = parts.mid(2).join(u'|').trimmed();
            return;
        }
        if (const auto next = YouTubeDownloader::parseProgressLine(line, currentProgress)) {
            currentProgress = *next;
            emit owner->progressChanged(currentProgress);
        }
    }
};

YouTubeDownloader::YouTubeDownloader(QSettings &settings, QObject *parent)
    : QObject(parent), state(std::make_unique<State>(this, settings))
{}

YouTubeDownloader::~YouTubeDownloader()
{
    cancelToolInstall();
    cancelDownload();
}

QString YouTubeDownloader::normalizeUrl(const QString &raw)
{
    QString trimmed = raw.trimmed();
    if (trimmed.isEmpty())
        return {};
    if (!trimmed.contains(QStringLiteral("://"))) {
        const auto lower = trimmed.toLower();
        if (lower.startsWith(QStringLiteral("youtube.com/")) ||
            lower.startsWith(QStringLiteral("www.youtube.com/")) ||
            lower.startsWith(QStringLiteral("m.youtube.com/")) ||
            lower.startsWith(QStringLiteral("music.youtube.com/")) ||
            lower.startsWith(QStringLiteral("youtu.be/"))) {
            trimmed.prepend(QStringLiteral("https://"));
        }
    }
    return trimmed;
}

bool YouTubeDownloader::isValidMediaUrl(const QString &raw)
{
    const QString text = normalizeUrl(raw);
    if (text.isEmpty() || text.size() > 2048 || text.startsWith(u'-'))
        return false;
    for (const QChar ch : text) {
        if (ch.isSpace() || ch.unicode() < 0x20)
            return false;
    }
    const QUrl url(text, QUrl::StrictMode);
    if (!url.isValid())
        return false;
    const auto scheme = url.scheme().toLower();
    return (scheme == QStringLiteral("https") || scheme == QStringLiteral("http")) &&
           !url.host().trimmed().isEmpty() && url.host().contains(u'.');
}

bool YouTubeDownloader::isYouTubeUrl(const QString &raw)
{
    if (!isValidMediaUrl(raw))
        return false;
    const QUrl url(normalizeUrl(raw), QUrl::StrictMode);
    const auto host = url.host().toLower();
    return host == QStringLiteral("youtu.be") ||
           host == QStringLiteral("youtube.com") ||
           host.endsWith(QStringLiteral(".youtube.com")) ||
           host == QStringLiteral("youtube-nocookie.com") ||
           host.endsWith(QStringLiteral(".youtube-nocookie.com"));
}

QString YouTubeDownloader::urlForYouTubeVideoId(const QString &videoId)
{
    static const QRegularExpression idPattern(QStringLiteral("^[A-Za-z0-9_-]{11}$"));
    const QString id = videoId.trimmed();
    if (!idPattern.match(id).hasMatch())
        return {};
    return QStringLiteral("https://www.youtube.com/watch?v=%1").arg(id);
}

QString YouTubeDownloader::defaultSaveFolder()
{
    const auto downloads = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
    if (downloads.isEmpty())
        return QDir::homePath();
    return QDir::toNativeSeparators(QDir(downloads).filePath(QStringLiteral("WinLook Media")));
}

QString YouTubeDownloader::managedFolder()
{
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    if (local.isEmpty())
        return {};
    return QDir::toNativeSeparators(QDir(local).filePath(QStringLiteral("WinLook/Plugins/YouTubeDownloader")));
}

QString YouTubeDownloader::validateExecutable(const QString &path, const QString &expectedFileName)
{
    if (path.trimmed().isEmpty())
        return {};
    const QFileInfo info(path.trimmed());
    if (!info.isAbsolute() || !info.isFile() || !info.isExecutable())
        return {};
    if (info.fileName().compare(expectedFileName, Qt::CaseInsensitive) != 0)
        return {};
    return QDir::toNativeSeparators(info.absoluteFilePath());
}

QString YouTubeDownloader::findYtDlp(const QString &customPath)
{
    if (const auto custom = validateExecutable(customPath, QStringLiteral("yt-dlp.exe")); !custom.isEmpty())
        return custom;
    if (const auto folder = managedFolder(); !folder.isEmpty()) {
        if (const auto managed = validateExecutable(QDir(folder).filePath(QStringLiteral("yt-dlp.exe")),
                                                    QStringLiteral("yt-dlp.exe"));
            !managed.isEmpty())
            return managed;
    }
    const auto onPath = QStandardPaths::findExecutable(QStringLiteral("yt-dlp"));
    if (const auto valid = validateExecutable(onPath, QStringLiteral("yt-dlp.exe")); !valid.isEmpty())
        return valid;
    return {};
}

QString YouTubeDownloader::findFfmpeg(const QString &customPath)
{
    if (const auto custom = validateExecutable(customPath, QStringLiteral("ffmpeg.exe")); !custom.isEmpty())
        return custom;
    if (const auto folder = managedFolder(); !folder.isEmpty()) {
        if (const auto managed = validateExecutable(QDir(folder).filePath(QStringLiteral("ffmpeg.exe")),
                                                    QStringLiteral("ffmpeg.exe"));
            !managed.isEmpty())
            return managed;
    }
    const auto onPath = QStandardPaths::findExecutable(QStringLiteral("ffmpeg"));
    if (const auto valid = validateExecutable(onPath, QStringLiteral("ffmpeg.exe")); !valid.isEmpty())
        return valid;
    return {};
}

QString YouTubeDownloader::findJsRuntime()
{
    static QString cachedSpec;
    static QElapsedTimer cacheAge;
    if (!cachedSpec.isEmpty() && cacheAge.isValid() && cacheAge.elapsed() < 60'000 &&
        QFileInfo::exists(cachedSpec.section(u':', 1))) {
        return cachedSpec;
    }
    const auto checkCandidate = [](const QString &runtime, const QString &exeName, const QStringList &fallbacks) -> QString {
        const auto onPath = QStandardPaths::findExecutable(QFileInfo(exeName).completeBaseName());
        if (const auto valid = validateExecutable(onPath, exeName); !valid.isEmpty())
            return runtime + u':' + valid;
        for (const auto &candidate : fallbacks) {
            if (const auto valid = validateExecutable(candidate, exeName); !valid.isEmpty())
                return runtime + u':' + valid;
        }
        return {};
    };

    const QString home = QDir::homePath();
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    const QString progFiles = qEnvironmentVariable("ProgramFiles");
    const QString progFiles86 = qEnvironmentVariable("ProgramFiles(x86)");
    const QString managed = managedFolder();

    QStringList denoPaths;
    if (!managed.isEmpty())
        denoPaths.append(QDir(managed).filePath(QStringLiteral("deno.exe")));
    if (!home.isEmpty())
        denoPaths.append(QDir(home).filePath(QStringLiteral(".deno/bin/deno.exe")));
    if (const auto deno = checkCandidate(QStringLiteral("deno"), QStringLiteral("deno.exe"), denoPaths); !deno.isEmpty()) {
        cachedSpec = deno;
        cacheAge.start();
        return deno;
    }

    QStringList nodePaths;
    if (!progFiles.isEmpty())
        nodePaths.append(QDir(progFiles).filePath(QStringLiteral("nodejs/node.exe")));
    if (!progFiles86.isEmpty())
        nodePaths.append(QDir(progFiles86).filePath(QStringLiteral("nodejs/node.exe")));
    if (!local.isEmpty())
        nodePaths.append(QDir(local).filePath(QStringLiteral("Programs/nodejs/node.exe")));
    if (const auto node = checkCandidate(QStringLiteral("node"), QStringLiteral("node.exe"), nodePaths); !node.isEmpty()) {
        cachedSpec = node;
        cacheAge.start();
        return node;
    }

    QStringList bunPaths;
    if (!home.isEmpty())
        bunPaths.append(QDir(home).filePath(QStringLiteral(".bun/bin/bun.exe")));
    if (const auto bun = checkCandidate(QStringLiteral("bun"), QStringLiteral("bun.exe"), bunPaths); !bun.isEmpty()) {
        cachedSpec = bun;
        cacheAge.start();
        return bun;
    }

    if (const auto qjs = checkCandidate(QStringLiteral("quickjs"), QStringLiteral("qjs.exe"), {}); !qjs.isEmpty()) {
        cachedSpec = qjs;
        cacheAge.start();
        return qjs;
    }

    cachedSpec.clear();
    return {};
}

QString YouTubeDownloader::jsRuntimeDisplayName(const QString &runtimeSpec)
{
    const auto spec = runtimeSpec.trimmed().toLower();
    if (spec.startsWith(QStringLiteral("deno")))
        return QStringLiteral("Deno");
    if (spec.startsWith(QStringLiteral("node")))
        return QStringLiteral("Node.js");
    if (spec.startsWith(QStringLiteral("bun")))
        return QStringLiteral("Bun");
    if (spec.startsWith(QStringLiteral("quickjs")))
        return QStringLiteral("QuickJS");
    return {};
}

QByteArray YouTubeDownloader::parseChecksumFile(const QByteArray &content, const QString &assetName)
{
    static const QRegularExpression hashPattern(QStringLiteral("^[a-fA-F0-9]{64}$"));
    const auto lines = QString::fromUtf8(content).split(u'\n', Qt::SkipEmptyParts);
    for (const auto &rawLine : lines) {
        const auto parts = rawLine.trimmed().split(QRegularExpression(QStringLiteral("\\s+")), Qt::SkipEmptyParts);
        if (parts.size() < 2)
            continue;
        QString file = parts.at(1);
        if (file.startsWith(u'*'))
            file.remove(0, 1);
        if (file.compare(assetName, Qt::CaseInsensitive) == 0 && hashPattern.match(parts.at(0)).hasMatch())
            return parts.at(0).toLower().toLatin1();
    }
    return {};
}

QStringList YouTubeDownloader::buildArguments(const MediaDownloadRequest &request, const QString &ffmpegExecutable,
                                              const QString &jsRuntime)
{
    const QString url = normalizeUrl(request.url);
    const QString folder = request.outputFolder.trimmed().isEmpty() ? defaultSaveFolder() : request.outputFolder.trimmed();
    const QString outTemplate = QDir::toNativeSeparators(
        QDir(folder).filePath(QStringLiteral("%(title).120B [%(id)s].%(ext)s")));

    QStringList args{
        QStringLiteral("--newline"),
        QStringLiteral("--no-color"),
        QStringLiteral("--no-exec"),
        QStringLiteral("--encoding"), QStringLiteral("utf-8"),
        QStringLiteral("--windows-filenames"),
        QStringLiteral("--progress"),
        QStringLiteral("--progress-template"),
        QStringLiteral("download:WLPROG|%(progress._percent_str)s|%(progress._speed_str)s|%(progress._eta_str)s|%(info.title)s"),
        QStringLiteral("--print"),
        QStringLiteral("after_move:WLDONE|%(filepath)s|%(title)s"),
        QStringLiteral("-o"),
        outTemplate
    };

    if (!request.allowPlaylist)
        args.append(QStringLiteral("--no-playlist"));

    if (!jsRuntime.trimmed().isEmpty())
        args << QStringLiteral("--js-runtimes") << jsRuntime.trimmed();

    const QFileInfo cookieInfo(request.cookiesFile.trimmed());
    if (!request.cookiesFile.trimmed().isEmpty() && cookieInfo.isAbsolute() && cookieInfo.isFile()) {
        args << QStringLiteral("--cookies") << QDir::toNativeSeparators(cookieInfo.absoluteFilePath());
    } else if (const auto browser = sanitizeCookiesBrowser(request.cookiesBrowser); !browser.isEmpty()) {
        args << QStringLiteral("--cookies-from-browser") << browser;
    }

    const bool hasFfmpeg = !ffmpegExecutable.trimmed().isEmpty();
    if (hasFfmpeg) {
        args.append(QStringLiteral("--ffmpeg-location"));
        args.append(QDir::toNativeSeparators(QFileInfo(ffmpegExecutable).absolutePath()));
    }

    if (request.format == MediaDownloadFormat::AudioMp3) {
        const int bitrate = (request.audioBitrateKbps == 320 || request.audioBitrateKbps == 256 ||
                             request.audioBitrateKbps == 192 || request.audioBitrateKbps == 128)
            ? request.audioBitrateKbps : 192;
        args << QStringLiteral("-f") << QStringLiteral("bestaudio/best")
             << QStringLiteral("-x")
             << QStringLiteral("--audio-format") << QStringLiteral("mp3")
             << QStringLiteral("--audio-quality") << QStringLiteral("%1K").arg(bitrate);
        if (request.embedMetadata) {
            args << QStringLiteral("--embed-metadata")
                 << QStringLiteral("--embed-thumbnail")
                 << QStringLiteral("--convert-thumbnails") << QStringLiteral("jpg");
        }
    } else {
        int maxHeight = 0;
        if (request.videoQuality == QStringLiteral("1080p"))
            maxHeight = 1080;
        else if (request.videoQuality == QStringLiteral("720p"))
            maxHeight = 720;
        else if (request.videoQuality == QStringLiteral("480p"))
            maxHeight = 480;

        QString formatExpr;
        if (hasFfmpeg) {
            if (maxHeight > 0) {
                formatExpr = QStringLiteral(
                    "bv*[height<=%1][ext=mp4]+ba[ext=m4a]/bv*[height<=%1]+ba/b[height<=%1][ext=mp4]/b[height<=%1]/bv*+ba/b")
                    .arg(maxHeight);
            } else {
                formatExpr = QStringLiteral("bv*[ext=mp4]+ba[ext=m4a]/bv*+ba/b[ext=mp4]/b");
            }
            args << QStringLiteral("-f") << formatExpr
                 << QStringLiteral("--merge-output-format") << QStringLiteral("mp4");
        } else {
            formatExpr = maxHeight > 0
                ? QStringLiteral("b[height<=%1][ext=mp4]/b[height<=%1]/b[ext=mp4]/b").arg(maxHeight)
                : QStringLiteral("b[ext=mp4]/b");
            args << QStringLiteral("-f") << formatExpr;
        }
        if (request.embedMetadata && hasFfmpeg)
            args.append(QStringLiteral("--embed-metadata"));
    }

    args << QStringLiteral("--") << url;
    return args;
}

std::optional<MediaDownloadProgress> YouTubeDownloader::parseProgressLine(const QString &line,
                                                                          const MediaDownloadProgress &current)
{
    if (line.startsWith(QStringLiteral("WLPROG|"))) {
        const auto parts = line.split(u'|');
        if (parts.size() < 4)
            return std::nullopt;
        MediaDownloadProgress next = current;
        next.active = true;
        next.postProcessing = false;
        QString pctStr = cleanYtDlpField(parts.at(1));
        pctStr.remove(u'%');
        bool ok = false;
        const double pctVal = pctStr.toDouble(&ok);
        if (ok)
            next.percent = qBound(0, qRound(pctVal), 100);
        next.speed = cleanYtDlpField(parts.at(2));
        next.eta = cleanYtDlpField(parts.at(3));
        if (parts.size() >= 5) {
            const auto title = cleanYtDlpField(parts.mid(4).join(u'|'));
            if (!title.isEmpty())
                next.title = title;
        }
        QStringList detail;
        if (next.percent >= 0)
            detail.append(QStringLiteral("Downloading · %1%").arg(next.percent));
        else
            detail.append(QStringLiteral("Downloading…"));
        if (!next.speed.isEmpty())
            detail.append(next.speed);
        if (!next.eta.isEmpty())
            detail.append(QStringLiteral("ETA %1").arg(next.eta));
        next.phase = detail.join(QStringLiteral(" · "));
        return next;
    }
    if (line.startsWith(QStringLiteral("[youtube]"))) {
        MediaDownloadProgress next = current;
        next.active = true;
        if (line.contains(QStringLiteral("Extracting URL"), Qt::CaseInsensitive) ||
            line.contains(QStringLiteral("Downloading webpage"), Qt::CaseInsensitive)) {
            next.phase = QStringLiteral("Connecting to YouTube…");
            return next;
        }
        if (line.contains(QStringLiteral("player"), Qt::CaseInsensitive) ||
            line.contains(QStringLiteral("JS"), Qt::CaseInsensitive) ||
            line.contains(QStringLiteral("client"), Qt::CaseInsensitive) ||
            line.contains(QStringLiteral("API"), Qt::CaseInsensitive) ||
            line.contains(QStringLiteral("m3u8"), Qt::CaseInsensitive)) {
            next.phase = QStringLiteral("Resolving video streams…");
            return next;
        }
    }
    if (line.startsWith(QStringLiteral("[info]")) && line.contains(QStringLiteral("Downloading"), Qt::CaseInsensitive)) {
        MediaDownloadProgress next = current;
        next.active = true;
        next.phase = QStringLiteral("Preparing download…");
        return next;
    }
    if (line.startsWith(QStringLiteral("[download] Destination:"))) {
        MediaDownloadProgress next = current;
        next.active = true;
        if (next.title.isEmpty()) {
            const QString dest = line.mid(QStringLiteral("[download] Destination:").size()).trimmed();
            const QString base = QFileInfo(dest).completeBaseName();
            if (!base.isEmpty())
                next.title = base;
        }
        next.phase = QStringLiteral("Downloading…");
        return next;
    }
    if (line.startsWith(QStringLiteral("[ExtractAudio]"))) {
        MediaDownloadProgress next = current;
        next.active = true;
        next.postProcessing = true;
        next.percent = 100;
        next.phase = QStringLiteral("Converting to MP3…");
        return next;
    }
    if (line.startsWith(QStringLiteral("[Merger]")) || line.startsWith(QStringLiteral("[VideoRemuxer]"))) {
        MediaDownloadProgress next = current;
        next.active = true;
        next.postProcessing = true;
        next.percent = 100;
        next.phase = QStringLiteral("Merging video and audio…");
        return next;
    }
    if (line.startsWith(QStringLiteral("[Metadata]")) || line.startsWith(QStringLiteral("[EmbedThumbnail]"))) {
        MediaDownloadProgress next = current;
        next.active = true;
        next.postProcessing = true;
        next.percent = 100;
        next.phase = QStringLiteral("Embedding metadata…");
        return next;
    }
    return std::nullopt;
}

QString YouTubeDownloader::ytDlpExecutable() const
{
    return findYtDlp(customYtDlpPath());
}

QString YouTubeDownloader::ffmpegExecutable() const
{
    return findFfmpeg(customFfmpegPath());
}

QString YouTubeDownloader::customYtDlpPath() const
{
    return state->settings.value(prefKey(QStringLiteral("YtDlpPath"))).toString();
}

void YouTubeDownloader::setCustomYtDlpPath(const QString &path)
{
    state->settings.setValue(prefKey(QStringLiteral("YtDlpPath")), path.trimmed());
    emit stateChanged();
}

QString YouTubeDownloader::customFfmpegPath() const
{
    return state->settings.value(prefKey(QStringLiteral("FfmpegPath"))).toString();
}

void YouTubeDownloader::setCustomFfmpegPath(const QString &path)
{
    state->settings.setValue(prefKey(QStringLiteral("FfmpegPath")), path.trimmed());
    emit stateChanged();
}

QString YouTubeDownloader::saveFolder() const
{
    const auto saved = state->settings.value(prefKey(QStringLiteral("SaveFolder"))).toString().trimmed();
    return saved.isEmpty() ? defaultSaveFolder() : QDir::toNativeSeparators(saved);
}

void YouTubeDownloader::setSaveFolder(const QString &folder)
{
    state->settings.setValue(prefKey(QStringLiteral("SaveFolder")), folder.trimmed());
    emit stateChanged();
}

MediaDownloadFormat YouTubeDownloader::defaultFormat() const
{
    return state->settings.value(prefKey(QStringLiteral("DefaultFormat")), 0).toInt() == int(MediaDownloadFormat::AudioMp3)
        ? MediaDownloadFormat::AudioMp3 : MediaDownloadFormat::VideoMp4;
}

void YouTubeDownloader::setDefaultFormat(MediaDownloadFormat format)
{
    state->settings.setValue(prefKey(QStringLiteral("DefaultFormat")), int(format));
    emit stateChanged();
}

QString YouTubeDownloader::defaultVideoQuality() const
{
    const auto q = state->settings.value(prefKey(QStringLiteral("VideoQuality")), QStringLiteral("1080p")).toString();
    if (q == QStringLiteral("best") || q == QStringLiteral("1080p") ||
        q == QStringLiteral("720p") || q == QStringLiteral("480p"))
        return q;
    return QStringLiteral("1080p");
}

void YouTubeDownloader::setDefaultVideoQuality(const QString &quality)
{
    state->settings.setValue(prefKey(QStringLiteral("VideoQuality")), quality);
    emit stateChanged();
}

int YouTubeDownloader::defaultAudioBitrate() const
{
    const int kbps = state->settings.value(prefKey(QStringLiteral("AudioBitrate")), 192).toInt();
    return (kbps == 320 || kbps == 256 || kbps == 192 || kbps == 128) ? kbps : 192;
}

void YouTubeDownloader::setDefaultAudioBitrate(int kbps)
{
    state->settings.setValue(prefKey(QStringLiteral("AudioBitrate")), kbps);
    emit stateChanged();
}

bool YouTubeDownloader::embedMetadata() const
{
    return state->settings.value(prefKey(QStringLiteral("EmbedMetadata")), true).toBool();
}

void YouTubeDownloader::setEmbedMetadata(bool enabled)
{
    state->settings.setValue(prefKey(QStringLiteral("EmbedMetadata")), enabled);
    emit stateChanged();
}

bool YouTubeDownloader::allowPlaylist() const
{
    return state->settings.value(prefKey(QStringLiteral("AllowPlaylist")), false).toBool();
}

void YouTubeDownloader::setAllowPlaylist(bool enabled)
{
    state->settings.setValue(prefKey(QStringLiteral("AllowPlaylist")), enabled);
    emit stateChanged();
}

QString YouTubeDownloader::cookiesBrowser() const
{
    return sanitizeCookiesBrowser(state->settings.value(prefKey(QStringLiteral("CookiesBrowser"))).toString());
}

void YouTubeDownloader::setCookiesBrowser(const QString &browser)
{
    state->settings.setValue(prefKey(QStringLiteral("CookiesBrowser")), sanitizeCookiesBrowser(browser));
    emit stateChanged();
}

QString YouTubeDownloader::cookiesFile() const
{
    return state->settings.value(prefKey(QStringLiteral("CookiesFile"))).toString().trimmed();
}

void YouTubeDownloader::setCookiesFile(const QString &path)
{
    state->settings.setValue(prefKey(QStringLiteral("CookiesFile")), path.trimmed());
    emit stateChanged();
}

QList<MediaDownloadRecord> YouTubeDownloader::history() const
{
    return state->loadHistory();
}

void YouTubeDownloader::clearHistory()
{
    state->settings.remove(prefKey(QStringLiteral("History")));
    emit stateChanged();
}

bool YouTubeDownloader::toolBusy() const
{
    return state->toolInstalling;
}

QString YouTubeDownloader::toolStatus() const
{
    return state->toolMessage;
}

int YouTubeDownloader::toolProgress() const
{
    return state->toolPercent;
}

void YouTubeDownloader::installYtDlp()
{
    if (state->toolInstalling)
        return;
    const QString folder = managedFolder();
    if (folder.isEmpty()) {
        state->finishToolInstall(false, QStringLiteral("LOCALAPPDATA is unavailable."));
        return;
    }
    state->toolInstalling = true;
    state->toolName = QStringLiteral("yt-dlp");
    state->toolPercent = -1;
    state->toolMessage = QStringLiteral("Checking latest yt-dlp release on GitHub…");
    emit stateChanged();

    state->fetchJson(QUrl(QStringLiteral("https://api.github.com/repos/yt-dlp/yt-dlp/releases/latest")),
                     [this, folder](QJsonObject release, QString error) {
        if (!error.isEmpty()) {
            state->finishToolInstall(false, error);
            return;
        }
        QUrl exeUrl, sumsUrl;
        for (const auto &entry : release.value(QStringLiteral("assets")).toArray()) {
            const auto obj = entry.toObject();
            const auto name = obj.value(QStringLiteral("name")).toString();
            const auto dl = QUrl(obj.value(QStringLiteral("browser_download_url")).toString());
            if (name == QStringLiteral("yt-dlp.exe"))
                exeUrl = dl;
            else if (name == QStringLiteral("SHA2-256SUMS"))
                sumsUrl = dl;
        }
        if (!exeUrl.isValid() || !sumsUrl.isValid()) {
            state->finishToolInstall(false, QStringLiteral("Couldn’t find yt-dlp.exe or SHA2-256SUMS in the latest release."));
            return;
        }
        state->toolMessage = QStringLiteral("Fetching yt-dlp checksum…");
        emit stateChanged();
        state->fetchBytes(sumsUrl, 256 * 1024, [this, folder, exeUrl](QByteArray sums, QString err) {
            if (!err.isEmpty()) {
                state->finishToolInstall(false, err);
                return;
            }
            const QByteArray expected = parseChecksumFile(sums, QStringLiteral("yt-dlp.exe"));
            if (expected.isEmpty()) {
                state->finishToolInstall(false, QStringLiteral("Couldn’t verify yt-dlp.exe SHA-256 checksum."));
                return;
            }
            state->toolPercent = 0;
            state->toolMessage = QStringLiteral("Downloading yt-dlp · 0%");
            emit stateChanged();
            const QString dest = QDir(folder).filePath(QStringLiteral("yt-dlp.exe"));
            state->downloadVerifiedFile(exeUrl, dest, expected, maxYtDlpBytes, [this](QString dlErr) {
                if (!dlErr.isEmpty()) {
                    state->finishToolInstall(false, dlErr);
                    return;
                }
                state->finishToolInstall(true, QStringLiteral("yt-dlp is installed and verified."));
            });
        });
    });
}

void YouTubeDownloader::installFfmpeg()
{
    if (state->toolInstalling)
        return;
    const QString folder = managedFolder();
    if (folder.isEmpty()) {
        state->finishToolInstall(false, QStringLiteral("LOCALAPPDATA is unavailable."));
        return;
    }
    state->toolInstalling = true;
    state->toolName = QStringLiteral("ffmpeg");
    state->toolPercent = -1;
    state->toolMessage = QStringLiteral("Checking latest ffmpeg build on GitHub…");
    emit stateChanged();

    state->fetchJson(QUrl(QStringLiteral("https://api.github.com/repos/yt-dlp/FFmpeg-Builds/releases/latest")),
                     [this, folder](QJsonObject release, QString error) {
        if (!error.isEmpty()) {
            state->finishToolInstall(false, error);
            return;
        }
        const QString assetName = QStringLiteral("ffmpeg-master-latest-win64-gpl.zip");
        QUrl zipUrl, sumsUrl;
        for (const auto &entry : release.value(QStringLiteral("assets")).toArray()) {
            const auto obj = entry.toObject();
            const auto name = obj.value(QStringLiteral("name")).toString();
            const auto dl = QUrl(obj.value(QStringLiteral("browser_download_url")).toString());
            if (name == assetName)
                zipUrl = dl;
            else if (name == QStringLiteral("checksums.sha256"))
                sumsUrl = dl;
        }
        if (!zipUrl.isValid() || !sumsUrl.isValid()) {
            state->finishToolInstall(false, QStringLiteral("Couldn’t locate ffmpeg-master-latest-win64-gpl.zip in release."));
            return;
        }
        state->toolMessage = QStringLiteral("Fetching ffmpeg checksum…");
        emit stateChanged();
        state->fetchBytes(sumsUrl, 256 * 1024, [this, folder, assetName, zipUrl](QByteArray sums, QString err) {
            if (!err.isEmpty()) {
                state->finishToolInstall(false, err);
                return;
            }
            const QByteArray expected = parseChecksumFile(sums, assetName);
            if (expected.isEmpty()) {
                state->finishToolInstall(false, QStringLiteral("Couldn’t verify ffmpeg SHA-256 checksum."));
                return;
            }
            auto staging = std::make_shared<QTemporaryDir>();
            if (!staging->isValid()) {
                state->finishToolInstall(false, QStringLiteral("Couldn’t create a temporary extraction folder."));
                return;
            }
            const QString zipPath = staging->filePath(assetName);
            state->toolPercent = 0;
            state->toolMessage = QStringLiteral("Downloading ffmpeg · 0%");
            emit stateChanged();
            state->downloadVerifiedFile(zipUrl, zipPath, expected, maxFfmpegZipBytes,
                                        [this, folder, staging, zipPath](QString dlErr) {
                if (!dlErr.isEmpty()) {
                    state->finishToolInstall(false, dlErr);
                    return;
                }
                state->toolPercent = -1;
                state->toolMessage = QStringLiteral("Extracting ffmpeg.exe…");
                emit stateChanged();

                const QString extractDir = staging->filePath(QStringLiteral("extracted"));
                QDir().mkpath(extractDir);
                auto *tar = new QProcess(this);
                state->extractProcess = tar;
                connect(tar, &QProcess::finished, this, [this, tar, folder, staging, extractDir](int code, QProcess::ExitStatus exit) {
                    if (state->extractProcess == tar)
                        state->extractProcess.clear();
                    tar->deleteLater();
                    if (!state->toolInstalling)
                        return;
                    if (exit != QProcess::NormalExit || code != 0) {
                        state->finishToolInstall(false, QStringLiteral("Couldn’t extract the ffmpeg archive."));
                        return;
                    }
                    QDir().mkpath(folder);
                    bool copiedFfmpeg = false;
                    QDirIterator it(extractDir, QStringList{QStringLiteral("ffmpeg.exe"), QStringLiteral("ffprobe.exe")},
                                    QDir::Files, QDirIterator::Subdirectories);
                    while (it.hasNext()) {
                        const QString src = it.next();
                        const QString name = QFileInfo(src).fileName();
                        const QString dst = QDir(folder).filePath(name);
                        QFile::remove(dst);
                        if (QFile::copy(src, dst) && name.compare(QStringLiteral("ffmpeg.exe"), Qt::CaseInsensitive) == 0)
                            copiedFfmpeg = true;
                    }
                    if (!copiedFfmpeg) {
                        state->finishToolInstall(false, QStringLiteral("ffmpeg.exe wasn’t found inside the archive."));
                        return;
                    }
                    state->finishToolInstall(true, QStringLiteral("ffmpeg is installed and verified."));
                });
                connect(tar, &QProcess::errorOccurred, this, [this, tar](QProcess::ProcessError err) {
                    if (err != QProcess::FailedToStart)
                        return;
                    if (state->extractProcess == tar)
                        state->extractProcess.clear();
                    tar->deleteLater();
                    if (state->toolInstalling)
                        state->finishToolInstall(false, QStringLiteral("Windows tar.exe couldn’t start to extract ffmpeg."));
                });
                tar->start(QStringLiteral("tar.exe"), {QStringLiteral("-xf"), zipPath, QStringLiteral("-C"), extractDir});
            });
        });
    });
}

void YouTubeDownloader::cancelToolInstall()
{
    if (!state->toolInstalling)
        return;
    state->toolInstalling = false;
    state->toolPercent = -1;
    state->toolMessage = QStringLiteral("Installation canceled.");
    state->releaseNetwork();
    if (state->extractProcess) {
        state->extractProcess->kill();
        state->extractProcess->deleteLater();
        state->extractProcess.clear();
    }
    emit stateChanged();
}

bool YouTubeDownloader::removeManagedTools()
{
    if (state->toolInstalling || downloading())
        return false;
    const QString folder = managedFolder();
    if (folder.isEmpty() || !QDir(folder).exists())
        return true;
    const bool ok = QDir(folder).removeRecursively();
    emit stateChanged();
    return ok;
}

bool YouTubeDownloader::downloading() const
{
    return state->downloadActive || (state->downloadProcess && state->downloadProcess->state() != QProcess::NotRunning);
}

const MediaDownloadProgress &YouTubeDownloader::progress() const
{
    return state->currentProgress;
}

QString YouTubeDownloader::lastError() const
{
    return state->errorText;
}

bool YouTubeDownloader::startDownload(const MediaDownloadRequest &request)
{
    if (downloading())
        return false;
    state->errorText.clear();
    const QString url = normalizeUrl(request.url);
    if (!isValidMediaUrl(url)) {
        state->errorText = QStringLiteral("Enter a valid http:// or https:// media URL.");
        emit stateChanged();
        return false;
    }
    const QString ytDlp = ytDlpExecutable();
    if (ytDlp.isEmpty()) {
        state->errorText = QStringLiteral("yt-dlp isn’t installed yet. Select Install yt-dlp first.");
        emit stateChanged();
        return false;
    }
    const QString ffmpeg = ffmpegExecutable();
    if (request.format == MediaDownloadFormat::AudioMp3 && ffmpeg.isEmpty()) {
        state->errorText = QStringLiteral("ffmpeg is required for MP3 downloads. Select Install ffmpeg.");
        emit stateChanged();
        return false;
    }

    MediaDownloadRequest resolved = request;
    resolved.url = url;
    if (resolved.outputFolder.trimmed().isEmpty())
        resolved.outputFolder = saveFolder();
    if (!QDir().mkpath(resolved.outputFolder)) {
        state->errorText = QStringLiteral("Couldn’t create the save folder.");
        emit stateChanged();
        return false;
    }

    state->activeRequest = resolved;
    state->stdoutBuffer.clear();
    state->stderrBuffer.clear();
    state->completedFilePath.clear();
    state->completedTitle.clear();
    state->downloadActive = true;
    state->canceledByUser = false;
    state->currentProgress = {true, false, -1, {}, {}, {}, QStringLiteral("Starting download · Connecting…")};

    auto *proc = new QProcess(this);
    state->downloadProcess = proc;
    proc->setWorkingDirectory(resolved.outputFolder);
    auto env = QProcessEnvironment::systemEnvironment();
    env.insert(QStringLiteral("PYTHONUTF8"), QStringLiteral("1"));
    env.insert(QStringLiteral("PYTHONIOENCODING"), QStringLiteral("utf-8"));
    proc->setProcessEnvironment(env);

    connect(proc, &QProcess::readyReadStandardOutput, this, [this, proc] {
        state->processStdoutChunk(proc->readAllStandardOutput());
    });
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc] {
        const auto chunk = proc->readAllStandardError();
        if (state->stderrBuffer.size() < 64 * 1024)
            state->stderrBuffer += decodeProcessText(chunk);
    });
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError err) {
        if (err != QProcess::FailedToStart)
            return;
        if (state->downloadProcess == proc)
            state->downloadProcess.clear();
        proc->deleteLater();
        state->downloadActive = false;
        state->currentProgress = {};
        state->errorText = QStringLiteral("Couldn’t start yt-dlp.");
        emit progressChanged(state->currentProgress);
        emit stateChanged();
        emit downloadFinished(false, {}, state->errorText);
    });
    connect(proc, &QProcess::finished, this, [this, proc](int exitCode, QProcess::ExitStatus exitStatus) {
        state->processStdoutChunk(proc->readAllStandardOutput());
        if (!state->stdoutBuffer.trimmed().isEmpty()) {
            state->handleOutputLine(state->stdoutBuffer.trimmed());
            state->stdoutBuffer.clear();
        }
        state->stderrBuffer += decodeProcessText(proc->readAllStandardError());
        if (state->downloadProcess == proc)
            state->downloadProcess.clear();
        proc->deleteLater();

        const bool canceled = state->canceledByUser;
        const QString title = !state->completedTitle.isEmpty() ? state->completedTitle
            : !state->currentProgress.title.isEmpty() ? state->currentProgress.title
            : !state->completedFilePath.isEmpty() ? QFileInfo(state->completedFilePath).completeBaseName()
            : QStringLiteral("Media download");
        state->downloadActive = false;
        state->currentProgress = {};
        emit progressChanged(state->currentProgress);

        if (canceled) {
            state->errorText = QStringLiteral("Download canceled.");
            emit stateChanged();
            emit downloadFinished(false, {}, state->errorText);
            return;
        }
        if (exitStatus == QProcess::NormalExit && exitCode == 0) {
            MediaDownloadRecord record;
            record.title = title;
            record.filePath = state->completedFilePath;
            record.url = state->activeRequest.url;
            record.format = state->activeRequest.format;
            record.completedAtMs = QDateTime::currentMSecsSinceEpoch();
            state->appendHistory(record);
            state->errorText.clear();
            emit stateChanged();
            emit downloadFinished(true, record, {});
        } else {
            state->errorText = friendlyYtDlpError(state->stderrBuffer, exitCode);
            emit stateChanged();
            emit downloadFinished(false, {}, state->errorText);
        }
    });

    proc->start(ytDlp, buildArguments(resolved, ffmpeg, findJsRuntime()));
    emit progressChanged(state->currentProgress);
    emit stateChanged();
    return true;
}

void YouTubeDownloader::cancelDownload()
{
    if (!downloading())
        return;
    state->canceledByUser = true;
    if (state->downloadProcess)
        state->downloadProcess->kill();
}

void YouTubeDownloader::releaseIdleResources()
{
    if (!state->toolInstalling)
        state->releaseNetwork();
    if (!downloading()) {
        state->stdoutBuffer.clear();
        state->stdoutBuffer.squeeze();
        state->stderrBuffer.clear();
        state->stderrBuffer.squeeze();
    }
}

#ifdef WINLOOK_TEST_FIXTURE
void YouTubeDownloader::recordCompletedForTest(const MediaDownloadRecord &record)
{
    state->appendHistory(record);
    emit stateChanged();
    emit downloadFinished(true, record, {});
}
#endif
