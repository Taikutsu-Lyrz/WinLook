#include "native_windows.h"
#include "media_artwork.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QCoreApplication>
#include <QFileInfo>
#include <QTimer>
#include <QDebug>
#include <QHash>
#include <QStringList>
#include <QPointer>
#include <QScopeGuard>
#include <QSet>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstddef>
#include <cwchar>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>
#include <windows.h>
#include <cfgmgr32.h>
#include <dbt.h>
#include <tlhelp32.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <appmodel.h>
#include <audiopolicy.h>
#include <objbase.h>
#include <oleauto.h>
#include <highlevelmonitorconfigurationapi.h>
#include <lowlevelmonitorconfigurationapi.h>
#include <physicalmonitorenumerationapi.h>
#include <wbemidl.h>
#include <mmdeviceapi.h>
#include <endpointvolume.h>
#include <functiondiscoverykeys_devpkey.h>
#include <UIAutomation.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Media.h>
#include <winrt/Windows.Media.Control.h>
#include <winrt/Windows.Networking.Connectivity.h>
#include <winrt/Windows.Storage.Streams.h>
#include <initguid.h>
#include <devpkey.h>
#include <usbiodef.h>

using namespace std::chrono_literals;
using namespace winrt::Windows::Media::Control;

namespace {
bool isCodexDesktop(DWORD pid, QString *appId = nullptr)
{
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return false;
    wchar_t family[256]{};
    UINT32 length = UINT32(std::size(family));
    const auto result = GetPackageFamilyName(process, &length, family);
    const bool codex = result == ERROR_SUCCESS && QString::fromWCharArray(family)
        .startsWith(QStringLiteral("OpenAI.Codex_"), Qt::CaseInsensitive);
    if (codex && appId) {
        wchar_t application[256]{};
        length = UINT32(std::size(application));
        if (GetApplicationUserModelId(process, &length, application) == ERROR_SUCCESS)
            *appId = QString::fromWCharArray(application);
    }
    CloseHandle(process);
    return codex;
}

HWND findAgentWindow(const QString &client, quint32 processId, bool windowsTerminal, const QString &sessionTitle,
                     QString *fallbackAppId)
{
    QString caption;
    QStringList executables;
    const bool codex = client == QStringLiteral("Codex");
    if (codex) {
        caption = client;
        executables = {QStringLiteral("codex.exe")};
    } else if (client == QStringLiteral("OpenCode")) {
        caption = client;
        executables = {QStringLiteral("opencode.exe"), QStringLiteral("opencode-desktop.exe")};
    } else if (client == QStringLiteral("Claude Code")) {
        caption = QStringLiteral("Claude");
        executables = {QStringLiteral("claude.exe")};
    } else if (client == QStringLiteral("Cursor")) {
        caption = client;
        executables = {QStringLiteral("cursor.exe")};
    } else if (client == QStringLiteral("DeepSeek Harness")) {
        caption = QStringLiteral("DeepSeek");
        executables = {QStringLiteral("dsh.exe"), QStringLiteral("deepseek-harness.exe"), QStringLiteral("deepseek harness.exe")};
    } else {
        return nullptr;
    }
    struct Process { DWORD parent; QString name; };
    QHash<DWORD, Process> processes;
    const auto snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE)
        return nullptr;
    PROCESSENTRY32W process{};
    process.dwSize = sizeof(process);
    for (bool more = Process32FirstW(snapshot, &process); more; more = Process32NextW(snapshot, &process))
        processes.insert(process.th32ProcessID, {process.th32ParentProcessID,
            QString::fromWCharArray(process.szExeFile).toLower()});
    CloseHandle(snapshot);

    QSet<DWORD> agents;
    if (processId) {
        const auto name = processes.value(processId).name;
        if (executables.contains(name) || name == QStringLiteral("node.exe") || name == QStringLiteral("bun.exe") ||
            (codex && name == QStringLiteral("chatgpt.exe") && isCodexDesktop(processId)))
            agents.insert(processId);
        else if (!codex)
            return nullptr;
    }
    if (agents.isEmpty()) {
        for (auto it = processes.cbegin(); it != processes.cend(); ++it) {
            if (executables.contains(it->name))
                agents.insert(it.key());
        }
    }

    QSet<DWORD> hosts;
    for (const auto agent : agents) {
        for (auto pid = agent; pid && !hosts.contains(pid); pid = processes.value(pid).parent) {
            const auto name = processes.value(pid).name;
            if (name.isEmpty() || name == QStringLiteral("explorer.exe") || name == QStringLiteral("svchost.exe") ||
                name == QStringLiteral("services.exe") || name == QStringLiteral("wininit.exe"))
                break;
            hosts.insert(pid);
        }
    }
    struct Windows {
        const QHash<DWORD, Process> &processes;
        const QSet<DWORD> &hosts;
        const QSet<DWORD> &agents;
        const QString &caption;
        QString title;
        bool codex;
        bool terminal;
        HWND best = nullptr;
        int score = 0;
        bool tied = false;
    } windows{processes, hosts, agents, caption, sessionTitle, codex, windowsTerminal};
    EnumWindows([](HWND hwnd, LPARAM context) -> BOOL {
        if (!IsWindowVisible(hwnd) || GetWindow(hwnd, GW_OWNER))
            return TRUE;
        DWORD cloaked = 0;
        if (SUCCEEDED(DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
            return TRUE;
        auto &choices = *reinterpret_cast<Windows *>(context);
        DWORD pid = 0;
        GetWindowThreadProcessId(hwnd, &pid);
        const auto owner = choices.processes.value(pid);
        int score = 0;
        if (choices.agents.contains(pid))
            score = 8;
        else if (choices.hosts.contains(pid))
            score = 7;
        else if (choices.codex && !choices.terminal &&
                 (owner.name == QStringLiteral("chatgpt.exe") || owner.name == QStringLiteral("codex.exe")) &&
                 isCodexDesktop(pid))
            score = 5;
        else if (owner.name == QStringLiteral("conhost.exe") && choices.hosts.contains(owner.parent))
            score = 6;
        else if (owner.name == QStringLiteral("windowsterminal.exe")) {
            wchar_t caption[256]{};
            GetWindowTextW(hwnd, caption, int(std::size(caption)));
            const auto title = QString::fromWCharArray(caption);
            if (!choices.title.isEmpty() && choices.title != QStringLiteral("New session") &&
                title.contains(choices.title, Qt::CaseInsensitive))
                score = 6;
            else if (title.contains(choices.caption, Qt::CaseInsensitive))
                score = 2;
            else if (choices.terminal)
                score = 1;
        }
        if (score && score >= choices.score) {
            choices.tied = score == choices.score;
            choices.score = score;
            choices.best = hwnd;
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&windows));
    if (!windows.best && codex && !windowsTerminal && fallbackAppId) {
        for (auto it = processes.cbegin(); it != processes.cend() && fallbackAppId->isEmpty(); ++it) {
            if (it->name == QStringLiteral("chatgpt.exe") || it->name == QStringLiteral("codex.exe"))
                isCodexDesktop(it.key(), fallbackAppId);
        }
    }
    return windows.tied ? nullptr : windows.best;
}

bool activateAgentPackage(const QString &appId)
{
    if (appId.isEmpty())
        return false;
    const auto initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    const auto apartment = qScopeGuard([initialized] { if (SUCCEEDED(initialized)) CoUninitialize(); });
    winrt::com_ptr<IApplicationActivationManager> launcher;
    if (FAILED(CoCreateInstance(CLSID_ApplicationActivationManager, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(launcher.put()))))
        return false;
    CoAllowSetForegroundWindow(launcher.get(), nullptr);
    DWORD process = 0;
    return SUCCEEDED(launcher->ActivateApplication(reinterpret_cast<LPCWSTR>(appId.utf16()), nullptr, AO_NOERRORUI, &process));
}
}

bool focusAgentWindow(const QString &client, quint32 processId, bool windowsTerminal, const QString &sessionTitle)
{
    QString fallbackAppId;
    const auto target = findAgentWindow(client, processId, windowsTerminal, sessionTitle, &fallbackAppId);
    if (!target)
        return activateAgentPackage(fallbackAppId);
    if (IsIconic(target))
        ShowWindowAsync(target, SW_RESTORE);
    if (SetForegroundWindow(target))
        return true;
    FLASHWINFO flash{sizeof(flash), target, FLASHW_TRAY, 3, 0};
    FlashWindowEx(&flash);
    return true;
}

#ifdef WINLOOK_TEST_FIXTURE
bool codexTargetMatchesForTest(quint32 expectedPid)
{
    DWORD pid = 0;
    QString fallbackAppId;
    if (const auto target = findAgentWindow(QStringLiteral("Codex"), UINT32_MAX, false, {}, &fallbackAppId)) {
        GetWindowThreadProcessId(target, &pid);
        return pid == expectedPid;
    }
    QString expectedId;
    return !fallbackAppId.isEmpty() && isCodexDesktop(expectedPid, &expectedId) && expectedId == fallbackAppId;
}
#endif

namespace {
struct Target {
    QString name;
    QString path;
};

QHash<QString, QList<Target>> displayTargets()
{
    UINT32 pathCount = 0;
    UINT32 modeCount = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS)
        return {};
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
    std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                           &modeCount, modes.data(), nullptr) != ERROR_SUCCESS)
        return {};

    QHash<QString, QList<Target>> targets;
    for (UINT32 index = 0; index < pathCount; ++index) {
        const auto &path = paths[index];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source),
                         path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_DEVICE_NAME target{};
        target.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_NAME, sizeof(target),
                         path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) == ERROR_SUCCESS
            && DisplayConfigGetDeviceInfo(&target.header) == ERROR_SUCCESS) {
            targets[QString::fromWCharArray(source.viewGdiDeviceName)].append({
                QString::fromWCharArray(target.monitorFriendlyDeviceName),
                QString::fromWCharArray(target.monitorDevicePath)
            });
        }
    }
    return targets;
}

QString instancePrefix(QString path)
{
    if (path.startsWith(QStringLiteral("\\\\?\\")))
        path.remove(0, 4);
    return path.section(u'#', 0, 2).replace(u'#', u'\\').toUpper();
}

class Bstr {
public:
    explicit Bstr(const wchar_t *value) : value(SysAllocString(value)) {}
    explicit Bstr(const QString &value)
        : value(SysAllocString(reinterpret_cast<const wchar_t *>(value.utf16()))) {}
    ~Bstr() { SysFreeString(value); }
    Bstr(const Bstr &) = delete;
    operator BSTR() const { return value; }
private:
    BSTR value;
};

struct InternalDisplay {
    QString instance;
    int percent;
};

QList<InternalDisplay> internalDisplays(IWbemServices *service)
{
    QList<InternalDisplay> result;
    if (!service)
        return result;
    winrt::com_ptr<IEnumWbemClassObject> rows;
    if (FAILED(service->ExecQuery(Bstr(L"WQL"),
            Bstr(L"SELECT InstanceName, CurrentBrightness FROM WmiMonitorBrightness WHERE Active = TRUE"),
            WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY, nullptr, rows.put())))
        return result;

    for (;;) {
        winrt::com_ptr<IWbemClassObject> row;
        ULONG count = 0;
        if (FAILED(rows->Next(1500, 1, row.put(), &count)) || count != 1)
            break;
        VARIANT name{}, level{};
        row->Get(L"InstanceName", 0, &name, nullptr, nullptr);
        row->Get(L"CurrentBrightness", 0, &level, nullptr, nullptr);
        if (name.vt == VT_BSTR && level.vt == VT_UI1)
            result.append({QString::fromWCharArray(name.bstrVal), static_cast<int>(level.bVal)});
        VariantClear(&name);
        VariantClear(&level);
    }
    return result;
}

