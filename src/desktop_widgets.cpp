#include "desktop_widgets.h"
#include "crisp_text.h"
#include "native_windows.h"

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
#include <QSvgRenderer>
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
constexpr int shadowPad = 12;
const QColor healthyGreen(QStringLiteral("#60D294"));
const QColor warningAmber(QStringLiteral("#F3B36C"));
const QColor criticalCoral(QStringLiteral("#FA8383"));

QString widgetKey(const QString &id, const QString &field)
{
    return QStringLiteral("Widgets/%1/%2").arg(id, field);
}

QColor loadColor(int percent)
{
    if (percent >= 85)
        return criticalCoral;
    if (percent >= 65)
        return warningAmber;
    return healthyGreen;
}

QColor tempColor(int celsius)
{
    if (celsius >= 85)
        return criticalCoral;
    if (celsius >= 72)
        return warningAmber;
    return healthyGreen;
}

QColor fpsColor(int fps)
{
    if (fps < 30)
        return criticalCoral;
    if (fps < 60)
        return warningAmber;
    return healthyGreen;
}

QString formatNetRate(double bytesPerSec, bool compact)
{
    if (!std::isfinite(bytesPerSec) || bytesPerSec < 0.0)
        bytesPerSec = 0.0;
    const double kb = bytesPerSec / 1024.0;
    const double mb = kb / 1024.0;
    const double gb = mb / 1024.0;
    if (gb >= 1.0)
        return QStringLiteral("%1%2").arg(gb, 0, 'f', gb >= 10.0 ? 1 : 2).arg(compact ? QStringLiteral("G") : QStringLiteral(" GB/s"));
    if (mb >= 1.0)
        return QStringLiteral("%1%2").arg(mb, 0, 'f', mb >= 100.0 ? 0 : 1).arg(compact ? QStringLiteral("M") : QStringLiteral(" MB/s"));
    if (kb >= 1.0)
        return QStringLiteral("%1%2").arg(kb, 0, 'f', kb >= 100.0 ? 0 : 1).arg(compact ? QStringLiteral("K") : QStringLiteral(" KB/s"));
    return QStringLiteral("%1%2").arg(qRound(bytesPerSec)).arg(compact ? QStringLiteral("B") : QStringLiteral(" B/s"));
}

QColor batteryFillFor(const DesktopWidgetTheme &theme, const PeripheralBatteryInfo &device, int lowThreshold)
{
    if (!device.connected) {
        auto muted = theme.subtle;
        muted.setAlpha(115);
        return muted;
    }
    if (device.power == PeripheralPowerState::Charging || device.power == PeripheralPowerState::Wired)
        return healthyGreen;
    const int critical = qMin(10, lowThreshold);
    if (device.percent >= 0 && lowThreshold > 0 && device.percent <= critical)
        return criticalCoral;
    if (device.percent >= 0 && lowThreshold > 0 && device.percent <= lowThreshold)
        return warningAmber;
    return healthyGreen;
}

QString widgetAsset(const DesktopWidgetTheme &theme, const QString &name)
{
    return QStringLiteral(":/assets/%1/img%2.svg").arg(theme.dark ? QStringLiteral("dark") : QStringLiteral("light"), name);
}

QString peripheralKindAsset(const DesktopWidgetTheme &theme, PeripheralKind kind)
{
    switch (kind) {
    case PeripheralKind::Headphones: return widgetAsset(theme, QStringLiteral("UsbHeadphones"));
    case PeripheralKind::Mouse: return widgetAsset(theme, QStringLiteral("UsbMouse"));
    case PeripheralKind::Keyboard: return widgetAsset(theme, QStringLiteral("UsbKeyboard"));
    case PeripheralKind::Gamepad: return widgetAsset(theme, QStringLiteral("UsbGamepad"));
    case PeripheralKind::Stylus: return widgetAsset(theme, QStringLiteral("UsbStylus"));
    case PeripheralKind::Generic: return widgetAsset(theme, QStringLiteral("BluetoothIcon"));
    }
    return widgetAsset(theme, QStringLiteral("BluetoothIcon"));
}

QPixmap renderSvgIcon(const QString &path, qreal dpr, QSize logicalSize)
{
    static QHash<QString, QPixmap> cache;
    const auto key = QStringLiteral("%1|%2|%3x%4").arg(path).arg(dpr).arg(logicalSize.width()).arg(logicalSize.height());
    if (const auto found = cache.constFind(key); found != cache.cend())
        return *found;
    QSvgRenderer renderer(path);
    if (!renderer.isValid())
        return {};
    QPixmap image((QSizeF(logicalSize) * dpr).toSize());
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, QRectF(QPointF(), image.deviceIndependentSize()));
    painter.end();
    cache.insert(key, image);
    return image;
}

void drawRounded(QPainter &painter, QRectF rect, const QColor &fill, qreal radius, const QColor &line = {})
{
    painter.setPen(line.isValid() ? QPen(line, 1) : QPen(Qt::NoPen));
    painter.setBrush(fill);
    if (line.isValid())
        rect.adjust(0.5, 0.5, -0.5, -0.5);
    painter.drawRoundedRect(rect, radius, radius);
}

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
    static HMODULE dxgi = LoadLibraryW(L"dxgi.dll");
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
        dll = LoadLibraryW(L"atiadlxx.dll");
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
        dll = LoadLibraryW(L"nvml.dll");
        if (!dll)
            dll = LoadLibraryW(L"C:\\Program Files\\NVIDIA Corporation\\NVSMI\\nvml.dll");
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
            ohmAvailable = probeNamespace(L"root\\OpenHardwareMonitor");
            acpiAvailable = probeNamespace(L"root\\WMI");
        }

        if (lhmAvailable)
            queryHardwareMonitor(L"root\\LibreHardwareMonitor", out);
        if (ohmAvailable && (out.cpuTempC < 0 || out.gpuTempC < 0)) {
            Readings ohmOut;
            queryHardwareMonitor(L"root\\OpenHardwareMonitor", ohmOut);
            if (out.cpuTempC < 0 && ohmOut.cpuTempC >= 0)
                out.cpuTempC = ohmOut.cpuTempC;
            if (out.gpuTempC < 0 && ohmOut.gpuTempC >= 0)
                out.gpuTempC = ohmOut.gpuTempC;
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

// ---------- Zero-admin Shared Memory thermal readers (HWiNFO64, MSI Afterburner, AIDA64) ----------
class SharedMemoryThermalReader {
public:
    struct Readings {
        int cpuTempC = -1;
        int gpuTempC = -1;
    };

    static Readings read()
    {
        Readings out;
        readHwinfo(out);
        if (out.cpuTempC < 0 || out.gpuTempC < 0)
            readAfterburner(out);
        if (out.cpuTempC < 0 || out.gpuTempC < 0)
            readAida64(out);
        return out;
    }

private:
#pragma pack(push, 1)
    struct HwinfoHeader {
        DWORD signature;
        DWORD version;
        DWORD revision;
        qint64 pollTime;
        DWORD offsetOfSensorSection;
        DWORD sizeOfSensorElement;
        DWORD numSensorElements;
        DWORD offsetOfReadingSection;
        DWORD sizeOfReadingElement;
        DWORD numReadingElements;
    };

    struct HwinfoReadingPrefix {
        DWORD readingType; // 1 = TEMP
        DWORD sensorIndex;
        DWORD readingId;
        char labelOrig[128];
        char labelUser[128];
        char unit[16];
        double value;
    };

    struct MahmHeader {
        DWORD signature; // 'MAHM' = 0x4D41484D
        DWORD version;
        DWORD headerSize;
        DWORD numEntries;
        DWORD entrySize;
        DWORD time;
    };

    struct MahmEntryPrefix {
        char srcName[MAX_PATH];
        char srcUnits[MAX_PATH];
        char localizedSrcName[MAX_PATH];
        char localizedSrcUnits[MAX_PATH];
        char recommendedFormat[MAX_PATH];
        float data;
    };
#pragma pack(pop)

    static int cpuLabelPriority(const QString &label)
    {
        if (label.contains(QStringLiteral("Tctl/Tdie"), Qt::CaseInsensitive) ||
            label.contains(QStringLiteral("CPU Package"), Qt::CaseInsensitive) ||
            label.compare(QStringLiteral("CPU temperature"), Qt::CaseInsensitive) == 0)
            return 4;
        if (label.contains(QStringLiteral("CPU (Tdie)"), Qt::CaseInsensitive) ||
            label.contains(QStringLiteral("CPU Die"), Qt::CaseInsensitive) ||
            label.contains(QStringLiteral("Core Average"), Qt::CaseInsensitive) ||
            label.contains(QStringLiteral("Core Temperatures"), Qt::CaseInsensitive))
            return 3;
        if (label.contains(QStringLiteral("CPU"), Qt::CaseInsensitive) &&
            !label.contains(QStringLiteral("GPU"), Qt::CaseInsensitive) &&
            !label.contains(QStringLiteral("Fan"), Qt::CaseInsensitive))
            return 2;
        return -1;
    }

    static int gpuLabelPriority(const QString &label)
    {
        if (label.compare(QStringLiteral("GPU temperature"), Qt::CaseInsensitive) == 0 ||
            label.contains(QStringLiteral("GPU Core"), Qt::CaseInsensitive) ||
            label.contains(QStringLiteral("GPU Edge"), Qt::CaseInsensitive))
            return 3;
        if (label.contains(QStringLiteral("GPU Temperature"), Qt::CaseInsensitive))
            return 2;
        return -1;
    }

    static void readHwinfo(Readings &out)
    {
        const HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"Global\\HWiNFO_SENS_SM2");
        if (!map)
            return;
        const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(map);
            return;
        }
        MEMORY_BASIC_INFORMATION mbi{};
        const size_t region = VirtualQuery(view, &mbi, sizeof(mbi)) ? mbi.RegionSize : 0;
        if (region >= sizeof(HwinfoHeader)) {
            const auto *hdr = static_cast<const HwinfoHeader *>(view);
            if (hdr->signature == 0x53695748u && hdr->sizeOfReadingElement >= sizeof(HwinfoReadingPrefix) &&
                hdr->numReadingElements <= 4096) {
                const auto *bytes = static_cast<const BYTE *>(view);
                int bestCpuPrio = -1;
                int bestGpuPrio = -1;
                for (DWORD i = 0; i < hdr->numReadingElements; ++i) {
                    const size_t off = size_t(hdr->offsetOfReadingSection) + size_t(i) * size_t(hdr->sizeOfReadingElement);
                    if (off + sizeof(HwinfoReadingPrefix) > region)
                        break;
                    const auto *elem = reinterpret_cast<const HwinfoReadingPrefix *>(bytes + off);
                    if (elem->readingType != 1 || !std::isfinite(elem->value))
                        continue;
                    const int c = qRound(elem->value);
                    if (c < 10 || c > 130)
                        continue;
                    const QString label = QString::fromLocal8Bit(elem->labelOrig,
                        int(strnlen(elem->labelOrig, sizeof(elem->labelOrig))));
                    if (out.cpuTempC < 0 || bestCpuPrio >= 0) {
                        const int cp = cpuLabelPriority(label);
                        if (cp > bestCpuPrio) {
                            bestCpuPrio = cp;
                            out.cpuTempC = c;
                        }
                    }
                    if (out.gpuTempC < 0 || bestGpuPrio >= 0) {
                        const int gp = gpuLabelPriority(label);
                        if (gp > bestGpuPrio) {
                            bestGpuPrio = gp;
                            out.gpuTempC = c;
                        }
                    }
                }
            }
        }
        UnmapViewOfFile(view);
        CloseHandle(map);
    }

    static void readAfterburner(Readings &out)
    {
        const HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"MAHMSharedMemory");
        if (!map)
            return;
        const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(map);
            return;
        }
        MEMORY_BASIC_INFORMATION mbi{};
        const size_t region = VirtualQuery(view, &mbi, sizeof(mbi)) ? mbi.RegionSize : 0;
        if (region >= sizeof(MahmHeader)) {
            const auto *hdr = static_cast<const MahmHeader *>(view);
            if (hdr->signature == 0x4D41484Du && hdr->entrySize >= sizeof(MahmEntryPrefix) &&
                hdr->numEntries <= 1024) {
                const auto *bytes = static_cast<const BYTE *>(view);
                int bestCpuPrio = -1;
                int bestGpuPrio = -1;
                for (DWORD i = 0; i < hdr->numEntries; ++i) {
                    const size_t off = size_t(hdr->headerSize) + size_t(i) * size_t(hdr->entrySize);
                    if (off + sizeof(MahmEntryPrefix) > region)
                        break;
                    const auto *entry = reinterpret_cast<const MahmEntryPrefix *>(bytes + off);
                    if (!std::isfinite(entry->data) || entry->data >= 1e6f)
                        continue;
                    const int c = qRound(entry->data);
                    if (c < 10 || c > 130)
                        continue;
                    const QString name = QString::fromLocal8Bit(entry->srcName,
                        int(strnlen(entry->srcName, sizeof(entry->srcName))));
                    if (!name.contains(QStringLiteral("temp"), Qt::CaseInsensitive))
                        continue;
                    if (out.cpuTempC < 0 || bestCpuPrio >= 0) {
                        const int cp = cpuLabelPriority(name);
                        if (cp > bestCpuPrio) {
                            bestCpuPrio = cp;
                            out.cpuTempC = c;
                        }
                    }
                    if (out.gpuTempC < 0 || bestGpuPrio >= 0) {
                        const int gp = gpuLabelPriority(name);
                        if (gp > bestGpuPrio) {
                            bestGpuPrio = gp;
                            out.gpuTempC = c;
                        }
                    }
                }
            }
        }
        UnmapViewOfFile(view);
        CloseHandle(map);
    }

    static void readAida64(Readings &out)
    {
        const HANDLE map = OpenFileMappingW(FILE_MAP_READ, FALSE, L"AIDA64_SensorValues");
        if (!map)
            return;
        const void *view = MapViewOfFile(map, FILE_MAP_READ, 0, 0, 0);
        if (!view) {
            CloseHandle(map);
            return;
        }
        MEMORY_BASIC_INFORMATION mbi{};
        const size_t region = VirtualQuery(view, &mbi, sizeof(mbi)) ? mbi.RegionSize : 0;
        const size_t cap = qMin<size_t>(region, 256 * 1024);
        const auto *raw = static_cast<const char *>(view);
        const QString xml = QString::fromLocal8Bit(raw, int(strnlen(raw, cap)));
        UnmapViewOfFile(view);
        CloseHandle(map);
        if (xml.isEmpty())
            return;

        int pos = 0;
        while ((pos = xml.indexOf(QStringLiteral("<temp>"), pos, Qt::CaseInsensitive)) >= 0) {
            const int end = xml.indexOf(QStringLiteral("</temp>"), pos, Qt::CaseInsensitive);
            if (end < 0)
                break;
            const QString chunk = xml.mid(pos, end - pos);
            pos = end + 7;
            const auto extractTag = [&chunk](const QString &tag) -> QString {
                const QString open = QStringLiteral("<%1>").arg(tag);
                const QString close = QStringLiteral("</%1>").arg(tag);
                const int s = chunk.indexOf(open, 0, Qt::CaseInsensitive);
                const int e = s >= 0 ? chunk.indexOf(close, s + open.size(), Qt::CaseInsensitive) : -1;
                return (s >= 0 && e > s) ? chunk.mid(s + open.size(), e - s - open.size()).trimmed() : QString();
            };
            const QString id = extractTag(QStringLiteral("id"));
            const QString label = extractTag(QStringLiteral("label"));
            bool ok = false;
            const int val = qRound(extractTag(QStringLiteral("value")).toDouble(&ok));
            if (!ok || val < 10 || val > 130)
                continue;
            if (out.cpuTempC < 0 && (id.compare(QStringLiteral("TCPUDIO"), Qt::CaseInsensitive) == 0 ||
                                     id.compare(QStringLiteral("TCPUPKG"), Qt::CaseInsensitive) == 0 ||
                                     id.compare(QStringLiteral("TCPU"), Qt::CaseInsensitive) == 0 ||
                                     cpuLabelPriority(label) > 0)) {
                out.cpuTempC = val;
            }
            if (out.gpuTempC < 0 && (id.startsWith(QStringLiteral("TGPU"), Qt::CaseInsensitive) ||
                                     gpuLabelPriority(label) > 0)) {
                out.gpuTempC = val;
            }
        }
    }
};

