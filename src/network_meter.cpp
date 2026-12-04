#include "network_meter.h"
#include "local_plugin.h"

#include <QLocale>
#include <QStringList>
#include <algorithm>
#include <tuple>
#include <windows.h>

namespace {
qint64 nowMs() { return qint64(GetTickCount64()); }

QString formatUnits(double number, const QStringList &units, double scale)
{
    int unit = 0;
    while (number >= scale - 0.5 && unit + 1 < units.size()) {
        number /= scale;
        ++unit;
    }
    const int decimals = unit && number < 100 ? 1 : 0;
    auto text = QLocale::c().toString(number, 'f', decimals);
    if (decimals && text.endsWith(QStringLiteral(".0")))
        text.chop(2);
    return text + u' ' + units.at(unit);
}
}

void NetworkSession::reset(qint64 now)
{
    downloaded = uploaded = 0;
    started = now;
    rebaseline();
}

void NetworkSession::rebaseline()
{
    last = -1;
    downloadRate = uploadRate = 0;
}

void NetworkSession::sample(const NetworkInterface *interface, qint64 now)
{
    if (!interface || !interface->connected) {
        rebaseline();
        return;
    }
    const auto milliseconds = now - last;
    if (last >= 0 && milliseconds > 0 && milliseconds <= 4000 &&
        luid == interface->luid && adapterId == interface->id && networkId == interface->network &&
        interface->received >= received && interface->sent >= sent) {
        const auto down = interface->received - received;
        const auto up = interface->sent - sent;
        downloaded += down;
        uploaded += up;
        downloadRate = double(down) * 1000 / milliseconds;
        uploadRate = double(up) * 1000 / milliseconds;
    } else {
        downloadRate = uploadRate = 0;
    }
    adapterId = interface->id;
    networkId = interface->network;
    luid = interface->luid;
    received = interface->received;
    sent = interface->sent;
    last = now;
}

qint64 NetworkSession::elapsed(qint64 now) const { return started < 0 ? 0 : qMax<qint64>(0, now - started); }

NetworkMeter::NetworkMeter() = default;
NetworkMeter::~NetworkMeter() = default;

void NetworkMeter::setEnabled(bool enable)
{
    if (enabled == enable)
        return;
    if (enable) {
        const auto open = reinterpret_cast<NetworkAdapterSource *(*)()>(
            LocalPlugin::networkMeter().resolve("openNetworkAdapterSource"));
        if (!open)
            return;
        source.reset(open());
    }
    enabled = enable;
    if (enabled) {
        reset();
    } else {
        source.reset();
        interfaces.clear();
        currentAdapter.clear();
        traffic.rebaseline();
    }
}

void NetworkMeter::setAdapter(const QString &adapter)
{
    if (requestedAdapter == adapter)
        return;
    requestedAdapter = adapter;
    traffic.rebaseline();
    sample();
}

void NetworkMeter::reset()
{
    traffic.reset(nowMs());
    sample();
}

void NetworkMeter::setSuspended(bool suspend)
{
    if (suspended == suspend)
        return;
    suspended = suspend;
    traffic.rebaseline();
    if (!suspended)
        sample();
}

const NetworkInterface *NetworkMeter::choose(const QList<NetworkInterface> &adapters, const QString &requested)
{
    const NetworkInterface *best = nullptr;
    for (const auto &adapter : adapters) {
        if (!adapter.connected)
            continue;
        if (!requested.isEmpty()) {
            if (adapter.id == requested)
                return &adapter;
        } else if (!best || std::tuple(!adapter.physical, adapter.routeMetric, adapter.id) <
                            std::tuple(!best->physical, best->routeMetric, best->id)) {
            best = &adapter;
        }
    }
    return best;
}

void NetworkMeter::sample()
{
    if (!enabled || suspended)
        return;
    interfaces = source->read();
    const auto *selected = choose(interfaces, requestedAdapter);
    if (source->select(selected ? selected->luid : 0))
        traffic.rebaseline();
    currentAdapter = selected ? selected->name : QString();
    traffic.sample(selected, nowMs());
}

qint64 NetworkMeter::elapsed() const { return traffic.elapsed(nowMs()); }

QString NetworkMeter::rate(double bytesPerSecond)
{
    return formatUnits(bytesPerSecond * 8, {QStringLiteral("bps"), QStringLiteral("Kbps"), QStringLiteral("Mbps"),
        QStringLiteral("Gbps"), QStringLiteral("Tbps")}, 1000);
}

QString NetworkMeter::bytes(quint64 count)
{
    return formatUnits(double(count), {QStringLiteral("B"), QStringLiteral("KB"), QStringLiteral("MB"), QStringLiteral("GB"),
        QStringLiteral("TB"), QStringLiteral("PB"), QStringLiteral("EB")}, 1000);
}

QString NetworkMeter::duration(qint64 milliseconds)
{
    const auto seconds = milliseconds / 1000;
    const QLatin1Char zero('0');
    return QStringLiteral("%1:%2:%3").arg(seconds / 3600, 2, 10, zero)
        .arg(seconds / 60 % 60, 2, 10, zero).arg(seconds % 60, 2, 10, zero);
}