bool setInternal(IWbemServices *service, QString instance, int percent)
{
    if (!service)
        return false;
    winrt::com_ptr<IWbemClassObject> definition, inputType, outputType, input, output;
    const Bstr className(L"WmiMonitorBrightnessMethods");
    const Bstr method(L"WmiSetBrightness");
    if (FAILED(service->GetObject(className, 0, nullptr, definition.put(), nullptr))
        || !definition
        || FAILED(definition->GetMethod(method, 0, inputType.put(), outputType.put()))
        || !inputType
        || FAILED(inputType->SpawnInstance(0, input.put()))
        || !input)
        return false;

    VARIANT timeout{}, brightness{};
    timeout.vt = VT_I4;
    timeout.lVal = 0;
    brightness.vt = VT_UI1;
    brightness.bVal = static_cast<BYTE>(percent);
    if (FAILED(input->Put(L"Timeout", 0, &timeout, 0))
        || FAILED(input->Put(L"Brightness", 0, &brightness, 0)))
        return false;
    instance.replace(u'\\', QStringLiteral("\\\\")).replace(u'"', QStringLiteral("\\\""));
    const Bstr object(QStringLiteral("WmiMonitorBrightnessMethods.InstanceName=\"%1\"").arg(instance));
    if (FAILED(service->ExecMethod(object, method, 0, nullptr, input.get(), output.put(), nullptr)))
        return false;
    // Some display drivers implement this method with no output parameters.
    if (!output)
        return true;
    VARIANT result{};
    const auto status = output->Get(L"ReturnValue", 0, &result, nullptr, nullptr);
    const bool success = status == WBEM_E_NOT_FOUND || (SUCCEEDED(status)
        && (result.vt == VT_EMPTY || result.vt == VT_NULL
            || (result.vt == VT_I4 && result.lVal == 0)
            || (result.vt == VT_UI4 && result.ulVal == 0)
            || (result.vt == VT_BOOL && result.boolVal == VARIANT_TRUE)));
    VariantClear(&result);
    return success;
}

struct MonitorHandle {
    explicit MonitorHandle(HANDLE value) : value(value) {}
    ~MonitorHandle() { DestroyPhysicalMonitor(value); }
    MonitorHandle(const MonitorHandle &) = delete;
    HANDLE value;
};

struct Monitor {
    DisplayLevel level;
    QString internalInstance;
    std::shared_ptr<MonitorHandle> handle;
    DWORD minimum = 0;
    DWORD maximum = 0;
    bool vcp = false;

    bool readExternal()
    {
        DWORD current = 0;
        vcp = readVcp(current);
        if (!vcp && !GetMonitorBrightness(handle->value, &minimum, &current, &maximum)) {
            qDebug() << "Brightness unavailable for" << level.name << Qt::hex << GetLastError();
            return false;
        }
        if (maximum <= minimum)
            return false;
        level.percent = qBound(0, qRound((static_cast<double>(current) - minimum)
                                       * 100 / (maximum - minimum)), 100);
        return true;
    }

    bool writeExternal(int percent) const
    {
        const DWORD value = minimum + qRound64((maximum - minimum) * (percent / 100.0));
        if (!vcp)
            return SetMonitorBrightness(handle->value, value);
        if (SetVCPFeature(handle->value, 0x10, value))
            return true;
        if (!transient(GetLastError()))
            return false;
        std::this_thread::sleep_for(60ms);
        return SetVCPFeature(handle->value, 0x10, value);
    }

    bool refreshExternal()
    {
        DWORD current = 0, measuredMax = 0, measuredMin = 0;
        const bool read = vcp
            ? GetVCPFeatureAndVCPFeatureReply(handle->value, 0x10, nullptr, &current, &measuredMax)
            : GetMonitorBrightness(handle->value, &measuredMin, &current, &measuredMax);
        if (!read || measuredMax <= measuredMin)
            return false;
        minimum = measuredMin;
        maximum = measuredMax;
        level.percent = qBound(0, qRound((static_cast<double>(current) - minimum) * 100 / (maximum - minimum)), 100);
        return true;
    }

private:
    static bool transient(DWORD error)
    {
        return error == static_cast<DWORD>(ERROR_GRAPHICS_I2C_ERROR_TRANSMITTING_DATA)
            || error == static_cast<DWORD>(ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_COMMAND)
            || error == static_cast<DWORD>(ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_LENGTH)
            || error == static_cast<DWORD>(ERROR_GRAPHICS_DDCCI_INVALID_MESSAGE_CHECKSUM);
    }

    bool readVcp(DWORD &current)
    {
        MC_VCP_CODE_TYPE type{};
        if (GetVCPFeatureAndVCPFeatureReply(handle->value, 0x10, &type, &current, &maximum))
            return true;
        const DWORD error = GetLastError();
        qDebug() << "DDC brightness read error for" << level.name << Qt::hex << error;
        if (!transient(error))
            return false;
        std::this_thread::sleep_for(60ms);
        return GetVCPFeatureAndVCPFeatureReply(handle->value, 0x10, &type, &current, &maximum);
    }
};

template<class Operation>
auto waitFor(Operation operation)
{
    if (operation.wait_for(2s) != winrt::Windows::Foundation::AsyncStatus::Completed) {
        operation.Cancel();
        using Result = decltype(operation.GetResults());
        if constexpr (std::is_void_v<Result>)
            return;
        else if constexpr (std::is_constructible_v<Result, std::nullptr_t>)
            return Result{nullptr};
        else
            return Result{};
    }
    return operation.GetResults();
}

QString fromRuntime(const winrt::hstring &value)
{
    return QString::fromWCharArray(value.c_str(), static_cast<qsizetype>(value.size()));
}
}

QHash<QString, MonitorIdentity> connectedMonitorIdentities()
{
    QHash<QString, MonitorIdentity> monitors;
    const auto targets = displayTargets();
    for (auto it = targets.cbegin(); it != targets.cend(); ++it) {
        QStringList paths;
        QStringList names;
        for (const auto &target : it.value()) {
            if (!target.path.isEmpty())
                paths.append(target.path.toCaseFolded());
            if (!target.name.isEmpty() && !names.contains(target.name))
                names.append(target.name);
        }
        paths.sort();
        names.sort();
        monitors.insert(it.key().toCaseFolded(), {paths.join(u'|'), names.join(QStringLiteral(" / "))});
    }
    return monitors;
}

struct BrightnessWorker::State {
    QList<Monitor> monitors;
    winrt::com_ptr<IWbemServices> service;
    bool apartment = false;

    ~State()
    {
        service = nullptr;
        if (apartment)
            CoUninitialize();
    }

    void connectWmi()
    {
        apartment = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (!apartment)
            return;
        winrt::com_ptr<IWbemLocator> locator;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                     IID_IWbemLocator, locator.put_void())))
            return;
        if (FAILED(locator->ConnectServer(Bstr(L"ROOT\\WMI"), nullptr, nullptr, nullptr,
                                          WBEM_FLAG_CONNECT_USE_MAX_WAIT, nullptr, nullptr, service.put())))
            return;
        if (FAILED(CoSetProxyBlanket(service.get(), RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE,
                nullptr, RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE)))
            service = nullptr;
    }
};

BrightnessWorker::BrightnessWorker() = default;
BrightnessWorker::~BrightnessWorker() = default;

void BrightnessWorker::scan()
{
    if (!state) {
        state = std::make_unique<State>();
        state->connectWmi();
    }
    state->monitors.clear();
    const auto builtin = internalDisplays(state->service.get());
    const auto targets = displayTargets();
    QList<HMONITOR> screens;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR screen, HDC, LPRECT, LPARAM context) -> BOOL {
        reinterpret_cast<QList<HMONITOR> *>(context)->append(screen);
        return TRUE;
    }, reinterpret_cast<LPARAM>(&screens));

    QVector<DisplayLevel> levels;
    for (const auto screen : screens) {
        MONITORINFOEXW info{};
        info.cbSize = sizeof(info);
        if (!GetMonitorInfoW(screen, &info))
            continue;
        const QString gdiName = QString::fromWCharArray(info.szDevice);
        const auto outputs = targets.value(gdiName);
        DWORD count = 0;
        GetNumberOfPhysicalMonitorsFromHMONITOR(screen, &count);
        std::vector<PHYSICAL_MONITOR> physical(count);
        if (count && !GetPhysicalMonitorsFromHMONITOR(screen, count, physical.data()))
            physical.clear();
        // A cloned desktop may have multiple physical displays behind one HMONITOR.
        // Only use a target's identity when it can be matched to its physical name,
        // or when there is exactly one target and one physical endpoint.
        auto unmatched = outputs;
        const qsizetype total = qMax<qsizetype>(1, qMax<qsizetype>(outputs.size(), physical.size()));
        for (qsizetype i = 0; i < total; ++i) {
            Monitor monitor;
            QString physicalName;
            if (i < static_cast<qsizetype>(physical.size())) {
                const auto &entry = physical[static_cast<size_t>(i)];
                monitor.handle = std::make_shared<MonitorHandle>(entry.hPhysicalMonitor);
                physicalName = QString::fromWCharArray(entry.szPhysicalMonitorDescription).trimmed();
            }
            Target target;
            auto matched = std::find_if(unmatched.begin(), unmatched.end(), [&](const Target &candidate) {
                return !physicalName.isEmpty() && candidate.name.compare(physicalName, Qt::CaseInsensitive) == 0;
            });
            if (matched == unmatched.end() && ((outputs.size() == 1 && physical.size() <= 1)
                || i >= static_cast<qsizetype>(physical.size())) && !unmatched.isEmpty())
                matched = unmatched.begin();
            if (matched != unmatched.end()) {
                target = *matched;
                unmatched.erase(matched);
            }
            const auto prefix = instancePrefix(target.path);
            const auto internal = std::find_if(builtin.cbegin(), builtin.cend(), [&](const InternalDisplay &display) {
                return !prefix.isEmpty() && display.instance.startsWith(prefix + u'_', Qt::CaseInsensitive);
            });
            monitor.level.id = target.path.isEmpty() ? gdiName + u':' + QString::number(i) : target.path;
            monitor.level.name = !target.name.isEmpty() ? target.name : physicalName;
            if (total == 1)
                monitor.level.screen = gdiName;
            if (monitor.level.name.isEmpty())
                monitor.level.name = QStringLiteral("Display %1").arg(levels.size() + 1);
            if (internal != builtin.cend()) {
                monitor.internalInstance = internal->instance;
                monitor.level.percent = internal->percent;
            } else if (monitor.handle) {
                monitor.readExternal();
            } else {
                qDebug() << "No physical monitor handle for" << monitor.level.name;
            }
            levels.append(monitor.level);
            state->monitors.append(std::move(monitor));
        }
    }
    emit displaysChanged(levels);
}