// ---------- Official AMD Ryzen Master SDK reader (used automatically when WinLook runs elevated) ----------
class AmdRyzenMasterReader {
public:
    ~AmdRyzenMasterReader() { shutdown(); }

    int readCpuTemperatureC()
    {
        if (!initialized)
            init();
        if (!cpuDevice)
            return -1;
        double temp = -1.0;
        if (cpuDevice->GetCurrentTemperature(temp) == 0 && std::isfinite(temp)) {
            const int c = qRound(temp);
            if (c >= 10 && c <= 130)
                return c;
        }
        return -1;
    }

private:
    struct RmDevice {
        virtual bool Init(unsigned long) = 0;
        virtual bool UnInit() = 0;
        virtual const wchar_t *GetName() = 0;
        virtual const wchar_t *GetDescription() = 0;
        virtual const wchar_t *GetVendor() = 0;
        virtual const wchar_t *GetRole() = 0;
        virtual const wchar_t *GetClassName() = 0;
        virtual int GetType() = 0;
        virtual unsigned long GetIndex() = 0;
        virtual ~RmDevice() = default;
    };

    struct RmCpuEx : RmDevice {
        virtual int GetL1DataCache(void *) = 0;
        virtual int GetL1InstructionCache(void *) = 0;
        virtual int GetL2Cache(void *) = 0;
        virtual int GetL3Cache(void *) = 0;
        virtual int GetCoreCount(unsigned int &) = 0;
        virtual int GetCorePark(unsigned int &) = 0;
        virtual const wchar_t *GetPackage() = 0;
        virtual int GetCPUParameters(void *) = 0;
        virtual int GetChipsetName(wchar_t *) = 0;
        virtual int GetFamily(unsigned long &) = 0;
        virtual int GetStepping(unsigned long &) = 0;
        virtual int GetModel(unsigned long &) = 0;
        virtual int GetBaseFamily(unsigned long &) = 0;
        virtual int GetExtendedFamily(unsigned long &) = 0;
        virtual int GetBaseModel(unsigned long &) = 0;
        virtual int GetExtendedModel(unsigned long &) = 0;
        virtual const wchar_t *GetRevision() = 0;
        virtual int GetInstructionSets(void *) = 0;
        virtual int GetCurrentFrequency(double &) = 0;
        virtual int GetEffectiveFrequency(double *, bool *) = 0;
        virtual int GetCurrentVoltage(unsigned int, double &) = 0;
        virtual int IsOverClockable(bool &) = 0;
        virtual int GetCurrentFID(unsigned int, unsigned int &) = 0;
        virtual int GetCurrentDID(unsigned int, unsigned int &) = 0;
        virtual int GetCurrentVIDIndex(unsigned int, unsigned int &) = 0;
        virtual int GetVoltagebyVID(unsigned int, double &) = 0;
        virtual int GetVIDbyVoltage(double, unsigned int &) = 0;
        virtual int GetFrequencybyFID(unsigned int, unsigned int, double &) = 0;
        virtual int GetFIDbyFrequency(double, unsigned int, unsigned int &) = 0;
        virtual int GetFrequencybyDID(unsigned int, unsigned int, double &) = 0;
        virtual int GetCurrentPState(unsigned int &) = 0;
        virtual int GetPstateMaxVal(unsigned int &) = 0;
        virtual int GetCurPstateLimit(unsigned int &) = 0;
        virtual int GetVDDCR_SOC(double &) = 0;
        virtual int GetCurrentTemperature(double &fTemperature) = 0;
    };

    struct RmDeviceManager {
        virtual bool Init(const char *, bool) = 0;
        virtual bool UnInit() = 0;
        virtual RmDevice *GetDevice(int eDeviceType, unsigned long uIndex) = 0;
        virtual RmDevice *GetDevice(unsigned long uIndex) = 0;
        virtual unsigned long GetDeviceCount(int eDeviceType) = 0;
        virtual unsigned long GetDeviceCount(const wchar_t *pszClassName) = 0;
        virtual unsigned long GetTotalDeviceCount() = 0;
    };

    struct RmPlatform {
        virtual bool Init(const char *pszBoardVendor, bool bUseCPUOnly) = 0;
        virtual bool UnInit() = 0;
        virtual RmDeviceManager &GetIDeviceManager() = 0;
    };

