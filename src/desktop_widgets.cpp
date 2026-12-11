#include "desktop_widgets.h"
#include "crisp_text.h"
#include "native_windows.h"
#include "local_plugin.h"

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
    std::function<void()> resetPositionRequested;
    std::function<void()> resetSizeRequested;
    std::function<void()> customizeRequested;
    std::function<void()> removeRequested;

protected:
    virtual QSize contentSize() const = 0;
    virtual void paintContent(QPainter &painter, const QRectF &box) = 0;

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

        if (backdrop != WidgetBackdrop::Minimal) {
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
        } else {
            // Minimal backdrop: keep a subtle hit target and hover frame so it remains easy to drag/resize.
            QColor fill = theme.shell;
            fill.setAlpha(hovered || dragging || resizing ? (theme.dark ? 110 : 120) : 14);
            QColor border = theme.outline;
            border.setAlpha(hovered || dragging || resizing ? 150 : 0);
            drawRounded(painter, box, fill, radius, border.alpha() > 0 ? border : QColor());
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

    void pushSample(const SystemMonitorSample &next)
    {
        sample = next;
        const auto record = [](QVector<int> &series, int value) {
            if (value < 0)
                return;
            series.append(qBound(0, value, 100));
            while (series.size() > 24)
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
        const int barRows = barRowCount();
        const int telemetryRows = int(showNet) + int(showFps);
        const int totalH = 42 + qMax(1, barRows) * 44 + telemetryRows * 30 + (telemetryRows > 0 ? 6 : 0) + 8;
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
                    drawCrispText(painter, QRectF(curX, box.top(), lw, box.height()),
                                  Qt::AlignLeft | Qt::AlignVCenter, s.label, theme.subtle);
                    curX += lw + 2.0;
                }
                painter.setFont(valueFont);
                drawCrispText(painter, QRectF(curX, box.top(), qMax(10.0, x + slotW - curX - 8.0), box.height()),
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
        drawCrispText(painter, headerRect, Qt::AlignLeft | Qt::AlignVCenter,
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
            drawCrispText(painter, headerRect, Qt::AlignRight | Qt::AlignVCenter, badge, theme.subtle);
        }

        struct MetricItem {
            QString name;
            QString detail;
            QString readout;
            QColor readoutColor;
            int percent;
            QColor barAccent;
            const QVector<int> *history;
        };
        QVector<MetricItem> items;
        if (showCpu || showCpuTemp) {
            QString readout;
            if (showCpu && showCpuTemp) {
                const QString pct = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
                readout = sample.cpuTempC >= 0 ? QStringLiteral("%1 · %2°C").arg(pct).arg(sample.cpuTempC) : pct;
            } else if (showCpu) {
                readout = sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—");
            } else {
                readout = sample.cpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.cpuTempC) : QStringLiteral("N/A");
            }
            const int pctVal = showCpu ? sample.cpuPercent
                                       : (sample.cpuTempC >= 0 ? qBound(0, sample.cpuTempC, 100) : -1);
            const QColor accent = showCpu ? (sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle)
                                          : (sample.cpuTempC >= 0 ? tempColor(sample.cpuTempC) : theme.subtle);
            const QColor ink = (showCpuTemp && sample.cpuTempC >= 80) ? tempColor(sample.cpuTempC)
                               : (pctVal >= 0 ? theme.foreground : theme.subtle);
            items.append({QStringLiteral("CPU"),
                          showCpu ? QStringLiteral("Processor") : QStringLiteral("Temperature"),
                          readout, ink, pctVal, accent, showCpu ? &cpuHistory : nullptr});
        }
        if (showRam) {
            const auto ramDetail = sample.ramTotalGb > 0.0
                ? QStringLiteral("%1 / %2 GB").arg(sample.ramUsedGb, 0, 'f', 1).arg(sample.ramTotalGb, 0, 'f', 1)
                : QStringLiteral("Memory");
            const QString readout = sample.ramPercent >= 0 ? QStringLiteral("%1%").arg(sample.ramPercent) : QStringLiteral("N/A");
            items.append({QStringLiteral("RAM"), ramDetail, readout,
                          sample.ramPercent >= 0 ? theme.foreground : theme.subtle,
                          sample.ramPercent,
                          sample.ramPercent >= 0 ? loadColor(sample.ramPercent) : theme.subtle,
                          &ramHistory});
        }
        if (showGpu || showGpuTemp) {
            const auto gpuDetail = !sample.gpuName.isEmpty() ? sample.gpuName : QStringLiteral("Graphics");
            QString readout;
            if (showGpu && showGpuTemp) {
                const QString pct = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("—");
                readout = sample.gpuTempC >= 0 ? QStringLiteral("%1 · %2°C").arg(pct).arg(sample.gpuTempC) : pct;
            } else if (showGpu) {
                readout = sample.gpuAvailable ? QStringLiteral("%1%").arg(sample.gpuPercent) : QStringLiteral("N/A");
            } else {
                readout = sample.gpuTempC >= 0 ? QStringLiteral("%1°C").arg(sample.gpuTempC) : QStringLiteral("N/A");
            }
            const int pctVal = showGpu ? (sample.gpuAvailable ? sample.gpuPercent : -1)
                                       : (sample.gpuTempC >= 0 ? qBound(0, sample.gpuTempC, 100) : -1);
            const QColor accent = showGpu ? (sample.gpuAvailable ? loadColor(sample.gpuPercent) : theme.subtle)
                                          : (sample.gpuTempC >= 0 ? tempColor(sample.gpuTempC) : theme.subtle);
            const QColor ink = (showGpuTemp && sample.gpuTempC >= 80) ? tempColor(sample.gpuTempC)
                               : (pctVal >= 0 ? theme.foreground : theme.subtle);
            items.append({QStringLiteral("GPU"), gpuDetail, readout, ink, pctVal, accent,
                          showGpu ? &gpuHistory : nullptr});
        }
        if (showVram) {
            const auto vramDetail = sample.vramAvailable && sample.vramTotalGb > 0.0
                ? QStringLiteral("%1 / %2 GB").arg(sample.vramUsedGb, 0, 'f', 1).arg(sample.vramTotalGb, 0, 'f', 1)
                : QStringLiteral("Dedicated memory");
            const QString readout = sample.vramAvailable && sample.vramPercent >= 0
                ? QStringLiteral("%1%").arg(sample.vramPercent) : QStringLiteral("N/A");
            items.append({QStringLiteral("VRAM"), vramDetail, readout,
                          sample.vramAvailable ? theme.foreground : theme.subtle,
                          sample.vramAvailable ? sample.vramPercent : -1,
                          sample.vramAvailable ? loadColor(sample.vramPercent) : theme.subtle,
                          &vramHistory});
        }
        if (items.isEmpty() && !showNet && !showFps) {
            items.append({QStringLiteral("CPU"), QStringLiteral("Processor"),
                          sample.cpuPercent >= 0 ? QStringLiteral("%1%").arg(sample.cpuPercent) : QStringLiteral("—"),
                          theme.foreground, sample.cpuPercent,
                          sample.cpuPercent >= 0 ? loadColor(sample.cpuPercent) : theme.subtle, &cpuHistory});
        }

        qreal y = box.top() + 42.0;
        for (const auto &item : items) {
            const QRectF rowRect(box.left() + inset, y, box.width() - 2 * inset, 36.0);
            painter.setFont(uiFont(12, QFont::Bold));
            const int nameW = qMax(42, QFontMetrics(painter.font()).horizontalAdvance(item.name) + 6);
            drawCrispText(painter, QRectF(rowRect.left(), rowRect.top(), nameW, 18.0),
                          Qt::AlignLeft | Qt::AlignVCenter, item.name, theme.foreground);

            const int valW = QFontMetrics(painter.font()).horizontalAdvance(item.readout) + 4;
            drawCrispText(painter, QRectF(rowRect.right() - valW, rowRect.top(), valW, 18.0),
                          Qt::AlignRight | Qt::AlignVCenter, item.readout, item.readoutColor);

            painter.setFont(uiFont(10));
            const qreal detailW = qMax<qreal>(0.0, rowRect.width() - nameW - valW - 8.0);
            const auto elidedDetail = QFontMetrics(painter.font()).elidedText(item.detail, Qt::ElideRight, qFloor(detailW));
            drawCrispText(painter, QRectF(rowRect.left() + nameW + 2.0, rowRect.top() + 1.0, detailW, 17.0),
                          Qt::AlignLeft | Qt::AlignVCenter, elidedDetail, theme.subtle);

            // Progress bar + mini live sparkline side by side.
            const qreal barY = rowRect.top() + 24.0;
            const bool hasSpark = item.history && item.history->size() >= 2;
            const qreal sparkW = hasSpark ? 54.0 : 0.0;
            const qreal barW = rowRect.width() - (hasSpark ? sparkW + 10.0 : 0.0);
            const QRectF track(rowRect.left(), barY, barW, 7.0);
            drawRounded(painter, track, theme.track, 3.5);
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

        if (showNet || showFps) {
            if (!items.isEmpty()) {
                painter.setPen(QPen(theme.outline, 1));
                painter.drawLine(QPointF(box.left() + inset, y - 2.0), QPointF(box.right() - inset, y - 2.0));
                y += 4.0;
            }
            if (showNet) {
                const QRectF netRow(box.left() + inset, y, box.width() - 2 * inset, 24.0);
                painter.setFont(uiFont(11, QFont::Bold));
                drawCrispText(painter, QRectF(netRow.left(), netRow.top(), 38.0, netRow.height()),
                              Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("NET"), theme.foreground);
                const QString netText = sample.netAvailable
                    ? QStringLiteral("↓ %1  ↑ %2").arg(formatNetRate(sample.netDownBps, false),
                                                       formatNetRate(sample.netUpBps, false))
                    : QStringLiteral("Offline");
                painter.setFont(uiFont(11, QFont::DemiBold));
                drawCrispText(painter, QRectF(netRow.left() + 40.0, netRow.top(), netRow.width() - 40.0, netRow.height()),
                              Qt::AlignRight | Qt::AlignVCenter, netText,
                              sample.netAvailable ? theme.foreground : theme.subtle);
                y += 30.0;
            }
            if (showFps) {
                const QRectF fpsRow(box.left() + inset, y, box.width() - 2 * inset, 24.0);
                painter.setFont(uiFont(11, QFont::Bold));
                drawCrispText(painter, QRectF(fpsRow.left(), fpsRow.top(), 36.0, fpsRow.height()),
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
                drawCrispText(painter, QRectF(fpsRow.right() - valW, fpsRow.top(), valW, fpsRow.height()),
                              Qt::AlignRight | Qt::AlignVCenter, fpsVal, valColor);
                if (!sample.activeFpsApp.isEmpty()) {
                    painter.setFont(uiFont(10));
                    const qreal appW = qMax<qreal>(0.0, fpsRow.width() - 38.0 - valW - 6.0);
                    const auto elided = QFontMetrics(painter.font()).elidedText(sample.activeFpsApp, Qt::ElideRight, qFloor(appW));
                    drawCrispText(painter, QRectF(fpsRow.left() + 38.0, fpsRow.top(), appW, fpsRow.height()),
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
            notes.append(QStringLiteral("CPU temperature uses Windows thermal zones or LibreHardwareMonitor if installed."));
        setToolTip(notes.join(u'\n'));
    }

    SystemMonitorSample sample;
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
                drawCrispText(painter, box, Qt::AlignCenter, QStringLiteral("No peripherals"), theme.subtle);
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
                drawCrispText(painter, QRectF(startX + 22.0, box.top(), pctW + 4.0, box.height()),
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
        drawCrispText(painter, headerRect.adjusted(22, 0, 0, 0), Qt::AlignLeft | Qt::AlignVCenter,
                      QStringLiteral("Peripheral Battery"), theme.foreground);
        if (locked) {
            painter.setFont(uiFont(10, QFont::DemiBold));
            drawCrispText(painter, headerRect, Qt::AlignRight | Qt::AlignVCenter,
                          QStringLiteral("Locked"), theme.subtle);
        }

        if (visible.isEmpty()) {
            painter.setFont(uiFont(11));
            drawCrispText(painter, QRectF(box.left() + inset, box.top() + 44.0, box.width() - 2 * inset, 32.0),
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
            drawCrispText(painter, QRectF(textLeft, rowRect.top(), textW, 18.0),
                          Qt::AlignLeft | Qt::AlignVCenter, name,
                          device.connected ? theme.foreground : theme.subtle);

            painter.setFont(uiFont(10));
            const auto status = QFontMetrics(painter.font()).elidedText(
                device.statusLabel(threshold), Qt::ElideRight, qFloor(textW));
            drawCrispText(painter, QRectF(textLeft, rowRect.top() + 18.0, textW, 16.0),
                          Qt::AlignLeft | Qt::AlignVCenter, status, theme.subtle);

            painter.setFont(uiFont(12, QFont::Bold));
            drawCrispText(painter, QRectF(rowRect.right() - meterW, rowRect.top(), meterW, 18.0),
                          Qt::AlignRight | Qt::AlignVCenter, device.percentLabel(),
                          device.connected ? theme.foreground : theme.subtle);

            const QRectF track(rowRect.right() - 44.0, rowRect.top() + 22.0, 44.0, 7.0);
            drawRounded(painter, track, theme.track, 3.5);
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

        if (backdrop == WidgetBackdrop::Minimal) {
            painter.setFont(timeFont);
            drawCrispText(painter, QRectF(startX, contentTop + 1.5, timeW, timeH),
                          Qt::AlignLeft | Qt::AlignVCenter, timeText, QColor(0, 0, 0, 145));
        }
        painter.setFont(timeFont);
        drawCrispText(painter, QRectF(startX, contentTop, timeW, timeH),
                      Qt::AlignLeft | Qt::AlignVCenter, timeText, theme.foreground);

        if (!periodText.isEmpty()) {
            painter.setFont(periodFont);
            drawCrispText(painter, QRectF(startX + timeW + 6.0, contentTop + qMax(2.0, timeH * 0.12), periodW, timeH * 0.78),
                          Qt::AlignLeft | Qt::AlignVCenter, periodText, theme.subtle);
        }

        if (hasDate) {
            const QRectF dateRect(box.left() + 10.0, contentTop + timeH - 2.0, box.width() - 20.0, dateH);
            if (backdrop == WidgetBackdrop::Minimal) {
                painter.setFont(dateFont);
                drawCrispText(painter, dateRect.translated(0, 1.0), Qt::AlignCenter, dateText, QColor(0, 0, 0, 145));
            }
            painter.setFont(dateFont);
            drawCrispText(painter, dateRect, Qt::AlignCenter, dateText, theme.subtle);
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
    std::shared_ptr<SystemMonitorSampler> sampler;
    std::atomic_bool pollInFlight{false};
    SystemMonitorSample systemSample;
    QList<PeripheralBatteryInfo> peripherals;
    int peripheralLowThreshold = 20;
    bool peripheralAvailable = false;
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

    void pollSystemAsync()
    {
        if (!sampler) {
            using Create = SystemMonitorSampler *(*)();
            if (const auto create = reinterpret_cast<Create>(LocalPlugin::desktopWidgets().resolve("winlookOpenSystemMonitor")))
                sampler.reset(create());
        }
        if (!sampler || pollInFlight.exchange(true))
            return;
        const bool wantCpuTemp = owner->showCpuTemp();
        const bool wantGpuTemp = owner->showGpuTemp();
        const bool wantVram = owner->showVram();
        const bool wantNet = owner->showNetwork();
        const bool wantFps = owner->showFps();
        auto sharedSampler = sampler;
        QPointer<DesktopWidgets> guard(owner);
        QThreadPool::globalInstance()->start([this, guard, sharedSampler, wantCpuTemp, wantGpuTemp, wantVram, wantNet, wantFps] {
            const auto sample = sharedSampler->sample(wantCpuTemp, wantGpuTemp, wantVram, wantNet, wantFps);
            if (!guard)
                return;
            QMetaObject::invokeMethod(guard, [this, guard, sample, sampled = std::weak_ptr(sharedSampler)] {
                if (!guard)
                    return;
                pollInFlight.store(false);
                if (!sampler || sampled.lock() != sampler)
                    return;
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
        const bool runSystem = !suspended && hostVisible && owner->isActive(systemMonitorId);
        systemTimer.setInterval(owner->systemMonitorIntervalMs());
        if (runSystem) {
            if (!systemTimer.isActive()) {
                pollSystemAsync();
                systemTimer.start();
            }
        } else {
            systemTimer.stop();
        }

        if (sampler) {
            sampler->setFpsMonitoringEnabled(runSystem && owner->showFps());
            if (!runSystem)
                sampler.reset();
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
        const bool wantVisible = hostVisible && owner->isActive(id) && (id != peripheralBatteryId || peripheralAvailable);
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
    if (state->sampler)
        state->sampler->setFpsMonitoringEnabled(false);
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
    return WidgetBackdrop(qBound(0, state->settings.value(widgetKey(id, QStringLiteral("Backdrop")), 0).toInt(), 2));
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

void DesktopWidgets::setPeripheralAvailable(bool available)
{
    if (state->peripheralAvailable == available)
        return;
    state->peripheralAvailable = available;
    state->syncOverlay(peripheralBatteryId);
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
    using Create = SystemMonitorSampler *(*)();
    if (const auto create = reinterpret_cast<Create>(LocalPlugin::desktopWidgets().resolve("winlookOpenSystemMonitor"))) {
        const std::unique_ptr<SystemMonitorSampler> probe(create());
        Sleep(80);
        return probe->sample(true, true, true, true, true);
    }
    return {};
}