void BrightnessWorker::setLevel(const QString &id, int percent)
{
    if (!state)
        return;
    for (auto &monitor : state->monitors) {
        if (monitor.level.id != id || monitor.level.percent < 0)
            continue;
        percent = qBound(0, percent, 100);
        const bool success = !monitor.internalInstance.isEmpty()
            ? setInternal(state->service.get(), monitor.internalInstance, percent)
            : monitor.writeExternal(percent);
        if (success)
            monitor.level.percent = percent;
        emit levelChanged(id, monitor.level.percent, success);
        return;
    }
    emit levelChanged(id, -1, false);
}

void BrightnessWorker::refreshLevels()
{
    QVector<DisplayLevel> levels;
    if (state) {
        const auto readings = internalDisplays(state->service.get());
        for (auto &monitor : state->monitors) {
            if (!monitor.internalInstance.isEmpty()) {
                const auto current = std::find_if(readings.cbegin(), readings.cend(), [&](const auto &reading) {
                    return reading.instance == monitor.internalInstance;
                });
                if (current != readings.cend()) {
                    monitor.level.percent = current->percent;
                    levels.append(monitor.level);
                }
            } else if (monitor.handle && monitor.level.percent >= 0 && monitor.refreshExternal()) {
                levels.append(monitor.level);
            }
        }
    }
    emit levelsRead(levels);
}

void BrightnessWorker::shutdown()
{
    state.reset();
}

namespace {
bool isAppleMusic(const QString &source)
{
    return source.startsWith(QStringLiteral("AppleInc.AppleMusicWin"), Qt::CaseInsensitive);
}

bool isSpotify(const QString &source)
{
    return source.contains(QStringLiteral("Spotify"), Qt::CaseInsensitive);
}

struct TransportButton {
    winrt::com_ptr<IUIAutomationElement> element;
    int mode = -1;

    bool press() const
    {
        if (!element)
            return false;
        winrt::com_ptr<IUIAutomationInvokePattern> invoke;
        if (SUCCEEDED(element->GetCurrentPatternAs(UIA_InvokePatternId, __uuidof(IUIAutomationInvokePattern), invoke.put_void())) && invoke) {
            return SUCCEEDED(invoke->Invoke());
        }
        winrt::com_ptr<IUIAutomationTogglePattern> toggle;
        return SUCCEEDED(element->GetCurrentPatternAs(UIA_TogglePatternId,
                         __uuidof(IUIAutomationTogglePattern), toggle.put_void())) && toggle && SUCCEEDED(toggle->Toggle());
    }
};

struct TransportPosition {
    winrt::com_ptr<IUIAutomationRangeValuePattern> range;
    double minimum = 0;
    double maximum = 0;
    bool seconds = false;

    bool seek(qint64 target, qint64 duration) const
    {
        if (!range || duration <= 0)
            return false;
        const auto value = seconds ? target / 1000.0 : minimum + (maximum - minimum) * (double(target) / duration);
        return SUCCEEDED(range->SetValue(qBound(minimum, value, maximum)));
    }

    std::optional<qint64> position(qint64 duration) const
    {
        double value = 0;
        if (!range || FAILED(range->get_CurrentValue(&value)) || !std::isfinite(value) || value < minimum || value > maximum)
            return {};
        return qBound<qint64>(0, qRound64(seconds ? value * 1000 : (value - minimum) / (maximum - minimum) * duration), duration);
    }
};

TransportPosition readTransportPosition(IUIAutomationElement *element, bool seconds = false)
{
    TransportPosition slider;
    slider.seconds = seconds;
    BOOL readOnly = TRUE;
    if (FAILED(element->GetCurrentPatternAs(UIA_RangeValuePatternId, __uuidof(IUIAutomationRangeValuePattern),
                                            slider.range.put_void())) || !slider.range
        || FAILED(slider.range->get_CurrentIsReadOnly(&readOnly)) || readOnly
        || FAILED(slider.range->get_CurrentMinimum(&slider.minimum))
        || FAILED(slider.range->get_CurrentMaximum(&slider.maximum))
        || !std::isfinite(slider.minimum) || !std::isfinite(slider.maximum) || slider.maximum <= slider.minimum)
        return {};
    return slider;
}

struct PlayerTransport {
    TransportButton previous, next, shuffle, repeat;
    winrt::com_ptr<IUIAutomationElement> playPause;
    HWND window = nullptr;
    TransportPosition progress;
};

QString controlText(IUIAutomationElement *control, bool automationId = false)
{
    BSTR raw = nullptr;
    if (automationId)
        control->get_CurrentAutomationId(&raw);
    else
        control->get_CurrentName(&raw);
    const auto text = raw ? QString::fromWCharArray(raw).simplified().toLower() : QString();
    SysFreeString(raw);
    return text;
}

std::optional<bool> applePlaybackState(const QString &action)
{
    // The control exposes the next action. A Pause button means music is playing.
    if (action == QStringLiteral("pause") || action == QStringLiteral("pause playback"))
        return true;
    if (action == QStringLiteral("play") || action == QStringLiteral("play playback"))
        return false;
    return {};
}

PlayerTransport playerTransport(bool apple)
{
    PlayerTransport result;
    struct Search { bool apple; HWND player = nullptr; qint64 area = 0; };
    Search search{apple};
    EnumWindows([](HWND window, LPARAM output) -> BOOL {
        auto &match = *reinterpret_cast<Search *>(output);
        if (!IsWindowVisible(window) || IsIconic(window))
            return TRUE;
        DWORD pid = 0;
        GetWindowThreadProcessId(window, &pid);
        const winrt::handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
        wchar_t family[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 length = static_cast<UINT32>(std::size(family));
        if (!process)
            return TRUE;
        const bool packaged = GetPackageFamilyName(process.get(), &length, family) == ERROR_SUCCESS;
        if (match.apple) {
            if (!packaged || !isAppleMusic(QString::fromWCharArray(family)))
                return TRUE;
        } else if (!packaged || !QString::fromWCharArray(family).startsWith(QStringLiteral("SpotifyAB.SpotifyMusic"), Qt::CaseInsensitive)) {
            wchar_t filename[1024]{};
            DWORD chars = DWORD(std::size(filename));
            if (!QueryFullProcessImageNameW(process.get(), 0, filename, &chars)
                || !QString::fromWCharArray(filename, chars).endsWith(QStringLiteral("\\Spotify.exe"), Qt::CaseInsensitive))
                return TRUE;
        }
        RECT bounds{};
        if (GetWindowRect(window, &bounds)) {
            const auto area = qint64(bounds.right - bounds.left) * (bounds.bottom - bounds.top);
            if (area > match.area) {
                match.player = window;
                match.area = area;
            }
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&search));
    const HWND player = search.player;
    RECT windowBounds{};
    if (!player || !GetWindowRect(player, &windowBounds))
        return result;
    result.window = player;
    winrt::com_ptr<IUIAutomation> automation;
    if (FAILED(CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IUIAutomation), automation.put_void())))
        return result;
    winrt::com_ptr<IUIAutomationElement> root;
    winrt::com_ptr<IUIAutomationCondition> buttons;
    winrt::com_ptr<IUIAutomationCondition> sliders;
    winrt::com_ptr<IUIAutomationCondition> controls;
    winrt::com_ptr<IUIAutomationElementArray> matches;
    VARIANT type{};
    type.vt = VT_I4;
    type.lVal = UIA_ButtonControlTypeId;
    if (FAILED(automation->ElementFromHandle(player, root.put())) || !root
        || FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, buttons.put())))
        return result;
    if (apple) {
        winrt::com_ptr<IUIAutomationCondition> scrubber;
        winrt::com_ptr<IUIAutomationElement> element;
        VARIANT id{};
        id.vt = VT_BSTR;
        id.bstrVal = SysAllocString(L"LCDScrubber");
        const auto condition = automation->CreatePropertyCondition(UIA_AutomationIdPropertyId, id, scrubber.put());
        VariantClear(&id);
        if (SUCCEEDED(condition) && scrubber
            && SUCCEEDED(root->FindFirst(TreeScope_Descendants, scrubber.get(), element.put())) && element)
            result.progress = readTransportPosition(element.get(), true);
    }
    type.lVal = UIA_SliderControlTypeId;
    if (FAILED(automation->CreatePropertyCondition(UIA_ControlTypePropertyId, type, sliders.put()))
        || FAILED(automation->CreateOrCondition(buttons.get(), sliders.get(), controls.put()))
        || FAILED(root->FindAll(TreeScope_Descendants, controls.get(), matches.put())) || !matches)
        return result;
    // Restrict results to the transport bar, away from album and playlist controls.
    const int dpi = int(GetDpiForWindow(player));
    const auto barHeight = MulDiv(apple ? 145 : 160, dpi, 96);
    const auto barTop = apple ? windowBounds.top : windowBounds.bottom - barHeight;
    const auto barBottom = apple ? windowBounds.top + barHeight : windowBounds.bottom;
    int count = 0, shuffleCount = 0, repeatCount = 0, previousCount = 0, nextCount = 0, playPauseCount = 0;
    int progressScore = result.progress.range ? 4 : 0;
    matches->get_Length(&count);
    for (int i = 0; i < count; ++i) {
        winrt::com_ptr<IUIAutomationElement> button;
        if (FAILED(matches->GetElement(i, button.put())) || !button)
            continue;
        RECT bounds{};
        BOOL enabled = FALSE, offscreen = TRUE;
        if (FAILED(button->get_CurrentBoundingRectangle(&bounds)) || bounds.top >= barBottom || bounds.bottom <= barTop
            || bounds.bottom <= bounds.top || FAILED(button->get_CurrentIsEnabled(&enabled)) || !enabled
            || FAILED(button->get_CurrentIsOffscreen(&offscreen)) || offscreen)
            continue;
        const auto name = controlText(button.get());
        const auto id = controlText(button.get(), true);
        CONTROLTYPEID controlType = 0;
        button->get_CurrentControlType(&controlType);
        if (controlType == UIA_SliderControlTypeId) {
            const auto label = name + u' ' + id;
            if (label.contains(QStringLiteral("volume")) || label.contains(QStringLiteral("balance")))
                continue;
            const bool named = label.contains(QStringLiteral("progress")) || label.contains(QStringLiteral("position"))
                || label.contains(QStringLiteral("seek")) || label.contains(QStringLiteral("scrub"))
                || label.contains(QStringLiteral("timeline"));
            const auto center = (bounds.left + bounds.right) / 2;
            const auto span = windowBounds.right - windowBounds.left;
            const bool inCenter = center > windowBounds.left + span * 28 / 100
                && center < windowBounds.right - span * 28 / 100
                && bounds.right - bounds.left >= MulDiv(90, dpi, 96);
            if (!named && !inCenter)
                continue;
            auto slider = readTransportPosition(button.get());
            if (!slider.range)
                continue;
            const int score = (named ? 2 : 0) + (inCenter ? 1 : 0);
            if (score > progressScore) {
                progressScore = score;
                result.progress = std::move(slider);
            } else if (score == progressScore) {
                result.progress = {};
            }
            continue;
        }
        if (apple && applePlaybackState(name).has_value()) {
            if (++playPauseCount == 1)
                result.playPause = button;
            continue;
        }
        if (name == QStringLiteral("previous") || name == QStringLiteral("previous track")
            || name == QStringLiteral("previous song") || id.contains(QStringLiteral("previoustrack"))) {
            if (++previousCount == 1)
                result.previous = {button};
            continue;
        }
        if (name == QStringLiteral("next") || name == QStringLiteral("next track")
            || name == QStringLiteral("next song") || id.contains(QStringLiteral("nexttrack"))) {
            if (++nextCount == 1)
                result.next = {button};
            continue;
        }
        if (name == QStringLiteral("shuffle") || name == QStringLiteral("shuffle on") || name == QStringLiteral("shuffle off")
            || name == QStringLiteral("turn shuffle on") || name == QStringLiteral("turn shuffle off")) {
            int mode = -1;
            winrt::com_ptr<IUIAutomationTogglePattern> toggle;
            ToggleState state{};
            if (SUCCEEDED(button->GetCurrentPatternAs(UIA_TogglePatternId, __uuidof(IUIAutomationTogglePattern), toggle.put_void()))
                && toggle && SUCCEEDED(toggle->get_CurrentToggleState(&state)))
                mode = state == ToggleState_On ? 1 : state == ToggleState_Off ? 0 : -1;
            else if (name == QStringLiteral("shuffle on") || name == QStringLiteral("turn shuffle off"))
                mode = 1;
            else if (name == QStringLiteral("shuffle off") || name == QStringLiteral("turn shuffle on"))
                mode = 0;
            if (++shuffleCount == 1)
                result.shuffle = {button, mode};
        } else if (name == QStringLiteral("repeat") || name.startsWith(QStringLiteral("repeat "))
                   || name.startsWith(QStringLiteral("turn repeat "))) {
            const int mode = name == QStringLiteral("repeat off") ? 0
                : name == QStringLiteral("repeat all") ? 2
                : name == QStringLiteral("repeat one") || name == QStringLiteral("repeat song") ? 1 : -1;
            if (++repeatCount == 1)
                result.repeat = {button, mode};
        }
    }
    if (shuffleCount != 1)
        result.shuffle = {};
    if (repeatCount != 1)
        result.repeat = {};
    if (previousCount != 1)
        result.previous = {};
    if (nextCount != 1)
        result.next = {};
    if (playPauseCount != 1)
        result.playPause = {};
    return result;
}

