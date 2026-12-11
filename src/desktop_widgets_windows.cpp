#include "desktop_widgets.h"

#include <QActionGroup>
#include <QApplication>
#include <QContextMenuEvent>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QMetaObject>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QScreen>
#include <QSettings>
#include <QThreadPool>
#include <QTimer>
#include <QUrl>
#include <QtMath>
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <mutex>
#include <optional>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>

#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <dxgi1_4.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <wbemidl.h>
#include <oleauto.h>
#include <evntrace.h>
#include <evntcons.h>

namespace {
struct PrimaryGpuInfo {
    QString name;
    quint64 dedicatedVramBytes = 0;
    LUID luid{};
    bool hasLuid = false;
};

PrimaryGpuInfo detectPrimaryGpu()
{
    PrimaryGpuInfo info;
    using CreateFactoryFn = HRESULT(WINAPI *)(REFIID, void **);
    static HMODULE dxgi = LoadLibraryExW(L"dxgi.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!dxgi)
        return info;
    const auto createFactory = reinterpret_cast<CreateFactoryFn>(GetProcAddress(dxgi, "CreateDXGIFactory1"));
    if (!createFactory)
        return info;
    IDXGIFactory1 *factory = nullptr;
    if (FAILED(createFactory(__uuidof(IDXGIFactory1), reinterpret_cast<void **>(&factory))) || !factory)
        return info;
    for (UINT index = 0;; ++index) {
        IDXGIAdapter1 *adapter = nullptr;
        if (factory->EnumAdapters1(index, &adapter) == DXGI_ERROR_NOT_FOUND)
            break;
        if (!adapter)
            continue;
        DXGI_ADAPTER_DESC1 desc{};
        if (SUCCEEDED(adapter->GetDesc1(&desc)) && !(desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) {
            if (info.name.isEmpty() || desc.DedicatedVideoMemory > info.dedicatedVramBytes) {
                info.dedicatedVramBytes = quint64(desc.DedicatedVideoMemory);
                info.name = QString::fromWCharArray(desc.Description).simplified();
                info.luid = desc.AdapterLuid;
                info.hasLuid = true;
            }
        }
        adapter->Release();
    }
    factory->Release();
    return info;
}

// ---------- AMD ADL2 GPU temperature reader (atiadlxx.dll) ----------
class AmdAdlTemperatureReader {
public:
    using AdlContext = void *;
    using AdlMallocCb = void *(__stdcall *)(int);

    static constexpr int adlOk = 0;
    static constexpr int adlPmLogMaxSensors = 256;
    static constexpr int adlPmLogTempEdge = 8;
    static constexpr int adlPmLogTempMem = 9;
    static constexpr int adlPmLogTempHotspot = 28;
    static constexpr int adlPmLogTempSoc = 29;

    struct SingleSensor {
        int supported;
        int value;
    };

    struct PmLogOutput {
        int size;
        SingleSensor sensors[adlPmLogMaxSensors];
    };

    struct Od5Temperature {
        int size;
        int temperature;
    };

    struct AdapterInfo {
        int size;
        int adapterIndex;
        char udid[256];
        int busNumber;
        int deviceNumber;
        int functionNumber;
        int vendorId;
        char adapterName[256];
        char displayName[256];
        int present;
        int exist;
        char driverPath[256];
        char driverPathExt[256];
        char pnpString[256];
        int osDisplayIndex;
    };

    AmdAdlTemperatureReader() = default;
    ~AmdAdlTemperatureReader() { shutdown(); }

    int readTemperatureC(const QString &preferredGpuName)
    {
        if (!initialized)
            init(preferredGpuName);
        if (!context || adapterIndices.empty())
            return -1;
        for (const int idx : adapterIndices) {
            if (queryPmLog) {
                PmLogOutput out{};
                out.size = int(sizeof(out));
                if (queryPmLog(context, idx, &out) == adlOk) {
                    for (const int sensor : {adlPmLogTempEdge, adlPmLogTempHotspot, adlPmLogTempSoc, adlPmLogTempMem}) {
                        if (out.sensors[sensor].supported &&
                            out.sensors[sensor].value >= 15 && out.sensors[sensor].value <= 125)
                            return out.sensors[sensor].value;
                    }
                }
            }
            if (overdriveNTemp) {
                int milliC = 0;
                if (overdriveNTemp(context, idx, 1, &milliC) == adlOk) {
                    const int c = qRound(milliC / 1000.0);
                    if (c >= 10 && c <= 130)
                        return c;
                }
            }
            if (overdrive5Temp) {
                Od5Temperature temp{};
                temp.size = int(sizeof(temp));
                if (overdrive5Temp(context, idx, 0, &temp) == adlOk) {
                    const int c = qRound(temp.temperature / 1000.0);
                    if (c >= 10 && c <= 130)
                        return c;
                }
            }
        }
        return -1;
    }

private:
    static void *__stdcall allocMem(int size) { return std::malloc(size_t(qMax(1, size))); }

    void init(const QString &preferredGpuName)
    {
        initialized = true;
        dll = LoadLibraryExW(L"atiadlxx.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll)
            return;
        using CreateFn = int (*)(AdlMallocCb, int, AdlContext *);
        using DestroyFn = int (*)(AdlContext);
        using CountFn = int (*)(AdlContext, int *);
        using InfoFn = int (*)(AdlContext, AdapterInfo *, int);

        const auto create = reinterpret_cast<CreateFn>(GetProcAddress(dll, "ADL2_Main_Control_Create"));
        destroy = reinterpret_cast<DestroyFn>(GetProcAddress(dll, "ADL2_Main_Control_Destroy"));
        const auto getCount = reinterpret_cast<CountFn>(GetProcAddress(dll, "ADL2_Adapter_NumberOfAdapters_Get"));
        const auto getInfo = reinterpret_cast<InfoFn>(GetProcAddress(dll, "ADL2_Adapter_AdapterInfo_Get"));
        queryPmLog = reinterpret_cast<PmLogFn>(GetProcAddress(dll, "ADL2_New_QueryPMLogData_Get"));
        overdriveNTemp = reinterpret_cast<OdNTempFn>(GetProcAddress(dll, "ADL2_OverdriveN_Temperature_Get"));
        overdrive5Temp = reinterpret_cast<Od5TempFn>(GetProcAddress(dll, "ADL2_Overdrive5_Temperature_Get"));
        if (!create || !destroy || !getCount || !getInfo)
            return;
        if (create(&allocMem, 1, &context) != adlOk || !context) {
            context = nullptr;
            return;
        }
        int count = 0;
        if (getCount(context, &count) != adlOk || count <= 0 || count > 64)
            return;
        std::vector<AdapterInfo> infos(static_cast<size_t>(count));
        if (getInfo(context, infos.data(), int(infos.size() * sizeof(AdapterInfo))) != adlOk)
            return;
        std::vector<std::pair<int, int>> seenBusDev;
        std::vector<int> preferred;
        std::vector<int> fallback;
        for (const auto &a : infos) {
            if (a.vendorId != 0x1002 && a.vendorId != 1002)
                continue;
            const std::pair<int, int> key(a.busNumber, a.deviceNumber);
            if (std::find(seenBusDev.begin(), seenBusDev.end(), key) != seenBusDev.end())
                continue;
            seenBusDev.push_back(key);
            const auto name = QString::fromLatin1(a.adapterName).simplified();
            if (!preferredGpuName.isEmpty() && name.contains(preferredGpuName, Qt::CaseInsensitive))
                preferred.push_back(a.adapterIndex);
            else
                fallback.push_back(a.adapterIndex);
        }
        adapterIndices = std::move(preferred);
        adapterIndices.insert(adapterIndices.end(), fallback.begin(), fallback.end());
    }

    void shutdown()
    {
        if (context && destroy)
            destroy(context);
        context = nullptr;
        if (dll) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }

    using DestroyFn = int (*)(AdlContext);
    using PmLogFn = int (*)(AdlContext, int, PmLogOutput *);
    using OdNTempFn = int (*)(AdlContext, int, int, int *);
    using Od5TempFn = int (*)(AdlContext, int, int, Od5Temperature *);

    bool initialized = false;
    HMODULE dll = nullptr;
    AdlContext context = nullptr;
    DestroyFn destroy = nullptr;
    PmLogFn queryPmLog = nullptr;
    OdNTempFn overdriveNTemp = nullptr;
    Od5TempFn overdrive5Temp = nullptr;
    std::vector<int> adapterIndices;
};

// ---------- NVIDIA NVML GPU temperature reader (nvml.dll) ----------
class NvidiaNvmlTemperatureReader {
public:
    ~NvidiaNvmlTemperatureReader() { shutdown(); }

    int readTemperatureC()
    {
        if (!initialized)
            init();
        if (!device || !getTemp)
            return -1;
        unsigned int temp = 0;
        if (getTemp(device, 0, &temp) == 0 && temp >= 10 && temp <= 130)
            return int(temp);
        return -1;
    }

private:
    void init()
    {
        initialized = true;
        dll = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll)
            dll = LoadLibraryExW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!dll)
            return;
        using InitFn = int (*)();
        using HandleFn = int (*)(unsigned int, void **);
        const auto nvmlInit = reinterpret_cast<InitFn>(GetProcAddress(dll, "nvmlInit_v2"));
        nvmlShutdown = reinterpret_cast<InitFn>(GetProcAddress(dll, "nvmlShutdown"));
        const auto getHandle = reinterpret_cast<HandleFn>(GetProcAddress(dll, "nvmlDeviceGetHandleByIndex_v2"));
        getTemp = reinterpret_cast<TempFn>(GetProcAddress(dll, "nvmlDeviceGetTemperature"));
        if (!nvmlInit || !nvmlShutdown || !getHandle || !getTemp)
            return;
        if (nvmlInit() != 0)
            return;
        nvmlReady = true;
        if (getHandle(0, &device) != 0)
            device = nullptr;
    }

    void shutdown()
    {
        if (nvmlReady && nvmlShutdown)
            nvmlShutdown();
        nvmlReady = false;
        device = nullptr;
        if (dll) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }

    using TempFn = int (*)(void *, int, unsigned int *);
    using ShutdownFn = int (*)();

    bool initialized = false;
    bool nvmlReady = false;
    HMODULE dll = nullptr;
    void *device = nullptr;
    TempFn getTemp = nullptr;
    ShutdownFn nvmlShutdown = nullptr;
};

// ---------- WMI sensor fallback (LibreHardwareMonitor / OpenHardwareMonitor / ACPI) ----------
class WmiThermalReader {
public:
    struct Readings {
        int cpuTempC = -1;
        int gpuTempC = -1;
    };

    Readings read()
    {
        Readings out;
        const HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool uninit = SUCCEEDED(hrCom);
        struct ComGuard {
            bool active;
            ~ComGuard()
            {
                if (active)
                    CoUninitialize();
            }
        } guard{uninit};

        const bool retryConnect = !lastConnectAttempt.isValid() || lastConnectAttempt.elapsed() >= 30000;
        if (retryConnect) {
            lastConnectAttempt.start();
            lhmAvailable = probeNamespace(L"root\\LibreHardwareMonitor");
            if (!lhmAvailable)
                ohmAvailable = probeNamespace(L"root\\OpenHardwareMonitor");
            if (!lhmAvailable && !ohmAvailable)
                acpiAvailable = probeNamespace(L"root\\WMI");
        }

        if (lhmAvailable) {
            queryHardwareMonitor(L"root\\LibreHardwareMonitor", out);
        } else if (ohmAvailable) {
            queryHardwareMonitor(L"root\\OpenHardwareMonitor", out);
        }
        if (out.cpuTempC < 0 && acpiAvailable)
            out.cpuTempC = queryAcpiThermalZone();
        return out;
    }

private:
    static bool connectNamespace(const wchar_t *ns, IWbemServices **services)
    {
        *services = nullptr;
        IWbemLocator *locator = nullptr;
        if (FAILED(CoCreateInstance(CLSID_WbemLocator, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_IWbemLocator, reinterpret_cast<void **>(&locator))) || !locator)
            return false;
        BSTR path = SysAllocString(ns);
        const HRESULT hr = locator->ConnectServer(path, nullptr, nullptr, nullptr, 0, nullptr, nullptr, services);
        SysFreeString(path);
        locator->Release();
        if (FAILED(hr) || !*services)
            return false;
        CoSetProxyBlanket(*services, RPC_C_AUTHN_WINNT, RPC_C_AUTHZ_NONE, nullptr,
                          RPC_C_AUTHN_LEVEL_CALL, RPC_C_IMP_LEVEL_IMPERSONATE, nullptr, EOAC_NONE);
        return true;
    }

    static bool probeNamespace(const wchar_t *ns)
    {
        IWbemServices *svc = nullptr;
        if (!connectNamespace(ns, &svc))
            return false;
        svc->Release();
        return true;
    }

    static void queryHardwareMonitor(const wchar_t *ns, Readings &out)
    {
        IWbemServices *svc = nullptr;
        if (!connectNamespace(ns, &svc))
            return;
        BSTR lang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT Name, Value FROM Sensor WHERE SensorType='Temperature'");
        IEnumWbemClassObject *enumerator = nullptr;
        const HRESULT hr = svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                          nullptr, &enumerator);
        SysFreeString(lang);
        SysFreeString(query);
        if (SUCCEEDED(hr) && enumerator) {
            int cpuPriority = -1;
            int gpuPriority = -1;
            IWbemClassObject *obj = nullptr;
            ULONG returned = 0;
            while (enumerator->Next(1500, 1, &obj, &returned) == S_OK && returned == 1) {
                VARIANT vName{}, vVal{};
                VariantInit(&vName);
                VariantInit(&vVal);
                if (SUCCEEDED(obj->Get(L"Name", 0, &vName, nullptr, nullptr)) &&
                    SUCCEEDED(obj->Get(L"Value", 0, &vVal, nullptr, nullptr)) &&
                    vName.vt == VT_BSTR && vName.bstrVal) {
                    double val = -1.0;
                    if (vVal.vt == VT_R4)
                        val = vVal.fltVal;
                    else if (vVal.vt == VT_R8)
                        val = vVal.dblVal;
                    else if (vVal.vt == VT_I4)
                        val = vVal.lVal;
                    const int c = qRound(val);
                    if (c >= 10 && c <= 130) {
                        const auto name = QString::fromWCharArray(vName.bstrVal);
                        int cp = -1;
                        if (name.contains(QStringLiteral("CPU Package"), Qt::CaseInsensitive) ||
                            name.contains(QStringLiteral("Tctl/Tdie"), Qt::CaseInsensitive))
                            cp = 3;
                        else if (name.contains(QStringLiteral("Core Average"), Qt::CaseInsensitive) ||
                                 name.contains(QStringLiteral("Core (Tdie)"), Qt::CaseInsensitive))
                            cp = 2;
                        else if (name.contains(QStringLiteral("CPU"), Qt::CaseInsensitive) &&
                                 !name.contains(QStringLiteral("GPU"), Qt::CaseInsensitive))
                            cp = 1;
                        if (cp > cpuPriority) {
                            cpuPriority = cp;
                            out.cpuTempC = c;
                        }

                        int gp = -1;
                        if (name.contains(QStringLiteral("GPU Core"), Qt::CaseInsensitive) ||
                            name.contains(QStringLiteral("GPU Edge"), Qt::CaseInsensitive))
                            gp = 3;
                        else if (name.contains(QStringLiteral("GPU Temperature"), Qt::CaseInsensitive))
                            gp = 2;
                        else if (name.contains(QStringLiteral("GPU"), Qt::CaseInsensitive))
                            gp = 1;
                        if (gp > gpuPriority) {
                            gpuPriority = gp;
                            out.gpuTempC = c;
                        }
                    }
                }
                VariantClear(&vName);
                VariantClear(&vVal);
                obj->Release();
            }
            enumerator->Release();
        }
        svc->Release();
    }

    static int queryAcpiThermalZone()
    {
        IWbemServices *svc = nullptr;
        if (!connectNamespace(L"root\\WMI", &svc))
            return -1;
        BSTR lang = SysAllocString(L"WQL");
        BSTR query = SysAllocString(L"SELECT CurrentTemperature FROM MSAcpi_ThermalZoneTemperature");
        IEnumWbemClassObject *enumerator = nullptr;
        const HRESULT hr = svc->ExecQuery(lang, query, WBEM_FLAG_FORWARD_ONLY | WBEM_FLAG_RETURN_IMMEDIATELY,
                                          nullptr, &enumerator);
        SysFreeString(lang);
        SysFreeString(query);
        int best = -1;
        if (SUCCEEDED(hr) && enumerator) {
            IWbemClassObject *obj = nullptr;
            ULONG returned = 0;
            while (enumerator->Next(1200, 1, &obj, &returned) == S_OK && returned == 1) {
                VARIANT vTemp{};
                VariantInit(&vTemp);
                if (SUCCEEDED(obj->Get(L"CurrentTemperature", 0, &vTemp, nullptr, nullptr))) {
                    double tenthsKelvin = 0.0;
                    if (vTemp.vt == VT_I4)
                        tenthsKelvin = double(vTemp.lVal);
                    else if (vTemp.vt == VT_UI4)
                        tenthsKelvin = double(vTemp.ulVal);
                    else if (vTemp.vt == VT_BSTR && vTemp.bstrVal)
                        tenthsKelvin = QString::fromWCharArray(vTemp.bstrVal).toDouble();
                    const int c = qRound(tenthsKelvin / 10.0 - 273.15);
                    if (c >= 15 && c <= 115 && c > best)
                        best = c;
                }
                VariantClear(&vTemp);
                obj->Release();
            }
            enumerator->Release();
        }
        svc->Release();
        return best;
    }

    QElapsedTimer lastConnectAttempt;
    bool lhmAvailable = false;
    bool ohmAvailable = false;
    bool acpiAvailable = false;
};

// ---------- Anti-cheat-safe read-only Active Game FPS Monitor (RTSS Shared Memory + Windows DXGI ETW) ----------
class ActiveFpsMonitor {
public:
    struct FpsReading {
        int fps = -1;
        QString appName;
        bool needsAdmin = false;
    };

