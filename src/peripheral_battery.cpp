#include "peripheral_battery.h"
#include "local_plugin.h"

#include <QFutureWatcher>
#include <QPointer>
#include <QPromise>
#include <QRegularExpression>
#include <QScopeGuard>
#include <QSet>
#include <QThreadPool>
#include <QUuid>
#include <algorithm>
#include <chrono>
#include <cwchar>
#include <tuple>
#include <utility>
#include <vector>
QString PeripheralBatteryInfo::statusLabel(int lowThreshold) const
{
    if (!connected)
        return QStringLiteral("Disconnected");
    if (power == PeripheralPowerState::Charging)
        return QStringLiteral("Charging");
    if (power == PeripheralPowerState::Wired)
        return QStringLiteral("Wired");
    const int critical = qMin(10, lowThreshold);
    if (percent >= 0 && lowThreshold > 0 && percent <= critical)
        return QStringLiteral("Critical");
    if (percent >= 0 && lowThreshold > 0 && percent <= lowThreshold)
        return QStringLiteral("Low battery");
    if (power == PeripheralPowerState::Full || percent == 100)
        return QStringLiteral("Full");
    return QStringLiteral("Connected");
}

QString PeripheralBatteryInfo::percentLabel() const
{
    if (percent < 0)
        return QStringLiteral("—");
    return approximate ? QStringLiteral("~%1%").arg(percent) : QStringLiteral("%1%").arg(percent);
}


QList<PeripheralBatteryInfo> PeripheralBatteryMonitor::scanWindowsDevices(bool forceUncached)
{
    QList<PeripheralBatteryInfo> output;
    using Read = void (*)(bool, QList<PeripheralBatteryInfo> &);
    if (const auto read = reinterpret_cast<Read>(LocalPlugin::peripheralBattery().resolve("winlookReadPeripheralBatteries")))
        read(forceUncached, output);
    return output;
}

struct PeripheralBatteryMonitor::State {
    QPointer<QFutureWatcher<QList<PeripheralBatteryInfo>>> watcher;
    bool rescanRequested = false;
    bool rescanUncached = false;
};

PeripheralBatteryMonitor::PeripheralBatteryMonitor(QObject *parent)
    : QObject(parent), state(std::make_unique<State>())
{
    pollTimer.setInterval(30000);
    pollTimer.setTimerType(Qt::VeryCoarseTimer);
    connect(&pollTimer, &QTimer::timeout, this, [this] { refresh(false); });
}

PeripheralBatteryMonitor::~PeripheralBatteryMonitor()
{
    pollTimer.stop();
}

void PeripheralBatteryMonitor::setEnabled(bool enable)
{
    if (enabled == enable)
        return;
    enabled = enable;
    if (!enabled) {
        pollTimer.stop();
        currentDevices.clear();
        history.clear();
        hasBaseline = false;
        emit devicesChanged();
        return;
    }
    if (!suspended) {
        pollTimer.start();
        refresh(false);
    }
}

void PeripheralBatteryMonitor::setSuspended(bool suspend)
{
    if (suspended == suspend)
        return;
    suspended = suspend;
    if (!enabled)
        return;
    if (suspended) {
        pollTimer.stop();
    } else {
        pollTimer.start();
        refresh(false);
    }
}

void PeripheralBatteryMonitor::setLowThreshold(int percent)
{
    lowAlertThreshold = qBound(0, percent, 50);
    emit devicesChanged();
}

void PeripheralBatteryMonitor::setAlertsEnabled(bool enable)
{
    emitAlerts = enable;
}

void PeripheralBatteryMonitor::setIncludeDisconnected(bool include)
{
    if (showDisconnected == include)
        return;
    showDisconnected = include;
    emit devicesChanged();
}

bool PeripheralBatteryMonitor::scanning() const
{
    return !state->watcher.isNull();
}

void PeripheralBatteryMonitor::refresh(bool forceUncached)
{
    if (!enabled)
        return;
    if (state->watcher) {
        state->rescanRequested = true;
        state->rescanUncached = state->rescanUncached || forceUncached;
        return;
    }
    auto *watcher = new QFutureWatcher<QList<PeripheralBatteryInfo>>(this);
    state->watcher = watcher;
    connect(watcher, &QFutureWatcher<QList<PeripheralBatteryInfo>>::finished, this, [this, watcher] {
        auto snapshot = watcher->result();
        watcher->deleteLater();
        if (state->watcher == watcher)
            state->watcher.clear();
        if (enabled)
            applySnapshot(std::move(snapshot));
        if (enabled && std::exchange(state->rescanRequested, false)) {
            const bool uncached = std::exchange(state->rescanUncached, false);
            refresh(uncached);
        }
    });
    QPromise<QList<PeripheralBatteryInfo>> promise;
    watcher->setFuture(promise.future());
    QThreadPool::globalInstance()->start([promise = std::move(promise), forceUncached]() mutable {
        promise.start();
        promise.addResult(scanWindowsDevices(forceUncached));
        promise.finish();
    });
}