qint64 timelinePosition(const GlobalSystemMediaTransportControlsSessionTimelineProperties &timeline,
                        bool playing, double rate)
{
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(timeline.Position() - timeline.StartTime()).count();
    if (playing && timeline.LastUpdatedTime().time_since_epoch().count() > 0) {
        const auto age = std::chrono::duration_cast<std::chrono::milliseconds>(
            winrt::clock::now() - timeline.LastUpdatedTime()).count();
        elapsed += qRound64(qMax<qint64>(0, age) * rate);
    }
    return elapsed;
}

qint64 seekTicks(const GlobalSystemMediaTransportControlsSessionTimelineProperties &timeline, qint64 milliseconds)
{
    const auto start = timeline.StartTime().count();
    const auto end = timeline.EndTime().count();
    auto first = qMin(start, end);
    auto last = qMax(start, end);
    const auto minimum = timeline.MinSeekTime().count();
    const auto maximum = timeline.MaxSeekTime().count();
    if (maximum > minimum && qMax(first, minimum) <= qMin(last, maximum)) {
        first = qMax(first, minimum);
        last = qMin(last, maximum);
    }
    const auto offset = qBound<qint64>(0, milliseconds, (qMax(start, end) - start) / 10000);
    return qBound<qint64>(first, start + offset * 10000, last);
}

struct MediaRefreshRequest {
    std::mutex mutex;
    MediaWorker *worker = nullptr;
    bool queued = false;
    bool metadataChanged = false;
};

void requestMediaRefresh(const std::shared_ptr<MediaRefreshRequest> &request, bool metadataChanged = false)
{
    const std::scoped_lock lock(request->mutex);
    auto *worker = request->worker;
    request->metadataChanged |= metadataChanged;
    if (!worker || request->queued)
        return;
    request->queued = true;
    QMetaObject::invokeMethod(worker, [request, worker] {
        {
            const std::scoped_lock callbackLock(request->mutex);
            request->queued = false;
            if (request->worker != worker)
                return;
        }
        worker->refresh();
    }, Qt::QueuedConnection);
}
}

struct MediaWorker::State {
    using MediaProperties = GlobalSystemMediaTransportControlsSessionMediaProperties;
    using PropertiesOperation = winrt::Windows::Foundation::IAsyncOperation<MediaProperties>;
    GlobalSystemMediaTransportControlsSessionManager manager{nullptr};
    GlobalSystemMediaTransportControlsSession watched{nullptr};
    GlobalSystemMediaTransportControlsSessionManager::CurrentSessionChanged_revoker currentChanged;
    GlobalSystemMediaTransportControlsSession::MediaPropertiesChanged_revoker mediaChanged;
    GlobalSystemMediaTransportControlsSession::PlaybackInfoChanged_revoker playbackChanged;
    GlobalSystemMediaTransportControlsSession::TimelinePropertiesChanged_revoker timelineChanged;
    std::shared_ptr<MediaRefreshRequest> refreshRequest = std::make_shared<MediaRefreshRequest>();
    QString selected;
    using Session = GlobalSystemMediaTransportControlsSession;
    QList<std::pair<QString, Session>> knownSessions;
    quint64 nextSessionId = 0;
    QHash<QString, QString> sourceNames;
    MediaArtwork artwork;
    Playback lastPlayback;
    QString restartedTrack;
    QElapsedTimer recentRestart;
    quint64 transportRevision = 0;
    PlayerTransport fallback;
    QElapsedTimer fallbackAge;
    MediaProperties properties{nullptr};
    PropertiesOperation propertiesOperation{nullptr};
    QElapsedTimer propertiesAge;
    quint64 propertiesRevision = 0;
    bool propertiesDirty = true;
    bool artworkDirty = false;
    bool apartment = false;
    bool managerListening = false;
    bool sessionListening = false;
    ~State()
    {
        resetManager();
        if (apartment)
            winrt::uninit_apartment();
    }

    bool watch(const GlobalSystemMediaTransportControlsSession &session)
    {
        if (watched == session)
            return false;
        mediaChanged.revoke();
        playbackChanged.revoke();
        timelineChanged.revoke();
        watched = session;
        fallback = {};
        fallbackAge.invalidate();
        cancelProperties();
        properties = nullptr;
        propertiesDirty = true;
        artworkDirty = false;
        sessionListening = false;
        if (watched) {
            const auto changed = [request = refreshRequest](const auto &, const auto &) {
                requestMediaRefresh(request);
            };
            try {
                mediaChanged = watched.MediaPropertiesChanged(winrt::auto_revoke,
                    [request = refreshRequest](const auto &, const auto &) {
                        requestMediaRefresh(request, true);
                    });
                playbackChanged = watched.PlaybackInfoChanged(winrt::auto_revoke, changed);
                timelineChanged = watched.TimelinePropertiesChanged(winrt::auto_revoke, changed);
                sessionListening = true;
            } catch (const winrt::hresult_error &) {
                // Some media providers do not allow event subscriptions.
            }
        }
        return true;
    }

    void resetManager()
    {
        watch(nullptr);
        currentChanged.revoke();
        knownSessions.clear();
        manager = nullptr;
        fallback = {};
        fallbackAge.invalidate();
        managerListening = false;
    }

    const PlayerTransport &playerControls(bool apple, bool refresh = false)
    {
        if (refresh || !fallbackAge.isValid() || fallbackAge.elapsed() >= 1250) {
            fallback = playerTransport(apple);
            fallbackAge.start();
        }
        return fallback;
    }

    void cancelProperties()
    {
        ++propertiesRevision;
        if (propertiesOperation) {
            try {
                propertiesOperation.Cancel();
            } catch (const winrt::hresult_error &) {
            }
            propertiesOperation = nullptr;
        }
    }

    void fetchProperties(MediaWorker *worker, bool metadataChanged)
    {
        if (metadataChanged) {
            propertiesDirty = true;
            artworkDirty = true;
        }
        if (propertiesOperation || (!propertiesDirty && propertiesAge.elapsed() < 1800))
            return;
        propertiesDirty = false;
        propertiesAge.start();
        const auto revision = ++propertiesRevision;
        const auto request = refreshRequest;
        propertiesOperation = watched.TryGetMediaPropertiesAsync();
        propertiesOperation.Completed([request, revision](const PropertiesOperation &operation,
                                                              auto status) {
            MediaProperties result{nullptr};
            try {
                if (status == winrt::Windows::Foundation::AsyncStatus::Completed)
                    result = operation.GetResults();
            } catch (const winrt::hresult_error &) {
            }
            const std::scoped_lock lock(request->mutex);
            if (auto *worker = request->worker) {
                QMetaObject::invokeMethod(worker, [worker, request, revision, result = std::move(result)] {
                    auto *state = worker->state.get();
                    if (!state || state->refreshRequest != request || state->propertiesRevision != revision)
                        return;
                    state->propertiesOperation = nullptr;
                    if (result) {
                        state->properties = result;
                        if (!state->propertiesDirty && std::exchange(state->artworkDirty, false))
                            state->artwork.requestRefresh();
                    }
                    worker->refresh();
                }, Qt::QueuedConnection);
            }
        });
        QTimer::singleShot(2000, worker, [worker, request, revision] {
            auto *state = worker->state.get();
            if (state && state->refreshRequest == request && state->propertiesRevision == revision
                && state->propertiesOperation) {
                state->cancelProperties();
            }
        });
    }

    QString sourceName(const QString &id)
    {
        if (const auto found = sourceNames.constFind(id); found != sourceNames.cend())
            return *found;

        QString name;
        try {
            using winrt::Windows::ApplicationModel::AppInfo;
            const auto app = AppInfo::GetFromAppUserModelId(winrt::hstring(id.toStdWString()));
            if (app)
                name = fromRuntime(app.DisplayInfo().DisplayName()).trimmed();
        } catch (const winrt::hresult_error &) {
            // Unpackaged players can publish identifiers without AppInfo.
        }
        if (name.isEmpty() && !id.isEmpty()) {
            QString base = QFileInfo(id.section(u'!', 0, 0)).fileName();
            if (base.endsWith(QStringLiteral(".exe"), Qt::CaseInsensitive))
                base.chop(4);
            const auto key = base.toLower();
            if (key == QStringLiteral("chrome") || key.startsWith(QStringLiteral("chrome.")))
                name = QStringLiteral("Google Chrome");
            else if (key == QStringLiteral("msedge") || key.startsWith(QStringLiteral("msedge.")))
                name = QStringLiteral("Microsoft Edge");
            else if (key == QStringLiteral("firefox") || key.startsWith(QStringLiteral("firefox.")))
                name = QStringLiteral("Mozilla Firefox");
            else if (key.startsWith(QStringLiteral("spotify")))
                name = QStringLiteral("Spotify");
            else if (key == QStringLiteral("vlc"))
                name = QStringLiteral("VLC");
            else
                name = base.section(u'_', 0, 0);
        }
        sourceNames.insert(id, name);
        return name;
    }

    bool connect()
    {
        if (!apartment) {
            winrt::init_apartment();
            apartment = true;
        }
        if (!manager) {
            manager = waitFor(GlobalSystemMediaTransportControlsSessionManager::RequestAsync());
            if (manager) {
                try {
                    currentChanged = manager.CurrentSessionChanged(winrt::auto_revoke,
                        [request = refreshRequest](const auto &, const auto &) {
                            requestMediaRefresh(request);
                        });
                    managerListening = true;
                } catch (const winrt::hresult_error &) {
                }
            }
        }
        return static_cast<bool>(manager);
    }