    static bool isElevated()
    {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            return false;
        TOKEN_ELEVATION elev{};
        DWORD size = 0;
        const bool ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &size) && elev.TokenIsElevated != 0;
        CloseHandle(token);
        return ok;
    }

    void init()
    {
        initialized = true;
        if (!isElevated())
            return;
        QStringList candidates;
        if (const QString sdkEnv = qEnvironmentVariable("AMDRMSDKPATH").trimmed(); !sdkEnv.isEmpty())
            candidates.append(sdkEnv + QStringLiteral("\\bin\\Platform.dll"));
        candidates.append(QStringLiteral("C:\\Program Files\\AMD\\RyzenMasterSDK\\bin\\Platform.dll"));
        for (const auto &path : candidates) {
            if (!QFileInfo::exists(path))
                continue;
            const auto wide = path.toStdWString();
            dll = LoadLibraryExW(wide.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
            if (dll)
                break;
        }
        if (!dll)
            return;
        using GetPlatformFn = RmPlatform &(*)();
        const auto getPlatform = reinterpret_cast<GetPlatformFn>(GetProcAddress(dll, "GetPlatform"));
        if (!getPlatform)
            return;
        RmPlatform &plat = getPlatform();
        if (!plat.Init(nullptr, true))
            return;
        platform = &plat;
        auto *dev = plat.GetIDeviceManager().GetDevice(0 /*dtCPU*/, 0);
        cpuDevice = static_cast<RmCpuEx *>(dev);
    }

    void shutdown()
    {
        cpuDevice = nullptr;
        if (platform) {
            platform->UnInit();
            platform = nullptr;
        }
        if (dll) {
            FreeLibrary(dll);
            dll = nullptr;
        }
    }

    bool initialized = false;
    HMODULE dll = nullptr;
    RmPlatform *platform = nullptr;
    RmCpuEx *cpuDevice = nullptr;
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
    static constexpr wchar_t sessionName[] = L"WinLook-Fps-ETW";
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

    static std::vector<BYTE> buildTraceProperties()
    {
        const size_t nameBytes = sizeof(sessionName);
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
        std::memcpy(buf.data() + props->LoggerNameOffset, sessionName, nameBytes);
        return buf;
    }

    static ActiveFpsMonitor *&activeInstance()
    {
        static ActiveFpsMonitor *instance = nullptr;
        return instance;
    }

    static VOID WINAPI onEtwRecord(PEVENT_RECORD record)
    {
        if (!record)
            return;
        auto *self = activeInstance();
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
        auto stopBuf = buildTraceProperties();
        ControlTraceW(0, sessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(stopBuf.data()),
                      EVENT_TRACE_CONTROL_STOP);

        auto startBuf = buildTraceProperties();
        TRACEHANDLE session = 0;
        const ULONG status = StartTraceW(&session, sessionName,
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
            ControlTraceW(session, sessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(cleanBuf.data()),
                          EVENT_TRACE_CONTROL_STOP);
            return;
        }

        EVENT_TRACE_LOGFILEW logfile{};
        logfile.LoggerName = const_cast<LPWSTR>(sessionName);
        logfile.ProcessTraceMode = PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD;
        logfile.EventRecordCallback = &ActiveFpsMonitor::onEtwRecord;
        const TRACEHANDLE trace = OpenTraceW(&logfile);
        if (trace == INVALID_PROCESSTRACE_HANDLE) {
            auto cleanBuf = buildTraceProperties();
            ControlTraceW(session, sessionName, reinterpret_cast<PEVENT_TRACE_PROPERTIES>(cleanBuf.data()),
                          EVENT_TRACE_CONTROL_STOP);
            return;
        }

        sessionHandle = session;
        traceHandle = trace;
        activeInstance() = this;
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
            ControlTraceW(sessionHandle, sessionName,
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
        if (activeInstance() == this)
            activeInstance() = nullptr;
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

class WindowsSystemSampler {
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

    void setFpsMonitoringEnabled(bool enabled)
    {
        std::lock_guard<std::mutex> lock(mutex);
        fpsMonitor.setEtwEnabled(enabled);
    }

    SystemMonitorSample sample(bool wantCpuTemp, bool wantGpuTemp, bool wantVram, bool wantNetwork, bool wantFps)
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

        // Zero-admin shared memory sensors (HWiNFO64, MSI Afterburner, AIDA64) if CPU or GPU temp still missing.
        if ((wantCpuTemp && out.cpuTempC < 0) || (wantGpuTemp && out.gpuTempC < 0)) {
            const auto shm = SharedMemoryThermalReader::read();
            if (wantCpuTemp && out.cpuTempC < 0 && shm.cpuTempC >= 0)
                out.cpuTempC = shm.cpuTempC;
            if (wantGpuTemp && out.gpuTempC < 0 && shm.gpuTempC >= 0)
                out.gpuTempC = shm.gpuTempC;
        }

        // Official AMD Ryzen Master SDK when WinLook runs elevated on Ryzen CPUs.
        if (wantCpuTemp && out.cpuTempC < 0)
            out.cpuTempC = ryzenMaster.readCpuTemperatureC();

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

        static HMODULE pdh = LoadLibraryW(L"pdh.dll");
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
    AmdRyzenMasterReader ryzenMaster;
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

class DesktopOverlayBase : public QWidget {
public:
    enum ResizeEdge {
        EdgeNone = 0,
        EdgeLeft = 1,
        EdgeRight = 2,
        EdgeTop = 4,
        EdgeBottom = 8
    };

    DesktopOverlayBase(QString id, QString title, DesktopWidgetTheme theme)
        : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint),
          widgetId(std::move(id)), theme(std::move(theme))
    {
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setWindowTitle(QStringLiteral("WinLook · ") + title);
        setMouseTracking(true);
    }

    const QString &id() const { return widgetId; }

    void applyTheme(const DesktopWidgetTheme &next)
    {
        theme = next;
        updateGeometryAndPaint();
    }

    void setLocked(bool value)
    {
        locked = value;
        setCursor(locked ? Qt::ArrowCursor : Qt::OpenHandCursor);
        applyNativeWindowLayer();
        update();
    }

    void setBackdrop(WidgetBackdrop style)
    {
        backdrop = style;
        update();
    }

    void setCompactMode(bool value)
    {
        compact = value;
        updateGeometryAndPaint();
    }

    void setLayer(WidgetLayer mode)
    {
        layer = mode;
        applyNativeWindowLayer();
        update();
    }

    WidgetLayer currentLayer() const { return layer; }

    void setCaptureExcluded(bool excluded)
    {
        captureExcluded = excluded;
        if (internalWinId())
            setPillCaptureExcluded(internalWinId(), captureExcluded);
    }

    void reassertGameOverlay()
    {
        if (layer != WidgetLayer::GameOverlay || !isVisible() || !internalWinId())
            return;
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            return;
        const auto hwnd = reinterpret_cast<HWND>(internalWinId());
        SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOSENDCHANGING);
    }

    void setResizable(bool enabled, QSize minSize, QSize maxSize)
    {
        resizable = enabled;
        minContent = minSize;
        maxContent = maxSize;
    }

    void setCustomContentSize(const QSize &size)
    {
        if (size.isValid() && !size.isEmpty()) {
            customContent = QSize(qBound(minContent.width(), size.width(), maxContent.width()),
                                  qBound(minContent.height(), size.height(), maxContent.height()));
        } else {
            customContent = {};
        }
        updateGeometryAndPaint();
    }

    QSize customContentSize() const { return customContent; }

    void updateGeometryAndPaint()
    {
        const QSize content = contentSize();
        const QSize full(content.width() + 2 * shadowPad, content.height() + 2 * shadowPad);
        if (size() != full) {
            setFixedSize(full);
            if (!resizing && sizeChanged)
                sizeChanged();
        }
        update();
    }

    std::function<void(QPoint globalTopLeft)> moved;
    std::function<void(QSize contentSize, QPoint globalTopLeft)> resized;
    std::function<void()> sizeChanged;
    std::function<void()> toggleLockRequested;
    std::function<void(WidgetLayer)> layerRequested;
    std::function<void(WidgetBackdrop)> backdropRequested;
    std::function<void(SystemMonitorStyle)> monitorStyleRequested;
    std::function<void()> resetPositionRequested;
    std::function<void()> resetSizeRequested;
    std::function<void()> customizeRequested;
    std::function<void()> removeRequested;

    void setMonitorStyleForMenu(SystemMonitorStyle style, bool showMenu)
    {
        menuMonitorStyle = style;
        hasMonitorStyleMenu = showMenu;
    }

protected:
    virtual QSize contentSize() const = 0;
    virtual void paintContent(QPainter &painter, const QRectF &box) = 0;

    void drawOverlayText(QPainter &painter, const QRectF &rect, Qt::Alignment alignment, const QString &text, const QColor &ink) const
    {
        if (backdrop == WidgetBackdrop::Transparent || backdrop == WidgetBackdrop::Minimal) {
            const QColor shadow = theme.dark ? QColor(0, 0, 0, 165) : QColor(255, 255, 255, 165);
            drawCrispText(painter, rect.translated(0.0, 1.0), alignment, text, shadow);
        }
        drawCrispText(painter, rect, alignment, text, ink);
    }

    void applyNativeWindowLayer()
    {
        if (!internalWinId() || QGuiApplication::platformName() != QStringLiteral("windows"))
            return;
        const auto hwnd = reinterpret_cast<HWND>(internalWinId());
        LONG_PTR exStyle = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
        const bool clickThrough = layer == WidgetLayer::GameOverlay && locked;
        const bool noActivate = layer == WidgetLayer::GameOverlay || layer == WidgetLayer::Desktop;
        if (clickThrough)
            exStyle |= WS_EX_TRANSPARENT;
        else
            exStyle &= ~WS_EX_TRANSPARENT;
        if (noActivate)
            exStyle |= WS_EX_NOACTIVATE;
        else
            exStyle &= ~WS_EX_NOACTIVATE;
        SetWindowLongPtrW(hwnd, GWL_EXSTYLE, exStyle);

        HWND insertAfter = HWND_TOPMOST;
        if (layer == WidgetLayer::Desktop) {
            setWindowAlwaysOnTop(internalWinId(), false);
            insertAfter = HWND_BOTTOM;
        } else {
            setWindowAlwaysOnTop(internalWinId(), true);
            insertAfter = HWND_TOPMOST;
        }
        SetWindowPos(hwnd, insertAfter, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    }

    int hitTestEdges(const QPointF &pos) const
    {
        if (!resizable || locked)
            return EdgeNone;
        const QRectF box = QRectF(rect()).adjusted(shadowPad, shadowPad, -shadowPad, -shadowPad);
        constexpr qreal grip = 11.0;
        int edges = EdgeNone;
        if (pos.x() >= box.left() - 6.0 && pos.x() <= box.left() + grip)
            edges |= EdgeLeft;
        else if (pos.x() >= box.right() - grip && pos.x() <= box.right() + 6.0)
            edges |= EdgeRight;
        if (pos.y() >= box.top() - 6.0 && pos.y() <= box.top() + grip)
            edges |= EdgeTop;
        else if (pos.y() >= box.bottom() - grip && pos.y() <= box.bottom() + 6.0)
            edges |= EdgeBottom;
        return edges;
    }

    Qt::CursorShape cursorForEdges(int edges) const
    {
        if (edges == (EdgeLeft | EdgeTop) || edges == (EdgeRight | EdgeBottom))
            return Qt::SizeFDiagCursor;
        if (edges == (EdgeRight | EdgeTop) || edges == (EdgeLeft | EdgeBottom))
            return Qt::SizeBDiagCursor;
        if (edges == EdgeLeft || edges == EdgeRight)
            return Qt::SizeHorCursor;
        if (edges == EdgeTop || edges == EdgeBottom)
            return Qt::SizeVerCursor;
        return locked ? Qt::ArrowCursor : Qt::OpenHandCursor;
    }

    bool nativeEvent(const QByteArray &eventType, void *message, qintptr *result) override
    {
        if (layer == WidgetLayer::Desktop && eventType == QByteArrayLiteral("windows_generic_MSG")) {
            const auto *msg = static_cast<const MSG *>(message);
            if (msg->message == WM_WINDOWPOSCHANGING) {
                auto *pos = reinterpret_cast<WINDOWPOS *>(msg->lParam);
                pos->hwndInsertAfter = HWND_BOTTOM;
                pos->flags = (pos->flags & ~SWP_NOZORDER) | SWP_NOACTIVATE;
            }
        }
        return QWidget::nativeEvent(eventType, message, result);
    }

    void showEvent(QShowEvent *event) override
    {
        QWidget::showEvent(event);
        setCursor(locked ? Qt::ArrowCursor : Qt::OpenHandCursor);
        applyNativeWindowLayer();
        if (internalWinId())
            setPillCaptureExcluded(internalWinId(), captureExcluded);
    }

    void enterEvent(QEnterEvent *event) override
    {
        hovered = true;
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        hovered = false;
        if (!dragging && !resizing)
            setCursor(locked ? Qt::ArrowCursor : Qt::OpenHandCursor);
        update();
        QWidget::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && !locked) {
            const int edges = hitTestEdges(event->position());
            if (edges != EdgeNone) {
                resizing = true;
                resizeEdges = edges;
                resizeStartGlobal = event->globalPosition().toPoint();
                resizeStartGeom = geometry();
                setCursor(cursorForEdges(edges));
                event->accept();
                return;
            }
            dragging = true;
            dragOffset = event->globalPosition().toPoint() - frameGeometry().topLeft();
            setCursor(Qt::ClosedHandCursor);
            event->accept();
            return;
        }
        QWidget::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (resizing && event->buttons().testFlag(Qt::LeftButton)) {
            const QPoint delta = event->globalPosition().toPoint() - resizeStartGlobal;
            int left = resizeStartGeom.left();
            int right = resizeStartGeom.right();
            int top = resizeStartGeom.top();
            int bottom = resizeStartGeom.bottom();
            const int minFullW = minContent.width() + 2 * shadowPad;
            const int maxFullW = maxContent.width() + 2 * shadowPad;
            const int minFullH = minContent.height() + 2 * shadowPad;
            const int maxFullH = maxContent.height() + 2 * shadowPad;

            if (resizeEdges & EdgeLeft) {
                left = resizeStartGeom.left() + delta.x();
                const int w = right - left + 1;
                if (w < minFullW)
                    left = right - minFullW + 1;
                else if (w > maxFullW)
                    left = right - maxFullW + 1;
            } else if (resizeEdges & EdgeRight) {
                right = resizeStartGeom.right() + delta.x();
                const int w = right - left + 1;
                if (w < minFullW)
                    right = left + minFullW - 1;
                else if (w > maxFullW)
                    right = left + maxFullW - 1;
            }
            if (resizeEdges & EdgeTop) {
                top = resizeStartGeom.top() + delta.y();
                const int h = bottom - top + 1;
                if (h < minFullH)
                    top = bottom - minFullH + 1;
                else if (h > maxFullH)
                    top = bottom - maxFullH + 1;
            } else if (resizeEdges & EdgeBottom) {
                bottom = resizeStartGeom.bottom() + delta.y();
                const int h = bottom - top + 1;
                if (h < minFullH)
                    bottom = top + minFullH - 1;
                else if (h > maxFullH)
                    bottom = top + maxFullH - 1;
            }

            const QSize nextContent(qBound(minContent.width(), (right - left + 1) - 2 * shadowPad, maxContent.width()),
                                    qBound(minContent.height(), (bottom - top + 1) - 2 * shadowPad, maxContent.height()));
            customContent = nextContent;
            setFixedSize(nextContent.width() + 2 * shadowPad, nextContent.height() + 2 * shadowPad);
            move(left, top);
            update();
            event->accept();
            return;
        }
        if (dragging && event->buttons().testFlag(Qt::LeftButton)) {
            move(event->globalPosition().toPoint() - dragOffset);
            event->accept();
            return;
        }
        if (!locked && resizable)
            setCursor(cursorForEdges(hitTestEdges(event->position())));
        QWidget::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton && resizing) {
            resizing = false;
            resizeEdges = EdgeNone;
            setCursor(cursorForEdges(hitTestEdges(event->position())));
            if (resized)
                resized(customContent, pos());
            update();
            event->accept();
            return;
        }
        if (event->button() == Qt::LeftButton && dragging) {
            dragging = false;
            setCursor(locked ? Qt::ArrowCursor : Qt::OpenHandCursor);
            if (moved)
                moved(pos());
            event->accept();
            return;
        }
        QWidget::mouseReleaseEvent(event);
    }

    void contextMenuEvent(QContextMenuEvent *event) override
    {
        QMenu menu(this);
        menu.setStyleSheet(QStringLiteral(
            "QMenu { background: %1; color: %2; border: 1px solid %3; border-radius: 10px; padding: 6px; }"
            "QMenu::item { padding: 6px 14px; border-radius: 6px; }"
            "QMenu::item:selected { background: %4; }"
            "QMenu::separator { height: 1px; background: %3; margin: 4px 8px; }")
            .arg(theme.shell.name(), theme.foreground.name(), theme.outline.name(), theme.quick.name()));
        auto *lockAction = menu.addAction(QStringLiteral("Lock position"));
        lockAction->setCheckable(true);
        lockAction->setChecked(locked);
        QObject::connect(lockAction, &QAction::triggered, this, [this] {
            if (toggleLockRequested)
                toggleLockRequested();
        });

        auto *layerMenu = menu.addMenu(QStringLiteral("Overlay level"));
        layerMenu->setStyleSheet(menu.styleSheet());
        auto *layerGroup = new QActionGroup(layerMenu);
        const std::array<std::pair<WidgetLayer, const char *>, 3> layerChoices{{
            {WidgetLayer::Desktop, "On desktop (behind windows)"},
            {WidgetLayer::AboveWindows, "Above windows"},
            {WidgetLayer::GameOverlay, "On top of everything (Game overlay)"}
        }};
        for (const auto &[mode, label] : layerChoices) {
            auto *act = layerMenu->addAction(QString::fromLatin1(label));
            act->setCheckable(true);
            act->setChecked(layer == mode);
            layerGroup->addAction(act);
            QObject::connect(act, &QAction::triggered, this, [this, mode] {
                if (layerRequested)
                    layerRequested(mode);
            });
        }

        auto *backdropMenu = menu.addMenu(QStringLiteral("Background style"));
        backdropMenu->setStyleSheet(menu.styleSheet());
        auto *backdropGroup = new QActionGroup(backdropMenu);
        const std::array<std::pair<WidgetBackdrop, const char *>, 4> backdropChoices{{
            {WidgetBackdrop::Solid, "Solid card"},
            {WidgetBackdrop::Translucent, "Translucent"},
            {WidgetBackdrop::Minimal, "Minimal"},
            {WidgetBackdrop::Transparent, "Transparent"}
        }};
        for (const auto &[style, label] : backdropChoices) {
            auto *act = backdropMenu->addAction(QString::fromLatin1(label));
            act->setCheckable(true);
            act->setChecked(backdrop == style);
            backdropGroup->addAction(act);
            QObject::connect(act, &QAction::triggered, this, [this, style] {
                if (backdropRequested)
                    backdropRequested(style);
            });
        }

        if (hasMonitorStyleMenu) {
            auto *styleMenu = menu.addMenu(QStringLiteral("Display style"));
            styleMenu->setStyleSheet(menu.styleSheet());
            auto *styleGroup = new QActionGroup(styleMenu);
            const std::array<std::pair<SystemMonitorStyle, const char *>, 4> styleChoices{{
                {SystemMonitorStyle::Bars, "Bars"},
                {SystemMonitorStyle::Rings, "Pie & rings"},
                {SystemMonitorStyle::Line, "Line graph"},
                {SystemMonitorStyle::MinimalText, "Minimal text"}
            }};
            for (const auto &[style, label] : styleChoices) {
                auto *act = styleMenu->addAction(QString::fromLatin1(label));
                act->setCheckable(true);
                act->setChecked(menuMonitorStyle == style);
                styleGroup->addAction(act);
                QObject::connect(act, &QAction::triggered, this, [this, style] {
                    if (monitorStyleRequested)
                        monitorStyleRequested(style);
                });
            }
        }

        if (resizable && customContent.isValid()) {
            menu.addAction(QStringLiteral("Reset size"), this, [this] {
                if (resetSizeRequested)
                    resetSizeRequested();
            });
        }
        menu.addAction(QStringLiteral("Reset position"), this, [this] {
            if (resetPositionRequested)
                resetPositionRequested();
        });
        menu.addSeparator();
        menu.addAction(QStringLiteral("Customize widget…"), this, [this] {
            if (customizeRequested)
                customizeRequested();
        });
        menu.addAction(QStringLiteral("Remove from desktop"), this, [this] {
            if (removeRequested)
                removeRequested();
        });
        menu.exec(event->globalPos());
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        painter.fillRect(rect(), Qt::transparent);
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::Antialiasing);

        const QRectF box = QRectF(rect()).adjusted(shadowPad, shadowPad, -shadowPad, -shadowPad);
        const qreal radius = compact ? qMin(20.0, box.height() / 2.0) : 22.0;

        if (backdrop == WidgetBackdrop::Solid || backdrop == WidgetBackdrop::Translucent) {
            for (int layerIdx = 7; layerIdx >= 1; layerIdx -= 2) {
                const qreal spread = layerIdx * 0.9;
                const int alpha = theme.dark ? 8 : 6;
                drawRounded(painter, box.adjusted(-spread, -spread + 2.0, spread, spread + 2.0),
                            QColor(0, 0, 0, alpha), radius + spread);
            }
            QColor fill = theme.shell;
            QColor border = theme.outline;
            if (backdrop == WidgetBackdrop::Translucent) {
                fill.setAlpha(theme.dark ? 204 : 212);
                border.setAlpha(theme.dark ? 185 : 195);
            }
            drawRounded(painter, box, fill, radius, border);
        } else if (backdrop == WidgetBackdrop::Minimal) {
            // Minimal backdrop: keep a subtle hit target and hover frame so it remains easy to drag/resize.
            QColor fill = theme.shell;
            fill.setAlpha(hovered || dragging || resizing ? (theme.dark ? 110 : 120) : 14);
            QColor border = theme.outline;
            border.setAlpha(hovered || dragging || resizing ? 150 : 0);
            drawRounded(painter, box, fill, radius, border.alpha() > 0 ? border : QColor());
        } else {
            // Transparent backdrop: completely invisible at rest; keep a 1-alpha hit target while unlocked so it stays draggable.
            if (!locked) {
                const bool activeHandle = hovered || dragging || resizing;
                QColor fill(0, 0, 0, activeHandle ? 24 : 1);
                QColor border = theme.outline;
                border.setAlpha(activeHandle ? 120 : 0);
                drawRounded(painter, box, fill, radius, border.alpha() > 0 ? border : QColor());
            }
        }

        paintContent(painter, box);

        // Subtle corner resize grips when hovered or resizing an unlocked resizable widget.
        if (resizable && !locked && (hovered || resizing)) {
            QColor grip = theme.subtle;
            grip.setAlpha(resizing ? 210 : 145);
            painter.setPen(QPen(grip, 1.6, Qt::SolidLine, Qt::RoundCap));
            painter.setBrush(Qt::NoBrush);
            const qreal inset = 7.0;
            const qreal len = 7.0;
            // Bottom-right corner grip
            painter.drawLine(QPointF(box.right() - inset - len, box.bottom() - inset),
                             QPointF(box.right() - inset, box.bottom() - inset));
            painter.drawLine(QPointF(box.right() - inset, box.bottom() - inset - len),
                             QPointF(box.right() - inset, box.bottom() - inset));
            // Bottom-left corner grip
            painter.drawLine(QPointF(box.left() + inset, box.bottom() - inset),
                             QPointF(box.left() + inset + len, box.bottom() - inset));
            painter.drawLine(QPointF(box.left() + inset, box.bottom() - inset - len),
                             QPointF(box.left() + inset, box.bottom() - inset));
        }
    }

    QString widgetId;
    DesktopWidgetTheme theme;
    WidgetBackdrop backdrop = WidgetBackdrop::Solid;
    WidgetLayer layer = WidgetLayer::AboveWindows;
    bool locked = false;
    bool captureExcluded = false;
    bool compact = false;
    bool hovered = false;
    bool dragging = false;
    QPoint dragOffset;
    bool resizable = false;
    bool resizing = false;
    int resizeEdges = EdgeNone;
    QPoint resizeStartGlobal;
    QRect resizeStartGeom;
    QSize minContent{140, 52};
    QSize maxContent{720, 340};
    QSize customContent;
    bool hasMonitorStyleMenu = false;
    SystemMonitorStyle menuMonitorStyle = SystemMonitorStyle::Bars;
};

