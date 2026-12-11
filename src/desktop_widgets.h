#pragma once

#include "peripheral_battery.h"

#include <QColor>
#include <QList>
#include <QObject>
#include <QSize>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>

class QSettings;
class QWidget;

struct SystemMonitorSample {
    int cpuPercent = -1;
    int cpuTempC = -1;
    int ramPercent = -1;
    double ramUsedGb = 0.0;
    double ramTotalGb = 0.0;
    int gpuPercent = -1;
    int gpuTempC = -1;
    QString gpuName;
    bool gpuAvailable = false;
    int vramPercent = -1;
    double vramUsedGb = 0.0;
    double vramTotalGb = 0.0;
    bool vramAvailable = false;
    double netDownBps = 0.0;
    double netUpBps = 0.0;
    bool netAvailable = false;
    int activeFps = -1;
    QString activeFpsApp;
    bool fpsNeedsAdmin = false;
};

class SystemMonitorSampler {
public:
    virtual ~SystemMonitorSampler() = default;
    virtual void setFpsMonitoringEnabled(bool enabled) = 0;
    virtual SystemMonitorSample sample(bool cpuTemperature, bool gpuTemperature, bool vram,
                                       bool network, bool fps) = 0;
};

struct DesktopWidgetTheme {
    bool dark = true;
    QColor shell;
    QColor outline;
    QColor card;
    QColor cardOutline;
    QColor quick;
    QColor foreground;
    QColor subtle;
    QColor track;
};

enum class WidgetBackdrop {
    Solid = 0,
    Translucent = 1,
    Minimal = 2
};

enum class WidgetLayer {
    Desktop = 0,
    AboveWindows = 1,
    GameOverlay = 2
};

struct DesktopWidgetDescriptor {
    QString id;
    QString name;
    QString description;
};

class DesktopWidgets final : public QObject {
    Q_OBJECT
public:
    static inline const QString systemMonitorId = QStringLiteral("system-monitor");
    static inline const QString peripheralBatteryId = QStringLiteral("peripheral-battery");
    static inline const QString clockId = QStringLiteral("desktop-clock");

    explicit DesktopWidgets(QSettings &settings, QObject *parent = nullptr);
    ~DesktopWidgets() override;

    static QList<DesktopWidgetDescriptor> catalog();
    static DesktopWidgetDescriptor descriptor(const QString &id);

    bool isActive(const QString &id) const;
    bool hasAnyActive() const;
    void setActive(const QString &id, bool active);
    void hideAll();

    bool isLocked(const QString &id) const;
    void setLocked(const QString &id, bool locked);
    WidgetLayer layer(const QString &id) const;
    void setLayer(const QString &id, WidgetLayer mode);
    bool isAlwaysOnTop(const QString &id) const;
    void setAlwaysOnTop(const QString &id, bool onTop);
    WidgetBackdrop backdrop(const QString &id) const;
    void setBackdrop(const QString &id, WidgetBackdrop style);
    bool isCompact(const QString &id) const;
    void setCompact(const QString &id, bool compact);
    void resetPosition(const QString &id);

    // System monitor widget options
    bool showCpu() const;
    void setShowCpu(bool show);
    bool showCpuTemp() const;
    void setShowCpuTemp(bool show);
    bool showRam() const;
    void setShowRam(bool show);
    bool showGpu() const;
    void setShowGpu(bool show);
    bool showGpuTemp() const;
    void setShowGpuTemp(bool show);
    bool showVram() const;
    void setShowVram(bool show);
    bool showNetwork() const;
    void setShowNetwork(bool show);
    bool showFps() const;
    void setShowFps(bool show);
    int systemMonitorIntervalMs() const;
    void setSystemMonitorIntervalMs(int ms);
    const SystemMonitorSample &lastSystemSample() const;

    // Peripheral battery widget options
    bool peripheralWidgetShowDisconnected() const;
    void setPeripheralWidgetShowDisconnected(bool show);
    void setPeripheralDevices(const QList<PeripheralBatteryInfo> &devices, int lowThreshold);
    void setPeripheralAvailable(bool available);

    // Clock widget options
    bool clock24Hour() const;
    void setClock24Hour(bool enabled);
    bool clockShowSeconds() const;
    void setClockShowSeconds(bool enabled);
    bool clockShowDate() const;
    void setClockShowDate(bool enabled);
    QString clockFontFamily() const;
    void setClockFontFamily(const QString &family);
    QSize clockCustomSize() const;
    void setClockCustomSize(const QSize &size);
    void resetClockSize();

    void setTheme(const DesktopWidgetTheme &theme);
    void setCaptureExcluded(bool excluded);
    void setHostVisible(bool visible);
    void setSuspended(bool suspended);
    void restoreScreens();

    // Test & inspection helpers
    QWidget *overlayWidget(const QString &id) const;
    void injectSystemSampleForTest(const SystemMonitorSample &sample);
    static SystemMonitorSample readSystemSampleOnce();

    std::function<void(const QString &id)> customizeRequested;
    std::function<void()> stateChanged;
    std::function<void()> peripheralRefreshRequested;

private:
    struct State;
    std::unique_ptr<State> state;
};