    QList<std::pair<QString, GlobalSystemMediaTransportControlsSession>> sessions()
    {
        QList<std::pair<QString, GlobalSystemMediaTransportControlsSession>> result;
        if (!connect())
            return result;
        for (auto const &session : manager.GetSessions()) {
            const auto source = fromRuntime(session.SourceAppUserModelId());
            const auto known = std::find_if(knownSessions.cbegin(), knownSessions.cend(),
                [&session](const auto &entry) { return entry.second == session; });
            const auto key = known == knownSessions.cend()
                ? source + u'|' + QString::number(++nextSessionId) : known->first;
            result.append({key, session});
        }
        knownSessions = result;
        return result;
    }

    std::pair<QString, GlobalSystemMediaTransportControlsSession> session()
    {
        if (!connect())
            return {{}, nullptr};
        const auto current = manager.GetCurrentSession();
        if (selected.isEmpty()) {
            if (current)
                return {fromRuntime(current.SourceAppUserModelId()), current};
        } else {
            const auto list = sessions();
            for (const auto &entry : list) {
                if (entry.first == selected)
                    return entry;
            }
            selected.clear();
            if (current)
                return {fromRuntime(current.SourceAppUserModelId()), current};
        }
        return {{}, nullptr};
    }

    static winrt::fire_and_forget readArtwork(
        std::shared_ptr<MediaRefreshRequest> request, quint64 requestId,
        GlobalSystemMediaTransportControlsSessionMediaProperties properties)
    {
        QByteArray artwork;
        try {
            const auto reference = properties.Thumbnail();
            if (reference) {
                const auto stream = co_await reference.OpenReadAsync();
                constexpr uint64_t sizeLimit = 3 * 1024 * 1024;
                const auto size = stream ? stream.Size() : 0;
                if (size > 0 && size <= sizeLimit) {
                    const winrt::Windows::Storage::Streams::DataReader reader(stream.GetInputStreamAt(0));
                    const auto count = co_await reader.LoadAsync(static_cast<uint32_t>(size));
                    if (count == size) {
                        artwork.resize(static_cast<qsizetype>(count));
                        auto *bytes = reinterpret_cast<uint8_t *>(artwork.data());
                        reader.ReadBytes(winrt::array_view<uint8_t>(bytes, bytes + count));
                    }
                }
            }
        } catch (const winrt::hresult_error &) {
            artwork.clear();
        }
        const std::scoped_lock lock(request->mutex);
        if (auto *worker = request->worker) {
            QMetaObject::invokeMethod(worker, [worker, requestId, artwork = std::move(artwork)]() mutable {
                worker->finishArtwork(requestId, std::move(artwork));
            }, Qt::QueuedConnection);
        }
    }
};

MediaWorker::MediaWorker() = default;
MediaWorker::~MediaWorker() { shutdown(); }

void MediaWorker::startWatching()
{
    if (watchTimer)
        return;
    if (!state)
        state = std::make_unique<State>();
    {
        const std::scoped_lock lock(state->refreshRequest->mutex);
        state->refreshRequest->worker = this;
    }
    watchTimer = new QTimer(this);
    watchTimer->setSingleShot(true);
    watchTimer->setTimerType(Qt::PreciseTimer);
    connect(watchTimer, &QTimer::timeout, this, &MediaWorker::refresh);
    refresh();
}

void MediaWorker::refresh()
{
    if (!state)
        state = std::make_unique<State>();
    bool metadataChanged;
    {
        const std::scoped_lock lock(state->refreshRequest->mutex);
        state->refreshRequest->worker = this;
        metadataChanged = std::exchange(state->refreshRequest->metadataChanged, false);
    }
    Playback playback;
    QStringList trackKey;
    QStringList albumKey;
    bool sessionChanged = false;
    bool ended = false;
    GlobalSystemMediaTransportControlsSessionMediaProperties properties{nullptr};
    try {
        const auto [identity, session] = state->session();
        sessionChanged = state->watch(session);
        if (session) {
            playback.identity = identity;
            playback.sourceId = fromRuntime(session.SourceAppUserModelId());
            playback.source = state->sourceName(playback.sourceId);
            // A slow title or artwork request must not hold up play/pause updates.
            state->fetchProperties(this, metadataChanged);
            properties = state->properties;
            if (properties) {
                playback.title = fromRuntime(properties.Title());
                playback.artist = fromRuntime(properties.Artist());
                playback.album = fromRuntime(properties.AlbumTitle());
                if (!playback.title.isEmpty()) {
                    const auto albumArtist = fromRuntime(properties.AlbumArtist());
                    trackKey = {identity, playback.title, playback.artist, playback.album, albumArtist,
                                QString::number(properties.TrackNumber())};
                    const auto coverArtist = albumArtist.isEmpty() ? playback.artist : albumArtist;
                    if (!playback.album.isEmpty() && !coverArtist.isEmpty())
                        albumKey = {playback.sourceId, playback.album, coverArtist};
                }
            }
            const auto info = session.GetPlaybackInfo();
            if (info) {
                using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
                const auto status = info.PlaybackStatus();
                playback.playing = status == Status::Playing;
                ended = status == Status::Stopped || status == Status::Closed;
                const auto controls = info.Controls();
                if (controls) {
                    playback.previous = controls.IsPreviousEnabled();
                    playback.toggle = controls.IsPlayPauseToggleEnabled()
                        || (playback.playing ? controls.IsPauseEnabled() : controls.IsPlayEnabled());
                    playback.next = controls.IsNextEnabled();
                    playback.seek = controls.IsPlaybackPositionEnabled();
                    playback.shuffle = controls.IsShuffleEnabled();
                    playback.repeat = controls.IsRepeatEnabled();
                }
                if (const auto shuffle = info.IsShuffleActive()) {
                    playback.shuffled = shuffle.Value();
                    playback.shuffleStateKnown = true;
                }
                if (const auto repeat = info.AutoRepeatMode())
                    playback.repeatMode = static_cast<int>(repeat.Value());
                if (const auto rate = info.PlaybackRate())
                    playback.rate = rate.Value();
            }
            const bool apple = isAppleMusic(playback.sourceId);
            const bool reportedPlaying = playback.playing;
            const auto &previousTrack = state->lastPlayback;
            const bool sameTrack = previousTrack.identity == identity && previousTrack.title == playback.title
                && previousTrack.artist == playback.artist && previousTrack.album == playback.album;
            const bool spotifyFallback = isSpotify(playback.sourceId)
                && (!playback.previous || !playback.next || !playback.seek);
            const auto *buttons = apple || spotifyFallback
                ? &state->playerControls(apple, !sameTrack) : nullptr;
            if (apple && !ended && buttons->playPause && IsWindowVisible(buttons->window) && !IsIconic(buttons->window)) {
                BOOL offscreen = TRUE;
                if (SUCCEEDED(buttons->playPause->get_CurrentIsOffscreen(&offscreen)) && !offscreen) {
                    if (const auto playing = applePlaybackState(controlText(buttons->playPause.get())))
                        playback.playing = *playing;
                }
            }
            const bool statusDisagrees = playback.playing != reportedPlaying;
            const auto timeline = session.GetTimelineProperties();
            playback.observedAt = QDateTime::currentMSecsSinceEpoch();
            if (timeline) {
                const auto start = timeline.StartTime();
                playback.duration = std::chrono::duration_cast<std::chrono::milliseconds>(timeline.EndTime() - start).count();
                playback.duration = qMax<qint64>(0, playback.duration);
                auto position = timelinePosition(timeline, playback.playing && !statusDisagrees, playback.rate);
                if (statusDisagrees && sameTrack && previousTrack.observedAt > 0) {
                    const auto elapsed = qMax<qint64>(0, playback.observedAt - previousTrack.observedAt);
                    position = previousTrack.position + (previousTrack.playing ? qRound64(elapsed * previousTrack.rate) : 0);
                }
                playback.position = qBound<qint64>(0, position, playback.duration);
            }
            if (buttons) {
                playback.previous |= bool(buttons->previous.element);
                playback.next |= bool(buttons->next.element);
                if (playback.duration > 0 && (!playback.seek || statusDisagrees)) {
                    if (const auto actual = buttons->progress.position(playback.duration)) {
                        playback.position = *actual;
                        playback.observedAt = QDateTime::currentMSecsSinceEpoch();
                    }
                    playback.seek |= bool(buttons->progress.range)
                        || (!apple && timeline && timeline.MaxSeekTime() > timeline.MinSeekTime());
                }
                if (apple) {
                    playback.toggle |= bool(buttons->playPause) && IsWindowVisible(buttons->window)
                        && !IsIconic(buttons->window);
                    playback.shuffle |= bool(buttons->shuffle.element);
                    playback.repeat |= bool(buttons->repeat.element);
                    if (buttons->shuffle.mode >= 0 && !playback.shuffleStateKnown) {
                        playback.shuffleStateKnown = true;
                        playback.shuffled = buttons->shuffle.mode == 1;
                    }
                    if (buttons->repeat.mode >= 0 && playback.repeatMode < 0)
                        playback.repeatMode = buttons->repeat.mode;
                }
            }
        }
    } catch (const winrt::hresult_error &) {
        state->resetManager();
        playback = {};
        trackKey.clear();
        albumKey.clear();
        properties = nullptr;
    }
    if (ended || (!playback.playing && playback.duration > 0 && playback.position >= playback.duration)) {
        trackKey.clear();
        albumKey.clear();
    }
    state->artwork.select(trackKey, albumKey, sessionChanged);
    playback.artwork = state->artwork.data();
    state->lastPlayback = playback;
    emit playbackChanged(playback);

    if (properties) {
        if (const auto requestId = state->artwork.begin()) {
            State::readArtwork(state->refreshRequest, *requestId, std::move(properties));
            QTimer::singleShot(2000, this, [this, request = state->refreshRequest, id = *requestId] {
                if (state && state->refreshRequest == request)
                    finishArtwork(id, {});
            });
        }
    }
    scheduleRefresh();
}

void MediaWorker::finishArtwork(quint64 requestId, QByteArray artwork)
{
    if (!state)
        return;
    {
        const std::scoped_lock lock(state->refreshRequest->mutex);
        if (state->refreshRequest->metadataChanged)
            artwork.clear();
    }
    if (state->artwork.complete(requestId, std::move(artwork))) {
        state->lastPlayback.artwork = state->artwork.data();
        emit playbackChanged(state->lastPlayback);
    }
    scheduleRefresh();
}

void MediaWorker::scheduleRefresh()
{
    if (!watchTimer)
        return;
    const bool eventBased = state->managerListening && (!state->watched || state->sessionListening);
    const auto &playback = state->lastPlayback;
    const int pollInterval = isAppleMusic(playback.sourceId) ? 150
        : !eventBased ? 400 : isSpotify(playback.sourceId) ? 650 : 1800;
    const int delay = state->artwork.nextReadIn(pollInterval);
    if (!watchTimer->isActive() || watchTimer->remainingTime() > delay)
        watchTimer->start(delay);
}

