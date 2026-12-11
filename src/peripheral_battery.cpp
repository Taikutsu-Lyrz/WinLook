#include "peripheral_battery.h"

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
#include <windows.h>
#include <cfgmgr32.h>
#include <setupapi.h>
#include <winioctl.h>
#include <batclass.h>
#include <xinput.h>
#include <objbase.h>
extern "C" {
#include <hidsdi.h>
#include <hidpi.h>
}
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>

using namespace std::chrono_literals;

namespace {
// Standard Windows PnP property keys defined inline to avoid initguid ODR collisions.
constexpr DEVPROPKEY kPropDeviceFriendlyName{
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
constexpr DEVPROPKEY kPropDeviceDesc{
    {0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 2};
constexpr DEVPROPKEY kPropDeviceName{
    {0xb725f130, 0x47ef, 0x101a, {0xa5, 0xf1, 0x02, 0x60, 0x8c, 0x9e, 0xeb, 0xac}}, 10};
constexpr DEVPROPKEY kPropDeviceContainerId{
    {0x8c7ed206, 0x3f8a, 0x4827, {0xb3, 0xab, 0xae, 0x9e, 0x1f, 0xae, 0xfc, 0x6c}}, 2};
constexpr DEVPROPKEY kPropDeviceIsPresent{
    {0x540b947e, 0x8b40, 0x45bc, {0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2}}, 5};
// DEVPKEY_Bluetooth_Battery ({104EA319-6EE2-4701-BD47-8DDBF425BBE5}, 2)
constexpr DEVPROPKEY kPropBluetoothBattery{
    {0x104ea319, 0x6ee2, 0x4701, {0xbd, 0x47, 0x8d, 0xdb, 0xf4, 0x25, 0xbb, 0xe5}}, 2};
// GUID_DEVINTERFACE_BATTERY ({72631E54-78A4-11D0-BCF7-00AA00B7B32A})
constexpr GUID kBatteryInterfaceGuid{
    0x72631e54, 0x78a4, 0x11d0, {0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a}};
// Bluetooth LE Battery Power State characteristic UUID (0x2A1A)
constexpr winrt::guid kGattBatteryPowerStateUuid{
    0x00002a1a, 0x0000, 0x1000, {0x80, 0x00, 0x00, 0x80, 0x5f, 0x9b, 0x34, 0xfb}};

void ensureWinRtApartment()
{
    thread_local struct ThreadApartment {
        bool initialized = false;
        ThreadApartment() { initialized = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)); }
        ~ThreadApartment()
        {
            if (initialized)
                CoUninitialize();
        }
    } apartment;
    (void)apartment;
}

QString fromHstring(const winrt::hstring &value)
{
    return QString::fromWCharArray(value.c_str(), int(value.size()));
}

template <class AsyncOp>
auto waitForOp(AsyncOp &&operation, std::chrono::milliseconds timeout = 1600ms) -> std::optional<decltype(operation.GetResults())>
{
    try {
        if (operation.wait_for(timeout) == winrt::Windows::Foundation::AsyncStatus::Completed)
            return operation.GetResults();
        operation.Cancel();
    } catch (const winrt::hresult_error &) {
    }
    return std::nullopt;
}

QString readDevNodeString(DEVINST node, const DEVPROPKEY &key)
{
    wchar_t buffer[512]{};
    ULONG bytes = sizeof(buffer);
    DEVPROPTYPE type{};
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(buffer), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_STRING || bytes < sizeof(wchar_t) || bytes > sizeof(buffer))
        return {};
    const auto length = bytes / sizeof(wchar_t);
    const auto end = std::find(buffer, buffer + length, L'\0');
    return QString::fromWCharArray(buffer, end - buffer).simplified();
}

QString readDevNodeGuid(DEVINST node, const DEVPROPKEY &key)
{
    GUID guid{};
    ULONG bytes = sizeof(guid);
    DEVPROPTYPE type{};
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(&guid), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_GUID || bytes != sizeof(guid))
        return {};
    const QUuid uuid(guid);
    return uuid.isNull() ? QString{} : uuid.toString(QUuid::WithoutBraces).toLower();
}