class SystemMonitorOverlay final : public DesktopOverlayBase {
public:
    explicit SystemMonitorOverlay(const DesktopWidgetTheme &theme)
        : DesktopOverlayBase(DesktopWidgets::systemMonitorId, QStringLiteral("System Monitor"), theme)
    {
        setObjectName(QStringLiteral("SystemMonitorWidget"));
        setAccessibleName(QStringLiteral("System Monitor desktop widget"));
        updateGeometryAndPaint();
    }

    void setMetrics(bool cpu, bool cpuTemp, bool ram, bool gpu, bool gpuTemp, bool vram, bool net, bool fps)
    {
        showCpu = cpu;
        showCpuTemp = cpuTemp;
        showRam = ram;
        showGpu = gpu;
        showGpuTemp = gpuTemp;
        showVram = vram;
        showNet = net;
        showFps = fps;
        updateToolTip();
        updateGeometryAndPaint();
    }

    void setDisplayStyle(SystemMonitorStyle next)
    {
        displayStyle = next;
        setMonitorStyleForMenu(next, true);
        updateGeometryAndPaint();
    }

    SystemMonitorStyle currentDisplayStyle() const { return displayStyle; }

    void pushSample(const SystemMonitorSample &next)
    {
        sample = next;
        const auto record = [](QVector<int> &series, int value) {
            if (value < 0)
                return;
            series.append(qBound(0, value, 100));
            while (series.size() > 36)
                series.removeFirst();
        };
        record(cpuHistory, next.cpuPercent);
        record(ramHistory, next.ramPercent);
        if (next.gpuAvailable)
            record(gpuHistory, next.gpuPercent);
        if (next.vramAvailable)
            record(vramHistory, next.vramPercent);
        updateToolTip();
        updateGeometryAndPaint();
    }

protected:
    QSize contentSize() const override
    {
        if (compact) {
            const auto slotsList = buildCompactSlots();
            int totalW = 24;
            const QFont labelFont = uiFont(10, QFont::DemiBold);
            const QFont valueFont = uiFont(12, QFont::Bold);
            const QFontMetrics lm(labelFont);
            const QFontMetrics vm(valueFont);
            for (int i = 0; i < slotsList.size(); ++i) {
                const auto &s = slotsList[i];
                int w = 14;
                if (!s.label.isEmpty())
                    w += lm.horizontalAdvance(s.label) + 6;
                w += vm.horizontalAdvance(s.value) + 12;
                totalW += qMax(72, w);
            }
            return {qMax(150, totalW), 44};
        }
        const int metricCount = qMax(1, barRowCount());
        const int telemetryRows = int(showNet) + int(showFps);
        const int extraSep = telemetryRows > 0 ? 8 : 0;
        if (displayStyle == SystemMonitorStyle::Rings) {
            const int cols = metricCount == 1 ? 1 : 2;
            const int gridRows = (metricCount + cols - 1) / cols;
            const int w = cols == 1 ? 176 : 286;
            const int h = 42 + gridRows * 96 + telemetryRows * 28 + extraSep + 8;
            return {w, h};
        }
        if (displayStyle == SystemMonitorStyle::Line) {
            const int h = 42 + metricCount * 62 + telemetryRows * 28 + extraSep + 8;
            return {296, h};
        }
        if (displayStyle == SystemMonitorStyle::MinimalText) {
            const int h = 40 + metricCount * 26 + telemetryRows * 26 + extraSep + 8;
            return {264, h};
        }
        const int totalH = 42 + metricCount * 44 + telemetryRows * 30 + (telemetryRows > 0 ? 6 : 0) + 8;
        return {286, totalH};
    }

