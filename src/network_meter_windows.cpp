#include "network_meter.h"

#include <QUuid>
#include <algorithm>
#include <atomic>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

namespace {
QList<NetworkInterface> readInterfaces()
{
    MIB_IF_TABLE2 *table = nullptr;
    if (GetIfTable2(&table) != NO_ERROR)
        return {};
    const std::unique_ptr<MIB_IF_TABLE2, decltype(&FreeMibTable)> rows(table, FreeMibTable);
    QList<NetworkInterface> interfaces;
    for (ULONG i = 0; i < table->NumEntries; ++i) {
        const auto &row = table->Table[i];
        const auto flags = row.InterfaceAndOperStatusFlags;
        if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || flags.FilterInterface ||
            row.OperStatus == IfOperStatusNotPresent || !row.InterfaceLuid.Value)
            continue;
        const auto id = QUuid(row.InterfaceGuid);
        auto name = QString::fromWCharArray(row.Alias);
        if (name.isEmpty())
            name = QString::fromWCharArray(row.Description);
        if (name.isEmpty())
            continue;
        NetworkInterface adapter;
        adapter.id = id.isNull() ? QString::number(row.InterfaceLuid.Value) : id.toString(QUuid::WithoutBraces);
        adapter.name = name;
        adapter.network = QUuid(row.NetworkGuid).toString(QUuid::WithoutBraces);
        adapter.luid = row.InterfaceLuid.Value;
        adapter.received = row.InOctets;
        adapter.sent = row.OutOctets;
        adapter.connected = row.OperStatus == IfOperStatusUp && !flags.NotMediaConnected && !flags.Paused && !flags.LowPower;
        adapter.physical = flags.HardwareInterface && row.Type != IF_TYPE_TUNNEL;
        interfaces.append(adapter);
    }

    MIB_IPFORWARD_TABLE2 *routes = nullptr;
    if (GetIpForwardTable2(AF_UNSPEC, &routes) == NO_ERROR) {
        const std::unique_ptr<MIB_IPFORWARD_TABLE2, decltype(&FreeMibTable)> routeRows(routes, FreeMibTable);
        for (ULONG i = 0; i < routes->NumEntries; ++i) {
            const auto &route = routes->Table[i];
            if (route.DestinationPrefix.PrefixLength != 0)
                continue;
            const auto adapter = std::find_if(interfaces.begin(), interfaces.end(), [&route](const auto &candidate) {
                return candidate.luid == route.InterfaceLuid.Value && candidate.connected;
            });
            if (adapter == interfaces.end())
                continue;
            MIB_IPINTERFACE_ROW ip{};
            ip.Family = route.DestinationPrefix.Prefix.si_family;
            ip.InterfaceLuid = route.InterfaceLuid;
            const auto metric = GetIpInterfaceEntry(&ip) == NO_ERROR ? ip.Metric : 0;
            adapter->routeMetric = qMin(adapter->routeMetric, quint64(route.Metric) + metric);
        }
    }
    std::stable_sort(interfaces.begin(), interfaces.end(), [](const auto &a, const auto &b) {
        return QString::localeAwareCompare(a.name, b.name) < 0;
    });
    return interfaces;
}


class WindowsAdapterSource final : public NetworkAdapterSource {
public:
    WindowsAdapterSource()
    {
        NotifyIpInterfaceChange(AF_UNSPEC, [](void *context, MIB_IPINTERFACE_ROW *row, MIB_NOTIFICATION_TYPE type) {
            auto &state = *static_cast<WindowsAdapterSource *>(context);
            if (row && type != MibInitialNotification && row->InterfaceLuid.Value == state.selected.load())
                state.changed.store(true);
        }, this, FALSE, &subscription);
    }

    ~WindowsAdapterSource() override
    {
        if (subscription)
            CancelMibChangeNotify2(subscription);
    }

    QList<NetworkInterface> read() override { return readInterfaces(); }

    bool select(quint64 luid) override
    {
        selected.store(luid);
        return changed.exchange(false);
    }

private:
    HANDLE subscription = nullptr;
    std::atomic<quint64> selected{0};
    std::atomic_bool changed{false};
};
}

extern "C" __declspec(dllexport) NetworkAdapterSource *openNetworkAdapterSource()
{
    return new WindowsAdapterSource;
}