int readDevNodeByte(DEVINST node, const DEVPROPKEY &key)
{
    BYTE value = 0;
    ULONG bytes = sizeof(value);
    DEVPROPTYPE type{};
    if (CM_Get_DevNode_PropertyW(node, &key, &type, &value, &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_BYTE || bytes != sizeof(value))
        return -1;
    return int(value);
}

std::optional<bool> readDevNodeBool(DEVINST node, const DEVPROPKEY &key)
{
    DEVPROP_BOOLEAN value = DEVPROP_FALSE;
    ULONG bytes = sizeof(value);
    DEVPROPTYPE type{};
    if (CM_Get_DevNode_PropertyW(node, &key, &type, reinterpret_cast<PBYTE>(&value), &bytes, 0) != CR_SUCCESS ||
        type != DEVPROP_TYPE_BOOLEAN || bytes != sizeof(value))
        return std::nullopt;
    return value != DEVPROP_FALSE;
}

struct MergedDevice {
    PeripheralBatteryInfo info;
    QString winrtId;
    bool isBle = false;
    bool hasAuthoritativeName = false;
    bool hasAuthoritativeConnection = false;
};

QString normalizeGuidString(QString text)
{
    text = text.trimmed().toLower();
    if (text.startsWith(u'{') && text.endsWith(u'}'))
        text = text.mid(1, text.size() - 2);
    return text;
}

void mergeKind(PeripheralKind &existing, PeripheralKind candidate)
{
    if (existing == PeripheralKind::Generic && candidate != PeripheralKind::Generic)
        existing = candidate;
}

void scanBluetoothAeps(QHash<QString, MergedDevice> &byContainer)
{
    using winrt::Windows::Devices::Bluetooth::BluetoothDevice;
    using winrt::Windows::Devices::Bluetooth::BluetoothLEDevice;
    using winrt::Windows::Devices::Enumeration::DeviceInformation;

    const auto properties = winrt::single_threaded_vector<winrt::hstring>({
        L"System.Devices.Aep.IsConnected",
        L"System.Devices.Aep.ContainerId",
        L"System.Devices.Aep.Category",
        L"System.Devices.Aep.DeviceAddress"
    });

    const auto inspectSelector = [&](const winrt::hstring &selector, bool ble) {
        const auto devices = waitForOp(DeviceInformation::FindAllAsync(selector, properties), 2200ms);
        if (!devices)
            return;
        for (const auto &device : *devices) {
            const auto props = device.Properties();
            QString containerId;
            if (props.HasKey(L"System.Devices.Aep.ContainerId")) {
                if (const auto raw = props.Lookup(L"System.Devices.Aep.ContainerId")) {
                    if (const auto guid = raw.try_as<winrt::guid>())
                        containerId = QUuid(*guid).toString(QUuid::WithoutBraces).toLower();
                    else if (const auto str = raw.try_as<winrt::hstring>())
                        containerId = normalizeGuidString(fromHstring(*str));
                }
            }
            const auto winrtId = fromHstring(device.Id());
            const auto key = !containerId.isEmpty() ? containerId : winrtId.toLower();
            if (key.isEmpty())
                continue;

            bool connected = false;
            if (props.HasKey(L"System.Devices.Aep.IsConnected")) {
                if (const auto raw = props.Lookup(L"System.Devices.Aep.IsConnected")) {
                    if (const auto flag = raw.try_as<bool>())
                        connected = *flag;
                }
            }

            QString category;
            if (props.HasKey(L"System.Devices.Aep.Category")) {
                if (const auto raw = props.Lookup(L"System.Devices.Aep.Category")) {
                    if (const auto ref = raw.try_as<winrt::Windows::Foundation::IReferenceArray<winrt::hstring>>()) {
                        QStringList parts;
                        for (const auto &entry : ref.Value())
                            parts.append(fromHstring(entry));
                        category = parts.join(u' ');
                    } else if (const auto single = raw.try_as<winrt::hstring>()) {
                        category = fromHstring(*single);
                    }
                }
            }

            const auto name = PeripheralBatteryMonitor::cleanDeviceName(fromHstring(device.Name()));
            auto &target = byContainer[key];
            if (target.info.id.isEmpty())
                target.info.id = key;
            if (!name.isEmpty() && (!target.hasAuthoritativeName || target.info.name.isEmpty())) {
                target.info.name = name;
                target.hasAuthoritativeName = true;
            }
            if (target.info.source.isEmpty() || ble)
                target.info.source = ble ? QStringLiteral("Bluetooth LE") : QStringLiteral("Bluetooth");
            target.info.connected = target.hasAuthoritativeConnection ? (target.info.connected || connected) : connected;
            target.hasAuthoritativeConnection = true;
            mergeKind(target.info.kind, PeripheralBatteryMonitor::inferKind(target.info.name, category));
            if (ble && !winrtId.isEmpty()) {
                target.winrtId = winrtId;
                target.isBle = true;
            }
        }
    };

    try {
        inspectSelector(BluetoothDevice::GetDeviceSelectorFromPairingState(true), false);
    } catch (const winrt::hresult_error &) {
    }
    try {
        inspectSelector(BluetoothLEDevice::GetDeviceSelectorFromPairingState(true), true);
    } catch (const winrt::hresult_error &) {
    }
}

void scanPnpBatteryProperties(QHash<QString, MergedDevice> &byContainer)
{
    const wchar_t *enumerators[] = {L"BTHENUM", L"BTHLE", L"BTHLEDEVICE", L"HID"};
    for (const wchar_t *enumerator : enumerators) {
        ULONG length = 0;
        constexpr ULONG flags = CM_GETIDLIST_FILTER_ENUMERATOR;
        if (CM_Get_Device_ID_List_SizeW(&length, enumerator, flags) != CR_SUCCESS || length < 2 || length > 512 * 1024)
            continue;
        std::vector<wchar_t> list(length);
        if (CM_Get_Device_ID_ListW(enumerator, list.data(), length, flags) != CR_SUCCESS)
            continue;
        for (const wchar_t *instance = list.data(); *instance; instance += std::wcslen(instance) + 1) {
            DEVINST node{};
            if (CM_Locate_DevNodeW(&node, const_cast<DEVINSTID_W>(instance), CM_LOCATE_DEVNODE_PHANTOM) != CR_SUCCESS)
                continue;
            const int battery = readDevNodeByte(node, kPropBluetoothBattery);
            if (battery < 0 || battery > 100)
                continue;

            const auto containerId = readDevNodeGuid(node, kPropDeviceContainerId);
            const auto instanceId = QString::fromWCharArray(instance).toLower();
            const auto key = !containerId.isEmpty() ? containerId : instanceId;

            auto rawName = readDevNodeString(node, kPropDeviceFriendlyName);
            if (rawName.isEmpty())
                rawName = readDevNodeString(node, kPropDeviceName);
            if (rawName.isEmpty())
                rawName = readDevNodeString(node, kPropDeviceDesc);
            const auto cleanedName = PeripheralBatteryMonitor::cleanDeviceName(rawName);

            ULONG status = 0, problem = 0;
            const bool activeNode = CM_Get_DevNode_Status(&status, &problem, node, 0) == CR_SUCCESS &&
                (status & DN_STARTED) != 0;
            const auto presentProp = readDevNodeBool(node, kPropDeviceIsPresent);
            const bool present = presentProp.value_or(activeNode);

            auto &target = byContainer[key];
            if (target.info.id.isEmpty())
                target.info.id = key;
            if (target.info.name.isEmpty() && !cleanedName.isEmpty())
                target.info.name = cleanedName;
            if (target.info.source.isEmpty()) {
                const auto enumStr = QString::fromWCharArray(enumerator);
                target.info.source = enumStr.startsWith(QStringLiteral("BTHLE"))
                    ? QStringLiteral("Bluetooth LE")
                    : enumStr == QStringLiteral("HID") ? QStringLiteral("Wireless HID")
                                                       : QStringLiteral("Bluetooth");
            }
            if (!target.hasAuthoritativeConnection)
                target.info.connected = target.info.connected || (activeNode && present);
            // Prefer the active node's battery reading over a stale phantom sibling node.
            if (target.info.percent < 0 || activeNode) {
                target.info.percent = battery;
                target.info.approximate = false;
            }
            mergeKind(target.info.kind, PeripheralBatteryMonitor::inferKind(cleanedName));
            if (target.info.power == PeripheralPowerState::Unknown)
                target.info.power = battery == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging;
        }
    }
}

void queryBleGattBatteries(QHash<QString, MergedDevice> &byContainer, bool forceUncached)
{
    using winrt::Windows::Devices::Bluetooth::BluetoothCacheMode;
    using winrt::Windows::Devices::Bluetooth::BluetoothLEDevice;
    using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCharacteristicUuids;
    using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattCommunicationStatus;
    using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattServiceUuids;
    using winrt::Windows::Storage::Streams::DataReader;

    const auto cacheMode = forceUncached ? BluetoothCacheMode::Uncached : BluetoothCacheMode::Cached;

    for (auto it = byContainer.begin(); it != byContainer.end(); ++it) {
        auto &entry = it.value();
        if (!entry.isBle || !entry.info.connected || entry.winrtId.isEmpty())
            continue;
        if (entry.info.percent >= 0 && !forceUncached)
            continue;
        try {
            const auto bleDevice = waitForOp(BluetoothLEDevice::FromIdAsync(entry.winrtId.toStdWString()), 1200ms);
            if (!bleDevice || !*bleDevice)
                continue;
            const auto cleanup = qScopeGuard([&bleDevice] { bleDevice->Close(); });
            const auto servicesResult = waitForOp(
                bleDevice->GetGattServicesForUuidAsync(GattServiceUuids::Battery(), cacheMode), 1500ms);
            if (!servicesResult || servicesResult->Status() != GattCommunicationStatus::Success)
                continue;
            for (const auto &service : servicesResult->Services()) {
                const auto serviceCleanup = qScopeGuard([&service] { service.Close(); });
                if (const auto chars = waitForOp(
                        service.GetCharacteristicsForUuidAsync(GattCharacteristicUuids::BatteryLevel(), cacheMode), 1200ms);
                    chars && chars->Status() == GattCommunicationStatus::Success && chars->Characteristics().Size() > 0) {
                    const auto read = waitForOp(chars->Characteristics().GetAt(0).ReadValueAsync(cacheMode), 1200ms);
                    if (read && read->Status() == GattCommunicationStatus::Success && read->Value() &&
                        read->Value().Length() >= 1) {
                        const auto reader = DataReader::FromBuffer(read->Value());
                        const int pct = int(reader.ReadByte());
                        if (pct >= 0 && pct <= 100) {
                            entry.info.percent = pct;
                            entry.info.approximate = false;
                            if (entry.info.power == PeripheralPowerState::Unknown)
                                entry.info.power = pct == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging;
                        }
                    }
                }
                // Optional BLE Battery Power State characteristic (0x2A1A): bits 4..5 report charging state.
                if (const auto stateChars = waitForOp(
                        service.GetCharacteristicsForUuidAsync(kGattBatteryPowerStateUuid, cacheMode), 900ms);
                    stateChars && stateChars->Status() == GattCommunicationStatus::Success &&
                    stateChars->Characteristics().Size() > 0) {
                    const auto read = waitForOp(stateChars->Characteristics().GetAt(0).ReadValueAsync(cacheMode), 900ms);
                    if (read && read->Status() == GattCommunicationStatus::Success && read->Value() &&
                        read->Value().Length() >= 1) {
                        const auto reader = DataReader::FromBuffer(read->Value());
                        const uint8_t flags = reader.ReadByte();
                        const uint8_t chargingBits = (flags >> 4) & 0x03;
                        if (chargingBits == 0x03)
                            entry.info.power = PeripheralPowerState::Charging;
                        else if (chargingBits == 0x02 && entry.info.power == PeripheralPowerState::Unknown)
                            entry.info.power = entry.info.percent == 100 ? PeripheralPowerState::Full
                                                                         : PeripheralPowerState::Discharging;
                    }
                }
                if (entry.info.percent >= 0)
                    break;
            }
        } catch (const winrt::hresult_error &) {
        }
    }
}

void scanXInputControllers(QList<PeripheralBatteryInfo> &results, const QHash<QString, MergedDevice> &btDevices)
{
    using GetStateFn = DWORD(WINAPI *)(DWORD, XINPUT_STATE *);
    using GetBatteryFn = DWORD(WINAPI *)(DWORD, BYTE, XINPUT_BATTERY_INFORMATION *);

    static HMODULE module = []() -> HMODULE {
        HMODULE loaded = LoadLibraryW(L"xinput1_4.dll");
        if (!loaded)
            loaded = LoadLibraryW(L"xinput9_1_0.dll");
        return loaded;
    }();
    if (!module)
        return;
    const auto getState = reinterpret_cast<GetStateFn>(GetProcAddress(module, "XInputGetState"));
    const auto getBattery = reinterpret_cast<GetBatteryFn>(GetProcAddress(module, "XInputGetBatteryInformation"));
    if (!getState || !getBattery)
        return;

    // Count connected Bluetooth gamepads already reporting exact percentages to avoid double-listing.
    int btGamepadsWithExact = 0;
    for (const auto &entry : btDevices) {
        if (entry.info.connected && entry.info.kind == PeripheralKind::Gamepad && entry.info.percent >= 0)
            ++btGamepadsWithExact;
    }

    int xinputMatched = 0;
    for (DWORD slot = 0; slot < XUSER_MAX_COUNT; ++slot) {
        XINPUT_STATE state{};
        if (getState(slot, &state) != ERROR_SUCCESS)
            continue;
        XINPUT_BATTERY_INFORMATION battery{};
        if (getBattery(slot, BATTERY_DEVTYPE_GAMEPAD, &battery) != ERROR_SUCCESS)
            continue;
        if (battery.BatteryType == BATTERY_TYPE_DISCONNECTED || battery.BatteryType == BATTERY_TYPE_UNKNOWN)
            continue;
        if (battery.BatteryType != BATTERY_TYPE_WIRED && xinputMatched < btGamepadsWithExact) {
            ++xinputMatched;
            continue;
        }
        PeripheralBatteryInfo item;
        item.id = QStringLiteral("xinput-gamepad-%1").arg(slot + 1);
        item.name = slot == 0 ? QStringLiteral("Xbox Controller")
                              : QStringLiteral("Xbox Controller %1").arg(slot + 1);
        item.source = QStringLiteral("Xbox Controller");
        item.kind = PeripheralKind::Gamepad;
        item.connected = true;
        if (battery.BatteryType == BATTERY_TYPE_WIRED) {
            item.percent = 100;
            item.power = PeripheralPowerState::Wired;
            item.approximate = false;
        } else {
            item.approximate = true;
            switch (battery.BatteryLevel) {
            case BATTERY_LEVEL_EMPTY: item.percent = 5; break;
            case BATTERY_LEVEL_LOW: item.percent = 25; break;
            case BATTERY_LEVEL_MEDIUM: item.percent = 60; break;
            case BATTERY_LEVEL_FULL: item.percent = 100; break;
            default: item.percent = -1; break;
            }
            item.power = item.percent == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging;
        }
        if (item.percent >= 0)
            results.append(std::move(item));
    }
}

void scanNonSystemBatteries(QList<PeripheralBatteryInfo> &results)
{
    GUID interfaceGuid = kBatteryInterfaceGuid;
    ULONG size = 0;
    constexpr ULONG flags = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
    if (CM_Get_Device_Interface_List_SizeW(&size, &interfaceGuid, nullptr, flags) != CR_SUCCESS ||
        size < 2 || size > 128 * 1024)
        return;
    std::vector<wchar_t> paths(size);
    if (CM_Get_Device_Interface_ListW(&interfaceGuid, nullptr, paths.data(), size, flags) != CR_SUCCESS)
        return;

    for (const wchar_t *path = paths.data(); *path; path += std::wcslen(path) + 1) {
        HANDLE handle = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (handle == INVALID_HANDLE_VALUE) {
            handle = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        }
        if (handle == INVALID_HANDLE_VALUE)
            continue;
        const auto closeHandle = qScopeGuard([handle] { CloseHandle(handle); });

        ULONG wait = 0;
        ULONG tag = 0;
        DWORD returned = 0;
        if (!DeviceIoControl(handle, IOCTL_BATTERY_QUERY_TAG, &wait, sizeof(wait),
                             &tag, sizeof(tag), &returned, nullptr) || !tag)
            continue;

        BATTERY_QUERY_INFORMATION query{};
        query.BatteryTag = tag;
        query.InformationLevel = BatteryInformation;
        BATTERY_INFORMATION info{};
        if (!DeviceIoControl(handle, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query),
                             &info, sizeof(info), &returned, nullptr))
            continue;
        // Skip the PC's internal system battery — WinLook already monitors it separately.
        if (info.Capabilities & BATTERY_SYSTEM_BATTERY)
            continue;

        BATTERY_WAIT_STATUS waitStatus{};
        waitStatus.BatteryTag = tag;
        BATTERY_STATUS status{};
        if (!DeviceIoControl(handle, IOCTL_BATTERY_QUERY_STATUS, &waitStatus, sizeof(waitStatus),
                             &status, sizeof(status), &returned, nullptr))
            continue;

        int percent = -1;
        if (info.FullChargedCapacity > 0 && status.Capacity != BATTERY_UNKNOWN_CAPACITY) {
            percent = qBound(0, qRound(100.0 * double(status.Capacity) / double(info.FullChargedCapacity)), 100);
        } else if (status.Capacity <= 100) {
            percent = int(status.Capacity);
        }
        if (percent < 0)
            continue;

        wchar_t nameBuffer[256]{};
        query.InformationLevel = BatteryDeviceName;
        QString name;
        if (DeviceIoControl(handle, IOCTL_BATTERY_QUERY_INFORMATION, &query, sizeof(query),
                            nameBuffer, sizeof(nameBuffer) - sizeof(wchar_t), &returned, nullptr) &&
            returned >= sizeof(wchar_t)) {
            name = PeripheralBatteryMonitor::cleanDeviceName(QString::fromWCharArray(nameBuffer));
        }
        if (name.isEmpty())
            name = QStringLiteral("External battery");

        PeripheralBatteryInfo device;
        device.id = QStringLiteral("hidbatt:") + QString::fromWCharArray(path).toLower();
        device.name = name;
        device.source = QStringLiteral("HID Battery");
        device.kind = PeripheralBatteryMonitor::inferKind(name);
        device.percent = percent;
        device.connected = true;
        if (status.PowerState & BATTERY_CHARGING)
            device.power = PeripheralPowerState::Charging;
        else if ((status.PowerState & BATTERY_POWER_ON_LINE) && percent >= 100)
            device.power = PeripheralPowerState::Full;
        else if (status.PowerState & BATTERY_DISCHARGING)
            device.power = PeripheralPowerState::Discharging;
        else
            device.power = percent == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging;
        results.append(std::move(device));
    }
}

