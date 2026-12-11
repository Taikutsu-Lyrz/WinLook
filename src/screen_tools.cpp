#include "screen_tools.h"
#include "crisp_text.h"

#include <QApplication>
#include <QCursor>
#include <QFutureWatcher>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPromise>
#include <QScreen>
#include <QThreadPool>
#include <QWidget>
#include <QtMath>
#include <algorithm>
#include <cstring>
#include <utility>
#include <windows.h>
#include <objbase.h>
#include <robuffer.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>

namespace {
QString fromHstring(const winrt::hstring &value)
{
    return QString::fromWCharArray(value.c_str(), int(value.size()));
}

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

QImage padEdgePixels(const QImage &source, int border)
{
    if (border <= 0 || source.isNull())
        return source;
    QImage padded(source.width() + 2 * border, source.height() + 2 * border, QImage::Format_ARGB32);
    const int sw = source.width();
    const int sh = source.height();
    for (int y = 0; y < padded.height(); ++y) {
        const int sy = qBound(0, y - border, sh - 1);
        const auto *src = reinterpret_cast<const QRgb *>(source.constScanLine(sy));
        auto *dst = reinterpret_cast<QRgb *>(padded.scanLine(y));
        std::fill(dst, dst + border, src[0]);
        std::memcpy(dst + border, src, size_t(sw) * sizeof(QRgb));
        std::fill(dst + border + sw, dst + padded.width(), src[sw - 1]);
    }
    return padded;
}

QImage prepareOcrImage(const QImage &source, int maxDimension)
{
    QImage image = source.convertToFormat(QImage::Format_ARGB32);
    if (image.isNull() || image.width() <= 0 || image.height() <= 0)
        return {};
    const int limit = maxDimension > 0 ? maxDimension : 2600;
    const int smallest = qMin(image.width(), image.height());
    const int largest = qMax(image.width(), image.height());
    // Windows.Media.Ocr accuracy improves markedly on small UI text when upscaled 2x-3x.
    int scale = 1;
    if (smallest < 40 && largest * 3 <= limit - 24)
        scale = 3;
    else if (smallest < 96 && largest * 2 <= limit - 24)
        scale = 2;
    if (scale > 1) {
        image = image.scaled(image.width() * scale, image.height() * scale,
                             Qt::IgnoreAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    }
    const int maxContent = qMax(16, limit - 24);
    if (image.width() > maxContent || image.height() > maxContent) {
        image = image.scaled(maxContent, maxContent, Qt::KeepAspectRatio, Qt::SmoothTransformation)
                     .convertToFormat(QImage::Format_ARGB32);
    }
    return padEdgePixels(image, 12);
}

enum class CaptureMode { Eyedropper, InstantOcr };

struct ScreenCapture {
    QPointer<QScreen> screen;
    QRect geometry;
    QPixmap pixmap;
    QImage image;
};

class CaptureOverlay final : public QWidget {
public:
    CaptureOverlay(ScreenCapture capture, CaptureMode mode, const ScreenTools::Palette &palette, bool lowercaseHex)
        : QWidget(nullptr, Qt::Window | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::Tool),
          capture(std::move(capture)), mode(mode), palette(palette), lowercaseHex(lowercaseHex)
    {
        setAttribute(Qt::WA_DeleteOnClose, false);
        setMouseTracking(true);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(mode == CaptureMode::Eyedropper ? Qt::BlankCursor : Qt::CrossCursor);
        if (this->capture.screen)
            setScreen(this->capture.screen);
        setGeometry(this->capture.geometry);
        setWindowTitle(mode == CaptureMode::Eyedropper ? QStringLiteral("WinLook · Eyedropper")
                                                       : QStringLiteral("WinLook · Instant OCR"));
    }

    std::function<void(const QColor &)> onColorPicked;
    std::function<void(const QImage &)> onRegionPicked;
    std::function<void()> onCancel;
    std::function<void(CaptureOverlay *)> onCursorEntered;

    void setCursorActive(bool active)
    {
        if (cursorInside == active)
            return;
        cursorInside = active;
        if (active)
            cursorLocal = mapFromGlobal(QCursor::pos());
        update();
    }

    QColor colorAt(const QPoint &local) const
    {
        const auto pixel = toPhysical(local);
        return capture.image.pixelColor(pixel);
    }

    void confirmCurrentPixel()
    {
        if (mode == CaptureMode::Eyedropper && onColorPicked)
            onColorPicked(colorAt(mapFromGlobal(QCursor::pos())));
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        cursorInside = true;
        cursorLocal = mapFromGlobal(QCursor::pos());
        if (onCursorEntered)
            onCursorEntered(this);
        update();
        QWidget::enterEvent(event);
    }

    void leaveEvent(QEvent *event) override
    {
        if (!dragging) {
            cursorInside = false;
            update();
        }
        QWidget::leaveEvent(event);
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::RightButton) {
            if (onCancel)
                onCancel();
            event->accept();
            return;
        }
        if (event->button() != Qt::LeftButton)
            return;
        cursorLocal = event->position().toPoint();
        if (mode == CaptureMode::Eyedropper) {
            if (onColorPicked)
                onColorPicked(colorAt(cursorLocal));
        } else {
            dragging = true;
            dragStart = cursorLocal;
            dragCurrent = cursorLocal;
            update();
        }
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        cursorInside = true;
        cursorLocal = event->position().toPoint();
        if (dragging)
            dragCurrent = cursorLocal;
        update();
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton || mode != CaptureMode::InstantOcr || !dragging)
            return;
        dragging = false;
        dragCurrent = event->position().toPoint();
        const QRect logical = QRect(dragStart, dragCurrent).normalized().intersected(rect());
        if (logical.width() < 6 || logical.height() < 6) {
            update();
            return;
        }
        const QPoint topLeft = toPhysical(logical.topLeft());
        const QPoint bottomRight = toPhysical(logical.bottomRight());
        const QRect physical = QRect(topLeft, bottomRight).normalized().intersected(capture.image.rect());
        if (physical.width() < 4 || physical.height() < 4) {
            update();
            return;
        }
        if (onRegionPicked)
            onRegionPicked(capture.image.copy(physical));
        event->accept();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape) {
            if (onCancel)
                onCancel();
            event->accept();
            return;
        }
        if (mode == CaptureMode::Eyedropper) {
            QPoint delta;
            const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? 10 : 1;
            if (event->key() == Qt::Key_Left)
                delta.setX(-step);
            else if (event->key() == Qt::Key_Right)
                delta.setX(step);
            else if (event->key() == Qt::Key_Up)
                delta.setY(-step);
            else if (event->key() == Qt::Key_Down)
                delta.setY(step);
            if (!delta.isNull()) {
                QCursor::setPos(QCursor::pos() + delta);
                cursorLocal = mapFromGlobal(QCursor::pos());
                cursorInside = rect().contains(cursorLocal);
                update();
                event->accept();
                return;
            }
            if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter || event->key() == Qt::Key_Space) {
                confirmCurrentPixel();
                event->accept();
                return;
            }
        }
        QWidget::keyPressEvent(event);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.drawPixmap(rect(), capture.pixmap);
        if (mode == CaptureMode::Eyedropper)
            paintEyedropper(painter);
        else
            paintOcrSelection(painter);
    }

