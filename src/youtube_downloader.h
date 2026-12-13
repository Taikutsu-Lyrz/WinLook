#pragma once
#include "download_engine.h"

class YouTubeDownloader final : public QObject, public DownloadEngine {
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

    void observe(QObject *client, std::function<void()> refresh) override;
    QString videoUrl(const QString &id) const override { return urlForYouTubeVideoId(id); }
    QString runtime() const override { return jsRuntimeDisplayName(findJsRuntime()); }
    QString ytDlpExecutable() const override;
    QString ffmpegExecutable() const override;
    QString customYtDlpPath() const override;
    void setCustomYtDlpPath(const QString &path) override;
    QString customFfmpegPath() const override;
    void setCustomFfmpegPath(const QString &path) override;

    QString saveFolder() const override;
    void setSaveFolder(const QString &folder) override;
    MediaDownloadFormat defaultFormat() const override;
    void setDefaultFormat(MediaDownloadFormat format) override;
    QString defaultVideoQuality() const override;
    void setDefaultVideoQuality(const QString &quality) override;
    int defaultAudioBitrate() const override;
    void setDefaultAudioBitrate(int kbps) override;
    bool embedMetadata() const override;
    void setEmbedMetadata(bool enabled) override;
    bool allowPlaylist() const override;
    void setAllowPlaylist(bool enabled) override;
    QList<MediaDownloadRecord> history() const override;
    void clearHistory() override;

    bool toolBusy() const override;
    QString toolStatus() const override;
    int toolProgress() const override;
    void installYtDlp() override;
    void installFfmpeg() override;
    // Host-side setup only; keep DownloadEngine's published vtable unchanged.
    enum class Tool { YtDlp, Ffmpeg, Deno };
    enum class ToolSource { Missing, Managed, Custom, System };
    struct ToolInfo {
        Tool tool = Tool::YtDlp;
        ToolSource source = ToolSource::Missing;
        QString path;
        QString version;
        QString runtimeName;
        bool incomplete = false;
    };
    static constexpr Tool allTools[] = {Tool::YtDlp, Tool::Ffmpeg, Tool::Deno};
    QList<Tool> missingTools() const;
    ToolInfo toolInfo(Tool tool) const;
    void installTool(Tool tool);
    bool removeManagedTool(Tool tool);
    void installDeno();
    static bool hasFfprobe(const QString &ffmpegExecutable);
    static QStringList managedFiles(Tool tool);
    static void removeStaleTempFiles();
    void cancelToolInstall() override;
    bool removeManagedTools() override;

    bool downloading() const override;
    const MediaDownloadProgress &progress() const override;
    QString lastError() const override;
    bool startDownload(const MediaDownloadRequest &request) override;
    void cancelDownload() override;
    void releaseIdleResources() override;

#ifdef WINLOOK_TEST_FIXTURE
    void recordCompletedForTest(const MediaDownloadRecord &record);
#endif

signals:
    void stateChanged();
    void progressChanged(const MediaDownloadProgress &progress);
    void downloadFinished(bool ok, const MediaDownloadRecord &record, const QString &error);
    void toolInstallFinished(bool ok, const QString &toolName, const QString &message);
    void toolInfoChanged();

private:
    struct State;
    std::unique_ptr<State> state;
};