bool queryRazerHidBattery(HANDLE handle, int &outPercent, bool &outCharging)
{
    const auto sendQuery = [handle](BYTE txId, BYTE cmdClass, BYTE cmdId, std::vector<BYTE> &reply) -> bool {
        std::vector<BYTE> pkt(91, 0);
        pkt[0] = 0x00; // HID report ID
        pkt[1] = 0x00; // new command
        pkt[2] = txId;
        pkt[6] = 0x02; // argument count
        pkt[7] = cmdClass;
        pkt[8] = cmdId;
        BYTE crc = 0;
        for (size_t i = 3; i <= 88; ++i)
            crc ^= pkt[i];
        pkt[89] = crc;
        if (!HidD_SetFeature(handle, pkt.data(), ULONG(pkt.size())))
            return false;
        Sleep(35);
        reply.assign(91, 0);
        reply[0] = 0x00;
        return HidD_GetFeature(handle, reply.data(), ULONG(reply.size())) != FALSE;
    };

    for (const BYTE txId : {BYTE(0x1F), BYTE(0x3F)}) {
        std::vector<BYTE> batResp;
        if (!sendQuery(txId, 0x07, 0x80, batResp))
            continue;
        if (batResp.size() < 12 || batResp[1] != 0x02 || batResp[7] != 0x07 || batResp[8] != 0x80)
            continue;
        const int rawLevel = int(batResp[10]);
        bool charging = false;
        std::vector<BYTE> chgResp;
        if (sendQuery(txId, 0x07, 0x84, chgResp) && chgResp.size() >= 12 &&
            chgResp[1] == 0x02 && chgResp[7] == 0x07 && chgResp[8] == 0x84) {
            charging = chgResp[10] == 0x01;
        }
        // Razer 2.4 GHz dongles report raw=0 when the wireless mouse/keyboard is powered off or asleep.
        if (rawLevel <= 0 && !charging)
            return false;
        outPercent = qBound(1, qRound(rawLevel * 100.0 / 255.0), 100);
        outCharging = charging;
        return true;
    }
    return false;
}

