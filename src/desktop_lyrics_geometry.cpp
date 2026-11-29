#include "desktop_lyrics_geometry.h"

#include <QRegion>
#include <QScreen>
#include <QSet>

#include <windows.h>
#include <dwmapi.h>
#include <oleacc.h>
#include <wrl/client.h>

#include <climits>

namespace {
QRect rectangle(const RECT &bounds)
{
    return {bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top};
}

struct WindowScan {
    HWND overlay;
    HWND backing;
    QVector<QRect> bounds;
};

BOOL CALLBACK addWindow(HWND window, LPARAM parameter)
{
    auto &scan = *reinterpret_cast<WindowScan *>(parameter);
    if (window == scan.overlay || window == scan.backing || window == GetShellWindow()
        || !IsWindowVisible(window) || IsIconic(window))
        return TRUE;
    DWORD cloaked = 0;
    if (SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked)
        return TRUE;
    wchar_t name[80]{};
    GetClassNameW(window, name, 80);
    const QStringView windowClass(name);
    if (windowClass == u"Progman" || windowClass == u"WorkerW" || windowClass == u"Shell_TrayWnd"
        || windowClass == u"Shell_SecondaryTrayWnd" || windowClass == u"SysShadow")
        return TRUE;
    // Full-screen HUD surfaces can be transparent everywhere while sitting in the window list.
    const auto extendedStyle = GetWindowLongPtrW(window, GWL_EXSTYLE);
    constexpr auto overlayStyles = WS_EX_LAYERED | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if ((extendedStyle & overlayStyles) == overlayStyles && !(extendedStyle & WS_EX_APPWINDOW)
        && (GetWindowLongPtrW(window, GWL_STYLE) & WS_POPUP))
        return TRUE;
    RECT bounds{};
    if ((SUCCEEDED(DwmGetWindowAttribute(window, DWMWA_EXTENDED_FRAME_BOUNDS, &bounds, sizeof(bounds)))
         || GetWindowRect(window, &bounds)) && !IsRectEmpty(&bounds))
        scan.bounds.push_back(rectangle(bounds));
    return TRUE;
}

BOOL CALLBACK findIconView(HWND window, LPARAM parameter)
{
    const HWND view = FindWindowExW(window, nullptr, L"SHELLDLL_DefView", nullptr);
    const HWND icons = view ? FindWindowExW(view, nullptr, L"SysListView32", nullptr) : nullptr;
    if (!icons || !IsWindowVisible(icons))
        return TRUE;
    *reinterpret_cast<HWND *>(parameter) = icons;
    return FALSE;
}

struct MonitorScan {
    QString name;
    QRect bounds;
};

BOOL CALLBACK findMonitor(HMONITOR monitor, HDC, LPRECT, LPARAM parameter)
{
    auto &scan = *reinterpret_cast<MonitorScan *>(parameter);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!GetMonitorInfoW(monitor, &info) || QString::fromWCharArray(info.szDevice) != scan.name)
        return TRUE;
    scan.bounds = rectangle(info.rcMonitor);
    return FALSE;
}
}