void MediaWorker::control(const QString &identity, MediaCommand command, qint64 position)
{
    bool seekAccepted = false;
    bool verifySeek = false;
    if (state) {
        const auto revision = ++state->transportRevision;
        try {
            const auto [current, session] = state->session();
            if (session && current == identity) {
                const auto source = fromRuntime(session.SourceAppUserModelId());
                const bool apple = isAppleMusic(source);
                const bool fallbackPlayer = apple || isSpotify(source);
                const auto dispatch = [](auto operation) {
                    try {
                        return waitFor(operation());
                    } catch (const winrt::hresult_error &) {
                        return false;
                    }
                };
                const auto skip = [&](bool forward) {
                    if (dispatch([&] { return forward ? session.TrySkipNextAsync() : session.TrySkipPreviousAsync(); }))
                        return true;
                    if (!fallbackPlayer)
                        return false;
                    const auto &transport = state->playerControls(apple, true);
                    return (forward ? transport.next : transport.previous).press();
                };
                const auto seek = [&](const GlobalSystemMediaTransportControlsSessionTimelineProperties &timeline, qint64 target) {
                    if (!timeline)
                        return false;
                    const auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
                        timeline.EndTime() - timeline.StartTime()).count();
                    if (duration <= 0)
                        return false;
                    const auto info = session.GetPlaybackInfo();
                    const auto controls = info ? info.Controls() : nullptr;
                    if (apple && state->playerControls(true, true).progress.seek(target, duration))
                        return true;
                    if (apple && (!controls || !controls.IsPlaybackPositionEnabled()))
                        return false;
                    if (dispatch([&] { return session.TryChangePlaybackPositionAsync(seekTicks(timeline, target)); }))
                        return true;
                    return !apple && fallbackPlayer && state->playerControls(false, true).progress.seek(target, duration);
                };
                if (command == MediaCommand::Previous) {
                    const auto &sample = state->lastPlayback;
                    const auto timeline = session.GetTimelineProperties();
                    const auto trackKey = identity + u'\n' + sample.title + u'\n' + sample.artist;
                    const bool canSeek = sample.identity == identity && sample.seek && timeline;
                    const bool justRestarted = state->restartedTrack == trackKey && state->recentRestart.isValid()
                        && state->recentRestart.elapsed() < 1200;
                    const auto elapsed = fallbackPlayer && sample.identity == identity ? sample.position
                        : timeline ? timelinePosition(timeline, sample.playing, sample.rate) : 0;
                    if (sample.previous && (justRestarted || elapsed < 5000 || !canSeek)) {
                        state->recentRestart.invalidate();
                        if (!skip(false) && !justRestarted && canSeek)
                            seek(timeline, 0);
                    } else if (canSeek && seek(timeline, 0)) {
                        state->restartedTrack = trackKey;
                        state->recentRestart.start();
                    } else if (sample.previous) {
                        skip(false);
                    }
                } else if (command == MediaCommand::Toggle) {
                    using Status = GlobalSystemMediaTransportControlsSessionPlaybackStatus;
                    const auto info = session.GetPlaybackInfo();
                    bool playing = info ? info.PlaybackStatus() == Status::Playing
                        : state->lastPlayback.identity == identity && state->lastPlayback.playing;
                    bool handled = false;
                    if (apple) {
                        const auto &transport = state->playerControls(true, true);
                        if (transport.playPause) {
                            if (const auto visibleState = applePlaybackState(controlText(transport.playPause.get()))) {
                                playing = *visibleState;
                                handled = TransportButton{transport.playPause}.press();
                            }
                        }
                    }
                    // Some sessions advertise toggle support but reject the toggle request.
                    if (!handled && !dispatch([&] { return playing ? session.TryPauseAsync() : session.TryPlayAsync(); }))
                        dispatch([&] { return session.TryTogglePlayPauseAsync(); });
                } else if (command == MediaCommand::Next) {
                    state->recentRestart.invalidate();
                    skip(true);
                } else if (command == MediaCommand::Seek) {
                    state->recentRestart.invalidate();
                    const auto timeline = session.GetTimelineProperties();
                    seekAccepted = seek(timeline, position);
                    if (seekAccepted && fallbackPlayer && timeline) {
                        verifySeek = true;
                        const auto track = state->lastPlayback;
                        const auto target = (seekTicks(timeline, position) - timeline.StartTime().count()) / 10000;
                        const auto completed = std::make_shared<bool>(false);
                        const auto confirm = [this, revision, track, position, target, apple, completed](bool retry) {
                            if (*completed || !state || state->transportRevision != revision)
                                return;
                            const auto &sample = state->lastPlayback;
                            if (sample.identity != track.identity || sample.title != track.title
                                || sample.artist != track.artist || sample.album != track.album || sample.duration <= 0)
                                return;
                            if (qAbs(sample.position - target) <= (retry ? 1000 : 1500)) {
                                *completed = true;
                                emit seekFinished(track.identity, position, true);
                                return;
                            }
                            if (retry && state->playerControls(apple, true).progress.seek(target, sample.duration))
                                return;
                            if (!retry) {
                                *completed = true;
                                emit seekFinished(track.identity, position, false);
                            }
                        };
                        QTimer::singleShot(420, this, [this, confirm] { refresh(); confirm(true); });
                        QTimer::singleShot(1100, this, [this, confirm] { refresh(); confirm(false); });
                    }
                } else if (command == MediaCommand::Shuffle) {
                    const auto info = session.GetPlaybackInfo();
                    const auto currentShuffle = info.IsShuffleActive();
                    const auto controls = info.Controls();
                    const bool handled = controls && controls.IsShuffleEnabled()
                        && waitFor(session.TryChangeShuffleActiveAsync(!(currentShuffle && currentShuffle.Value())));
                    if (!handled && apple)
                        state->playerControls(true, true).shuffle.press();
                } else if (command == MediaCommand::Repeat) {
                    using Repeat = winrt::Windows::Media::MediaPlaybackAutoRepeatMode;
                    const auto info = session.GetPlaybackInfo();
                    const auto currentRepeat = info.AutoRepeatMode();
                    const auto mode = currentRepeat ? currentRepeat.Value() : Repeat::None;
                    const auto next = mode == Repeat::None ? Repeat::List
                                    : mode == Repeat::List ? Repeat::Track : Repeat::None;
                    const auto controls = info.Controls();
                    const bool handled = controls && controls.IsRepeatEnabled()
                        && waitFor(session.TryChangeAutoRepeatModeAsync(next));
                    if (!handled && apple)
                        state->playerControls(true, true).repeat.press();
                }
            }
        } catch (const winrt::hresult_error &) {
            state->resetManager();
        }
    }
    if (command == MediaCommand::Seek && !verifySeek)
        emit seekFinished(identity, position, seekAccepted);
    refresh();
    if (watchTimer && (command == MediaCommand::Toggle || command == MediaCommand::Previous ||
        command == MediaCommand::Next || command == MediaCommand::Seek)
        && watchTimer->remainingTime() > 90)
        watchTimer->start(90);
}

void MediaWorker::requestSources()
{
    if (!state)
        state = std::make_unique<State>();
    QVector<MediaSource> list;
    list.append({{}, QStringLiteral("Follow active player"), state->selected.isEmpty()});
    try {
        for (const auto &[key, session] : state->sessions()) {
            const auto app = state->sourceName(fromRuntime(session.SourceAppUserModelId()));
            list.append({key, app.isEmpty() ? QStringLiteral("Windows media") : app, state->selected == key});
        }
    } catch (const winrt::hresult_error &) {
        state->resetManager();
    }
    emit sourcesChanged(list);
}

void MediaWorker::selectSource(const QString &id)
{
    if (!state)
        state = std::make_unique<State>();
    state->selected = id;
    refresh();
}

void MediaWorker::shutdown()
{
    if (watchTimer)
        watchTimer->stop();
    if (state) {
        const std::scoped_lock lock(state->refreshRequest->mutex);
        state->refreshRequest->worker = nullptr;
    }
    state.reset();
}

quintptr watchUsbDevices(quintptr window)
{
    DEV_BROADCAST_DEVICEINTERFACE_W filter{};
    filter.dbcc_size = sizeof(filter);
    filter.dbcc_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
    filter.dbcc_classguid = GUID_DEVINTERFACE_USB_DEVICE;
    return reinterpret_cast<quintptr>(
        RegisterDeviceNotificationW(reinterpret_cast<HWND>(window), &filter, DEVICE_NOTIFY_WINDOW_HANDLE));
}

void unwatchUsbDevices(quintptr subscription)
{
    if (subscription)
        UnregisterDeviceNotification(reinterpret_cast<HDEVNOTIFY>(subscription));
}

UsbDeviceChange usbDeviceChange(quintptr reason, qintptr details)
{
    if (!details || (reason != DBT_DEVICEARRIVAL && reason != DBT_DEVICEREMOVECOMPLETE))
        return {};
    const auto *header = reinterpret_cast<const DEV_BROADCAST_HDR *>(details);
    constexpr auto nameOffset = offsetof(DEV_BROADCAST_DEVICEINTERFACE_W, dbcc_name);
    if (header->dbch_devicetype != DBT_DEVTYP_DEVICEINTERFACE || header->dbch_size < nameOffset + sizeof(wchar_t))
        return {};
    const auto *device = reinterpret_cast<const DEV_BROADCAST_DEVICEINTERFACE_W *>(details);
    if (device->dbcc_classguid != GUID_DEVINTERFACE_USB_DEVICE)
        return {};
    const auto *name = device->dbcc_name;
    const auto length = (header->dbch_size - nameOffset) / sizeof(wchar_t);
    if (length > 4096)
        return {};
    const auto *end = std::find(name, name + length, L'\0');
    if (end == name || end == name + length)
        return {};
    return {QString::fromWCharArray(name, end - name), reason == DBT_DEVICEARRIVAL};
}

namespace {
UsbIcon usbIconFromName(const QString &name)
{
    const auto label = name.toCaseFolded();
    if (label.contains(QStringLiteral("headset")) || label.contains(QStringLiteral("headphon")) ||
        label.contains(QStringLiteral("earbuds")))
        return UsbIcon::Headphones;
    if (label.contains(QStringLiteral("keyboard")))
        return UsbIcon::Keyboard;
    if (label.contains(QStringLiteral("mouse")) || label.contains(QStringLiteral("trackball")))
        return UsbIcon::Mouse;
    return UsbIcon::Generic;
}
}