bool queryStandardHidFeatureBattery(HANDLE handle, PHIDP_PREPARSED_DATA preparsed, const HIDP_CAPS &caps,
                                    int &outPercent)
{
    if (caps.NumberFeatureValueCaps == 0 || caps.FeatureReportByteLength < 2 || caps.FeatureReportByteLength > 512)
        return false;
    USHORT valueCapsLen = caps.NumberFeatureValueCaps;
    std::vector<HIDP_VALUE_CAPS> valueCaps(valueCapsLen);
    if (HidP_GetValueCaps(HidP_Feature, valueCaps.data(), &valueCapsLen, preparsed) != HIDP_STATUS_SUCCESS)
        return false;
    for (USHORT i = 0; i < valueCapsLen; ++i) {
        const auto &vc = valueCaps[i];
        if (vc.IsRange)
            continue;
        const bool isBatteryStrength = vc.UsagePage == 0x0006 && vc.NotRange.Usage == 0x0020;
        const bool isPowerBattery = vc.UsagePage == 0x0085 &&
            (vc.NotRange.Usage == 0x0065 || vc.NotRange.Usage == 0x0066);
        if (!isBatteryStrength && !isPowerBattery)
            continue;
        std::vector<BYTE> report(caps.FeatureReportByteLength, 0);
        report[0] = vc.ReportID;
        if (!HidD_GetFeature(handle, report.data(), ULONG(report.size())))
            continue;
        ULONG rawVal = 0;
        if (HidP_GetUsageValue(HidP_Feature, vc.UsagePage, vc.LinkCollection, vc.NotRange.Usage, &rawVal,
                               preparsed, reinterpret_cast<PCHAR>(report.data()), ULONG(report.size())) != HIDP_STATUS_SUCCESS)
            continue;
        int pct = -1;
        if (vc.LogicalMax > vc.LogicalMin && vc.LogicalMax > 0) {
            const double span = double(vc.LogicalMax - vc.LogicalMin);
            pct = qBound(0, qRound(100.0 * (double(LONG(rawVal)) - double(vc.LogicalMin)) / span), 100);
        } else if (rawVal <= 100) {
            pct = int(rawVal);
        }
        if (pct >= 0 && pct <= 100) {
            outPercent = pct;
            return true;
        }
    }
    return false;
}

