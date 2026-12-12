#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <functional>
#include <memory>
#include <optional>

class QSettings;

enum class MediaDownloadFormat {
    VideoMp4 = 0,
    AudioMp3 = 1
};

struct MediaDownloadRequest {
    QString url;
    MediaDownloadFormat format = MediaDownloadFormat::VideoMp4;
    QString videoQuality = QStringLiteral("1080p");
    int audioBitrateKbps = 192;
    QString outputFolder;
    bool embedMetadata = true;
    bool allowPlaylist = false;
};

struct MediaDownloadProgress {
    bool active = false;
    bool postProcessing = false;
    int percent = -1;
    QString speed;
    QString eta;
    QString title;
    QString phase;
};

struct MediaDownloadRecord {
    QString title;
    QString filePath;
    QString url;
    MediaDownloadFormat format = MediaDownloadFormat::VideoMp4;
    qint64 completedAtMs = 0;
};


class DownloadEngine {
public:
    virtual ~DownloadEngine() = default;
    virtual void observe(QObject *client, std::function<void()> refresh) = 0;
    virtual QString videoUrl(const QString &id) const = 0;
    virtual QString runtime() const = 0;
    virtual QString ytDlpExecutable() const = 0;
    virtual QString ffmpegExecutable() const = 0;
    virtual QString customYtDlpPath() const = 0;
    virtual void setCustomYtDlpPath(const QString &path) = 0;
    virtual QString customFfmpegPath() const = 0;
    virtual void setCustomFfmpegPath(const QString &path) = 0;

    virtual QString saveFolder() const = 0;
    virtual void setSaveFolder(const QString &folder) = 0;
    virtual MediaDownloadFormat defaultFormat() const = 0;
    virtual void setDefaultFormat(MediaDownloadFormat format) = 0;
    virtual QString defaultVideoQuality() const = 0;
    virtual void setDefaultVideoQuality(const QString &quality) = 0;
    virtual int defaultAudioBitrate() const = 0;
    virtual void setDefaultAudioBitrate(int kbps) = 0;
    virtual bool embedMetadata() const = 0;
    virtual void setEmbedMetadata(bool enabled) = 0;
    virtual bool allowPlaylist() const = 0;
    virtual void setAllowPlaylist(bool enabled) = 0;
    virtual QList<MediaDownloadRecord> history() const = 0;
    virtual void clearHistory() = 0;

    virtual bool toolBusy() const = 0;
    virtual QString toolStatus() const = 0;
    virtual int toolProgress() const = 0;
    virtual void installYtDlp() = 0;
    virtual void installFfmpeg() = 0;
    virtual void cancelToolInstall() = 0;
    virtual bool removeManagedTools() = 0;

    virtual bool downloading() const = 0;
    virtual const MediaDownloadProgress &progress() const = 0;
    virtual QString lastError() const = 0;
    virtual bool startDownload(const MediaDownloadRequest &request) = 0;
    virtual void cancelDownload() = 0;
    virtual void releaseIdleResources() = 0;

};
using CreateDownloader = DownloadEngine *(*)(QSettings *);