    ActiveFpsMonitor() = default;
    ~ActiveFpsMonitor() { stopEtw(); }

    void setEtwEnabled(bool enabled)
    {
        if (enabled)
            startEtw();
        else
            stopEtw();
    }

    FpsReading sample()
    {
        FpsReading out;
        DWORD fgPid = 0;
        if (const HWND fg = GetForegroundWindow())
            GetWindowThreadProcessId(fg, &fgPid);
        const QString fgName = processDisplayName(fgPid);

        // Source 1: RTSS read-only shared memory (zero admin, anti-cheat safe).
        if (const auto rtss = readRtssFps(fgPid)) {
            out.fps = rtss->first;
            out.appName = !rtss->second.isEmpty() ? rtss->second : fgName;
            return out;
        }

        // Source 2: Built-in Windows DXGI ETW present timestamps for foreground process.
        if (etwRunning.load()) {
            const qint64 nowMs = clockMs();
            std::lock_guard<std::mutex> lock(etwMutex);
            pruneLocked(nowMs);
            if (fgPid && fgPid != GetCurrentProcessId()) {
                const auto it = presentsByPid.find(fgPid);
                if (it != presentsByPid.end() && !it->second.empty()) {
                    out.fps = int(it->second.size());
                    out.appName = fgName;
                    return out;
                }
            }
            // Fallback: pick most active non-WinLook rendering process if foreground is a borderless wrapper.
            DWORD bestPid = 0;
            size_t bestCount = 0;
            for (const auto &[pid, stamps] : presentsByPid) {
                if (pid == GetCurrentProcessId())
                    continue;
                if (stamps.size() > bestCount && stamps.size() >= 15) {
                    bestCount = stamps.size();
                    bestPid = pid;
                }
            }
            if (bestPid) {
                out.fps = int(bestCount);
                out.appName = processDisplayName(bestPid);
                return out;
            }
            out.appName = fgName;
            return out;
        }

        out.appName = fgName;
        out.needsAdmin = etwAccessDenied.load();
        return out;
    }

private:
    const std::wstring sessionName = L"WinLook-Fps-ETW-" + std::to_wstring(GetCurrentProcessId());
    // Microsoft-Windows-DXGI {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9}
    static constexpr GUID dxgiProviderGuid = {
        0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}
    };