bool hidppExchange(HANDLE handle, size_t reportLen, const std::vector<BYTE> &request,
                   BYTE expectedDevIdx, BYTE expectedFeatureIdx, std::vector<BYTE> &response)
{
    if (reportLen < 7 || request.size() != reportLen)
        return false;
    OVERLAPPED ovWrite{};
    ovWrite.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ovWrite.hEvent)
        return false;
    const auto closeWriteEvent = qScopeGuard([&ovWrite] { CloseHandle(ovWrite.hEvent); });
    DWORD written = 0;
    if (!WriteFile(handle, request.data(), DWORD(request.size()), &written, &ovWrite)) {
        if (GetLastError() != ERROR_IO_PENDING)
            return false;
        if (WaitForSingleObject(ovWrite.hEvent, 120) != WAIT_OBJECT_0 ||
            !GetOverlappedResult(handle, &ovWrite, &written, FALSE)) {
            CancelIoEx(handle, &ovWrite);
            return false;
        }
    }

    OVERLAPPED ovRead{};
    ovRead.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!ovRead.hEvent)
        return false;
    const auto closeReadEvent = qScopeGuard([&ovRead] { CloseHandle(ovRead.hEvent); });

    const ULONGLONG deadline = GetTickCount64() + 180;
    while (GetTickCount64() < deadline) {
        ResetEvent(ovRead.hEvent);
        response.assign(reportLen, 0);
        DWORD readBytes = 0;
        if (!ReadFile(handle, response.data(), DWORD(response.size()), &readBytes, &ovRead)) {
            if (GetLastError() != ERROR_IO_PENDING)
                return false;
            const ULONGLONG now = GetTickCount64();
            const DWORD waitMs = now < deadline ? DWORD(deadline - now) : 0;
            if (WaitForSingleObject(ovRead.hEvent, waitMs) != WAIT_OBJECT_0 ||
                !GetOverlappedResult(handle, &ovRead, &readBytes, FALSE)) {
                CancelIoEx(handle, &ovRead);
                return false;
            }
        }
        if (readBytes >= 7 && response[1] == expectedDevIdx) {
            if (response[2] == 0xFF || response[2] == 0x8F)
                return false; // HID++ error reply
            if (response[2] == expectedFeatureIdx)
                return true;
        }
    }
    return false;
}