UsbDevice describeUsbDevice(const QString &path)
{
    const auto interfaceId = path.toCaseFolded();
    UsbDevice device{interfaceId, {}, UsbIcon::Generic, interfaceId};
    const auto nativePath = path.toStdWString();
    const auto readString = [](auto readProperty) {
        wchar_t buffer[512]{};
        ULONG bytes = sizeof(buffer);
        DEVPROPTYPE type{};
        if (readProperty(&type, reinterpret_cast<PBYTE>(buffer), &bytes) != CR_SUCCESS ||
            type != DEVPROP_TYPE_STRING || bytes < sizeof(wchar_t) || bytes > sizeof(buffer))
            return QString{};
        const auto length = bytes / sizeof(wchar_t);
        const auto end = std::find(buffer, buffer + length, L'\0');
        return QString::fromWCharArray(buffer, end - buffer).simplified();
    };
    const auto interfaceProperty = [&](const DEVPROPKEY &key) {
        return readString([&](auto *type, auto *data, auto *bytes) {
            return CM_Get_Device_Interface_PropertyW(nativePath.c_str(), &key, type, data, bytes, 0);
        });
    };
    const auto instanceId = interfaceProperty(DEVPKEY_Device_InstanceId);
    if (!instanceId.isEmpty())
        device.id = instanceId.toCaseFolded();
    auto id = instanceId.toStdWString();
    DEVINST node{};
    if (id.empty() || CM_Locate_DevNodeW(&node, id.data(), CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS) {
        device.name = interfaceProperty(DEVPKEY_NAME);
        device.icon = usbIconFromName(device.name);
        return device;
    }

    const auto property = [&](DEVINST item, const DEVPROPKEY &key) {
        return readString([&](auto *type, auto *data, auto *bytes) {
            return CM_Get_DevNode_PropertyW(item, &key, type, data, bytes, 0);
        });
    };
    for (const auto *key : {&DEVPKEY_Device_FriendlyName, &DEVPKEY_Device_BusReportedDeviceDesc, &DEVPKEY_NAME}) {
        device.name = property(node, *key);
        if (!device.name.isEmpty())
            break;
    }
    device.icon = usbIconFromName(device.name);
    if (device.icon != UsbIcon::Generic ||
        property(node, DEVPKEY_Device_Service).startsWith(QStringLiteral("usbhub"), Qt::CaseInsensitive))
        return device;

    // USB composite devices expose the functional setup classes on their child nodes.
    bool mouse = false;
    bool keyboard = false;
    QVector<DEVINST> nodes{node};
    for (qsizetype index = 0; index < nodes.size(); ++index) {
        const auto item = nodes[index];
        const auto kind = property(item, DEVPKEY_Device_Class).toCaseFolded();
        const auto inferred = usbIconFromName(property(item, DEVPKEY_NAME));
        if (inferred == UsbIcon::Headphones ||
            (kind == QStringLiteral("media") &&
             property(item, DEVPKEY_Device_Service).startsWith(QStringLiteral("usbaudio"), Qt::CaseInsensitive))) {
            device.icon = UsbIcon::Headphones;
            return device;
        }
        mouse |= kind == QStringLiteral("mouse") || inferred == UsbIcon::Mouse;
        keyboard |= kind == QStringLiteral("keyboard") || inferred == UsbIcon::Keyboard;
        DEVINST child{};
        if (nodes.size() < 64 && CM_Get_Child(&child, item, 0) == CR_SUCCESS) {
            do {
                nodes.append(child);
            } while (nodes.size() < 64 && CM_Get_Sibling(&child, child, 0) == CR_SUCCESS);
        }
    }
    device.icon = mouse ? UsbIcon::Mouse : keyboard ? UsbIcon::Keyboard : UsbIcon::Generic;
    return device;
}

QVector<UsbDevice> presentUsbDevices()
{
    GUID interfaceClass = GUID_DEVINTERFACE_USB_DEVICE;
    for (int attempt = 0; attempt < 3; ++attempt) {
        ULONG size = 0;
        constexpr auto flags = CM_GET_DEVICE_INTERFACE_LIST_PRESENT;
        if (CM_Get_Device_Interface_List_SizeW(&size, &interfaceClass, nullptr, flags) != CR_SUCCESS ||
            size < 2 || size > 256 * 1024)
            return {};
        std::vector<wchar_t> paths(size);
        const auto result = CM_Get_Device_Interface_ListW(&interfaceClass, nullptr, paths.data(), size, flags);
        if (result == CR_BUFFER_SMALL)
            continue;
        if (result != CR_SUCCESS)
            return {};
        QVector<UsbDevice> devices;
        for (auto *path = paths.data(); *path; path += std::wcslen(path) + 1) {
            auto device = describeUsbDevice(QString::fromWCharArray(path));
            if (!device.id.isEmpty())
                devices.append(std::move(device));
        }
        return devices;
    }
    return {};
}

bool windowsAnimationsEnabled()
{
    BOOL enabled = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &enabled, 0);
    return enabled;
}

void openAppleMusic()
{
    ShellExecuteW(nullptr, L"open", L"shell:AppsFolder\\AppleInc.AppleMusicWin_nzyj5cx40ttqa!App",
                  nullptr, nullptr, SW_SHOWNORMAL);
}

void setWindowAlwaysOnTop(quintptr handle, bool enabled)
{
    SetWindowPos(reinterpret_cast<HWND>(handle), enabled ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
}

bool foregroundFullscreenOnPrimary()
{
    const auto window = GetForegroundWindow();
    if (!window || window == GetShellWindow() || !IsWindowVisible(window) || IsIconic(window))
        return false;
    DWORD process = 0;
    GetWindowThreadProcessId(window, &process);
    if (process == GetCurrentProcessId())
        return false;
    const auto style = GetWindowLongPtrW(window, GWL_STYLE);
    if ((style & WS_MAXIMIZE) && (style & WS_CAPTION) == WS_CAPTION)
        return false;
    MONITORINFO monitor{};
    monitor.cbSize = sizeof(monitor);
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONULL), &monitor) ||
        !(monitor.dwFlags & MONITORINFOF_PRIMARY))
        return false;
    RECT bounds{};
    if (FAILED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds))) &&
        !GetWindowRect(window, &bounds))
        return false;
    const auto &screen = monitor.rcMonitor;
    return bounds.left <= screen.left + 2 && bounds.top <= screen.top + 2 &&
        bounds.right >= screen.right - 2 && bounds.bottom >= screen.bottom - 2;
}