    void paintContent(QPainter &painter, const QRectF &box) override
    {
        if (compact) {
            const auto slotsList = buildCompactSlots();
            const QFont labelFont = uiFont(10, QFont::DemiBold);
            const QFont valueFont = uiFont(12, QFont::Bold);
            const QFontMetrics lm(labelFont);
            const QFontMetrics vm(valueFont);
            QVector<qreal> widths;
            qreal sumW = 0.0;
            for (const auto &s : slotsList) {
                qreal w = 14.0 + (s.label.isEmpty() ? 0.0 : lm.horizontalAdvance(s.label) + 6.0) +
                    vm.horizontalAdvance(s.value) + 12.0;
                w = qMax<qreal>(72.0, w);
                widths.append(w);
                sumW += w;
            }
            const qreal avail = box.width() - 24.0;
            const qreal scale = sumW > 0.0 ? avail / sumW : 1.0;
            qreal x = box.left() + 12.0;
            for (int i = 0; i < slotsList.size(); ++i) {
                const auto &s = slotsList[i];
                const qreal slotW = widths[i] * scale;
                painter.setPen(Qt::NoPen);
                painter.setBrush(s.dotColor);
                painter.drawEllipse(QPointF(x + 6.0, box.center().y()), 3.5, 3.5);
                qreal curX = x + 15.0;
                if (!s.label.isEmpty()) {
                    const qreal lw = lm.horizontalAdvance(s.label) + 4.0;
                    painter.setFont(labelFont);
                    drawOverlayText(painter, QRectF(curX, box.top(), lw, box.height()),
                                    Qt::AlignLeft | Qt::AlignVCenter, s.label, theme.subtle);
                    curX += lw + 2.0;
                }
                painter.setFont(valueFont);
                drawOverlayText(painter, QRectF(curX, box.top(), qMax(10.0, x + slotW - curX - 8.0), box.height()),
                                Qt::AlignRight | Qt::AlignVCenter, s.value, s.valueColor);
                if (i + 1 < slotsList.size()) {
                    painter.setPen(QPen(theme.outline, 1));
                    const qreal sepX = x + slotW - 1.0;
                    painter.drawLine(QPointF(sepX, box.top() + 11.0), QPointF(sepX, box.bottom() - 11.0));
                }
                x += slotW;
            }
            return;
        }

        const qreal inset = 16.0;
        const QRectF headerRect(box.left() + inset, box.top() + 12.0, box.width() - 2 * inset, 20.0);
        painter.setFont(uiFont(12, QFont::Bold));
        drawOverlayText(painter, headerRect, Qt::AlignLeft | Qt::AlignVCenter,
                        QStringLiteral("System Monitor"), theme.foreground);
        QString badge;
        if (layer == WidgetLayer::GameOverlay)
            badge = locked ? QStringLiteral("Game HUD · Locked") : QStringLiteral("Game HUD");
        else if (locked)
            badge = QStringLiteral("Locked");
        else if (layer == WidgetLayer::Desktop)
            badge = QStringLiteral("Desktop");
        if (!badge.isEmpty()) {
            painter.setFont(uiFont(10, QFont::DemiBold));
            drawOverlayText(painter, headerRect, Qt::AlignRight | Qt::AlignVCenter, badge, theme.subtle);
        }

        struct MetricItem {
            QString name;
            QString detail;
            QString shortDetail;
            QString readout;
            QColor readoutColor;
            int percent;
            QColor barAccent;
            const QVector<int> *history;
        };
        QVector<MetricItem> items;
        if (showCpu || showCpuTemp) {
            QString readout;
            QString shortSub;
            if (showCpu && showCpuTemp) {
                const QString pct = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
                readout = sample.cpuTempC >= 0 ? QStringLiteral("%1 · %2°C").arg(pct).arg(sample.cpuTempC)
                                               : QStringLiteral("%1 · --°C").arg(pct);
                shortSub = sample.cpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.cpuTempC) : QStringLiteral("--°C");
            } else if (showCpu) {
                readout = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
                shortSub = QStringLiteral("Load");
            } else {
                readout = sample.cpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.cpuTempC) : QStringLiteral("--°C");
                shortSub = readout;
            }
            const int pctVal = showCpu ? sample.cpuPercent
                                       : (sample.cpuTempC >= 0 ? qBound(0, sample.cpuTempC, 100) : -1);
            const QColor accent = showCpu ? (sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle)
                                          : (sample.cpuTempC >= 0 ? tempColor(sample.cpuTempC) : theme.subtle);
            const QColor ink = (showCpuTemp && sample.cpuTempC >= 80) ? tempColor(sample.cpuTempC)
                               : (pctVal >= 0 ? theme.foreground : theme.subtle);
            items.append({QStringLiteral("CPU"),
                          showCpu ? QStringLiteral("Processor") : QStringLiteral("Temperature"),
                          shortSub, readout, ink, pctVal, accent, showCpu ? &cpuHistory : nullptr});
        }
        if (showRam) {
            const auto ramDetail = sample.ramTotalGb > 0.0
                ? QStringLiteral("%1 / %2 GB").arg(sample.ramUsedGb, 0, 'f', 1).arg(sample.ramTotalGb, 0, 'f', 1)
                : QStringLiteral("Memory");
            const auto ramShort = sample.ramTotalGb > 0.0
                ? QStringLiteral("%1 GB").arg(sample.ramUsedGb, 0, 'f', 1) : QStringLiteral("Memory");
            const QString readout = sample.ramPercent >= 0 ? QStringLiteral("%1%").arg(sample.ramPercent) : QStringLiteral("N/A");
            items.append({QStringLiteral("RAM"), ramDetail, ramShort, readout,
                          sample.ramPercent >= 0 ? theme.foreground : theme.subtle,
                          sample.ramPercent,
                          sample.ramPercent >= 0 ? loadColor(sample.ramPercent) : theme.subtle,
                          &ramHistory});
        }
        if (showGpu || showGpuTemp) {
            const auto gpuDetail = !sample.gpuName.isEmpty() ? sample.gpuName : QStringLiteral("Graphics");
            QString readout;
            QString shortSub;
            if (showGpu && showGpuTemp) {
                const QString pct = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("—");
                readout = sample.gpuTempC >= 0 ? QStringLiteral("%1 · %2°C").arg(pct).arg(sample.gpuTempC) : pct;
                shortSub = sample.gpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.gpuTempC) : QStringLiteral("GPU");
            } else if (showGpu) {
                readout = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("N/A");
                shortSub = QStringLiteral("Load");
            } else {
                readout = sample.gpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.gpuTempC) : QStringLiteral("N/A");
                shortSub = readout;
            }
            const int pctVal = showGpu ? (sample.gpuAvailable ? sample.gpuPercent : -1)
                                       : (sample.gpuTempC >= 0 ? qBound(0, sample.gpuTempC, 100) : -1);
            const QColor accent = showGpu ? (sample.gpuAvailable ? loadColor(sample.gpuPercent) : theme.subtle)
                                          : (sample.gpuTempC >= 0 ? tempColor(sample.gpuTempC) : theme.subtle);
            const QColor ink = (showGpuTemp && sample.gpuTempC >= 80) ? tempColor(sample.gpuTempC)
                               : (pctVal >= 0 ? theme.foreground : theme.subtle);
            items.append({QStringLiteral("GPU"), gpuDetail, shortSub, readout, ink, pctVal, accent,
                          showGpu ? &gpuHistory : nullptr});
        }
        if (showVram) {
            const auto vramDetail = sample.vramAvailable && sample.vramTotalGb > 0.0
                ? QStringLiteral("%1 / %2 GB").arg(sample.vramUsedGb, 0, 'f', 1).arg(sample.vramTotalGb, 0, 'f', 1)
                : QStringLiteral("Dedicated memory");
            const auto vramShort = sample.vramAvailable && sample.vramTotalGb > 0.0
                ? QStringLiteral("%1 GB").arg(sample.vramUsedGb, 0, 'f', 1) : QStringLiteral("VRAM");
            const QString readout = sample.vramAvailable && sample.vramPercent >= 0
                ? QStringLiteral("%1%").arg(sample.vramPercent) : QStringLiteral("N/A");
            items.append({QStringLiteral("VRAM"), vramDetail, vramShort, readout,
                          sample.vramAvailable ? theme.foreground : theme.subtle,
                          sample.vramAvailable ? sample.vramPercent : -1,
                          sample.vramAvailable ? loadColor(sample.vramPercent) : theme.subtle,
                          &vramHistory});
        }
        if (items.isEmpty() && !showNet && !showFps) {
            items.append({QStringLiteral("CPU"), QStringLiteral("Processor"), QStringLiteral("Load"),
                          sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—"),
                          theme.foreground, sample.cpuPercent,
                          sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle, &cpuHistory});
        }

        qreal y = box.top() + 42.0;
        if (displayStyle == SystemMonitorStyle::Rings) {
            const int cols = items.size() == 1 ? 1 : 2;
            const qreal cellW = (box.width() - 2 * inset) / cols;
            const qreal cellH = 92.0;
            for (int idx = 0; idx < items.size(); ++idx) {
                const auto &item = items[idx];
                const int col = idx % cols;
                const int rowIdx = idx / cols;
                const QRectF cell(box.left() + inset + col * cellW, y + rowIdx * 96.0, cellW, cellH);
                const qreal diameter = 54.0;
                const QRectF ringRect(cell.center().x() - diameter / 2.0, cell.top() + 2.0, diameter, diameter);
                const qreal penW = 5.5;
                QColor trackCol = theme.track;
                if (backdrop == WidgetBackdrop::Transparent)
                    trackCol.setAlpha(155);
                painter.setBrush(Qt::NoBrush);
                painter.setPen(QPen(trackCol, penW, Qt::SolidLine, Qt::RoundCap));
                painter.drawArc(ringRect.adjusted(penW / 2, penW / 2, -penW / 2, -penW / 2), 0, 360 * 16);
                if (item.percent > 0) {
                    const int span = -qRound(qBound(0, item.percent, 100) * 3.6 * 16.0);
                    painter.setPen(QPen(item.barAccent, penW, Qt::SolidLine, Qt::RoundCap));
                    painter.drawArc(ringRect.adjusted(penW / 2, penW / 2, -penW / 2, -penW / 2), 90 * 16, span);
                }
                const QString centerText = item.percent >= 0 ? QStringLiteral("%1%").arg(item.percent) : QStringLiteral("—");
                painter.setFont(uiFont(12, QFont::Bold));
                drawOverlayText(painter, ringRect, Qt::AlignCenter, centerText, item.readoutColor);
                painter.setFont(uiFont(11, QFont::Bold));
                drawOverlayText(painter, QRectF(cell.left(), ringRect.bottom() + 4.0, cell.width(), 15.0),
                                Qt::AlignCenter, item.name, theme.foreground);
                painter.setFont(uiFont(10));
                drawOverlayText(painter, QRectF(cell.left(), ringRect.bottom() + 19.0, cell.width(), 14.0),
                                Qt::AlignCenter, item.shortDetail, theme.subtle);
            }
            const int gridRows = (int(items.size()) + cols - 1) / cols;
            y += gridRows * 96.0;
        } else if (displayStyle == SystemMonitorStyle::Line) {
            for (const auto &item : items) {
                const QRectF rowRect(box.left() + inset, y, box.width() - 2 * inset, 56.0);
                painter.setFont(uiFont(12, QFont::Bold));
                const int nameW = qMax(42, QFontMetrics(painter.font()).horizontalAdvance(item.name) + 6);
                drawOverlayText(painter, QRectF(rowRect.left(), rowRect.top(), nameW, 18.0),
                                Qt::AlignLeft | Qt::AlignVCenter, item.name, theme.foreground);
                const int valW = QFontMetrics(painter.font()).horizontalAdvance(item.readout) + 4;
                drawOverlayText(painter, QRectF(rowRect.right() - valW, rowRect.top(), valW, 18.0),
                                Qt::AlignRight | Qt::AlignVCenter, item.readout, item.readoutColor);
                painter.setFont(uiFont(10));
                const qreal detailW = qMax<qreal>(0.0, rowRect.width() - nameW - valW - 8.0);
                const auto elidedDetail = QFontMetrics(painter.font()).elidedText(item.detail, Qt::ElideRight, qFloor(detailW));
                drawOverlayText(painter, QRectF(rowRect.left() + nameW + 2.0, rowRect.top() + 1.0, detailW, 17.0),
                                Qt::AlignLeft | Qt::AlignVCenter, elidedDetail, theme.subtle);

                const QRectF chart(rowRect.left(), rowRect.top() + 21.0, rowRect.width(), 32.0);
                QColor chartBg = theme.track;
                chartBg.setAlpha(backdrop == WidgetBackdrop::Transparent ? 85 : 140);
                drawRounded(painter, chart, chartBg, 6.0);
                QColor gridCol = theme.outline;
                gridCol.setAlpha(90);
                painter.setPen(QPen(gridCol, 1, Qt::DotLine));
                painter.drawLine(QPointF(chart.left() + 4.0, chart.center().y()),
                                 QPointF(chart.right() - 4.0, chart.center().y()));

                const QRectF plot = chart.adjusted(3.0, 4.0, -3.0, -3.0);
                QVector<int> pts;
                if (item.history && !item.history->isEmpty())
                    pts = *item.history;
                else if (item.percent >= 0)
                    pts.append(item.percent);
                if (pts.size() == 1)
                    pts.append(pts.first());
                if (pts.size() >= 2) {
                    QPainterPath linePath;
                    QPainterPath areaPath;
                    QPointF lastPt;
                    for (int i = 0; i < pts.size(); ++i) {
                        const qreal px = plot.left() + plot.width() * i / qMax(1, int(pts.size()) - 1);
                        const qreal py = plot.bottom() - plot.height() * qBound(0, pts[i], 100) / 100.0;
                        if (i == 0) {
                            linePath.moveTo(px, py);
                            areaPath.moveTo(px, plot.bottom());
                            areaPath.lineTo(px, py);
                        } else {
                            linePath.lineTo(px, py);
                            areaPath.lineTo(px, py);
                        }
                        lastPt = QPointF(px, py);
                    }
                    areaPath.lineTo(lastPt.x(), plot.bottom());
                    areaPath.closeSubpath();
                    QLinearGradient fillGrad(plot.topLeft(), plot.bottomLeft());
                    QColor topCol = item.barAccent;
                    topCol.setAlpha(92);
                    QColor botCol = item.barAccent;
                    botCol.setAlpha(8);
                    fillGrad.setColorAt(0.0, topCol);
                    fillGrad.setColorAt(1.0, botCol);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(fillGrad);
                    painter.drawPath(areaPath);

                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(item.barAccent, 1.8, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.drawPath(linePath);
                    painter.setPen(Qt::NoPen);
                    painter.setBrush(item.barAccent);
                    painter.drawEllipse(lastPt, 2.6, 2.6);
                }
                y += 62.0;
            }
        } else if (displayStyle == SystemMonitorStyle::MinimalText) {
            y = box.top() + 40.0;
            for (const auto &item : items) {
                const QRectF rowRect(box.left() + inset, y, box.width() - 2 * inset, 22.0);
                painter.setPen(Qt::NoPen);
                painter.setBrush(item.barAccent);
                painter.drawEllipse(QPointF(rowRect.left() + 4.0, rowRect.center().y()), 3.5, 3.5);
                painter.setFont(uiFont(11, QFont::Bold));
                drawOverlayText(painter, QRectF(rowRect.left() + 14.0, rowRect.top(), 46.0, rowRect.height()),
                                Qt::AlignLeft | Qt::AlignVCenter, item.name, theme.foreground);
                painter.setFont(uiFont(11, QFont::DemiBold));
                const QString combined = item.name == QStringLiteral("RAM") || item.name == QStringLiteral("VRAM")
                    ? QStringLiteral("%1 (%2)").arg(item.shortDetail, item.readout) : item.readout;
                drawOverlayText(painter, QRectF(rowRect.left() + 62.0, rowRect.top(), rowRect.width() - 62.0, rowRect.height()),
                                Qt::AlignRight | Qt::AlignVCenter, combined, item.readoutColor);
                y += 26.0;
            }
        } else {
            for (const auto &item : items) {
                const QRectF rowRect(box.left() + inset, y, box.width() - 2 * inset, 36.0);
                painter.setFont(uiFont(12, QFont::Bold));
                const int nameW = qMax(42, QFontMetrics(painter.font()).horizontalAdvance(item.name) + 6);
                drawOverlayText(painter, QRectF(rowRect.left(), rowRect.top(), nameW, 18.0),
                                Qt::AlignLeft | Qt::AlignVCenter, item.name, theme.foreground);

                const int valW = QFontMetrics(painter.font()).horizontalAdvance(item.readout) + 4;
                drawOverlayText(painter, QRectF(rowRect.right() - valW, rowRect.top(), valW, 18.0),
                                Qt::AlignRight | Qt::AlignVCenter, item.readout, item.readoutColor);

                painter.setFont(uiFont(10));
                const qreal detailW = qMax<qreal>(0.0, rowRect.width() - nameW - valW - 8.0);
                const auto elidedDetail = QFontMetrics(painter.font()).elidedText(item.detail, Qt::ElideRight, qFloor(detailW));
                drawOverlayText(painter, QRectF(rowRect.left() + nameW + 2.0, rowRect.top() + 1.0, detailW, 17.0),
                                Qt::AlignLeft | Qt::AlignVCenter, elidedDetail, theme.subtle);

                // Progress bar + mini live sparkline side by side.
                const qreal barY = rowRect.top() + 24.0;
                const bool hasSpark = item.history && item.history->size() >= 2;
                const qreal sparkW = hasSpark ? 54.0 : 0.0;
                const qreal barW = rowRect.width() - (hasSpark ? sparkW + 10.0 : 0.0);
                const QRectF track(rowRect.left(), barY, barW, 7.0);
                QColor trackCol = theme.track;
                if (backdrop == WidgetBackdrop::Transparent)
                    trackCol.setAlpha(150);
                drawRounded(painter, track, trackCol, 3.5);
                if (item.percent > 0) {
                    const qreal fillW = qMax<qreal>(6.0, track.width() * item.percent / 100.0);
                    drawRounded(painter, QRectF(track.left(), track.top(), qMin(track.width(), fillW), track.height()),
                                item.barAccent, 3.5);
                }
                if (hasSpark) {
                    const QRectF sparkRect(rowRect.right() - sparkW, rowRect.top() + 18.0, sparkW, 15.0);
                    QPainterPath spark;
                    const auto &pts = *item.history;
                    for (int i = 0; i < pts.size(); ++i) {
                        const qreal px = sparkRect.left() + sparkRect.width() * i / qMax(1, int(pts.size()) - 1);
                        const qreal py = sparkRect.bottom() - sparkRect.height() * pts[i] / 100.0;
                        if (i == 0)
                            spark.moveTo(px, py);
                        else
                            spark.lineTo(px, py);
                    }
                    painter.setBrush(Qt::NoBrush);
                    painter.setPen(QPen(item.barAccent, 1.4, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
                    painter.drawPath(spark);
                }
                y += 44.0;
            }
        }

        const qreal teleStep = displayStyle == SystemMonitorStyle::MinimalText ? 26.0
            : (displayStyle == SystemMonitorStyle::Bars ? 30.0 : 28.0);
        if (showNet || showFps) {
            if (!items.isEmpty()) {
                QColor lineCol = theme.outline;
                if (backdrop == WidgetBackdrop::Transparent)
                    lineCol.setAlpha(120);
                painter.setPen(QPen(lineCol, 1));
                painter.drawLine(QPointF(box.left() + inset, y - 2.0), QPointF(box.right() - inset, y - 2.0));
                y += 4.0;
            }
            if (showNet) {
                const QRectF netRow(box.left() + inset, y, box.width() - 2 * inset, 22.0);
                painter.setFont(uiFont(11, QFont::Bold));
                drawOverlayText(painter, QRectF(netRow.left(), netRow.top(), 38.0, netRow.height()),
                                Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("NET"), theme.foreground);
                const QString netText = sample.netAvailable
                    ? QStringLiteral("↓ %1  ↑ %2").arg(formatNetRate(sample.netDownBps, false),
                                                       formatNetRate(sample.netUpBps, false))
                    : QStringLiteral("Offline");
                painter.setFont(uiFont(11, QFont::DemiBold));
                drawOverlayText(painter, QRectF(netRow.left() + 40.0, netRow.top(), netRow.width() - 40.0, netRow.height()),
                                Qt::AlignRight | Qt::AlignVCenter, netText,
                                sample.netAvailable ? theme.foreground : theme.subtle);
                y += teleStep;
            }
            if (showFps) {
                const QRectF fpsRow(box.left() + inset, y, box.width() - 2 * inset, 22.0);
                painter.setFont(uiFont(11, QFont::Bold));
                drawOverlayText(painter, QRectF(fpsRow.left(), fpsRow.top(), 36.0, fpsRow.height()),
                                Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("FPS"), theme.foreground);
                QString fpsVal;
                QColor valColor = theme.subtle;
                if (sample.activeFps >= 0) {
                    fpsVal = QStringLiteral("%1 FPS").arg(sample.activeFps);
                    valColor = fpsColor(sample.activeFps);
                } else if (sample.fpsNeedsAdmin) {
                    fpsVal = QStringLiteral("Admin / RTSS");
                } else {
                    fpsVal = QStringLiteral("Idle");
                }
                painter.setFont(uiFont(12, QFont::Bold));
                const int valW = QFontMetrics(painter.font()).horizontalAdvance(fpsVal) + 4;
                drawOverlayText(painter, QRectF(fpsRow.right() - valW, fpsRow.top(), valW, fpsRow.height()),
                                Qt::AlignRight | Qt::AlignVCenter, fpsVal, valColor);
                if (!sample.activeFpsApp.isEmpty()) {
                    painter.setFont(uiFont(10));
                    const qreal appW = qMax<qreal>(0.0, fpsRow.width() - 38.0 - valW - 6.0);
                    const auto elided = QFontMetrics(painter.font()).elidedText(sample.activeFpsApp, Qt::ElideRight, qFloor(appW));
                    drawOverlayText(painter, QRectF(fpsRow.left() + 38.0, fpsRow.top(), appW, fpsRow.height()),
                                    Qt::AlignLeft | Qt::AlignVCenter, elided, theme.subtle);
                }
            }
        }
    }

private:
    struct CompactSlot {
        QString label;
        QString value;
        QColor dotColor;
        QColor valueColor;
    };

    QVector<CompactSlot> buildCompactSlots() const
    {
        QVector<CompactSlot> out;
        if (showCpu || showCpuTemp) {
            QString val;
            if (showCpu && showCpuTemp) {
                const QString pct = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
                val = sample.cpuTempC >= 0 ? QStringLiteral("%1 %2°C").arg(pct).arg(sample.cpuTempC) : pct;
            } else if (showCpu) {
                val = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
            } else {
                val = sample.cpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.cpuTempC) : QStringLiteral("—");
            }
            const QColor dot = showCpu ? (sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle)
                                       : (sample.cpuTempC >= 0 ? tempColor(sample.cpuTempC) : theme.subtle);
            out.append({QStringLiteral("CPU"), val, dot, theme.foreground});
        }
        if (showRam) {
            const QString val = sample.ramPercent >= 0 ? QStringLiteral("%1%").arg(sample.ramPercent) : QStringLiteral("—");
            out.append({QStringLiteral("RAM"), val,
                        sample.ramPercent >= 0 ? loadColor(sample.ramPercent) : theme.subtle, theme.foreground});
        }
        if (showGpu || showGpuTemp) {
            QString val;
            if (showGpu && showGpuTemp) {
                const QString pct = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("—");
                val = sample.gpuTempC >= 0 ? QStringLiteral("%1 %2°C").arg(pct).arg(sample.gpuTempC) : pct;
            } else if (showGpu) {
                val = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("—");
            } else {
                val = sample.gpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.gpuTempC) : QStringLiteral("—");
            }
            const QColor dot = showGpu ? (sample.gpuAvailable ? loadColor(sample.gpuPercent) : theme.subtle)
                                       : (sample.gpuTempC >= 0 ? tempColor(sample.gpuTempC) : theme.subtle);
            out.append({QStringLiteral("GPU"), val, dot, theme.foreground});
        }
        if (showVram) {
            const QString val = sample.vramAvailable
                ? QStringLiteral("%1G").arg(sample.vramUsedGb, 0, 'f', 1)
                : QStringLiteral("—");
            out.append({QStringLiteral("VRAM"), val,
                        sample.vramAvailable ? loadColor(sample.vramPercent) : theme.subtle, theme.foreground});
        }
        if (showNet) {
            const QString val = sample.netAvailable
                ? QStringLiteral("↓%1 ↑%2").arg(formatNetRate(sample.netDownBps, true),
                                                formatNetRate(sample.netUpBps, true))
                : QStringLiteral("Offline");
            out.append({QString(), val, sample.netAvailable ? healthyGreen : theme.subtle, theme.foreground});
        }
        if (showFps) {
            const QString val = sample.activeFps >= 0 ? QStringLiteral("%1").arg(sample.activeFps)
                : sample.fpsNeedsAdmin ? QStringLiteral("Admin") : QStringLiteral("—");
            const QColor col = sample.activeFps >= 0 ? fpsColor(sample.activeFps) : theme.subtle;
            out.append({QStringLiteral("FPS"), val, col, sample.activeFps >= 0 ? col : theme.subtle});
        }
        if (out.isEmpty()) {
            out.append({QStringLiteral("CPU"),
                        sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—"),
                        sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle, theme.foreground});
        }
        return out;
    }

    int barRowCount() const
    {
        return int(showCpu || showCpuTemp) + int(showRam) + int(showGpu || showGpuTemp) + int(showVram);
    }

    void updateToolTip()
    {
        QStringList notes;
        if (showFps && sample.activeFps < 0 && sample.fpsNeedsAdmin)
            notes.append(QStringLiteral("Run WinLook as Administrator (or run RTSS/Afterburner) to measure game FPS."));
        if (showCpuTemp && sample.cpuTempC < 0)
            notes.append(QStringLiteral("CPU temperature reads Windows thermal zones, MSI Afterburner, HWiNFO64 (Shared Memory), LibreHardwareMonitor, or AMD Ryzen Master (when run as Admin)."));
        setToolTip(notes.join(u'\n'));
    }

    SystemMonitorSample sample;
    SystemMonitorStyle displayStyle = SystemMonitorStyle::Bars;
    QVector<int> cpuHistory, ramHistory, gpuHistory, vramHistory;
    bool showCpu = true;
    bool showCpuTemp = true;
    bool showRam = true;
    bool showGpu = true;
    bool showGpuTemp = true;
    bool showVram = true;
    bool showNet = true;
    bool showFps = true;
};