void queryLogitechHidppDevices(const wchar_t *path, const HIDP_CAPS &caps, const QString &fallbackName,
                               QSet<QString> &seenIds, QList<PeripheralBatteryInfo> &results)
{
    const size_t reportLen = caps.OutputReportByteLength >= 20 && caps.InputReportByteLength >= 20 ? 20
        : (caps.OutputReportByteLength >= 7 && caps.InputReportByteLength >= 7 ? 7 : 0);
    if (reportLen == 0)
        return;
    const BYTE reportId = reportLen == 20 ? 0x11 : 0x10;
    HANDLE h = CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE)
        return;
    const auto closeHandle = qScopeGuard([h] { CloseHandle(h); });

    constexpr BYTE swId = 0x0A;
    for (const BYTE devIdx : {BYTE(0xFF), BYTE(1), BYTE(2), BYTE(3), BYTE(4), BYTE(5), BYTE(6)}) {
        const auto getFeatureIndex = [&](USHORT featureId) -> BYTE {
            std::vector<BYTE> req(reportLen, 0);
            req[0] = reportId;
            req[1] = devIdx;
            req[2] = 0x00; // IRoot
            req[3] = swId; // fn 0: getFeature
            req[4] = BYTE((featureId >> 8) & 0xFF);
            req[5] = BYTE(featureId & 0xFF);
            std::vector<BYTE> resp;
            if (!hidppExchange(h, reportLen, req, devIdx, 0x00, resp) || resp.size() < 5)
                return 0;
            return resp[4];
        };

        int percent = -1;
        PeripheralPowerState power = PeripheralPowerState::Discharging;
        if (const BYTE unifiedIdx = getFeatureIndex(0x1004); unifiedIdx != 0) {
            std::vector<BYTE> req(reportLen, 0);
            req[0] = reportId;
            req[1] = devIdx;
            req[2] = unifiedIdx;
            req[3] = BYTE((1 << 4) | swId); // get_status
            std::vector<BYTE> resp;
            if (hidppExchange(h, reportLen, req, devIdx, unifiedIdx, resp) && resp.size() >= 7) {
                if (resp[4] <= 100)
                    percent = int(resp[4]);
                const BYTE status = resp[6];
                if (status == 1 || status == 2)
                    power = PeripheralPowerState::Charging;
                else if (status == 3)
                    power = PeripheralPowerState::Full;
            }
        } else if (const BYTE batIdx = getFeatureIndex(0x1000); batIdx != 0) {
            std::vector<BYTE> req(reportLen, 0);
            req[0] = reportId;
            req[1] = devIdx;
            req[2] = batIdx;
            req[3] = swId; // getBatteryLevelStatus
            std::vector<BYTE> resp;
            if (hidppExchange(h, reportLen, req, devIdx, batIdx, resp) && resp.size() >= 7) {
                if (resp[4] <= 100)
                    percent = int(resp[4]);
                const BYTE status = resp[6];
                if (status == 1 || status == 2)
                    power = PeripheralPowerState::Charging;
                else if (status == 3)
                    power = PeripheralPowerState::Full;
            }
        }
        if (percent < 0)
            continue;

        QString devName = fallbackName;
        if (const BYTE nameIdx = getFeatureIndex(0x0005); nameIdx != 0) {
            std::vector<BYTE> lenReq(reportLen, 0);
            lenReq[0] = reportId;
            lenReq[1] = devIdx;
            lenReq[2] = nameIdx;
            lenReq[3] = swId; // getCount
            std::vector<BYTE> lenResp;
            if (hidppExchange(h, reportLen, lenReq, devIdx, nameIdx, lenResp) && lenResp.size() >= 5 && lenResp[4] > 0) {
                const int totalLen = qMin<int>(lenResp[4], 48);
                QByteArray rawName;
                for (int off = 0; off < totalLen;) {
                    std::vector<BYTE> chunkReq(reportLen, 0);
                    chunkReq[0] = reportId;
                    chunkReq[1] = devIdx;
                    chunkReq[2] = nameIdx;
                    chunkReq[3] = BYTE((1 << 4) | swId); // getDeviceName
                    chunkReq[4] = BYTE(off);
                    std::vector<BYTE> chunkResp;
                    if (!hidppExchange(h, reportLen, chunkReq, devIdx, nameIdx, chunkResp) || chunkResp.size() < 5)
                        break;
                    const int take = qMin<int>(totalLen - off, int(chunkResp.size()) - 4);
                    if (take <= 0)
                        break;
                    rawName.append(reinterpret_cast<const char *>(chunkResp.data() + 4), take);
                    off += take;
                }
                const auto parsed = PeripheralBatteryMonitor::cleanDeviceName(QString::fromUtf8(rawName));
                if (!parsed.isEmpty())
                    devName = parsed;
            }
        }
        if (devName.isEmpty())
            devName = QStringLiteral("Logitech Wireless");
        const QString id = QStringLiteral("logihidpp:%1:%2").arg(devName.toCaseFolded()).arg(int(devIdx));
        if (seenIds.contains(id))
            continue;
        seenIds.insert(id);

        PeripheralBatteryInfo item;
        item.id = id;
        item.name = devName;
        item.source = QStringLiteral("2.4 GHz USB");
        item.kind = PeripheralBatteryMonitor::inferKind(devName);
        item.percent = percent;
        item.connected = true;
        item.power = percent == 100 && power != PeripheralPowerState::Charging ? PeripheralPowerState::Full : power;
        results.append(std::move(item));
        if (devIdx == 0xFF)
            break; // Direct wired/Lightspeed device found; skip receiver slots.
    }
}