    struct RtssHeader {
        DWORD signature;
        DWORD version;
        DWORD appEntrySize;
        DWORD appArrOffset;
        DWORD appArrSize;
        DWORD osdEntrySize;
        DWORD osdArrOffset;
        DWORD osdArrSize;
        DWORD osdFrame;
    };

    struct RtssAppEntryPrefix {
        DWORD processId;
        char name[260];
        DWORD flags;
        DWORD time0;
        DWORD time1;
        DWORD frames;
        DWORD frameTime;
    };

    static qint64 clockMs()
    {
        return qint64(GetTickCount64());
    }

    static QString processDisplayName(DWORD pid)
    {
        if (!pid)
            return {};
        const HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!proc)
            return {};
        wchar_t path[MAX_PATH]{};
        DWORD len = DWORD(std::size(path));
        QString result;
        if (QueryFullProcessImageNameW(proc, 0, path, &len)) {
            const auto base = QFileInfo(QString::fromWCharArray(path, int(len))).completeBaseName();
            const auto lower = base.toLower();
            if (lower != QStringLiteral("explorer") && lower != QStringLiteral("winlook") &&
                lower != QStringLiteral("searchhost") && lower != QStringLiteral("shellexperiencehost") &&
                lower != QStringLiteral("applicationframehost"))
                result = base;
        }
        CloseHandle(proc);
        return result;
    }

    static std::optional<std::pair<int, QString>> readRtssFps(DWORD fgPid)
    {
        const HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, L"RTSSSharedMemoryV2");
        if (!mapping)
            return std::nullopt;
        const void *view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(mapping);
            return std::nullopt;
        }
        MEMORY_BASIC_INFORMATION mbi{};
        const size_t regionSize = VirtualQuery(view, &mbi, sizeof(mbi)) ? mbi.RegionSize : 0;
        std::optional<std::pair<int, QString>> best;
        if (regionSize >= sizeof(RtssHeader)) {
            const auto *hdr = static_cast<const RtssHeader *>(view);
            if (hdr->signature == 0x52545353u && hdr->version >= 0x00020000u &&
                hdr->appEntrySize >= sizeof(RtssAppEntryPrefix) && hdr->appArrSize <= 256) {
                const DWORD nowTick = GetTickCount();
                const auto *bytes = static_cast<const BYTE *>(view);
                std::optional<std::pair<int, QString>> fallback;
                for (DWORD i = 0; i < hdr->appArrSize; ++i) {
                    const size_t offset = size_t(hdr->appArrOffset) + size_t(i) * size_t(hdr->appEntrySize);
                    if (offset + sizeof(RtssAppEntryPrefix) > regionSize)
                        break;
                    const auto *entry = reinterpret_cast<const RtssAppEntryPrefix *>(bytes + offset);
                    if (!entry->processId || entry->processId == GetCurrentProcessId())
                        continue;
                    if (nowTick - entry->time1 > 2500)
                        continue;
                    int fps = -1;
                    if (entry->time1 > entry->time0 && entry->frames > 0)
                        fps = qRound(1000.0 * double(entry->frames) / double(entry->time1 - entry->time0));
                    else if (entry->frameTime > 0)
                        fps = qRound(1000000.0 / double(entry->frameTime));
                    if (fps <= 0 || fps > 2000)
                        continue;
                    const auto appPath = QString::fromLocal8Bit(entry->name, int(strnlen(entry->name, sizeof(entry->name))));
                    const auto appName = QFileInfo(appPath).completeBaseName();
                    if (entry->processId == fgPid) {
                        best = std::make_pair(fps, appName);
                        break;
                    }
                    if (!fallback)
                        fallback = std::make_pair(fps, appName);
                }
                if (!best)
                    best = fallback;
            }
        }
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return best;
    }

    std::vector<BYTE> buildTraceProperties() const
    {
        const size_t nameBytes = (sessionName.size() + 1) * sizeof(wchar_t);
        std::vector<BYTE> buf(sizeof(EVENT_TRACE_PROPERTIES) + nameBytes, 0);
        auto *props = reinterpret_cast<EVENT_TRACE_PROPERTIES *>(buf.data());
        props->Wnode.BufferSize = ULONG(buf.size());
        props->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
        props->Wnode.ClientContext = 1; // QPC
        props->LogFileMode = EVENT_TRACE_REAL_TIME_MODE;
        props->BufferSize = 64;
        props->MinimumBuffers = 2;
        props->MaximumBuffers = 8;
        props->FlushTimer = 1;
        props->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
        std::memcpy(buf.data() + props->LoggerNameOffset, sessionName.c_str(), nameBytes);
        return buf;
    }

    static VOID WINAPI onEtwRecord(PEVENT_RECORD record)
    {
        if (!record)
            return;
        auto *self = static_cast<ActiveFpsMonitor *>(record->UserContext);
        if (!self || !self->etwRunning.load())
            return;
        if (!IsEqualGUID(record->EventHeader.ProviderId, dxgiProviderGuid))
            return;
        const USHORT id = record->EventHeader.EventDescriptor.Id;
        // DXGI Present_Start (42) and PresentMultiplaneOverlay_Start (54).
        if (id != 42 && id != 54)
            return;
        const DWORD pid = record->EventHeader.ProcessId;
        if (!pid)
            return;
        const qint64 now = clockMs();
        std::lock_guard<std::mutex> lock(self->etwMutex);
        auto &q = self->presentsByPid[pid];
        q.push_back(now);
        while (!q.empty() && now - q.front() > 1000)
            q.pop_front();
    }

    void pruneLocked(qint64 nowMs)
    {
        for (auto it = presentsByPid.begin(); it != presentsByPid.end();) {
            auto &q = it->second;
            while (!q.empty() && nowMs - q.front() > 1000)
                q.pop_front();
            if (q.empty())
                it = presentsByPid.erase(it);
            else
                ++it;
        }
    }

    void startEtw()
    {
        if (etwRunning.load() || etwAccessDenied.load())
            return;
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            return;
        if (etwThread.joinable())
            stopEtw();

        auto startBuf = buildTraceProperties();
        TRACEHANDLE session = 0;
        const ULONG status = StartTraceW(&session, sessionName.c_str(),
                                         reinterpret_cast<PEVENT_TRACE_PROPERTIES>(startBuf.data()));
        if (status == ERROR_ACCESS_DENIED) {
            etwAccessDenied.store(true);
            return;
        }
        if (status != ERROR_SUCCESS)
            return;

        if (EnableTraceEx2(session, &dxgiProviderGuid, EVENT_CONTROL_CODE_ENABLE_PROVIDER,
                           TRACE_LEVEL_INFORMATION, 0, 0, 0, nullptr) != ERROR_SUCCESS) {
            auto cleanBuf = buildTraceProperties();
            ControlTraceW(session, sessionName.c_str(), reinterpret_cast<PEVENT_TRACE_PROPERTIES>(cleanBuf.data()),
                          EVENT_TRACE_CONTROL_STOP);
            return;
        }

        EVENT_TRACE_LOGFILEW logfile{};
        logfile.LoggerName = const_cast<LPWSTR>(sessionName.c_str());
        logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        logfile.Context = this;
        logfile.EventRecordCallback = &ActiveFpsMonitor::onEtwRecord;
        const TRACEHANDLE trace = OpenTraceW(&logfile);
        if (trace == INVALID_PROCESSTRACE_HANDLE) {
            auto cleanBuf = buildTraceProperties();
            ControlTraceW(session, sessionName.c_str(), reinterpret_cast<PEVENT_TRACE_PROPERTIES>(cleanBuf.data()),
                          EVENT_TRACE_CONTROL_STOP);
            return;
        }

        sessionHandle = session;
        traceHandle = trace;
        etwRunning.store(true);
        etwThread = std::thread([this, trace] {
            TRACEHANDLE handles[1] = {trace};
            ProcessTrace(handles, 1, nullptr, nullptr);
            etwRunning.store(false);
        });
    }

    void stopEtw()
    {
        etwRunning.store(false);
        if (sessionHandle) {
            auto stopBuf = buildTraceProperties();
            ControlTraceW(sessionHandle, sessionName.c_str(),
                          reinterpret_cast<PEVENT_TRACE_PROPERTIES>(stopBuf.data()),
                          EVENT_TRACE_CONTROL_STOP);
            sessionHandle = 0;
        }
        if (traceHandle && traceHandle != INVALID_PROCESSTRACE_HANDLE) {
            CloseTrace(traceHandle);
            traceHandle = 0;
        }
        if (etwThread.joinable())
            etwThread.join();
        std::lock_guard<std::mutex> lock(etwMutex);
        presentsByPid.clear();
    }

    std::atomic_bool etwRunning{false};
    std::atomic_bool etwAccessDenied{false};
    TRACEHANDLE sessionHandle = 0;
    TRACEHANDLE traceHandle = 0;
    std::thread etwThread;
    std::mutex etwMutex;
    std::unordered_map<DWORD, std::deque<qint64>> presentsByPid;
};