QList<PeripheralBatteryInfo> PeripheralBatteryMonitor::visibleDevices() const
{
    if (showDisconnected)
        return currentDevices;
    QList<PeripheralBatteryInfo> connected;
    for (const auto &device : currentDevices) {
        if (device.connected)
            connected.append(device);
    }
    return connected;
}

const PeripheralBatteryInfo *PeripheralBatteryMonitor::primaryConnected() const
{
    for (const auto &device : currentDevices) {
        if (device.connected && device.percent >= 0)
            return &device;
    }
    return nullptr;
}

void PeripheralBatteryMonitor::applySnapshot(QList<PeripheralBatteryInfo> snapshot)
{
    std::stable_sort(snapshot.begin(), snapshot.end(), [](const PeripheralBatteryInfo &a, const PeripheralBatteryInfo &b) {
        return std::tuple(!a.connected, a.percent < 0 ? 101 : a.percent, a.name.toCaseFolded()) <
               std::tuple(!b.connected, b.percent < 0 ? 101 : b.percent, b.name.toCaseFolded());
    });
    const bool changed = currentDevices != snapshot;
    currentDevices = std::move(snapshot);
    processTransitions(currentDevices);
    if (changed || !hasBaseline) {
        hasBaseline = true;
        emit devicesChanged();
    }
}

void PeripheralBatteryMonitor::processTransitions(const QList<PeripheralBatteryInfo> &snapshot)
{
    QSet<QString> seen;
    const int low = lowAlertThreshold;
    const int critical = qMin(10, low);

    for (const auto &device : snapshot) {
        if (device.id.isEmpty())
            continue;
        seen.insert(device.id);
        const bool existed = history.contains(device.id);
        auto &tracked = history[device.id];

        if (!hasBaseline) {
            tracked.connected = device.connected;
            tracked.lastPercent = device.percent;
            tracked.lastPower = device.power;
            tracked.lowAlerted = low > 0 && device.percent >= 0 && device.percent <= low;
            tracked.criticalAlerted = low > 0 && device.percent >= 0 && device.percent <= critical;
            tracked.fullAlerted = device.percent == 100;
            continue;
        }

        const bool becameConnected = device.connected && (!existed || !tracked.connected);
        const bool isCharging = device.power == PeripheralPowerState::Charging;
        const bool wasCharging = existed && tracked.lastPower == PeripheralPowerState::Charging;
        const bool isWired = device.power == PeripheralPowerState::Wired;

        if (!device.connected) {
            tracked.connected = false;
            tracked.lastPower = device.power;
            if (device.percent >= 0)
                tracked.lastPercent = device.percent;
            tracked.lowAlerted = false;
            tracked.criticalAlerted = false;
            tracked.fullAlerted = false;
            continue;
        }

        // Hysteresis so small percentage fluctuations don't repeat alerts.
        if (device.percent >= low + 5 || isCharging || isWired) {
            tracked.lowAlerted = false;
            tracked.criticalAlerted = false;
        }
        if (device.percent >= 0 && device.percent < 96)
            tracked.fullAlerted = false;

        if (emitAlerts && device.percent >= 0) {
            if (becameConnected) {
                emit alertTriggered({PeripheralBatteryAlert::Kind::Connected, device,
                    isCharging ? QStringLiteral("%1 · Charging").arg(device.name) : device.name});
                if (low > 0 && device.percent <= critical)
                    tracked.criticalAlerted = tracked.lowAlerted = true;
                else if (low > 0 && device.percent <= low)
                    tracked.lowAlerted = true;
                if (device.percent == 100)
                    tracked.fullAlerted = true;
            } else if (!isCharging && !isWired && low > 0 && device.percent <= critical && !tracked.criticalAlerted) {
                tracked.criticalAlerted = true;
                tracked.lowAlerted = true;
                emit alertTriggered({PeripheralBatteryAlert::Kind::Critical, device,
                    QStringLiteral("%1 · Battery critical").arg(device.name)});
            } else if (!isCharging && !isWired && low > 0 && device.percent <= low && !tracked.lowAlerted) {
                tracked.lowAlerted = true;
                emit alertTriggered({PeripheralBatteryAlert::Kind::Low, device,
                    QStringLiteral("%1 · Battery low").arg(device.name)});
            } else if (isCharging && !wasCharging) {
                emit alertTriggered({PeripheralBatteryAlert::Kind::Charging, device,
                    QStringLiteral("%1 · Charging").arg(device.name)});
            } else if ((isCharging || wasCharging) && device.percent == 100 && !tracked.fullAlerted) {
                tracked.fullAlerted = true;
                emit alertTriggered({PeripheralBatteryAlert::Kind::Full, device,
                    QStringLiteral("%1 · Fully charged").arg(device.name)});
            }
        }

        tracked.connected = true;
        tracked.lastPercent = device.percent;
        tracked.lastPower = device.power;
    }

    // Mark previously connected devices that vanished from the snapshot as disconnected.
    for (auto it = history.begin(); it != history.end(); ++it) {
        if (!seen.contains(it.key()) && it->connected) {
            it->connected = false;
            it->lowAlerted = false;
            it->criticalAlerted = false;
            it->fullAlerted = false;
        }
    }
}