class PeripheralBatteryOverlay final : public DesktopOverlayBase {
public:
    explicit PeripheralBatteryOverlay(const DesktopWidgetTheme &theme)
        : DesktopOverlayBase(DesktopWidgets::peripheralBatteryId, QStringLiteral("Peripheral Battery"), theme)
    {
        setObjectName(QStringLiteral("PeripheralBatteryWidget"));
        setAccessibleName(QStringLiteral("Peripheral Battery desktop widget"));
        updateGeometryAndPaint();
    }

    void setDevices(const QList<PeripheralBatteryInfo> &allDevices, bool includeDisconnected, int lowThreshold)
    {
        visible.clear();
        for (const auto &device : allDevices) {
            if (includeDisconnected || device.connected)
                visible.append(device);
        }
        threshold = lowThreshold;
        updateGeometryAndPaint();
    }

protected:
    QSize contentSize() const override
    {
        if (compact) {
            const int count = qBound(1, int(visible.size()), 4);
            if (visible.isEmpty())
                return {188, 44};
            return {count * 84 + 24, 44};
        }
        const int rows = qBound(1, int(visible.size()), 6);
        return {268, 42 + rows * 44 + 8};
    }

    void paintContent(QPainter &painter, const QRectF &box) override
    {
        const qreal dpr = devicePixelRatioF();
        if (compact) {
            if (visible.isEmpty()) {
                painter.setFont(uiFont(11, QFont::DemiBold));
                drawOverlayText(painter, box, Qt::AlignCenter, QStringLiteral("No peripherals"), theme.subtle);
                return;
            }
            const int count = qMin(4, int(visible.size()));
            const qreal innerLeft = box.left() + 12.0;
            const qreal slotW = (box.width() - 24.0) / count;
            painter.setFont(uiFont(12, QFont::Bold));
            for (int i = 0; i < count; ++i) {
                const auto &device = visible[i];
                const qreal x = innerLeft + i * slotW;
                const auto icon = renderSvgIcon(peripheralKindAsset(theme, device.kind), dpr, QSize(16, 16));
                const auto pct = device.percentLabel();
                const int pctW = QFontMetrics(painter.font()).horizontalAdvance(pct);
                const qreal groupW = 16.0 + 6.0 + pctW;
                const qreal startX = x + qMax(0.0, (slotW - groupW) / 2.0);
                painter.drawPixmap(QPointF(startX, box.center().y() - 8.0), icon);
                drawOverlayText(painter, QRectF(startX + 22.0, box.top(), pctW + 4.0, box.height()),
                                Qt::AlignLeft | Qt::AlignVCenter, pct, batteryFillFor(theme, device, threshold));
                if (i + 1 < count) {
                    painter.setPen(QPen(theme.outline, 1));
                    painter.drawLine(QPointF(x + slotW, box.top() + 11.0), QPointF(x + slotW, box.bottom() - 11.0));
                }
            }
            return;
        }

        const qreal inset = 16.0;
        const QRectF headerRect(box.left() + inset, box.top() + 12.0, box.width() - 2 * inset, 20.0);
        const auto headerIcon = renderSvgIcon(widgetAsset(theme, QStringLiteral("Battery")), dpr, QSize(16, 16));
        painter.drawPixmap(QPointF(headerRect.left(), headerRect.center().y() - 8.0), headerIcon);
        painter.setFont(uiFont(12, QFont::Bold));
        drawOverlayText(painter, headerRect.adjusted(22, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                        QStringLiteral("Peripheral Battery"), theme.foreground);
        if (locked) {
            painter.setFont(uiFont(10, QFont::DemiBold));
            drawOverlayText(painter, headerRect, Qt::AlignRight | Qt::AlignVCenter,
                            QStringLiteral("Locked"), theme.subtle);
        }

        if (visible.isEmpty()) {
            painter.setFont(uiFont(11));
            drawOverlayText(painter, QRectF(box.left() + inset, box.top() + 44.0, box.width() - 2 * inset, 32.0),
                            Qt::AlignLeft | Qt::AlignVCenter,
                            QStringLiteral("No battery-reporting peripherals"), theme.subtle);
            return;
        }

        qreal y = box.top() + 42.0;
        const int count = qMin(6, int(visible.size()));
        for (int i = 0; i < count; ++i) {
            const auto &device = visible[i];
            const QRectF rowRect(box.left() + inset, y, box.width() - 2 * inset, 36.0);
            const auto icon = renderSvgIcon(peripheralKindAsset(theme, device.kind), dpr, QSize(18, 18));
            painter.drawPixmap(QPointF(rowRect.left(), rowRect.center().y() - 9.0), icon);

            const qreal meterW = 48.0;
            const qreal textLeft = rowRect.left() + 26.0;
            const qreal textW = qMax<qreal>(0.0, rowRect.width() - 26.0 - meterW - 10.0);
            painter.setFont(uiFont(12, QFont::DemiBold));
            const auto name = QFontMetrics(painter.font()).elidedText(device.name, Qt::ElideRight, qFloor(textW));
            drawOverlayText(painter, QRectF(textLeft, rowRect.top(), textW, 18.0),
                            Qt::AlignLeft | Qt::AlignVCenter, name,
                            device.connected ? theme.foreground : theme.subtle);

            painter.setFont(uiFont(10));
            const auto status = QFontMetrics(painter.font()).elidedText(
                device.statusLabel(threshold), Qt::ElideRight, qFloor(textW));
            drawOverlayText(painter, QRectF(textLeft, rowRect.top() + 18.0, textW, 16.0),
                            Qt::AlignLeft | Qt::AlignVCenter, status, theme.subtle);

            painter.setFont(uiFont(12, QFont::Bold));
            drawOverlayText(painter, QRectF(rowRect.right() - meterW, rowRect.top(), meterW, 18.0),
                            Qt::AlignRight | Qt::AlignVCenter, device.percentLabel(),
                            device.connected ? theme.foreground : theme.subtle);

            const QRectF track(rowRect.right() - 44.0, rowRect.top() + 22.0, 44.0, 7.0);
            QColor trackCol = theme.track;
            if (backdrop == WidgetBackdrop::Transparent)
                trackCol.setAlpha(150);
            drawRounded(painter, track, trackCol, 3.5);
            if (device.percent >= 0) {
                const qreal fillW = qMax<qreal>(6.0, track.width() * qBound(0, device.percent, 100) / 100.0);
                drawRounded(painter, QRectF(track.left(), track.top(), qMin(track.width(), fillW), track.height()),
                            batteryFillFor(theme, device, threshold), 3.5);
            }
            y += 44.0;
        }
    }

private:
    QList<PeripheralBatteryInfo> visible;
    int threshold = 20;
};

class ClockOverlay final : public DesktopOverlayBase {
public:
    explicit ClockOverlay(const DesktopWidgetTheme &theme)
        : DesktopOverlayBase(DesktopWidgets::clockId, QStringLiteral("Clock"), theme)
    {
        setObjectName(QStringLiteral("DesktopClockWidget"));
        setAccessibleName(QStringLiteral("Clock desktop widget"));
        setResizable(true, QSize(140, 52), QSize(720, 340));
        updateGeometryAndPaint();
    }

    void setFormat(bool use24h, bool seconds, bool date)
    {
        hour24 = use24h;
        showSeconds = seconds;
        showDate = date;
        refreshTime(true);
    }

    void setFontFamily(const QString &family)
    {
        fontFamily = family.trimmed();
        updateGeometryAndPaint();
    }

    void refreshTime(bool force = false)
    {
        const auto now = QDateTime::currentDateTime();
        const auto nextTime = hour24
            ? now.toString(showSeconds ? QStringLiteral("HH:mm:ss") : QStringLiteral("HH:mm"))
            : now.toString(showSeconds ? QStringLiteral("h:mm:ss") : QStringLiteral("h:mm"));
        const auto nextPeriod = hour24 ? QString() : now.toString(QStringLiteral("AP"));
        const auto nextDate = showDate ? now.toString(QStringLiteral("dddd, MMM d")) : QString();
        if (!force && nextTime == timeText && nextPeriod == periodText && nextDate == dateText)
            return;
        timeText = nextTime;
        periodText = nextPeriod;
        dateText = nextDate;
        updateGeometryAndPaint();
    }

protected:
    QFont makeClockFont(int pixelSize, QFont::Weight weight) const
    {
        QFont font(fontFamily.isEmpty() ? QStringLiteral("Nunito") : fontFamily);
        font.setPixelSize(qMax(10, pixelSize));
        font.setWeight(weight);
        setCrispFontRendering(font);
        return font;
    }

