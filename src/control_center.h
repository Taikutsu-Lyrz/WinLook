#pragma once

#include "native_windows.h"

#include <QPoint>
#include <QWidget>
#include <functional>
#include <memory>

class QSettings;
struct ReleaseUpdate;
class QAction;
class QShowEvent;
class QHideEvent;
class QDragEnterEvent;
class QDragMoveEvent;
class QDragLeaveEvent;
class QDropEvent;
class BrowserBridge;
class DesktopLyrics;
#ifdef WINLOOK_TEST_FIXTURE
struct WindowsNotification;
struct PeripheralBatteryInfo;
struct SystemMonitorSample;
#endif

class ControlCenter : public QWidget {
    Q_OBJECT
public:
    explicit ControlCenter(QSettings &settings);
    ~ControlCenter() override;
    void place();
    void toggle();
    void setTheme(const QString &theme);
    void attachBrowserBridge(BrowserBridge *bridge);
    void attachDesktopLyrics(DesktopLyrics *lyrics);
    void attachUpdateActions(QAction *automatic, QAction *startup, QAction *unsignedInstallers, QAction *check, QAction *install = nullptr,
                             QAction *cancelDownload = nullptr);
    void setPlayback(const Playback &playback);
    void acknowledgeSeek(const QString &identity, qint64 position, bool accepted);
    void setAudioPeak(float peak);
    void setSystemStatus(const SystemStatus &status);
    void setRadioStatus(const SystemStatus &status);
    void acknowledgeVolume(int requested);
    void setDisplays(const QVector<DisplayLevel> &displays);
    void updateDisplayLevels(const QVector<DisplayLevel> &levels);
    void acknowledgeBrightness(const QString &id, int percent, bool success);
    void showSources(const QVector<MediaSource> &sources);
    void tick();
    bool isExpanded() const;
    void releaseIdlePanel();
    bool releaseIdleResources();
    bool isEditingBrightness() const;
    bool hasPinnedVolume() const;
    bool hasPinnedBrightness() const;
    bool wantsBrightnessPins() const;
    void showAudioOutputs(const QVector<AudioEndpoint> &outputs);
    void showAudioInputs(const QVector<AudioEndpoint> &inputs);
    void showStatus(const QString &message);
#ifdef WINLOOK_TEST_FIXTURE
    void simulateVideoDownloadForTest(const QString &path);
    void setDownloaderSetupForTest(int percent);
    void showWindowsNotificationForTest(WindowsNotification item);
    void triggerColorPickedForTest(const QColor &color);
    void triggerOcrResultForTest(const QString &text, int lineCount, const QString &error = {});
    void setPeripheralBatteriesForTest(const QList<PeripheralBatteryInfo> &devices);
    void setSystemMonitorSampleForTest(const SystemMonitorSample &sample);
    QWidget *desktopWidgetForTest(const QString &id) const;
    int shortcutDropDirectionForTest() const;
    void setPrimaryFullscreenForTest(bool fullscreen);
    QRectF paintedShellForTest() const;
    bool notificationCaptureExcludedForTest() const;
    bool sendGlobalShortcutForTest();
#endif
    void showStartupGreeting();
    void prepareForUpdate(std::function<void(QString)> done);
    void setUpdateDownloadProgress(int percent);
    void setAvailableUpdate(const ReleaseUpdate &release);
    void showUpdatedWelcome(const ReleaseUpdate &release);
    void setInstalledReleaseNotes(const QString &version, const QString &notes);
    void showUpdateStatus(const QString &message, bool inProgress = false, bool offerInstall = false);
    void updateAlerts(const SystemStatus &sample);
signals:
    void themeChanged(const QString &theme);
    void chromeCompanionFolderRequested();
    void chromeCompanionKeyRequested();
    void panelOpened();
    void panelClosed();
    void audioMeterRequested(const QString &sourceId);
    void showTrayMenu(const QPoint &point);
    void playbackCommand(const QString &identity, MediaCommand command, qint64 position);
    void sourcesRequested();
    void sourceSelected(const QString &id);
    void volumeRequested(int percent);
    void muteRequested();
    void audioOutputsRequested();
    void audioOutputSelected(const QString &id);
    void audioInputsRequested();
    void audioInputSelected(const QString &id);
    void microphoneMuteRequested();
    void powerStatusChanged();
    void pinnedControlsChanged();
    void brightnessRequested(const QString &id, int percent);
    void radioRequested(RadioControl radio);
    void focusFinished();
protected:
    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override;
    bool eventFilter(QObject *target, QEvent *event) override;
    void changeEvent(QEvent *event) override;
    void paintEvent(QPaintEvent *) override;
    void resizeEvent(QResizeEvent *) override;
    void mousePressEvent(QMouseEvent *) override;
    void enterEvent(QEnterEvent *) override;
    void leaveEvent(QEvent *) override;
    void keyPressEvent(QKeyEvent *) override;
    void showEvent(QShowEvent *) override;
    void hideEvent(QHideEvent *) override;
    void dragEnterEvent(QDragEnterEvent *) override;
    void dragMoveEvent(QDragMoveEvent *) override;
    void dragLeaveEvent(QDragLeaveEvent *) override;
    void dropEvent(QDropEvent *) override;
private:
    struct State;
    std::unique_ptr<State> state;
};