void scanUsbHidBatteries(QList<PeripheralBatteryInfo> &results)
{
    GUID hidGuid{};
    HidD_GetHidGuid(&hidGuid);
    HDEVINFO set = SetupDiGetClassDevsW(&hidGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE)
        return;
    const auto freeSet = qScopeGuard([set] { SetupDiDestroyDeviceInfoList(set); });

    QSet<QString> seenNames;
    for (const auto &existing : results)
        seenNames.insert(existing.name.toCaseFolded());
    QSet<QString> seenRazerKeys;
    QSet<QString> seenStandardKeys;
    QSet<QString> seenLogiIds;
    QSet<QString> probedLogiPaths;

    SP_DEVICE_INTERFACE_DATA ifData{};
    ifData.cbSize = sizeof(ifData);
    for (DWORD idx = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hidGuid, idx, &ifData); ++idx) {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &ifData, nullptr, 0, &required, nullptr);
        if (required < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W) || required > 4096)
            continue;
        std::vector<BYTE> detailBuf(required, 0);
        auto *detail = reinterpret_cast<PSP_DEVICE_INTERFACE_DETAIL_DATA_W>(detailBuf.data());
        detail->cbSize = sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &ifData, detail, required, nullptr, nullptr))
            continue;

        const wchar_t *path = detail->DevicePath;
        HANDLE handle = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE)
            continue;
        const auto closeHandle = qScopeGuard([handle] { CloseHandle(handle); });

        HIDD_ATTRIBUTES attr{};
        attr.Size = sizeof(attr);
        if (!HidD_GetAttributes(handle, &attr))
            continue;
        PHIDP_PREPARSED_DATA preparsed = nullptr;
        if (!HidD_GetPreparsedData(handle, &preparsed) || !preparsed)
            continue;
        const auto freePreparsed = qScopeGuard([preparsed] { HidD_FreePreparsedData(preparsed); });
        HIDP_CAPS caps{};
        if (HidP_GetCaps(preparsed, &caps) != HIDP_STATUS_SUCCESS)
            continue;

        wchar_t prodBuf[128]{};
        QString productName;
        if (HidD_GetProductString(handle, prodBuf, sizeof(prodBuf)))
            productName = PeripheralBatteryMonitor::cleanDeviceName(QString::fromWCharArray(prodBuf));

        // 1. Razer 2.4 GHz HyperSpeed / Wireless mice, keyboards, and headsets (VID 0x1532, 91-byte feature report).
        if (attr.VendorID == 0x1532 && caps.FeatureReportByteLength == 91) {
            const QString key = QStringLiteral("razer:%1:%2")
                .arg(attr.VendorID, 4, 16, QLatin1Char('0'))
                .arg(attr.ProductID, 4, 16, QLatin1Char('0'));
            if (!seenRazerKeys.contains(key)) {
                int percent = -1;
                bool charging = false;
                if (queryRazerHidBattery(handle, percent, charging)) {
                    seenRazerKeys.insert(key);
                    const QString name = !productName.isEmpty() ? productName : QStringLiteral("Razer Wireless");
                    if (!seenNames.contains(name.toCaseFolded())) {
                        seenNames.insert(name.toCaseFolded());
                        PeripheralBatteryInfo item;
                        item.id = key;
                        item.name = name;
                        item.source = QStringLiteral("2.4 GHz USB");
                        item.kind = PeripheralBatteryMonitor::inferKind(name);
                        item.percent = percent;
                        item.connected = true;
                        item.power = charging ? PeripheralPowerState::Charging
                            : (percent == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging);
                        results.append(std::move(item));
                    }
                }
            }
            continue;
        }

        // 2. Logitech HID++ 2.0 2.4 GHz receivers (Unifying, Bolt, Lightspeed; VID 0x046D, UsagePage 0xFF00).
        if (attr.VendorID == 0x046D && caps.UsagePage == 0xFF00 &&
            (caps.OutputReportByteLength >= 7 || caps.OutputReportByteLength >= 20)) {
            const QString pathKey = QString::fromWCharArray(path).toLower();
            if (!probedLogiPaths.contains(pathKey)) {
                probedLogiPaths.insert(pathKey);
                queryLogitechHidppDevices(path, caps, productName, seenLogiIds, results);
            }
            continue;
        }

        // 3. Standard USB HID Battery Strength (0x0006:0x0020) / Power Battery System (0x0085:0x0065..0x0066).
        if (caps.NumberFeatureValueCaps > 0 && caps.FeatureReportByteLength >= 2) {
            const QString key = QStringLiteral("usbhid:%1:%2")
                .arg(attr.VendorID, 4, 16, QLatin1Char('0'))
                .arg(attr.ProductID, 4, 16, QLatin1Char('0'));
            if (!seenStandardKeys.contains(key)) {
                int percent = -1;
                if (queryStandardHidFeatureBattery(handle, preparsed, caps, percent)) {
                    seenStandardKeys.insert(key);
                    const QString name = !productName.isEmpty() ? productName : QStringLiteral("Wireless HID Device");
                    if (!seenNames.contains(name.toCaseFolded())) {
                        seenNames.insert(name.toCaseFolded());
                        PeripheralBatteryInfo item;
                        item.id = key;
                        item.name = name;
                        item.source = QStringLiteral("2.4 GHz USB");
                        item.kind = PeripheralBatteryMonitor::inferKind(name);
                        item.percent = percent;
                        item.connected = true;
                        item.power = percent == 100 ? PeripheralPowerState::Full : PeripheralPowerState::Discharging;
                        results.append(std::move(item));
                    }
                }
            }
        }
    }
}
} // namespace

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