private:
    QPoint toPhysical(const QPoint &local) const
    {
        if (capture.image.isNull() || width() <= 0 || height() <= 0)
            return {};
        const qreal sx = qreal(capture.image.width()) / qMax(1, width());
        const qreal sy = qreal(capture.image.height()) / qMax(1, height());
        return {qBound(0, qFloor(local.x() * sx), capture.image.width() - 1),
                qBound(0, qFloor(local.y() * sy), capture.image.height() - 1)};
    }

    void paintHintPill(QPainter &painter, const QString &text) const
    {
        const QFont font = uiFont(12, QFont::DemiBold);
        painter.setFont(font);
        const int textWidth = QFontMetrics(font).horizontalAdvance(text);
        const QSize pillSize(textWidth + 30, 34);
        const QRectF box((width() - pillSize.width()) / 2.0, 20.0, pillSize.width(), pillSize.height());
        if (cursorInside && box.adjusted(-28, -28, 28, 28).contains(cursorLocal))
            return;
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(palette.outline, 1));
        painter.setBrush(palette.shell);
        painter.drawRoundedRect(box.adjusted(0.5, 0.5, -0.5, -0.5), 17, 17);
        drawCrispText(painter, box, Qt::AlignCenter, text, palette.foreground);
        painter.restore();
    }

    void paintEyedropper(QPainter &painter) const
    {
        if (!cursorInside || capture.image.isNull())
            return;
        paintHintPill(painter, QStringLiteral("Click to copy #HEX · Arrow keys nudge · Esc to cancel"));

        const QPoint physical = toPhysical(cursorLocal);
        const QColor sampled = capture.image.pixelColor(physical);

        // Draw crisp target crosshair directly at the cursor position.
        painter.save();
        painter.setRenderHint(QPainter::Antialiasing, false);
        const int cx = cursorLocal.x();
        const int cy = cursorLocal.y();
        painter.setPen(QPen(QColor(0, 0, 0, 210), 3));
        painter.drawLine(cx - 11, cy, cx - 4, cy);
        painter.drawLine(cx + 4, cy, cx + 11, cy);
        painter.drawLine(cx, cy - 11, cx, cy - 4);
        painter.drawLine(cx, cy + 4, cx, cy + 11);
        painter.setPen(QPen(QColor(255, 255, 255, 245), 1));
        painter.drawLine(cx - 10, cy, cx - 4, cy);
        painter.drawLine(cx + 4, cy, cx + 10, cy);
        painter.drawLine(cx, cy - 10, cx, cy - 4);
        painter.drawLine(cx, cy + 4, cx, cy + 10);
        painter.restore();

        // Magnifier loupe + color info badge.
        constexpr int gridCells = 11;
        constexpr int cellSize = 11;
        constexpr int lensSide = gridCells * cellSize;
        constexpr int badgeWidth = 156;
        constexpr int badgeHeight = 46;
        constexpr int gap = 8;
        constexpr int offset = 22;
        const int groupWidth = qMax(lensSide, badgeWidth);
        const int groupHeight = lensSide + gap + badgeHeight;

        int originX = cx + offset;
        int originY = cy + offset;
        if (originX + groupWidth + 12 > width())
            originX = cx - offset - groupWidth;
        if (originY + groupHeight + 12 > height())
            originY = cy - offset - groupHeight;
        originX = qBound(12, originX, qMax(12, width() - groupWidth - 12));
        originY = qBound(12, originY, qMax(12, height() - groupHeight - 12));

        const QRectF lensRect(originX + (groupWidth - lensSide) / 2.0, originY, lensSide, lensSide);
        const QRectF badgeRect(originX + (groupWidth - badgeWidth) / 2.0, lensRect.bottom() + gap,
                               badgeWidth, badgeHeight);

        painter.save();
        painter.setRenderHint(QPainter::Antialiasing);
        // Subtle shadow behind the loupe.
        for (int spread = 6; spread >= 2; spread -= 2) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(QColor(0, 0, 0, 20));
            painter.drawRoundedRect(lensRect.adjusted(-spread, -spread + 2, spread, spread + 2), 22 + spread, 22 + spread);
            painter.drawRoundedRect(badgeRect.adjusted(-spread, -spread + 2, spread, spread + 2), 16 + spread, 16 + spread);
        }

        // Clipped magnified pixel grid.
        QPainterPath lensClip;
        lensClip.addRoundedRect(lensRect, 22, 22);
        painter.save();
        painter.setClipPath(lensClip);
        const int half = gridCells / 2;
        for (int gy = 0; gy < gridCells; ++gy) {
            const int sy = physical.y() + gy - half;
            for (int gx = 0; gx < gridCells; ++gx) {
                const int sx = physical.x() + gx - half;
                const QColor pixel = capture.image.rect().contains(sx, sy)
                    ? capture.image.pixelColor(sx, sy) : palette.shell;
                painter.fillRect(QRectF(lensRect.left() + gx * cellSize, lensRect.top() + gy * cellSize,
                                        cellSize, cellSize), pixel);
            }
        }
        painter.setRenderHint(QPainter::Antialiasing, false);
        painter.setPen(QPen(QColor(128, 128, 128, 42), 1));
        for (int i = 1; i < gridCells; ++i) {
            const qreal x = lensRect.left() + i * cellSize;
            const qreal y = lensRect.top() + i * cellSize;
            painter.drawLine(QPointF(x, lensRect.top()), QPointF(x, lensRect.bottom()));
            painter.drawLine(QPointF(lensRect.left(), y), QPointF(lensRect.right(), y));
        }
        // Highlighted center cell reticle.
        const QRectF centerCell(lensRect.left() + half * cellSize, lensRect.top() + half * cellSize,
                                cellSize, cellSize);
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(QColor(0, 0, 0, 220), 2));
        painter.drawRect(centerCell.adjusted(-0.5, -0.5, 0.5, 0.5));
        painter.setPen(QPen(QColor(255, 255, 255, 245), 1));
        painter.drawRect(centerCell.adjusted(0.5, 0.5, -0.5, -0.5));
        painter.restore();

        // Outer ring on lens.
        painter.setBrush(Qt::NoBrush);
        painter.setPen(QPen(palette.outline, 2));
        painter.drawRoundedRect(lensRect.adjusted(0.5, 0.5, -0.5, -0.5), 22, 22);

        // Info badge with swatch + HEX + RGB.
        painter.setBrush(palette.shell);
        painter.setPen(QPen(palette.outline, 1));
        painter.drawRoundedRect(badgeRect.adjusted(0.5, 0.5, -0.5, -0.5), 16, 16);

        const QRectF swatchRect(badgeRect.left() + 10, badgeRect.top() + (badgeRect.height() - 26) / 2.0, 26, 26);
        painter.setBrush(sampled);
        painter.setPen(QPen(sampled.lightness() < 128 ? QColor(255, 255, 255, 70) : QColor(0, 0, 0, 60), 1));
        painter.drawRoundedRect(swatchRect, 8, 8);

        const QRectF textArea(swatchRect.right() + 10, badgeRect.top() + 5,
                              badgeRect.right() - swatchRect.right() - 18, badgeRect.height() - 10);
        const QRectF hexArea(textArea.left(), textArea.top(), textArea.width(), textArea.height() * 0.56);
        const QRectF rgbArea(textArea.left(), hexArea.bottom() - 1, textArea.width(), textArea.height() * 0.44);
        painter.setFont(uiFont(13, QFont::Bold));
        drawCrispText(painter, hexArea, Qt::AlignLeft | Qt::AlignVCenter,
                      ScreenTools::formatHex(sampled, lowercaseHex), palette.foreground);
        painter.setFont(uiFont(10));
        drawCrispText(painter, rgbArea, Qt::AlignLeft | Qt::AlignVCenter,
                      QStringLiteral("%1, %2, %3").arg(sampled.red()).arg(sampled.green()).arg(sampled.blue()),
                      palette.subtle);
        painter.restore();
    }

    void paintOcrSelection(QPainter &painter) const
    {
        const QRect selection = dragging ? QRect(dragStart, dragCurrent).normalized().intersected(rect()) : QRect();
        painter.save();
        QPainterPath scrim;
        scrim.addRect(rect());
        if (selection.width() > 1 && selection.height() > 1) {
            QPainterPath hole;
            hole.addRoundedRect(QRectF(selection), 6, 6);
            scrim = scrim.subtracted(hole);
        }
        painter.fillPath(scrim, QColor(0, 0, 0, 96));

        if (selection.width() > 1 && selection.height() > 1) {
            painter.setRenderHint(QPainter::Antialiasing);
            const QRectF border = QRectF(selection).adjusted(0.5, 0.5, -0.5, -0.5);
            painter.setBrush(Qt::NoBrush);
            painter.setPen(QPen(QColor(0, 0, 0, 140), 3));
            painter.drawRoundedRect(border, 6, 6);
            painter.setPen(QPen(QColor(239, 239, 237), 1.5));
            painter.drawRoundedRect(border, 6, 6);

            const auto sizeText = QStringLiteral("%1 × %2").arg(selection.width()).arg(selection.height());
            const QFont font = uiFont(11, QFont::DemiBold);
            painter.setFont(font);
            const int pillW = QFontMetrics(font).horizontalAdvance(sizeText) + 20;
            constexpr int pillH = 26;
            qreal pillX = selection.right() - pillW;
            qreal pillY = selection.bottom() + 8;
            if (pillY + pillH + 8 > height())
                pillY = selection.top() - pillH - 8;
            pillX = qBound<qreal>(8, pillX, qMax<qreal>(8, width() - pillW - 8));
            pillY = qBound<qreal>(8, pillY, qMax<qreal>(8, height() - pillH - 8));
            const QRectF sizePill(pillX, pillY, pillW, pillH);
            painter.setBrush(palette.shell);
            painter.setPen(QPen(palette.outline, 1));
            painter.drawRoundedRect(sizePill, 13, 13);
            drawCrispText(painter, sizePill, Qt::AlignCenter, sizeText, palette.foreground);
        } else if (cursorInside) {
            paintHintPill(painter, QStringLiteral("Drag to select text for offline OCR · Esc to cancel"));
        }
        painter.restore();
    }

    ScreenCapture capture;
    CaptureMode mode;
    ScreenTools::Palette palette;
    bool lowercaseHex = false;
    bool cursorInside = false;
    bool dragging = false;
    QPoint cursorLocal;
    QPoint dragStart;
    QPoint dragCurrent;
};
} // namespace

