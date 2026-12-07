#pragma once

#include <QObject>
#include <QByteArray>
#include <QHash>
#include <QString>
#include <QStringList>
#include <QVector>
#include <memory>

class QTimer;

struct DisplayLevel {
    QString id;
    QString name;
    QString screen;
    int percent = -1;
    bool software = false;
};

struct MonitorIdentity {
    QString id;
    QString name;
};

QHash<QString, MonitorIdentity> connectedMonitorIdentities();
bool focusAgentWindow(const QString &client, quint32 processId, bool windowsTerminal, const QString &sessionTitle);
#ifdef WINLOOK_TEST_FIXTURE
bool codexTargetMatchesForTest(quint32 expectedPid);
#endif

struct Playback {
    QString identity;
    QString source;
    QString sourceId;
    QString title;
    QString artist;
    QString album;
    QByteArray artwork;
    qint64 position = 0;
    qint64 duration = 0;
    qint64 observedAt = 0;
    bool playing = false;
    bool previous = false;
    bool toggle = false;
    bool next = false;
    bool seek = false;
    bool shuffle = false;
    bool shuffled = false;
    bool shuffleStateKnown = false;
    bool repeat = false;
    int repeatMode = -1;
    double rate = 1;
};

struct MediaSource {
    QString id;
    QString label;
    bool selected = false;
};

enum class MediaCommand { Previous, Toggle, Next, Seek, Shuffle, Repeat };
enum class RadioControl { Wifi, Bluetooth };

struct AudioEndpoint {
    QString id;
    QString name;
    bool current = false;
};

enum class PowerSource { Unknown, Battery, AC };
struct BatteryStatus {
    int percent = -1;
    PowerSource source = PowerSource::Unknown;
    bool charging = false;
};

struct SystemStatus {
    QString outputId;
    QString outputName;
    QStringList headphones;
    int microphoneMuted = -1;
    int volume = -1;
    bool muted = false;
    BatteryStatus battery;
    int wifi = -1;
    QString wifiName;
    int bluetooth = -1;
    bool bluetoothConnected = false;
};

class BrightnessWorker : public QObject {
    Q_OBJECT
public:
    BrightnessWorker();
    ~BrightnessWorker() override;
    void scan();
    void refreshLevels();
    void setLevel(const QString &id, int percent);
    void shutdown();
signals:
    void displaysChanged(const QVector<DisplayLevel> &displays);
    void levelChanged(const QString &id, int percent, bool success);
    void levelsRead(const QVector<DisplayLevel> &levels);
private:
    struct State;
    std::unique_ptr<State> state;
};

class MediaWorker : public QObject {
    Q_OBJECT
public:
    MediaWorker();
    ~MediaWorker() override;
    void startWatching();
    void refresh();
    void control(const QString &identity, MediaCommand command, qint64 position = 0);
    void requestSources();
    void selectSource(const QString &id);
    void shutdown();
signals:
    void playbackChanged(const Playback &playback);
    void seekFinished(const QString &identity, qint64 position, bool accepted);
    void sourcesChanged(const QVector<MediaSource> &sources);
private:
    void finishArtwork(quint64 requestId, QByteArray artwork);
    void scheduleRefresh();
    struct State;
    std::unique_ptr<State> state;
    QTimer *watchTimer = nullptr;
};

class SystemWorker : public QObject {
    Q_OBJECT
public:
    SystemWorker();
    ~SystemWorker() override;
    void refresh(bool includeRadios);
    void setVolume(int percent);
    void requestAudioOutputs();
    void selectAudioOutput(const QString &id);
    void requestAudioInputs();
    void selectAudioInput(const QString &id);
    void toggleMicrophoneMute();
    void refreshAlerts();
    void toggleMute();
    void toggleRadio(RadioControl radio);
    void watchAudioPeak(const QString &sourceId);
    void releaseIdleControls();
    void shutdown();
signals:
    void statusChanged(const SystemStatus &status);
    void volumeApplied(int requested);
    void audioOutputsChanged(const QVector<AudioEndpoint> &outputs);
    void audioInputsChanged(const QVector<AudioEndpoint> &inputs);
    void audioOutputFailed();
    void microphoneChangeFailed();
    void alertsChanged(const SystemStatus &status);
    void radioSettingsNeeded(RadioControl radio);
    void audioPeak(float peak);
private:
    struct State;
    std::unique_ptr<State> state;
    State &ensureState();
    QTimer *meterTimer = nullptr;
};

void requestRadioToggle(SystemWorker *worker, RadioControl radio);
void openAppleMusic();

struct UsbDeviceChange {
    QString path;
    bool connected = false;
};

enum class UsbIcon { Generic, Mouse, Headphones, Keyboard };
struct UsbDevice {
    QString id;
    QString name;
    UsbIcon icon = UsbIcon::Generic;
    QString interfaceId;
};

quintptr watchUsbDevices(quintptr window);
void unwatchUsbDevices(quintptr subscription);
UsbDeviceChange usbDeviceChange(quintptr reason, qintptr details);
UsbDevice describeUsbDevice(const QString &path);
QVector<UsbDevice> presentUsbDevices();

bool windowsAnimationsEnabled();
void setWindowAlwaysOnTop(quintptr handle, bool enabled);
bool foregroundFullscreenOnPrimary();
bool setPillCaptureExcluded(quintptr handle, bool exclude);