QString PeripheralBatteryMonitor::cleanDeviceName(QString name)
{
    name = name.simplified();
    static const QRegularExpression suffix(
        QStringLiteral("\\s*(?:Hands-Free(?:\\s+AG)?(?:\\s+Audio)?|Avrcp\\s+Transport|Stereo|LE-?\\s*GATT|\\(Bluetooth\\))\\s*$"),
        QRegularExpression::CaseInsensitiveOption);
    name.remove(suffix);
    return name.simplified();
}

PeripheralKind PeripheralBatteryMonitor::inferKind(const QString &name, const QString &category)
{
    const auto combined = (name + u' ' + category).toCaseFolded();
    if (combined.contains(QStringLiteral("headphone")) || combined.contains(QStringLiteral("headset")) ||
        combined.contains(QStringLiteral("earbud")) || combined.contains(QStringLiteral("airpod")) ||
        combined.contains(QStringLiteral("buds")) || combined.contains(QStringLiteral("wh-1000")) ||
        combined.contains(QStringLiteral("wf-1000")) || combined.contains(QStringLiteral("quietcomfort")) ||
        combined.contains(QStringLiteral("audio.headphone")) || combined.contains(QStringLiteral("audio.headset")) ||
        combined.contains(QStringLiteral("speaker")))
        return PeripheralKind::Headphones;
    if (combined.contains(QStringLiteral("mouse")) || combined.contains(QStringLiteral("trackball")) ||
        combined.contains(QStringLiteral("trackpad")) || combined.contains(QStringLiteral("mx master")) ||
        combined.contains(QStringLiteral("mx anywhere")) || combined.contains(QStringLiteral("superlight")) ||
        combined.contains(QStringLiteral("viper")) || combined.contains(QStringLiteral("deathadder")))
        return PeripheralKind::Mouse;
    if (combined.contains(QStringLiteral("keyboard")) || combined.contains(QStringLiteral("keychron")) ||
        combined.contains(QStringLiteral("mx keys")) || combined.contains(QStringLiteral("nuphy")))
        return PeripheralKind::Keyboard;
    if (combined.contains(QStringLiteral("controller")) || combined.contains(QStringLiteral("gamepad")) ||
        combined.contains(QStringLiteral("dualsense")) || combined.contains(QStringLiteral("dualshock")) ||
        combined.contains(QStringLiteral("xbox")) || combined.contains(QStringLiteral("joy-con")) ||
        combined.contains(QStringLiteral("pro controller")) || combined.contains(QStringLiteral("gamecontroller")))
        return PeripheralKind::Gamepad;
    if (combined.contains(QStringLiteral("pen")) || combined.contains(QStringLiteral("stylus")) ||
        combined.contains(QStringLiteral("digitizer")))
        return PeripheralKind::Stylus;
    return PeripheralKind::Generic;
}

QList<PeripheralBatteryInfo> PeripheralBatteryMonitor::scanWindowsDevices(bool forceUncached)
{
    ensureWinRtApartment();
    QHash<QString, MergedDevice> byContainer;
    scanBluetoothAeps(byContainer);
    scanPnpBatteryProperties(byContainer);
    queryBleGattBatteries(byContainer, forceUncached);

    QList<PeripheralBatteryInfo> results;
    for (auto it = byContainer.cbegin(); it != byContainer.cend(); ++it) {
        const auto &info = it.value().info;
        if (info.percent < 0 || info.name.isEmpty())
            continue;
        results.append(info);
    }
    scanXInputControllers(results, byContainer);
    scanNonSystemBatteries(results);
    scanUsbHidBatteries(results);

    std::stable_sort(results.begin(), results.end(), [](const PeripheralBatteryInfo &a, const PeripheralBatteryInfo &b) {
        return std::tuple(!a.connected, a.percent < 0 ? 101 : a.percent, a.name.toCaseFolded()) <
               std::tuple(!b.connected, b.percent < 0 ? 101 : b.percent, b.name.toCaseFolded());
    });
    return results;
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