    QSize contentSize() const override
    {
        if (customContent.isValid() && !customContent.isEmpty())
            return customContent;
        const QFont timeFont = makeClockFont(compact ? 24 : 38, QFont::Bold);
        const QFontMetrics tm(timeFont);
        int width = tm.horizontalAdvance(timeText) + 38;
        if (!periodText.isEmpty())
            width += QFontMetrics(makeClockFont(compact ? 11 : 14, QFont::DemiBold)).horizontalAdvance(periodText) + 6;
        if (showDate && !dateText.isEmpty())
            width = qMax(width, QFontMetrics(makeClockFont(compact ? 10 : 12, QFont::DemiBold)).horizontalAdvance(dateText) + 38);
        const int height = compact ? (showDate ? 64 : 46) : (showDate ? 96 : 68);
        return {qMax(compact ? 140 : 192, width), height};
    }

    void paintContent(QPainter &painter, const QRectF &box) override
    {
        const bool hasDate = showDate && !dateText.isEmpty();
        const qreal padX = qBound(12.0, box.width() * 0.08, 30.0);
        const qreal availW = qMax(40.0, box.width() - 2.0 * padX);
        const qreal availTimeH = hasDate ? box.height() * 0.56 : box.height() * 0.70;

        int timePx = compact ? 24 : 38;
        if (customContent.isValid() && !customContent.isEmpty()) {
            // Binary search largest pixel size that fits both box width and height without clipping.
            int lo = 14;
            int hi = qBound(24, qRound(availTimeH * 1.1), 180);
            while (lo < hi) {
                const int mid = (lo + hi + 1) / 2;
                const QFont tf = makeClockFont(mid, QFont::Bold);
                const QFontMetrics tm(tf);
                const int periodPx = qBound(10, qRound(mid * 0.34), 48);
                const int pw = periodText.isEmpty() ? 0 : QFontMetrics(makeClockFont(periodPx, QFont::DemiBold)).horizontalAdvance(periodText) + 6;
                if (tm.horizontalAdvance(timeText) + pw <= availW && tm.height() <= availTimeH * 1.08)
                    lo = mid;
                else
                    hi = mid - 1;
            }
            timePx = lo;
        }

        const int periodPx = qBound(10, qRound(timePx * 0.35), 48);
        int datePx = customContent.isValid() && !customContent.isEmpty()
            ? qBound(10, qRound(qMin(timePx * 0.30, box.height() * 0.19)), 36)
            : (compact ? 10 : 12);
        if (hasDate) {
            while (datePx > 9 && QFontMetrics(makeClockFont(datePx, QFont::DemiBold)).horizontalAdvance(dateText) > availW)
                --datePx;
        }

        const QFont timeFont = makeClockFont(timePx, QFont::Bold);
        const QFont periodFont = makeClockFont(periodPx, QFont::DemiBold);
        const QFont dateFont = makeClockFont(datePx, QFont::DemiBold);

        const int timeW = QFontMetrics(timeFont).horizontalAdvance(timeText);
        const int periodW = periodText.isEmpty() ? 0 : QFontMetrics(periodFont).horizontalAdvance(periodText) + 6;
        const int totalW = timeW + periodW;
        const qreal startX = box.center().x() - totalW / 2.0;

        const qreal timeH = hasDate ? box.height() * 0.58 : box.height();
        const qreal dateH = hasDate ? box.height() * 0.28 : 0.0;
        const qreal contentTop = hasDate ? box.center().y() - (timeH + dateH) / 2.0 : box.top();

        painter.setFont(timeFont);
        drawOverlayText(painter, QRectF(startX, contentTop, timeW, timeH),
                        Qt::AlignLeft | Qt::AlignVCenter, timeText, theme.foreground);

        if (!periodText.isEmpty()) {
            painter.setFont(periodFont);
            drawOverlayText(painter, QRectF(startX + timeW + 6.0, contentTop + qMax(2.0, timeH * 0.12), periodW, timeH * 0.78),
                            Qt::AlignLeft | Qt::AlignVCenter, periodText, theme.subtle);
        }

        if (hasDate) {
            const QRectF dateRect(box.left() + 10.0, contentTop + timeH - 2.0, box.width() - 20.0, dateH);
            painter.setFont(dateFont);
            drawOverlayText(painter, dateRect, Qt::AlignCenter, dateText, theme.subtle);
        }
    }

private:
    bool hour24 = false;
    bool showSeconds = false;
    bool showDate = true;
    QString fontFamily;
    QString timeText;
    QString periodText;
    QString dateText;
};
} // namespace

struct DesktopWidgets::State {
    DesktopWidgets *owner;
    QSettings &settings;
    DesktopWidgetTheme theme;
    // Lazy-initialized only while System Monitor widget is active; released when deactivated to save RAM.
    std::shared_ptr<WindowsSystemSampler> sampler;
    std::atomic_bool pollInFlight{false};
    SystemMonitorSample systemSample;
    QList<PeripheralBatteryInfo> peripherals;
    int peripheralLowThreshold = 20;
    bool hostVisible = false;
    bool suspended = false;
    bool captureExcluded = false;

    QTimer systemTimer;
    QTimer clockTimer;
    QTimer gameOverlayKeepAlive;
    QPointer<SystemMonitorOverlay> systemOverlay;
    QPointer<PeripheralBatteryOverlay> peripheralOverlay;
    QPointer<ClockOverlay> clockOverlay;

    State(DesktopWidgets *owner, QSettings &settings) : owner(owner), settings(settings) {}

    DesktopOverlayBase *overlayFor(const QString &id) const
    {
        if (id == systemMonitorId)
            return systemOverlay;
        if (id == peripheralBatteryId)
            return peripheralOverlay;
        if (id == clockId)
            return clockOverlay;
        return nullptr;
    }

    QPoint defaultOffsetFor(const QString &id, const QScreen *screen, const QSize &widgetSize) const
    {
        const QRect area = screen->availableGeometry();
        const int x = qMax(18, area.width() - widgetSize.width() - 22);
        int y = 78;
        if (id == clockId)
            y = 72;
        else if (id == systemMonitorId)
            y = 196;
        else if (id == peripheralBatteryId)
            y = 468;
        return {x, qBound(18, y, qMax(18, area.height() - widgetSize.height() - 18))};
    }

    void placeOverlay(DesktopOverlayBase *widget, QScreen *screen, QPoint localPos)
    {
        if (!widget || !screen)
            return;
        const QRect area = screen->availableGeometry();
        widget->setScreen(screen);
        const QPoint clamped(qBound(0, localPos.x(), qMax(0, area.width() - widget->width())),
                             qBound(0, localPos.y(), qMax(0, area.height() - widget->height())));
        widget->move(area.topLeft() + clamped);
    }

    void restorePosition(DesktopOverlayBase *widget)
    {
        if (!widget)
            return;
        const auto id = widget->id();
        const auto savedScreen = settings.value(widgetKey(id, QStringLiteral("Screen"))).toString();
        auto *screen = QGuiApplication::primaryScreen();
        for (auto *candidate : QGuiApplication::screens()) {
            if (candidate && candidate->name() == savedScreen) {
                screen = candidate;
                break;
            }
        }
        if (!screen)
            return;
        const auto posKey = widgetKey(id, QStringLiteral("Position/") + screen->name());
        const auto savedPos = settings.value(posKey);
        const QPoint local = savedPos.isValid() ? savedPos.toPoint() : defaultOffsetFor(id, screen, widget->size());
        placeOverlay(widget, screen, local);
    }

    void savePosition(DesktopOverlayBase *widget, QPoint globalTopLeft)
    {
        if (!widget)
            return;
        auto *screen = QGuiApplication::screenAt(widget->frameGeometry().center());
        if (!screen)
            screen = QGuiApplication::screenAt(globalTopLeft);
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        if (!screen)
            return;
        const QRect area = screen->availableGeometry();
        placeOverlay(widget, screen, globalTopLeft - area.topLeft());
        const auto id = widget->id();
        settings.setValue(widgetKey(id, QStringLiteral("Screen")), screen->name());
        settings.setValue(widgetKey(id, QStringLiteral("Position/") + screen->name()), widget->pos() - area.topLeft());
    }

    std::shared_ptr<WindowsSystemSampler> ensureSampler()
    {
        if (!sampler)
            sampler = std::make_shared<WindowsSystemSampler>();
        return sampler;
    }

    void pollSystemAsync()
    {
        if (pollInFlight.exchange(true))
            return;
        const bool wantCpuTemp = owner->showCpuTemp();
        const bool wantGpuTemp = owner->showGpuTemp();
        const bool wantVram = owner->showVram();
        const bool wantNet = owner->showNetwork();
        const bool wantFps = owner->showFps();
        auto sharedSampler = ensureSampler();
        QPointer<DesktopWidgets> guard(owner);
        QThreadPool::globalInstance()->start([this, guard, sharedSampler, wantCpuTemp, wantGpuTemp, wantVram, wantNet, wantFps] {
            const auto sample = sharedSampler->sample(wantCpuTemp, wantGpuTemp, wantVram, wantNet, wantFps);
            if (!guard)
                return;
            QMetaObject::invokeMethod(guard, [this, guard, sample] {
                if (!guard)
                    return;
                pollInFlight.store(false);
                systemSample = sample;
                if (systemOverlay)
                    systemOverlay->pushSample(systemSample);
            }, Qt::QueuedConnection);
        });
    }

    void wireCommon(DesktopOverlayBase *widget)
    {
        const auto id = widget->id();
        widget->setLocked(owner->isLocked(id));
        widget->setLayer(owner->layer(id));
        widget->setBackdrop(owner->backdrop(id));
        widget->setCompactMode(owner->isCompact(id));
        widget->setCaptureExcluded(captureExcluded);
        widget->moved = [this, widget](QPoint topLeft) { savePosition(widget, topLeft); };
        widget->resized = [this, widget, id](QSize content, QPoint topLeft) {
            if (id == clockId)
                settings.setValue(widgetKey(clockId, QStringLiteral("CustomSize")), content);
            savePosition(widget, topLeft);
            if (owner->stateChanged)
                owner->stateChanged();
        };
        widget->sizeChanged = [this, widget] { restorePosition(widget); };
        widget->toggleLockRequested = [this, id] {
            owner->setLocked(id, !owner->isLocked(id));
            if (owner->stateChanged)
                owner->stateChanged();
        };
        widget->layerRequested = [this, id](WidgetLayer mode) {
            owner->setLayer(id, mode);
            if (owner->stateChanged)
                owner->stateChanged();
        };
        widget->backdropRequested = [this, id](WidgetBackdrop style) {
            owner->setBackdrop(id, style);
            if (owner->stateChanged)
                owner->stateChanged();
        };
        widget->monitorStyleRequested = [this](SystemMonitorStyle style) {
            owner->setSystemMonitorStyle(style);
            if (owner->stateChanged)
                owner->stateChanged();
        };
        widget->resetPositionRequested = [this, id] { owner->resetPosition(id); };
        widget->resetSizeRequested = [this, id] {
            if (id == clockId)
                owner->resetClockSize();
        };
        widget->customizeRequested = [this, id] {
            if (owner->customizeRequested)
                owner->customizeRequested(id);
        };
        widget->removeRequested = [this, id] {
            owner->setActive(id, false);
            if (owner->stateChanged)
                owner->stateChanged();
        };
    }

    void syncTimers()
    {
        const bool sysActive = owner->isActive(systemMonitorId);
        const bool runSystem = !suspended && hostVisible && sysActive;
        systemTimer.setInterval(owner->systemMonitorIntervalMs());
        if (runSystem) {
            ensureSampler()->setFpsMonitoringEnabled(owner->showFps());
            if (!systemTimer.isActive()) {
                pollSystemAsync();
                systemTimer.start();
            }
        } else {
            systemTimer.stop();
            if (sampler) {
                sampler->setFpsMonitoringEnabled(false);
                if (!sysActive)
                    sampler.reset();
            }
        }

        const bool runClock = !suspended && hostVisible && owner->isActive(clockId);
        if (runClock) {
            if (clockOverlay)
                clockOverlay->refreshTime(true);
            if (!clockTimer.isActive())
                clockTimer.start();
        } else {
            clockTimer.stop();
        }

        bool anyGameOverlay = false;
        if (!suspended && hostVisible) {
            for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
                if (owner->isActive(id) && owner->layer(id) == WidgetLayer::GameOverlay)
                    anyGameOverlay = true;
            }
        }
        if (anyGameOverlay) {
            if (!gameOverlayKeepAlive.isActive())
                gameOverlayKeepAlive.start();
        } else {
            gameOverlayKeepAlive.stop();
        }
    }

    void syncOverlay(const QString &id)
    {
        const bool wantVisible = hostVisible && owner->isActive(id);
        auto *existing = overlayFor(id);
        if (!wantVisible) {
            if (existing) {
                existing->hide();
                existing->deleteLater();
                if (id == systemMonitorId)
                    systemOverlay.clear();
                else if (id == peripheralBatteryId)
                    peripheralOverlay.clear();
                else if (id == clockId)
                    clockOverlay.clear();
            }
            syncTimers();
            return;
        }
        if (!existing) {
            if (id == systemMonitorId) {
                systemOverlay = new SystemMonitorOverlay(theme);
                systemOverlay->setDisplayStyle(owner->systemMonitorStyle());
                systemOverlay->setMetrics(owner->showCpu(), owner->showCpuTemp(), owner->showRam(),
                                          owner->showGpu(), owner->showGpuTemp(), owner->showVram(),
                                          owner->showNetwork(), owner->showFps());
                systemOverlay->pushSample(systemSample);
                existing = systemOverlay;
            } else if (id == peripheralBatteryId) {
                peripheralOverlay = new PeripheralBatteryOverlay(theme);
                peripheralOverlay->setDevices(peripherals, owner->peripheralWidgetShowDisconnected(), peripheralLowThreshold);
                existing = peripheralOverlay;
                if (owner->peripheralRefreshRequested)
                    owner->peripheralRefreshRequested();
            } else if (id == clockId) {
                clockOverlay = new ClockOverlay(theme);
                clockOverlay->setFontFamily(owner->clockFontFamily());
                const auto savedSize = owner->clockCustomSize();
                if (savedSize.isValid() && !savedSize.isEmpty())
                    clockOverlay->setCustomContentSize(savedSize);
                clockOverlay->setFormat(owner->clock24Hour(), owner->clockShowSeconds(), owner->clockShowDate());
                existing = clockOverlay;
            }
            if (existing)
                wireCommon(existing);
        }
        if (existing) {
            restorePosition(existing);
            existing->show();
            existing->setLayer(owner->layer(id));
            existing->setCaptureExcluded(captureExcluded);
        }
        syncTimers();
    }
};

