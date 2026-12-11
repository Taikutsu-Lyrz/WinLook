#pragma once

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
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
    QString cookiesBrowser;
    QString cookiesFile;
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

class YouTubeDownloader final : public QObject {
    Q_OBJECT
public:
    explicit YouTubeDownloader(QSettings &settings, QObject *parent = nullptr);
    ~YouTubeDownloader() override;

    static QString normalizeUrl(const QString &raw);
    static bool isValidMediaUrl(const QString &url);
    static bool isYouTubeUrl(const QString &url);
    static QString urlForYouTubeVideoId(const QString &videoId);
    static QString defaultSaveFolder();
    static QString managedFolder();
    static QString validateExecutable(const QString &path, const QString &expectedFileName);
    static QString findYtDlp(const QString &customPath = {});
    static QString findFfmpeg(const QString &customPath = {});
    static QString findJsRuntime();
    static QString jsRuntimeDisplayName(const QString &runtimeSpec);
    static QByteArray parseChecksumFile(const QByteArray &content, const QString &assetName);
    static QStringList buildArguments(const MediaDownloadRequest &request, const QString &ffmpegExecutable,
                                      const QString &jsRuntime = {});
    static std::optional<MediaDownloadProgress> parseProgressLine(const QString &line,
                                                                  const MediaDownloadProgress &current);

    QString ytDlpExecutable() const;
    QString ffmpegExecutable() const;
    QString customYtDlpPath() const;
    void setCustomYtDlpPath(const QString &path);
    QString customFfmpegPath() const;
    void setCustomFfmpegPath(const QString &path);

    QString saveFolder() const;
    void setSaveFolder(const QString &folder);
    MediaDownloadFormat defaultFormat() const;
    void setDefaultFormat(MediaDownloadFormat format);
    QString defaultVideoQuality() const;
    void setDefaultVideoQuality(const QString &quality);
    int defaultAudioBitrate() const;
    void setDefaultAudioBitrate(int kbps);
    bool embedMetadata() const;
    void setEmbedMetadata(bool enabled);
    bool allowPlaylist() const;
    void setAllowPlaylist(bool enabled);
    QString cookiesBrowser() const;
    void setCookiesBrowser(const QString &browser);
    QString cookiesFile() const;
    void setCookiesFile(const QString &path);

    QList<MediaDownloadRecord> history() const;
    void clearHistory();

    bool toolBusy() const;
    QString toolStatus() const;
    int toolProgress() const;
    void installYtDlp();
    void installFfmpeg();
    void cancelToolInstall();
    bool removeManagedTools();

    bool downloading() const;
    const MediaDownloadProgress &progress() const;
    QString lastError() const;
    bool startDownload(const MediaDownloadRequest &request);
    void cancelDownload();
    void releaseIdleResources();

#ifdef WINLOOK_TEST_FIXTURE
    void recordCompletedForTest(const MediaDownloadRecord &record);
#endif

signals:
    void stateChanged();
    void progressChanged(const MediaDownloadProgress &progress);
    void downloadFinished(bool ok, const MediaDownloadRecord &record, const QString &error);
    void toolInstallFinished(bool ok, const QString &toolName, const QString &message);

private:
    struct State;
    std::unique_ptr<State> state;
};