struct ScreenTools::State {
    QList<QPointer<CaptureOverlay>> overlays;
    QPointer<QFutureWatcher<OcrResult>> ocrWatcher;
    QString ocrLanguage;
    bool lowercaseHex = false;

    void closeOverlays()
    {
        const auto current = std::exchange(overlays, {});
        for (const auto &overlay : current) {
            if (overlay) {
                overlay->hide();
                overlay->deleteLater();
            }
        }
    }
};

ScreenTools::ScreenTools(QObject *parent) : QObject(parent), state(std::make_unique<State>()) {}

ScreenTools::~ScreenTools()
{
    state->closeOverlays();
}

bool ScreenTools::active() const
{
    return std::any_of(state->overlays.cbegin(), state->overlays.cend(), [](const QPointer<CaptureOverlay> &overlay) {
        return !overlay.isNull();
    });
}

void ScreenTools::cancel()
{
    if (!active())
        return;
    state->closeOverlays();
    emit canceled();
}

QString ScreenTools::formatHex(const QColor &color, bool lowercase)
{
    const auto hex = QStringLiteral("#%1%2%3")
        .arg(color.red(), 2, 16, QLatin1Char('0'))
        .arg(color.green(), 2, 16, QLatin1Char('0'))
        .arg(color.blue(), 2, 16, QLatin1Char('0'));
    return lowercase ? hex.toLower() : hex.toUpper();
}