QVector<QRect> desktopIconBounds()
{
    HWND icons = nullptr;
    EnumWindows(findIconView, reinterpret_cast<LPARAM>(&icons));
    QVector<QRect> bounds;
    if (!icons || FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return bounds;
    {
        using Microsoft::WRL::ComPtr;
        ComPtr<IAccessible> list;
        LONG count = 0;
        if (SUCCEEDED(AccessibleObjectFromWindow(icons, static_cast<DWORD>(OBJID_CLIENT), IID_IAccessible,
                                                reinterpret_cast<void **>(list.GetAddressOf())))
            && SUCCEEDED(list->get_accChildCount(&count)) && count > 0 && count <= 4096) {
            QVector<VARIANT> children(count);
            LONG returned = 0;
            if (SUCCEEDED(AccessibleChildren(list.Get(), 0, count, children.data(), &returned))) {
                for (LONG i = 0; i < returned; ++i) {
                    auto &child = children[i];
                    LONG x = 0, y = 0, width = 0, height = 0;
                    if (child.vt == VT_I4) {
                        list->accLocation(&x, &y, &width, &height, child);
                    } else if (child.vt == VT_DISPATCH && child.pdispVal) {
                        ComPtr<IAccessible> item;
                        if (SUCCEEDED(child.pdispVal->QueryInterface(IID_PPV_ARGS(&item)))) {
                            VARIANT self{};
                            self.vt = VT_I4;
                            self.lVal = CHILDID_SELF;
                            item->accLocation(&x, &y, &width, &height, self);
                        }
                    }
                    if (width > 0 && height > 0)
                        bounds.push_back({x, y, width, height});
                }
            }
            for (auto &child : children)
                VariantClear(&child);
        }
    }
    CoUninitialize();
    return bounds;
}

QVector<QRect> desktopWindowBounds(quintptr overlay, quintptr backing)
{
    WindowScan scan{reinterpret_cast<HWND>(overlay), reinterpret_cast<HWND>(backing), {}};
    EnumWindows(addWindow, reinterpret_cast<LPARAM>(&scan));
    return scan.bounds;
}

QVector<QRect> screenObstacles(const QScreen &screen, const QVector<QRect> &nativeBounds)
{
    MonitorScan monitor{screen.name(), {}};
    EnumDisplayMonitors(nullptr, nullptr, findMonitor, reinterpret_cast<LPARAM>(&monitor));
    if (monitor.bounds.isEmpty()) {
        const auto origin = screen.geometry().topLeft();
        monitor.bounds = QRect(origin, screen.geometry().size() * screen.devicePixelRatio());
    }
    QVector<QRect> obstacles;
    const auto ratio = screen.devicePixelRatio();
    for (const auto &native : nativeBounds) {
        const auto overlap = native.intersected(monitor.bounds);
        if (overlap.isEmpty())
            continue;
        const auto offset = overlap.topLeft() - monitor.bounds.topLeft();
        const QRectF logical(QPointF(screen.geometry().topLeft()) + QPointF(offset) / ratio,
                             QSizeF(overlap.size()) / ratio);
        obstacles.push_back(logical.toAlignedRect());
    }
    return obstacles;
}

LyricsPlacement fitLyrics(const QRect &workArea, const QVector<QRect> &obstacles,
                          LyricsPlacement previous, bool compactOnly)
{
    const auto safe = workArea.adjusted(16, 16, -16, -16);
    QRegion blocked;
    QVector<QRect> padded;
    for (const auto &item : obstacles) {
        const auto inset = item.adjusted(-10, -10, 10, 10).intersected(safe);
        if (!inset.isEmpty()) {
            blocked += inset;
            padded.push_back(inset);
        }
    }
    if (!previous.bounds.isEmpty() && (!compactOnly || previous.compact) &&
        safe.contains(previous.bounds) && !blocked.intersects(previous.bounds))
        return previous;

    const QSize sizes[] = {{900, 232}, {660, 208}, {490, 185}, {540, 92}, {330, 90}, {216, 96}};
    for (int i = compactOnly ? 3 : 0; i < 6; ++i) {
        const auto size = sizes[i];
        if (size.width() > safe.width() || size.height() > safe.height())
            continue;
        QRect starts(safe.topLeft(), safe.size() - size + QSize(1, 1));
        const auto lowerBand = workArea.top() + workArea.height() / 2 - size.height() / 2;
        starts.setTop(qBound(starts.top(), lowerBand, starts.bottom()));
        const QPoint preferred(starts.center().x(), qMax(starts.top(), starts.bottom() - 22));
        QSet<int> xs{preferred.x(), starts.left(), starts.right()};
        QSet<int> ys{preferred.y(), starts.top(), starts.bottom()};
        for (const auto &item : padded) {
            xs.insert(qBound(starts.left(), item.left() - size.width(), starts.right()));
            xs.insert(qBound(starts.left(), item.right() + 1, starts.right()));
            ys.insert(qBound(starts.top(), item.top() - size.height(), starts.bottom()));
            ys.insert(qBound(starts.top(), item.bottom() + 1, starts.bottom()));
        }
        QRect best;
        int distance = INT_MAX;
        for (const int y : ys) {
            for (const int x : xs) {
                const QPoint point(x, y);
                const int score = qAbs(x - preferred.x()) + 2 * qAbs(y - preferred.y());
                const QRect candidate(point, size);
                if (score <= distance && !blocked.intersects(candidate)
                    && (score < distance || y > best.y() || (y == best.y() && x < best.x()))) {
                    best = candidate;
                    distance = score;
                }
            }
        }
        if (!best.isEmpty())
            return {best, i >= 3};
    }
    return {};
}