DesktopWidgets::DesktopWidgets(QSettings &settings, QObject *parent)
    : QObject(parent), state(std::make_unique<State>(this, settings))
{
    state->systemTimer.setTimerType(Qt::CoarseTimer);
    connect(&state->systemTimer, &QTimer::timeout, this, [this] {
        state->pollSystemAsync();
    });
    state->clockTimer.setInterval(1000);
    state->clockTimer.setTimerType(Qt::CoarseTimer);
    connect(&state->clockTimer, &QTimer::timeout, this, [this] {
        if (state->clockOverlay)
            state->clockOverlay->refreshTime(false);
    });
    state->gameOverlayKeepAlive.setInterval(1500);
    state->gameOverlayKeepAlive.setTimerType(Qt::CoarseTimer);
    connect(&state->gameOverlayKeepAlive, &QTimer::timeout, this, [this] {
        for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
            if (auto *widget = state->overlayFor(id))
                widget->reassertGameOverlay();
        }
    });
}

DesktopWidgets::~DesktopWidgets()
{
    state->systemTimer.stop();
    state->clockTimer.stop();
    state->gameOverlayKeepAlive.stop();
    if (state->sampler) {
        state->sampler->setFpsMonitoringEnabled(false);
        state->sampler.reset();
    }
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
        if (auto *widget = state->overlayFor(id))
            delete widget;
    }
}

QList<DesktopWidgetDescriptor> DesktopWidgets::catalog()
{
    return {
        {systemMonitorId, QStringLiteral("System Monitor"),
         QStringLiteral("Track CPU, RAM, GPU, temperatures, VRAM, network speed, and active game FPS on your desktop or over games.")},
        {peripheralBatteryId, QStringLiteral("Peripheral Battery"),
         QStringLiteral("Keep wireless headphones, mouse, keyboard, and controller battery status on your desktop.")},
        {clockId, QStringLiteral("Clock"),
         QStringLiteral("Add a resizable desktop clock with custom fonts, optional seconds, 24-hour time, and date.")}
    };
}

DesktopWidgetDescriptor DesktopWidgets::descriptor(const QString &id)
{
    for (const auto &item : catalog()) {
        if (item.id == id)
            return item;
    }
    return {id, QStringLiteral("Widget"), {}};
}

bool DesktopWidgets::isActive(const QString &id) const
{
    return state->settings.value(widgetKey(id, QStringLiteral("Active")), false).toBool();
}

bool DesktopWidgets::hasAnyActive() const
{
    return isActive(systemMonitorId) || isActive(peripheralBatteryId) || isActive(clockId);
}

void DesktopWidgets::setActive(const QString &id, bool active)
{
    state->settings.setValue(widgetKey(id, QStringLiteral("Active")), active);
    state->syncOverlay(id);
}

void DesktopWidgets::hideAll()
{
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
        state->settings.setValue(widgetKey(id, QStringLiteral("Active")), false);
        state->syncOverlay(id);
    }
}

bool DesktopWidgets::isLocked(const QString &id) const
{
    return state->settings.value(widgetKey(id, QStringLiteral("Locked")), false).toBool();
}

void DesktopWidgets::setLocked(const QString &id, bool locked)
{
    state->settings.setValue(widgetKey(id, QStringLiteral("Locked")), locked);
    if (auto *widget = state->overlayFor(id))
        widget->setLocked(locked);
}

WidgetLayer DesktopWidgets::layer(const QString &id) const
{
    const auto key = widgetKey(id, QStringLiteral("Layer"));
    if (state->settings.contains(key))
        return WidgetLayer(qBound(0, state->settings.value(key, 1).toInt(), 2));
    const bool legacyOnTop = state->settings.value(widgetKey(id, QStringLiteral("AlwaysOnTop")), true).toBool();
    return legacyOnTop ? WidgetLayer::AboveWindows : WidgetLayer::Desktop;
}

void DesktopWidgets::setLayer(const QString &id, WidgetLayer mode)
{
    state->settings.setValue(widgetKey(id, QStringLiteral("Layer")), int(mode));
    state->settings.setValue(widgetKey(id, QStringLiteral("AlwaysOnTop")), mode != WidgetLayer::Desktop);
    if (auto *widget = state->overlayFor(id))
        widget->setLayer(mode);
    state->syncTimers();
}

bool DesktopWidgets::isAlwaysOnTop(const QString &id) const
{
    return layer(id) != WidgetLayer::Desktop;
}

void DesktopWidgets::setAlwaysOnTop(const QString &id, bool onTop)
{
    setLayer(id, onTop ? WidgetLayer::AboveWindows : WidgetLayer::Desktop);
}

WidgetBackdrop DesktopWidgets::backdrop(const QString &id) const
{
    return WidgetBackdrop(qBound(0, state->settings.value(widgetKey(id, QStringLiteral("Backdrop")), 0).toInt(), 3));
}

void DesktopWidgets::setBackdrop(const QString &id, WidgetBackdrop style)
{
    state->settings.setValue(widgetKey(id, QStringLiteral("Backdrop")), int(style));
    if (auto *widget = state->overlayFor(id))
        widget->setBackdrop(style);
}

bool DesktopWidgets::isCompact(const QString &id) const
{
    return state->settings.value(widgetKey(id, QStringLiteral("Compact")), false).toBool();
}

void DesktopWidgets::setCompact(const QString &id, bool compact)
{
    state->settings.setValue(widgetKey(id, QStringLiteral("Compact")), compact);
    if (auto *widget = state->overlayFor(id))
        widget->setCompactMode(compact);
}

void DesktopWidgets::resetPosition(const QString &id)
{
    state->settings.remove(widgetKey(id, QStringLiteral("Screen")));
    state->settings.beginGroup(widgetKey(id, QStringLiteral("Position")));
    state->settings.remove(QString());
    state->settings.endGroup();
    if (auto *widget = state->overlayFor(id))
        state->restorePosition(widget);
}

bool DesktopWidgets::showCpu() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowCpu")), true).toBool();
}

void DesktopWidgets::setShowCpu(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowCpu")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showCpuTemp() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowCpuTemp")), true).toBool();
}

void DesktopWidgets::setShowCpuTemp(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowCpuTemp")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showRam() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowRam")), true).toBool();
}

void DesktopWidgets::setShowRam(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowRam")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showGpu() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowGpu")), true).toBool();
}

void DesktopWidgets::setShowGpu(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowGpu")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showGpuTemp() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowGpuTemp")), true).toBool();
}

void DesktopWidgets::setShowGpuTemp(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowGpuTemp")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showVram() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowVram")), true).toBool();
}

void DesktopWidgets::setShowVram(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowVram")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showNetwork() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowNetwork")), true).toBool();
}

void DesktopWidgets::setShowNetwork(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowNetwork")), show);
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

bool DesktopWidgets::showFps() const
{
    return state->settings.value(widgetKey(systemMonitorId, QStringLiteral("ShowFps")), true).toBool();
}

void DesktopWidgets::setShowFps(bool show)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("ShowFps")), show);
    state->syncTimers();
    if (state->systemOverlay)
        state->systemOverlay->setMetrics(showCpu(), showCpuTemp(), showRam(), showGpu(), showGpuTemp(), showVram(), showNetwork(), showFps());
}

int DesktopWidgets::systemMonitorIntervalMs() const
{
    return qBound(500, state->settings.value(widgetKey(systemMonitorId, QStringLiteral("IntervalMs")), 2000).toInt(), 10000);
}

void DesktopWidgets::setSystemMonitorIntervalMs(int ms)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("IntervalMs")), qBound(500, ms, 10000));
    state->syncTimers();
}

SystemMonitorStyle DesktopWidgets::systemMonitorStyle() const
{
    return SystemMonitorStyle(qBound(0, state->settings.value(widgetKey(systemMonitorId, QStringLiteral("Style")), 0).toInt(), 3));
}

void DesktopWidgets::setSystemMonitorStyle(SystemMonitorStyle style)
{
    state->settings.setValue(widgetKey(systemMonitorId, QStringLiteral("Style")), int(style));
    if (state->systemOverlay)
        state->systemOverlay->setDisplayStyle(style);
}

const SystemMonitorSample &DesktopWidgets::lastSystemSample() const
{
    return state->systemSample;
}

bool DesktopWidgets::peripheralWidgetShowDisconnected() const
{
    return state->settings.value(widgetKey(peripheralBatteryId, QStringLiteral("ShowDisconnected")), false).toBool();
}

void DesktopWidgets::setPeripheralWidgetShowDisconnected(bool show)
{
    state->settings.setValue(widgetKey(peripheralBatteryId, QStringLiteral("ShowDisconnected")), show);
    if (state->peripheralOverlay)
        state->peripheralOverlay->setDevices(state->peripherals, show, state->peripheralLowThreshold);
}

void DesktopWidgets::setPeripheralDevices(const QList<PeripheralBatteryInfo> &devices, int lowThreshold)
{
    state->peripherals = devices;
    state->peripheralLowThreshold = lowThreshold;
    if (state->peripheralOverlay)
        state->peripheralOverlay->setDevices(devices, peripheralWidgetShowDisconnected(), lowThreshold);
}

bool DesktopWidgets::clock24Hour() const
{
    return state->settings.value(widgetKey(clockId, QStringLiteral("Use24Hour")), false).toBool();
}

void DesktopWidgets::setClock24Hour(bool enabled)
{
    state->settings.setValue(widgetKey(clockId, QStringLiteral("Use24Hour")), enabled);
    if (state->clockOverlay)
        state->clockOverlay->setFormat(clock24Hour(), clockShowSeconds(), clockShowDate());
}

bool DesktopWidgets::clockShowSeconds() const
{
    return state->settings.value(widgetKey(clockId, QStringLiteral("ShowSeconds")), false).toBool();
}

void DesktopWidgets::setClockShowSeconds(bool enabled)
{
    state->settings.setValue(widgetKey(clockId, QStringLiteral("ShowSeconds")), enabled);
    if (state->clockOverlay)
        state->clockOverlay->setFormat(clock24Hour(), clockShowSeconds(), clockShowDate());
}

bool DesktopWidgets::clockShowDate() const
{
    return state->settings.value(widgetKey(clockId, QStringLiteral("ShowDate")), true).toBool();
}

void DesktopWidgets::setClockShowDate(bool enabled)
{
    state->settings.setValue(widgetKey(clockId, QStringLiteral("ShowDate")), enabled);
    if (state->clockOverlay)
        state->clockOverlay->setFormat(clock24Hour(), clockShowSeconds(), clockShowDate());
}

QString DesktopWidgets::clockFontFamily() const
{
    const auto family = state->settings.value(widgetKey(clockId, QStringLiteral("FontFamily")), QStringLiteral("Nunito")).toString().trimmed();
    return family.isEmpty() ? QStringLiteral("Nunito") : family;
}

void DesktopWidgets::setClockFontFamily(const QString &family)
{
    const auto normalized = family.trimmed().isEmpty() ? QStringLiteral("Nunito") : family.trimmed();
    state->settings.setValue(widgetKey(clockId, QStringLiteral("FontFamily")), normalized);
    if (state->clockOverlay)
        state->clockOverlay->setFontFamily(normalized);
}

QSize DesktopWidgets::clockCustomSize() const
{
    const auto value = state->settings.value(widgetKey(clockId, QStringLiteral("CustomSize")));
    return value.isValid() ? value.toSize() : QSize{};
}

void DesktopWidgets::setClockCustomSize(const QSize &size)
{
    if (size.isValid() && !size.isEmpty())
        state->settings.setValue(widgetKey(clockId, QStringLiteral("CustomSize")), size);
    else
        state->settings.remove(widgetKey(clockId, QStringLiteral("CustomSize")));
    if (state->clockOverlay)
        state->clockOverlay->setCustomContentSize(size);
}

void DesktopWidgets::resetClockSize()
{
    setClockCustomSize({});
}

void DesktopWidgets::setTheme(const DesktopWidgetTheme &theme)
{
    state->theme = theme;
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
        if (auto *widget = state->overlayFor(id))
            widget->applyTheme(theme);
    }
}

void DesktopWidgets::setCaptureExcluded(bool excluded)
{
    state->captureExcluded = excluded;
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
        if (auto *widget = state->overlayFor(id))
            widget->setCaptureExcluded(excluded);
    }
}

void DesktopWidgets::setHostVisible(bool visible)
{
    state->hostVisible = visible;
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId})
        state->syncOverlay(id);
}

void DesktopWidgets::setSuspended(bool suspended)
{
    state->suspended = suspended;
    state->syncTimers();
}

void DesktopWidgets::restoreScreens()
{
    for (const auto &id : {systemMonitorId, peripheralBatteryId, clockId}) {
        if (auto *widget = state->overlayFor(id))
            state->restorePosition(widget);
    }
}

QWidget *DesktopWidgets::overlayWidget(const QString &id) const
{
    return state->overlayFor(id);
}

void DesktopWidgets::injectSystemSampleForTest(const SystemMonitorSample &sample)
{
    state->systemSample = sample;
    if (state->systemOverlay)
        state->systemOverlay->pushSample(sample);
}

SystemMonitorSample DesktopWidgets::readSystemSampleOnce()
{
    WindowsSystemSampler probe;
    Sleep(80);
    return probe.sample(true, true, true, true, true);
}