QString ScreenTools::formatRgb(const QColor &color)
{
    return QStringLiteral("RGB(%1, %2, %3)").arg(color.red()).arg(color.green()).arg(color.blue());
}

void ScreenTools::startEyedropper(const Palette &palette, bool lowercaseHex)
{
    state->closeOverlays();
    state->lowercaseHex = lowercaseHex;

    const auto screens = QGuiApplication::screens();
    QList<ScreenCapture> captures;
    captures.reserve(screens.size());
    for (auto *screen : screens) {
        if (!screen)
            continue;
        const QPixmap pixmap = screen->grabWindow(0);
        if (pixmap.isNull())
            continue;
        captures.append({screen, screen->geometry(), pixmap, pixmap.toImage().convertToFormat(QImage::Format_ARGB32)});
    }
    if (captures.isEmpty()) {
        emit canceled();
        return;
    }

    const QPoint pointer = QCursor::pos();
    CaptureOverlay *focusOverlay = nullptr;
    for (auto &capture : captures) {
        auto *overlay = new CaptureOverlay(std::move(capture), CaptureMode::Eyedropper, palette, lowercaseHex);
        overlay->onColorPicked = [this](const QColor &color) {
            state->closeOverlays();
            emit colorPicked(color, formatHex(color, state->lowercaseHex));
        };
        overlay->onCancel = [this] { cancel(); };
        overlay->onCursorEntered = [this](CaptureOverlay *entered) {
            for (const auto &other : std::as_const(state->overlays)) {
                if (other && other != entered)
                    other->setCursorActive(false);
            }
            if (entered) {
                entered->activateWindow();
                entered->setFocus(Qt::OtherFocusReason);
            }
        };
        state->overlays.append(overlay);
        if (overlay->geometry().contains(pointer))
            focusOverlay = overlay;
    }
    for (const auto &overlay : std::as_const(state->overlays)) {
        if (!overlay)
            continue;
        overlay->show();
        overlay->raise();
    }
    if (!focusOverlay && !state->overlays.isEmpty())
        focusOverlay = state->overlays.first();
    if (focusOverlay) {
        focusOverlay->setCursorActive(true);
        focusOverlay->activateWindow();
        focusOverlay->setFocus(Qt::OtherFocusReason);
    }
}