bool setPillCaptureExcluded(quintptr handle, bool exclude)
{
    return SetWindowDisplayAffinity(reinterpret_cast<HWND>(handle), exclude ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

using namespace winrt::Windows::Devices::Radios;

namespace {
bool audioProcessMatches(DWORD pid, const QString &sourceId)
{
    if (!pid)
        return false;
    const winrt::handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process)
        return false;
    wchar_t appId[APPLICATION_USER_MODEL_ID_MAX_LENGTH]{};
    UINT32 appIdSize = static_cast<UINT32>(std::size(appId));
    if (GetApplicationUserModelId(process.get(), &appIdSize, appId) == ERROR_SUCCESS
        && QString::fromWCharArray(appId).compare(sourceId, Qt::CaseInsensitive) == 0)
        return true;
    auto sourceName = sourceId;
    if (const auto marker = sourceId.indexOf(u'!'); marker >= 0) {
        const auto family = sourceId.first(marker);
        wchar_t processFamily[PACKAGE_FAMILY_NAME_MAX_LENGTH]{};
        UINT32 familySize = static_cast<UINT32>(std::size(processFamily));
        if (GetPackageFamilyName(process.get(), &familySize, processFamily) == ERROR_SUCCESS
            && family.compare(QString::fromWCharArray(processFamily), Qt::CaseInsensitive) == 0)
            return true;
        sourceName = family.section(u'_', 0, 0);
    }

    wchar_t filename[MAX_PATH]{};
    DWORD filenameSize = static_cast<DWORD>(std::size(filename));
    if (!QueryFullProcessImageNameW(process.get(), 0, filename, &filenameSize))
        return false;
    const auto executable = QFileInfo(QString::fromWCharArray(filename, filenameSize)).completeBaseName().toLower();
    const auto source = QFileInfo(sourceName).fileName().toLower();
    if (executable.size() < 3)
        return false;
    return source == executable || source == executable + QStringLiteral(".exe")
        || source.startsWith(executable + u'.') || source.contains(u'.' + executable + u'.')
        || source.endsWith(u'.' + executable) || source.endsWith(u'.' + executable + QStringLiteral("win"));
}
}

namespace {
// Audio Policy exposes this COM interface on Windows desktop. Keep the Sound Settings fallback.
struct __declspec(uuid("f8679f50-850a-41cf-9c72-430f290290c8")) AudioPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(LPCWSTR, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(LPCWSTR, INT, void **) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(LPCWSTR, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(LPCWSTR, INT, void *, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(LPCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(LPCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(LPCWSTR, void *) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(LPCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(LPCWSTR, const PROPERTYKEY &, PROPVARIANT *) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(LPCWSTR, ERole) = 0;
};

QString deviceId(IMMDevice *device)
{
    LPWSTR raw = nullptr;
    if (!device || FAILED(device->GetId(&raw)))
        return {};
    const auto id = QString::fromWCharArray(raw);
    CoTaskMemFree(raw);
    return id;
}

QString deviceName(IPropertyStore *properties)
{
    PROPVARIANT value{};
    QString name;
    if (properties && SUCCEEDED(properties->GetValue(PKEY_Device_FriendlyName, &value)) && value.vt == VT_LPWSTR)
        name = QString::fromWCharArray(value.pwszVal);
    PropVariantClear(&value);
    return name;
}

bool isHeadphones(IPropertyStore *properties, const QString &name)
{
    constexpr PROPERTYKEY formFactor{{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
    PROPVARIANT value{};
    const bool headphones = properties
        && SUCCEEDED(properties->GetValue(formFactor, &value)) && value.vt == VT_UI4
        && (value.ulVal == Headphones || value.ulVal == Headset);
    PropVariantClear(&value);
    return headphones || name.contains(QStringLiteral("headphone"), Qt::CaseInsensitive)
        || name.contains(QStringLiteral("headset"), Qt::CaseInsensitive);
}
}

struct SystemWorker::State {
    bool apartment = false;
    winrt::com_ptr<IMMDeviceEnumerator> audio;
    SystemStatus status;
    QString meterSource;
    std::vector<winrt::com_ptr<IAudioMeterInformation>> meters;
    QElapsedTimer meterDiscovery;

    State()
    {
        apartment = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
        if (apartment)
            CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                             __uuidof(IMMDeviceEnumerator), audio.put_void());
    }

    ~State()
    {
        meters.clear();
        audio = nullptr;
        if (apartment)
            CoUninitialize();
    }

    winrt::com_ptr<IMMDevice> defaultDevice(EDataFlow flow) const
    {
        winrt::com_ptr<IMMDevice> device;
        if (audio)
            audio->GetDefaultAudioEndpoint(flow, eMultimedia, device.put());
        return device;
    }

    static winrt::com_ptr<IAudioEndpointVolume> volumeFor(IMMDevice *device)
    {
        winrt::com_ptr<IAudioEndpointVolume> volume;
        if (device)
            device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, volume.put_void());
        return volume;
    }

    winrt::com_ptr<IAudioEndpointVolume> endpoint() const
    {
        return volumeFor(defaultDevice(eRender).get());
    }

    QVector<AudioEndpoint> devices(EDataFlow flow, QStringList *headphones = nullptr) const
    {
        QVector<AudioEndpoint> result;
        winrt::com_ptr<IMMDeviceCollection> devices;
        UINT count = 0;
        if (!audio || FAILED(audio->EnumAudioEndpoints(flow, DEVICE_STATE_ACTIVE, devices.put()))
            || FAILED(devices->GetCount(&count)))
            return result;
        const auto current = deviceId(defaultDevice(flow).get());
        for (UINT index = 0; index < count; ++index) {
            winrt::com_ptr<IMMDevice> device;
            if (FAILED(devices->Item(index, device.put())))
                continue;
            const auto id = deviceId(device.get());
            if (id.isEmpty())
                continue;
            winrt::com_ptr<IPropertyStore> properties;
            device->OpenPropertyStore(STGM_READ, properties.put());
            const auto name = deviceName(properties.get());
            if (headphones && isHeadphones(properties.get(), name))
                headphones->append(id);
            const auto fallback = flow == eCapture ? QStringLiteral("Microphone") : QStringLiteral("Audio output");
            result.append({id, name.isEmpty() ? fallback : name, id == current});
        }
        return result;
    }

    bool selectEndpoint(EDataFlow flow, const QString &id) const
    {
        const auto available = devices(flow);
        if (std::none_of(available.cbegin(), available.cend(), [&](const auto &device) { return device.id == id; }))
            return false;
        constexpr CLSID policyClient{0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}};
        winrt::com_ptr<AudioPolicyConfig> policy;
        if (FAILED(CoCreateInstance(policyClient, nullptr, CLSCTX_INPROC_SERVER,
                                   __uuidof(AudioPolicyConfig), policy.put_void())))
            return false;
        const auto endpoint = id.toStdWString();
        if (FAILED(policy->SetDefaultEndpoint(endpoint.c_str(), eMultimedia)))
            return false;
        policy->SetDefaultEndpoint(endpoint.c_str(), eConsole);
        return true;
    }

    void refreshMicrophone()
    {
        status.microphoneMuted = -1;
        if (const auto endpoint = volumeFor(defaultDevice(eCapture).get())) {
            BOOL muted = FALSE;
            if (SUCCEEDED(endpoint->GetMute(&muted)))
                status.microphoneMuted = muted ? 1 : 0;
        }
    }

    void discoverMeters()
    {
        meters.clear();
        meterDiscovery.start();
        winrt::com_ptr<IMMDeviceCollection> outputs;
        UINT count = 0;
        if (!audio || FAILED(audio->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, outputs.put()))
            || FAILED(outputs->GetCount(&count)))
            return;
        for (UINT output = 0; output < count; ++output) {
            winrt::com_ptr<IMMDevice> device;
            winrt::com_ptr<IAudioSessionManager2> manager;
            winrt::com_ptr<IAudioSessionEnumerator> sessions;
            int size = 0;
            if (FAILED(outputs->Item(output, device.put()))
                || FAILED(device->Activate(__uuidof(IAudioSessionManager2), CLSCTX_INPROC_SERVER, nullptr, manager.put_void()))
                || FAILED(manager->GetSessionEnumerator(sessions.put())) || FAILED(sessions->GetCount(&size)))
                continue;
            for (int index = 0; index < size; ++index) {
                winrt::com_ptr<IAudioSessionControl> session;
                if (FAILED(sessions->GetSession(index, session.put())))
                    continue;
                const auto process = session.try_as<IAudioSessionControl2>();
                DWORD pid = 0;
                if (process && SUCCEEDED(process->GetProcessId(&pid)) && audioProcessMatches(pid, meterSource)) {
                    if (auto meter = session.try_as<IAudioMeterInformation>())
                        meters.push_back(std::move(meter));
                }
            }
        }
    }

    float peak()
    {
        if (!meterDiscovery.isValid() || meterDiscovery.elapsed() >= (meters.empty() ? 900 : 3500))
            discoverMeters();
        float peak = 0;
        for (const auto &meter : meters) {
            float sample = 0;
            if (SUCCEEDED(meter->GetPeakValue(&sample)))
                peak = qMax(peak, sample);
        }
        return qBound(0.0f, peak, 1.0f);
    }

    void refreshRadios()
    {
        status.wifi = status.bluetooth = -1;
        status.wifiName.clear();
        status.bluetoothConnected = false;
        try {
            const auto radios = waitFor(Radio::GetRadiosAsync());
            if (radios) {
                for (const auto &radio : radios) {
                    const int on = radio.State() == RadioState::On ? 1 : 0;
                    if (radio.Kind() == RadioKind::WiFi)
                        status.wifi = qMax(status.wifi, on);
                    if (radio.Kind() == RadioKind::Bluetooth)
                        status.bluetooth = qMax(status.bluetooth, on);
                }
            }
            using namespace winrt::Windows::Networking::Connectivity;
            for (const auto &profile : NetworkInformation::GetConnectionProfiles()) {
                if (profile.IsWlanConnectionProfile() &&
                    profile.GetNetworkConnectivityLevel() != NetworkConnectivityLevel::None) {
                    status.wifi = 1;
                    status.wifiName = fromRuntime(profile.ProfileName());
                    break;
                }
            }
            if (status.bluetooth == 1) {
                using namespace winrt::Windows::Devices::Bluetooth;
                using winrt::Windows::Devices::Enumeration::DeviceInformation;
                const auto connected = BluetoothConnectionStatus::Connected;
                const auto classic = waitFor(DeviceInformation::FindAllAsync(
                    BluetoothDevice::GetDeviceSelectorFromConnectionStatus(connected)));
                if (classic && classic.Size()) {
                    status.bluetoothConnected = true;
                } else {
                    const auto lowEnergy = waitFor(DeviceInformation::FindAllAsync(
                        BluetoothLEDevice::GetDeviceSelectorFromConnectionStatus(connected)));
                    status.bluetoothConnected = lowEnergy && lowEnergy.Size() > 0;
                }
            }
        } catch (const winrt::hresult_error &) {
            // Windows may limit network profile or Bluetooth visibility.
        }
    }
};

SystemWorker::SystemWorker() = default;
SystemWorker::~SystemWorker() = default;

SystemWorker::State &SystemWorker::ensureState()
{
    if (!state)
        state = std::make_unique<State>();
    return *state;
}

void SystemWorker::refresh(bool includeRadios)
{
    auto &backend = ensureState();
    backend.status.volume = -1;
    backend.status.muted = false;
    const auto device = backend.defaultDevice(eRender);
    const auto id = deviceId(device.get());
    if (backend.status.outputId != id) {
        backend.status.outputId = id;
        winrt::com_ptr<IPropertyStore> properties;
        if (device)
            device->OpenPropertyStore(STGM_READ, properties.put());
        backend.status.outputName = deviceName(properties.get());
    }
    if (const auto volume = State::volumeFor(device.get())) {
        float scalar = 0;
        BOOL muted = FALSE;
        if (SUCCEEDED(volume->GetMasterVolumeLevelScalar(&scalar)))
            backend.status.volume = qBound(0, qRound(scalar * 100), 100);
        if (SUCCEEDED(volume->GetMute(&muted)))
            backend.status.muted = muted;
    }
    SYSTEM_POWER_STATUS power{};
    backend.status.battery = {};
    if (GetSystemPowerStatus(&power) && power.BatteryLifePercent <= 100 && power.BatteryFlag != 128) {
        backend.status.battery.percent = power.BatteryLifePercent;
        backend.status.battery.source = power.ACLineStatus == 1 ? PowerSource::AC
            : power.ACLineStatus == 0 ? PowerSource::Battery : PowerSource::Unknown;
        backend.status.battery.charging = power.ACLineStatus == 1 && power.BatteryFlag != 255 && (power.BatteryFlag & 8);
    }
    if (includeRadios)
        backend.refreshRadios();
    emit statusChanged(backend.status);
}

void SystemWorker::refreshAlerts()
{
    auto &backend = ensureState();
    backend.status.headphones.clear();
    backend.devices(eRender, &backend.status.headphones);
    backend.refreshMicrophone();
    refresh(false);
    emit alertsChanged(backend.status);
}

void SystemWorker::requestAudioOutputs()
{
    emit audioOutputsChanged(ensureState().devices(eRender));
}

void SystemWorker::selectAudioOutput(const QString &id)
{
    if (!ensureState().selectEndpoint(eRender, id)) {
        emit audioOutputFailed();
        return;
    }
    refresh(false);
}

void SystemWorker::requestAudioInputs()
{
    emit audioInputsChanged(ensureState().devices(eCapture));
}

void SystemWorker::selectAudioInput(const QString &id)
{
    auto &backend = ensureState();
    if (!backend.selectEndpoint(eCapture, id))
        emit microphoneChangeFailed();
    backend.refreshMicrophone();
    refresh(false);
}

void SystemWorker::toggleMicrophoneMute()
{
    auto &backend = ensureState();
    const auto microphone = State::volumeFor(backend.defaultDevice(eCapture).get());
    BOOL muted = FALSE;
    if (!microphone || FAILED(microphone->GetMute(&muted)) || FAILED(microphone->SetMute(!muted, nullptr)))
        emit microphoneChangeFailed();
    refreshAlerts();
}

void SystemWorker::setVolume(int percent)
{
    if (const auto endpoint = ensureState().endpoint()) {
        endpoint->SetMasterVolumeLevelScalar(qBound(0, percent, 100) / 100.0f, nullptr);
        BOOL muted = FALSE;
        if (percent > 0 && SUCCEEDED(endpoint->GetMute(&muted)) && muted)
            endpoint->SetMute(FALSE, nullptr);
    }
    refresh(false);
    emit volumeApplied(percent);
}

void SystemWorker::toggleMute()
{
    if (const auto endpoint = ensureState().endpoint()) {
        BOOL muted = FALSE;
        if (SUCCEEDED(endpoint->GetMute(&muted)))
            endpoint->SetMute(!muted, nullptr);
    }
    refresh(false);
}

void SystemWorker::toggleRadio(RadioControl control)
{
    ensureState();
    bool changed = false;
    try {
        const auto radios = waitFor(Radio::GetRadiosAsync());
        const auto kind = control == RadioControl::Wifi ? RadioKind::WiFi : RadioKind::Bluetooth;
        if (radios) {
            for (const auto &radio : radios) {
                if (radio.Kind() != kind || radio.State() == RadioState::Disabled)
                    continue;
                const auto next = radio.State() == RadioState::On ? RadioState::Off : RadioState::On;
                changed = waitFor(radio.SetStateAsync(next)) == RadioAccessStatus::Allowed;
                break;
            }
        }
    } catch (const winrt::hresult_error &) {
    }
    if (!changed)
        emit radioSettingsNeeded(control);
    refresh(true);
}

void SystemWorker::shutdown()
{
    if (meterTimer)
        meterTimer->stop();
    state.reset();
}

void SystemWorker::watchAudioPeak(const QString &sourceId)
{
    if (sourceId.isEmpty()) {
        if (meterTimer)
            meterTimer->stop();
        if (state) {
            state->meterSource.clear();
            state->meters.clear();
            state->meterDiscovery.invalidate();
        }
        return;
    }
    auto &backend = ensureState();
    if (backend.meterSource == sourceId && meterTimer && meterTimer->isActive())
        return;
    backend.meterSource = sourceId;
    backend.meterDiscovery.invalidate();
    if (!meterTimer) {
        meterTimer = new QTimer(this);
        meterTimer->setInterval(50);
        connect(meterTimer, &QTimer::timeout, this, [this] {
            if (state)
                emit audioPeak(state->peak());
        });
    }
    meterTimer->start();
}

void SystemWorker::releaseIdleControls()
{
    if (!meterTimer || !meterTimer->isActive())
        state.reset();
}

void requestRadioToggle(SystemWorker *worker, RadioControl control)
{
    const QPointer<SystemWorker> target(worker);
    try {
        const auto operation = Radio::RequestAccessAsync();
        operation.Completed([target, control](const auto &result, auto status) {
            bool allowed = false;
            try {
                allowed = status == winrt::Windows::Foundation::AsyncStatus::Completed
                       && result.GetResults() == RadioAccessStatus::Allowed;
            } catch (const winrt::hresult_error &) {
            }
            if (auto *app = QCoreApplication::instance()) {
                QMetaObject::invokeMethod(app, [target, control, allowed] {
                    if (!target)
                        return;
                    if (allowed)
                        QMetaObject::invokeMethod(target.data(), [target, control] { target->toggleRadio(control); });
                    else
                        emit target->radioSettingsNeeded(control);
                }, Qt::QueuedConnection);
            }
        });
    } catch (const winrt::hresult_error &) {
        emit worker->radioSettingsNeeded(control);
    }
}
