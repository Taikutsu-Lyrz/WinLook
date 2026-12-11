#pragma once

#include <QHash>
#include <QList>
#include <QObject>
#include <QString>
#include <QTimer>
#include <memory>

enum class PeripheralKind {
    Generic,
    Headphones,
    Mouse,
    Keyboard,
    Gamepad,
    Stylus
};

enum class PeripheralPowerState {
    Unknown,
    Discharging,
    Charging,
    Full,
    Wired
};

struct PeripheralBatteryInfo {
    QString id;
    QString name;
    QString source;
    PeripheralKind kind = PeripheralKind::Generic;
    PeripheralPowerState power = PeripheralPowerState::Unknown;
    int percent = -1;
    bool connected = false;
    bool approximate = false;

    QString statusLabel(int lowThreshold = 20) const;
    QString percentLabel() const;
    bool operator==(const PeripheralBatteryInfo &) const = default;
};

struct PeripheralBatteryAlert {
    enum class Kind { Connected, Low, Critical, Charging, Full };
    Kind kind = Kind::Connected;
    PeripheralBatteryInfo device;
    QString headline;
};

class PeripheralBatteryMonitor : public QObject {
    Q_OBJECT
public:
    explicit PeripheralBatteryMonitor(QObject *parent = nullptr);
    ~PeripheralBatteryMonitor() override;

    void setEnabled(bool enabled);
    bool isEnabled() const { return enabled; }
    void setSuspended(bool suspended);
    void setLowThreshold(int percent);
    int lowThreshold() const { return lowAlertThreshold; }
    void setAlertsEnabled(bool enabled);
    bool alertsEnabled() const { return emitAlerts; }
    void setIncludeDisconnected(bool include);
    bool includeDisconnected() const { return showDisconnected; }

    void refresh(bool forceUncached = false);
    bool scanning() const;
    const QList<PeripheralBatteryInfo> &devices() const { return currentDevices; }
    QList<PeripheralBatteryInfo> visibleDevices() const;
    const PeripheralBatteryInfo *primaryConnected() const;

    // Deterministic entry point used by automated tests and direct snapshot updates.
    void applySnapshot(QList<PeripheralBatteryInfo> snapshot);

    static QList<PeripheralBatteryInfo> scanWindowsDevices(bool forceUncached = false);
    static PeripheralKind inferKind(const QString &name, const QString &category = {});
    static QString cleanDeviceName(QString name);

signals:
    void devicesChanged();
    void alertTriggered(const PeripheralBatteryAlert &alert);

private:
    struct TrackedDevice {
        bool connected = false;
        int lastPercent = -1;
        PeripheralPowerState lastPower = PeripheralPowerState::Unknown;
        bool lowAlerted = false;
        bool criticalAlerted = false;
        bool fullAlerted = false;
    };

    void processTransitions(const QList<PeripheralBatteryInfo> &snapshot);

    QTimer pollTimer;
    QList<PeripheralBatteryInfo> currentDevices;
    QHash<QString, TrackedDevice> history;
    bool enabled = false;
    bool suspended = false;
    bool emitAlerts = true;
    bool showDisconnected = false;
    bool hasBaseline = false;
    int lowAlertThreshold = 20;
    struct State;
    std::unique_ptr<State> state;
};