void ScreenTools::startInstantOcr(const Palette &palette, const QString &languageTag)
{
    state->closeOverlays();
    state->ocrLanguage = languageTag;

    const auto screens = QGuiApplication::screens();
    QList<ScreenCapture> captures;
    captures.reserve(screens.size());
    for (auto *screen : screens) {
        if (!screen)
            continue;
        const QPixmap pixmap = screen->grabWindow(0);
        if (pixmap.isNull())
            continue;
        captures.append({screen, screen->geometry(), pixmap, pixmap.toImage().convertToFormat(QImage::Format_ARGB32)});
    }
    if (captures.isEmpty()) {
        emit canceled();
        return;
    }

    const QPoint pointer = QCursor::pos();
    CaptureOverlay *focusOverlay = nullptr;
    for (auto &capture : captures) {
        auto *overlay = new CaptureOverlay(std::move(capture), CaptureMode::InstantOcr, palette, false);
        overlay->onRegionPicked = [this](const QImage &region) {
            state->closeOverlays();
            emit ocrStarted();
            auto *watcher = new QFutureWatcher<OcrResult>(this);
            state->ocrWatcher = watcher;
            const auto tag = state->ocrLanguage;
            connect(watcher, &QFutureWatcher<OcrResult>::finished, this, [this, watcher] {
                const auto result = watcher->result();
                watcher->deleteLater();
                if (state->ocrWatcher == watcher)
                    state->ocrWatcher.clear();
                emit ocrFinished(result);
            });
            QPromise<OcrResult> promise;
            watcher->setFuture(promise.future());
            QThreadPool::globalInstance()->start([promise = std::move(promise), region, tag]() mutable {
                promise.start();
                promise.addResult(recognizeImage(region, tag));
                promise.finish();
            });
        };
        overlay->onCancel = [this] { cancel(); };
        overlay->onCursorEntered = [this](CaptureOverlay *entered) {
            for (const auto &other : std::as_const(state->overlays)) {
                if (other && other != entered)
                    other->setCursorActive(false);
            }
            if (entered) {
                entered->activateWindow();
                entered->setFocus(Qt::OtherFocusReason);
            }
        };
        state->overlays.append(overlay);
        if (overlay->geometry().contains(pointer))
            focusOverlay = overlay;
    }
    for (const auto &overlay : std::as_const(state->overlays)) {
        if (!overlay)
            continue;
        overlay->show();
        overlay->raise();
    }
    if (!focusOverlay && !state->overlays.isEmpty())
        focusOverlay = state->overlays.first();
    if (focusOverlay) {
        focusOverlay->setCursorActive(true);
        focusOverlay->activateWindow();
        focusOverlay->setFocus(Qt::OtherFocusReason);
    }
}