class WindowsSystemSampler : public SystemMonitorSampler {
public:
    WindowsSystemSampler()
    {
        gpuInfo = detectPrimaryGpu();
        initPdh();
        readCpuRaw(lastIdle, lastKernel, lastUser);
        hasCpuBaseline = true;
        hasNetBaseline = readNetworkBytes(lastNetIn, lastNetOut);
        netTimer.start();
    }

    ~WindowsSystemSampler()
    {
        fpsMonitor.setEtwEnabled(false);
        if (pdhQuery && pdhCloseQuery)
            pdhCloseQuery(pdhQuery);
    }

    void setFpsMonitoringEnabled(bool enabled) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        fpsMonitor.setEtwEnabled(enabled);
    }

    SystemMonitorSample sample(bool wantCpuTemp, bool wantGpuTemp, bool wantVram, bool wantNetwork, bool wantFps) override
    {
        std::lock_guard<std::mutex> lock(mutex);
        SystemMonitorSample out;
        out.gpuName = gpuInfo.name;

        // CPU via GetSystemTimes delta.
        quint64 idle = 0, kernel = 0, user = 0;
        if (readCpuRaw(idle, kernel, user)) {
            if (hasCpuBaseline) {
                const quint64 idleDelta = idle >= lastIdle ? idle - lastIdle : 0;
                const quint64 kernelDelta = kernel >= lastKernel ? kernel - lastKernel : 0;
                const quint64 userDelta = user >= lastUser ? user - lastUser : 0;
                const quint64 total = kernelDelta + userDelta;
                if (total > 0) {
                    const quint64 busy = total > idleDelta ? total - idleDelta : 0;
                    out.cpuPercent = qBound(0, qRound(100.0 * double(busy) / double(total)), 100);
                } else {
                    out.cpuPercent = lastCpu >= 0 ? lastCpu : 0;
                }
            }
            lastIdle = idle;
            lastKernel = kernel;
            lastUser = user;
            hasCpuBaseline = true;
            if (out.cpuPercent >= 0)
                lastCpu = out.cpuPercent;
        }

        // RAM via GlobalMemoryStatusEx.
        MEMORYSTATUSEX mem{};
        mem.dwLength = sizeof(mem);
        if (GlobalMemoryStatusEx(&mem) && mem.ullTotalPhys > 0) {
            constexpr double gib = 1024.0 * 1024.0 * 1024.0;
            out.ramPercent = qBound(0, int(mem.dwMemoryLoad), 100);
            out.ramTotalGb = double(mem.ullTotalPhys) / gib;
            out.ramUsedGb = double(mem.ullTotalPhys - mem.ullAvailPhys) / gib;
        }

        // Collect all PDH counters (GPU utilization, VRAM dedicated usage, Thermal Zone temp) in one call.
        if (pdhQuery && pdhCollect && pdhGetArray && pdhCollect(pdhQuery) == ERROR_SUCCESS) {
            // GPU utilization.
            if (pdhGpuCounter) {
                std::map<QString, double> perEngine;
                forEachPdhItem(pdhGpuCounter, [&](const QString &instance, double val) {
                    const int tag = instance.indexOf(QStringLiteral("engtype_"), 0, Qt::CaseInsensitive);
                    const auto engineKey = tag >= 0 ? instance.mid(tag) : QStringLiteral("default");
                    if (std::isfinite(val) && val >= 0.0)
                        perEngine[engineKey] += val;
                });
                if (!perEngine.empty()) {
                    double highest = 0.0;
                    for (const auto &[_, total] : perEngine)
                        highest = qMax(highest, total);
                    out.gpuAvailable = true;
                    out.gpuPercent = qBound(0, qRound(highest), 100);
                }
            }

            // System-wide Dedicated VRAM Usage (matches Task Manager Dedicated GPU Memory).
            if (wantVram && pdhVramCounter && gpuInfo.dedicatedVramBytes > 0) {
                const QString expectedLuid = gpuInfo.hasLuid
                    ? QStringLiteral("luid_0x%1_0x%2")
                          .arg(quint32(gpuInfo.luid.HighPart), 8, 16, QLatin1Char('0'))
                          .arg(quint32(gpuInfo.luid.LowPart), 8, 16, QLatin1Char('0'))
                    : QString();
                double matchedBytes = -1.0;
                double maxBytes = -1.0;
                forEachPdhItem(pdhVramCounter, [&](const QString &instance, double val) {
                    if (!std::isfinite(val) || val < 0.0)
                        return;
                    if (!expectedLuid.isEmpty() && instance.contains(expectedLuid, Qt::CaseInsensitive))
                        matchedBytes = qMax(matchedBytes, val);
                    maxBytes = qMax(maxBytes, val);
                });
                const double usedBytes = matchedBytes >= 0.0 ? matchedBytes : maxBytes;
                if (usedBytes >= 0.0) {
                    constexpr double gib = 1024.0 * 1024.0 * 1024.0;
                    out.vramAvailable = true;
                    out.vramUsedGb = usedBytes / gib;
                    out.vramTotalGb = double(gpuInfo.dedicatedVramBytes) / gib;
                    out.vramPercent = qBound(0, qRound(100.0 * usedBytes / double(gpuInfo.dedicatedVramBytes)), 100);
                }
            }

            // Thermal Zone Information (Kelvin -> Celsius) as zero-admin CPU temp source.
            if (wantCpuTemp && pdhThermalCounter) {
                int bestTemp = -1;
                int bestPriority = -1;
                forEachPdhItem(pdhThermalCounter, [&](const QString &instance, double val) {
                    if (!std::isfinite(val))
                        return;
                    const int c = qRound(val - 273.15);
                    if (c < 15 || c > 115)
                        return;
                    int prio = 1;
                    if (instance.contains(QStringLiteral("CPU"), Qt::CaseInsensitive))
                        prio = 3;
                    else if (instance.contains(QStringLiteral("TZ"), Qt::CaseInsensitive))
                        prio = 2;
                    if (prio > bestPriority || (prio == bestPriority && c > bestTemp)) {
                        bestPriority = prio;
                        bestTemp = c;
                    }
                });
                if (bestTemp >= 0)
                    out.cpuTempC = bestTemp;
            }
        }

        // GPU temperature: AMD ADL2 -> NVIDIA NVML.
        if (wantGpuTemp) {
            out.gpuTempC = amdAdl.readTemperatureC(gpuInfo.name);
            if (out.gpuTempC < 0)
                out.gpuTempC = nvidiaNvml.readTemperatureC();
        }

        // WMI fallback (LibreHardwareMonitor / OpenHardwareMonitor / ACPI) if CPU or GPU temp still missing.
        if ((wantCpuTemp && out.cpuTempC < 0) || (wantGpuTemp && out.gpuTempC < 0)) {
            const auto wmi = wmiThermal.read();
            if (wantCpuTemp && out.cpuTempC < 0 && wmi.cpuTempC >= 0)
                out.cpuTempC = wmi.cpuTempC;
            if (wantGpuTemp && out.gpuTempC < 0 && wmi.gpuTempC >= 0)
                out.gpuTempC = wmi.gpuTempC;
        }

        // Network speed via GetIfTable2 byte deltas.
        if (wantNetwork) {
            quint64 inBytes = 0, outBytes = 0;
            if (readNetworkBytes(inBytes, outBytes)) {
                const qint64 elapsedMs = netTimer.restart();
                if (hasNetBaseline && elapsedMs > 50) {
                    const double sec = double(elapsedMs) / 1000.0;
                    const quint64 inDelta = inBytes >= lastNetIn ? inBytes - lastNetIn : 0;
                    const quint64 outDelta = outBytes >= lastNetOut ? outBytes - lastNetOut : 0;
                    out.netDownBps = double(inDelta) / sec;
                    out.netUpBps = double(outDelta) / sec;
                    out.netAvailable = true;
                }
                lastNetIn = inBytes;
                lastNetOut = outBytes;
                hasNetBaseline = true;
            }
        }

        // Active game FPS via RTSS Shared Memory or Windows DXGI ETW.
        if (wantFps) {
            const auto reading = fpsMonitor.sample();
            out.activeFps = reading.fps;
            out.activeFpsApp = reading.appName;
            out.fpsNeedsAdmin = reading.needsAdmin;
        }

        return out;
    }

private:
    static bool readCpuRaw(quint64 &idle, quint64 &kernel, quint64 &user)
    {
        FILETIME ftIdle{}, ftKernel{}, ftUser{};
        if (!GetSystemTimes(&ftIdle, &ftKernel, &ftUser))
            return false;
        const auto toU64 = [](const FILETIME &ft) {
            return (quint64(ft.dwHighDateTime) << 32) | quint64(ft.dwLowDateTime);
        };
        idle = toU64(ftIdle);
        kernel = toU64(ftKernel);
        user = toU64(ftUser);
        return true;
    }

    static bool readNetworkBytes(quint64 &inOctets, quint64 &outOctets)
    {
        inOctets = 0;
        outOctets = 0;
        MIB_IF_TABLE2 *table = nullptr;
        if (GetIfTable2(&table) != NO_ERROR || !table)
            return false;
        bool any = false;
        for (ULONG i = 0; i < table->NumEntries; ++i) {
            const auto &row = table->Table[i];
            const auto flags = row.InterfaceAndOperStatusFlags;
            if (row.Type == IF_TYPE_SOFTWARE_LOOPBACK || row.Type == IF_TYPE_TUNNEL ||
                flags.FilterInterface || !flags.HardwareInterface)
                continue;
            if (row.OperStatus != IfOperStatusUp || flags.NotMediaConnected || flags.Paused || flags.LowPower)
                continue;
            inOctets += row.InOctets;
            outOctets += row.OutOctets;
            any = true;
        }
        FreeMibTable(table);
        return any;
    }

    template<class Fn>
    void forEachPdhItem(PDH_HCOUNTER counter, Fn &&callback)
    {
        DWORD bufferSize = 0;
        DWORD itemCount = 0;
        const auto probe = pdhGetArray(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, nullptr);
        if (probe != static_cast<PDH_STATUS>(PDH_MORE_DATA) || bufferSize == 0 || bufferSize > 4 * 1024 * 1024)
            return;
        std::vector<BYTE> buffer(bufferSize);
        auto *items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W *>(buffer.data());
        if (pdhGetArray(counter, PDH_FMT_DOUBLE, &bufferSize, &itemCount, items) != ERROR_SUCCESS)
            return;
        for (DWORD i = 0; i < itemCount; ++i) {
            if (items[i].FmtValue.CStatus != ERROR_SUCCESS || !items[i].szName)
                continue;
            callback(QString::fromWCharArray(items[i].szName), items[i].FmtValue.doubleValue);
        }
    }

    void initPdh()
    {
        using OpenFn = PDH_STATUS(WINAPI *)(LPCWSTR, DWORD_PTR, PDH_HQUERY *);
        using AddFn = PDH_STATUS(WINAPI *)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *);
        using CollectFn = PDH_STATUS(WINAPI *)(PDH_HQUERY);
        using ArrayFn = PDH_STATUS(WINAPI *)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W);
        using CloseFn = PDH_STATUS(WINAPI *)(PDH_HQUERY);

        static HMODULE pdh = LoadLibraryExW(L"pdh.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!pdh)
            return;
        const auto openQuery = reinterpret_cast<OpenFn>(GetProcAddress(pdh, "PdhOpenQueryW"));
        const auto addCounter = reinterpret_cast<AddFn>(GetProcAddress(pdh, "PdhAddEnglishCounterW"));
        pdhCollect = reinterpret_cast<CollectFn>(GetProcAddress(pdh, "PdhCollectQueryData"));
        pdhGetArray = reinterpret_cast<ArrayFn>(GetProcAddress(pdh, "PdhGetFormattedCounterArrayW"));
        pdhCloseQuery = reinterpret_cast<CloseFn>(GetProcAddress(pdh, "PdhCloseQuery"));
        if (!openQuery || !addCounter || !pdhCollect || !pdhGetArray || !pdhCloseQuery)
            return;
        if (openQuery(nullptr, 0, &pdhQuery) != ERROR_SUCCESS) {
            pdhQuery = nullptr;
            return;
        }
        if (addCounter(pdhQuery, L"\\GPU Engine(*)\\Utilization Percentage", 0, &pdhGpuCounter) != ERROR_SUCCESS)
            pdhGpuCounter = nullptr;
        if (addCounter(pdhQuery, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &pdhVramCounter) != ERROR_SUCCESS)
            pdhVramCounter = nullptr;
        if (addCounter(pdhQuery, L"\\Thermal Zone Information(*)\\Temperature", 0, &pdhThermalCounter) != ERROR_SUCCESS)
            pdhThermalCounter = nullptr;
        if (pdhGpuCounter || pdhVramCounter || pdhThermalCounter)
            pdhCollect(pdhQuery);
    }

    std::mutex mutex;
    quint64 lastIdle = 0, lastKernel = 0, lastUser = 0;
    bool hasCpuBaseline = false;
    int lastCpu = -1;
    quint64 lastNetIn = 0, lastNetOut = 0;
    bool hasNetBaseline = false;
    QElapsedTimer netTimer;
    PrimaryGpuInfo gpuInfo;
    AmdAdlTemperatureReader amdAdl;
    NvidiaNvmlTemperatureReader nvidiaNvml;
    WmiThermalReader wmiThermal;
    ActiveFpsMonitor fpsMonitor;
    PDH_HQUERY pdhQuery = nullptr;
    PDH_HCOUNTER pdhGpuCounter = nullptr;
    PDH_HCOUNTER pdhVramCounter = nullptr;
    PDH_HCOUNTER pdhThermalCounter = nullptr;
    PDH_STATUS(WINAPI *pdhCollect)(PDH_HQUERY) = nullptr;
    PDH_STATUS(WINAPI *pdhGetArray)(PDH_HCOUNTER, DWORD, LPDWORD, LPDWORD, PPDH_FMT_COUNTERVALUE_ITEM_W) = nullptr;
    PDH_STATUS(WINAPI *pdhCloseQuery)(PDH_HQUERY) = nullptr;
};


} // namespace

extern "C" __declspec(dllexport) SystemMonitorSampler *winlookOpenSystemMonitor()
{
    return new WindowsSystemSampler;
}