QVector<OcrLanguageInfo> ScreenTools::availableOcrLanguages()
{
    QVector<OcrLanguageInfo> languages;
    ensureWinRtApartment();
    try {
        using winrt::Windows::Media::Ocr::OcrEngine;
        for (const auto &language : OcrEngine::AvailableRecognizerLanguages()) {
            const auto tag = fromHstring(language.LanguageTag());
            const auto display = fromHstring(language.DisplayName());
            if (!tag.isEmpty())
                languages.append({tag, display.isEmpty() ? tag : display});
        }
    } catch (const winrt::hresult_error &) {
    }
    std::stable_sort(languages.begin(), languages.end(), [](const auto &a, const auto &b) {
        return QString::localeAwareCompare(a.displayName, b.displayName) < 0;
    });
    return languages;
}

OcrResult ScreenTools::recognizeImage(const QImage &image, const QString &languageTag)
{
    OcrResult output;
    if (image.isNull() || image.width() <= 0 || image.height() <= 0) {
        output.error = QStringLiteral("No screen area selected.");
        return output;
    }

    ensureWinRtApartment();
    try {
        using winrt::Windows::Globalization::Language;
        using winrt::Windows::Graphics::Imaging::BitmapAlphaMode;
        using winrt::Windows::Graphics::Imaging::BitmapPixelFormat;
        using winrt::Windows::Graphics::Imaging::SoftwareBitmap;
        using winrt::Windows::Media::Ocr::OcrEngine;
        using winrt::Windows::Storage::Streams::Buffer;

        OcrEngine engine{nullptr};
        if (!languageTag.isEmpty()) {
            const auto wide = languageTag.toStdWString();
            if (Language::IsWellFormed(wide)) {
                const Language preferred(wide);
                if (OcrEngine::IsLanguageSupported(preferred))
                    engine = OcrEngine::TryCreateFromLanguage(preferred);
            }
        }
        if (!engine)
            engine = OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) {
            const auto available = OcrEngine::AvailableRecognizerLanguages();
            if (available.Size() > 0)
                engine = OcrEngine::TryCreateFromLanguage(available.GetAt(0));
        }
        if (!engine) {
            output.engineUnavailable = true;
            output.error = QStringLiteral("Install a Windows language pack to use offline OCR.");
            return output;
        }

        const int maxDim = int(OcrEngine::MaxImageDimension());
        const QImage prepared = prepareOcrImage(image, maxDim);
        if (prepared.isNull()) {
            output.error = QStringLiteral("Couldn’t prepare the captured region.");
            return output;
        }

        const size_t rowBytes = size_t(prepared.width()) * 4;
        const size_t totalBytes = rowBytes * size_t(prepared.height());
        if (totalBytes == 0 || totalBytes > 64 * 1024 * 1024) {
            output.error = QStringLiteral("Selected area is too large for OCR.");
            return output;
        }

        Buffer buffer(static_cast<uint32_t>(totalBytes));
        buffer.Length(static_cast<uint32_t>(totalBytes));
        auto byteAccess = buffer.as<::Windows::Storage::Streams::IBufferByteAccess>();
        uint8_t *destination = nullptr;
        winrt::check_hresult(byteAccess->Buffer(&destination));
        for (int y = 0; y < prepared.height(); ++y)
            std::memcpy(destination + size_t(y) * rowBytes, prepared.constScanLine(y), rowBytes);

        const auto bitmap = SoftwareBitmap::CreateCopyFromBuffer(
            buffer, BitmapPixelFormat::Bgra8, prepared.width(), prepared.height(), BitmapAlphaMode::Ignore);

        const auto recognized = engine.RecognizeAsync(bitmap).get();
        QStringList lines;
        for (const auto &line : recognized.Lines()) {
            const auto text = fromHstring(line.Text()).trimmed();
            if (!text.isEmpty())
                lines.append(text);
        }
        output.ok = true;
        output.lineCount = int(lines.size());
        output.text = lines.join(u'\n');
        return output;
    } catch (const winrt::hresult_error &) {
        output.error = QStringLiteral("Windows OCR couldn’t read the selection.");
        return output;
    }
}
