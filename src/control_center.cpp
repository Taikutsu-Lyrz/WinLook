#include "control_center.h"
#include "clipboard_history.h"
#include "download_engine.h"
#include "youtube_downloader.h"
#include "agent_status.h"
#include "crisp_text.h"
#include "desktop_lyrics.h"
#include "browser_bridge.h"
#include "video_bookmarks.h"
#include "local_plugin.h"
#include "network_meter.h"
#include "desktop_widgets.h"
#include "peripheral_battery.h"
#include "screen_tools.h"
#include "file_converter.h"
#include "landrop_bridge.h"
#include "landrop_plugin.h"
#include "plugin_catalog.h"
#include "slider_drag_sound.h"
#include "motion.h"
#include "startup.h"
#include "track_waveform.h"
#include "weather.h"
#include "windows_notifications.h"

#include <QAbstractButton>
#include <QApplication>
#include <QBuffer>
#include <QCache>
#include <QChronoTimer>
#include <QButtonGroup>
#include <QCheckBox>
#include <QClipboard>
#include <QCursor>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QDialog>
#include <QDir>
#include <QDesktopServices>
#include <QTextDocument>
#include "release_updates.h"
#include <QPropertyAnimation>
#include <QDragEnterEvent>
#include <QDragLeaveEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QFile>
#include <QFileInfo>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QGridLayout>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QKeySequenceEdit>
#include <QLabel>
#include <QLineEdit>
#include <QLinearGradient>
#include <QLocale>
#include <QMimeData>
#include <QHideEvent>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPaintEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QProcess>
#include <QRadioButton>
#include <QPromise>
#include <QQueue>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QResizeEvent>
#include <QResource>
#include <QSaveFile>
#include <QScreen>
#include <QScrollArea>
#include <QMenu>
#include <QScrollBar>
#include <QSettings>
#include <QSet>
#include <QSignalBlocker>
#include <QSlider>
#include <QStandardPaths>
#include <QStyleHints>
#include <QStyleOptionToolButton>
#include <QStylePainter>
#include <QSvgRenderer>
#include <QTextLayout>
#include <QTextEdit>
#include <QThreadPool>
#include <QTimer>
#include <QToolButton>
#include <QtEndian>
#include <QUrl>
#include <QVariantAnimation>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <tuple>
#include <array>
#include <cmath>
#include <functional>
#include <map>
#include <numbers>
#include <optional>
#include <type_traits>
#include <utility>
#include <windows.h>
#include <dbt.h>
#include <lm.h>
#include <mmsystem.h>
#include <wtsapi32.h>
#include <xaudio2.h>

namespace {
constexpr int padding = 15;
constexpr QSize idlePill(132, 34);
constexpr QSize networkPill(200, 32);
constexpr QSize welcomePill(218, 54);
constexpr QSize wakePill(268, 54);
constexpr QSize playingPill(288, 52);
constexpr int lyricsStatusHeight = 26;
constexpr QSize lyricsStatusPill(playingPill.width(), playingPill.height() + lyricsStatusHeight);
constexpr QSize focusPill(200, 54);
constexpr QSize alertPill(388, 74);
constexpr QSize agentPill = playingPill;
const auto agentStatusPluginId = QStringLiteral("agent-status");
const auto videoBookmarksPluginId = QStringLiteral("video-bookmarks");
const auto networkMeterPluginId = QStringLiteral("network-meter");
const auto screenToolsPluginId = QStringLiteral("screen-tools");
const auto peripheralBatteryPluginId = QStringLiteral("peripheral-battery");
const auto desktopWidgetsPluginId = QStringLiteral("desktop-widgets");
constexpr QSize incomingPill(400, 116);
constexpr int shareWidth = 324;
constexpr int converterWidth = 392;
constexpr int quickColumns = 3;
constexpr qreal shellRadius = 30.0;
constexpr int panelWidth = 448;
constexpr int maxPanelColumns = 4;
constexpr int panelColumnWidth = 330;
constexpr int panelGutter = 16;
constexpr int panelSideMargin = 25;

enum class View { Compact, Panel, Settings, Share, Convert };
enum class FileDropAction { Share, Convert, Ask };
enum class FileDropMode { Ask, Split, Share, Convert };
const auto downloadId = QStringLiteral("youtube-downloader");
const auto converterPluginId = QStringLiteral("file-converter");
enum class SettingsPage { Overview, Displays, Alerts, Devices, Updates, Plugins, PluginDetails, VideoBookmarks, Widgets, WidgetDetails, ClipboardHistory, ClipboardDetail, NotificationHistory, NotificationDetail };
enum class PanelCloseMode { MinimizeButton, ClickOutside, LeaveWindow };
struct SettingsDestination {
    SettingsPage page;
    const char *title;
    const char *icon;
};
constexpr std::array settingsDestinations{
    SettingsDestination{SettingsPage::Displays, "Displays", "DeviceDesktop"},
    SettingsDestination{SettingsPage::Alerts, "Alerts", "Battery"},
    SettingsDestination{SettingsPage::ClipboardHistory, "Clipboard history", "Bookmark"},
    SettingsDestination{SettingsPage::Devices, "Devices", "UsbDevice"},
    SettingsDestination{SettingsPage::Updates, "Updates", "Repeat"}
};
enum class PillVisibility { Always, ShortcutAutoHide, ShortcutToggle };
constexpr int pillShortcutId = 0x574C;

bool registerPillShortcut(HWND receiver, const QKeySequence &sequence)
{
    if (sequence.count() != 1)
        return false;
    const auto chord = sequence[0];
    const auto modifiers = chord.keyboardModifiers();
    if (!(modifiers & (Qt::ControlModifier | Qt::AltModifier | Qt::MetaModifier)) ||
        (modifiers & (Qt::KeypadModifier | Qt::GroupSwitchModifier)))
        return false;
    UINT flags = MOD_NOREPEAT;
    if (modifiers & Qt::ControlModifier) flags |= MOD_CONTROL;
    if (modifiers & Qt::AltModifier) flags |= MOD_ALT;
    if (modifiers & Qt::ShiftModifier) flags |= MOD_SHIFT;
    if (modifiers & Qt::MetaModifier) flags |= MOD_WIN;
    const auto key = chord.key();
    UINT virtualKey = 0;
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9))
        virtualKey = UINT(key);
    else if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        virtualKey = VK_F1 + UINT(key - Qt::Key_F1);
    else {
        switch (key) {
        case Qt::Key_Space: virtualKey = VK_SPACE; break;
        case Qt::Key_Tab: virtualKey = VK_TAB; break;
        case Qt::Key_Return: virtualKey = VK_RETURN; break;
        case Qt::Key_Left: virtualKey = VK_LEFT; break;
        case Qt::Key_Right: virtualKey = VK_RIGHT; break;
        case Qt::Key_Up: virtualKey = VK_UP; break;
        case Qt::Key_Down: virtualKey = VK_DOWN; break;
        default:
            if (key >= 0x21 && key <= 0xffff) {
                const auto scanned = VkKeyScanW(wchar_t(key));
                if (scanned != -1 && (HIBYTE(scanned) & ~1) == 0) {
                    virtualKey = LOBYTE(scanned);
                    if (HIBYTE(scanned) & 1)
                        flags |= MOD_SHIFT;
                }
            }
            break;
        }
    }
    return virtualKey && RegisterHotKey(receiver, pillShortcutId, flags, virtualKey);
}
enum class Onboarding { Pending, Falling, Welcome, Preview, Complete };

class PageFadeEffect final : public QGraphicsOpacityEffect {
public:
    explicit PageFadeEffect(QWidget *widget)
        : QGraphicsOpacityEffect(widget), widget(widget), frame(widget->grab())
    {}

protected:
    void draw(QPainter *painter) override
    {
        if (opacity() <= 0)
            return;
        const auto bounds = sourceBoundingRect(Qt::LogicalCoordinates);
        painter->save();
        const auto mask = widget->mask();
        if (!mask.isEmpty())
            painter->setClipRegion(mask.translated(bounds.topLeft().toPoint()), Qt::IntersectClip);
        const auto position = bounds.topLeft() - QPointF(0, 6 * (1 - opacity()));
        painter->translate(pixelAligned(*painter, position) - bounds.topLeft());
        if (frame.isNull() || bounds.size().toSize() != frame.deviceIndependentSize().toSize()
            || QApplication::mouseButtons() != Qt::NoButton) {
            QGraphicsOpacityEffect::draw(painter);
        } else {
            painter->setOpacity(painter->opacity() * opacity());
            painter->drawPixmap(bounds.topLeft(), frame);
        }
        painter->restore();
    }

private:
    QWidget *widget;
    QPixmap frame;
};

QStringList localDropPaths(const QMimeData *mime)
{
    QStringList paths;
    for (const auto &url : mime->urls()) {
        if (url.isLocalFile())
            paths.append(url.toLocalFile());
    }
    paths.removeDuplicates();
    return paths;
}
struct Theme {
    bool dark = true;
    QColor shell, outline, card, cardOutline, quick, hover, foreground, subtle, inverse,
           inverseInk, track, fill, thumb, tick, wave;
};

Theme paletteFor(bool dark)
{
    if (dark)
        return {true, "#1d1d1f", "#39393b", "#272729", "#363638", "#2d2d2f", "#39393b",
                "#efefed", "#c9c9c5", "#e5e5e1", "#29292b", "#303032", "#7c7c78",
                "#d8d8d4", "#73736f", "#555557"};
    return {false, "#efefed", "#d5d5d1", "#fafaf8", "#e5e5e1", "#fafaf8", "#e0e0db",
            "#242424", "#5b5b56", "#292929", "#efefed", "#e0e0db", "#b6b6af",
            "#fafaf8", "#a5a59f", "#c0c0c0"};
}

const QStringList appearanceModes{QStringLiteral("System"), QStringLiteral("Light"),
                                  QStringLiteral("Dark"), QStringLiteral("True Black")};

Theme appearancePalette(bool dark, const QString &mode)
{
    auto theme = paletteFor(dark);
    if (mode == QStringLiteral("True Black")) {
        theme.shell = theme.card = theme.quick = Qt::black;
        theme.outline = theme.cardOutline = QColor("#262629");
        theme.hover = QColor("#242426");
        theme.foreground = QColor("#fafafa");
        theme.subtle = QColor("#aeaeb2");
    }
    return theme;
}

Theme islandTheme(Theme theme)
{
    if (theme.shell == Qt::black) {
        theme.quick = QColor("#242426");
        theme.card = QColor("#161618");
    }
    return theme;
}

QFont islandFont(int pixels, QFont::Weight weight = QFont::Normal)
{
    auto font = uiFont(14, weight);
    font.setPixelSize(pixels);
    return font;
}

class CrispLineEdit final : public QLineEdit {
public:
    CrispLineEdit(const QString &text, const QColor &ink, const QColor &muted)
        : QLineEdit(text), ink(ink), muted(muted) {}

protected:
    void paintEvent(QPaintEvent *event) override
    {
        if (hasFocus() || hasSelectedText()) {
            QLineEdit::paintEvent(event);
            return;
        }
        QStylePainter painter(this);
        QStyleOptionFrame option;
        initStyleOption(&option);
        painter.drawPrimitive(QStyle::PE_PanelLineEdit, option);
        const auto area = style()->subElementRect(QStyle::SE_LineEditContents, &option, this).adjusted(1, 0, -1, 0);
        painter.setClipRect(area);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(font());
        const auto displayed = displayText();
        drawCrispText(painter, area, QStyle::visualAlignment(layoutDirection(), alignment()),
                      fontMetrics().elidedText(displayed.isEmpty() ? placeholderText() : displayed,
                                               Qt::ElideRight, area.width()),
                      displayed.isEmpty() || !isEnabled() ? muted : ink);
    }

private:
    QColor ink, muted;
};

void fitText(QLabel *label, const QString &value, int width)
{
    label->setText(label->fontMetrics().elidedText(value, Qt::ElideRight, width));
    label->setToolTip(label->text() == value ? QString() : value);
}

QStringList previewLines(const QString &text, const QFont &font, int width, int maximumLines)
{
    QTextLayout layout(text, font);
    QTextOption options;
    options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    layout.setTextOption(options);
    QStringList lines;
    layout.beginLayout();
    for (int index = 0; index < maximumLines; ++index) {
        auto line = layout.createLine();
        if (!line.isValid())
            break;
        line.setLineWidth(qMax(1, width));
        const bool truncated = index + 1 == maximumLines && line.textStart() + line.textLength() < text.size();
        lines.append(truncated ? QFontMetrics(font).elidedText(text.sliced(line.textStart()), Qt::ElideRight, width)
                               : text.mid(line.textStart(), line.textLength()).trimmed());
    }
    layout.endLayout();
    return lines;
}

class AgentReplyLabel final : public CrispLabel {
public:
    AgentReplyLabel(QString text, const QColor &ink) : CrispLabel({}, ink), reply(std::move(text))
    {
        setObjectName(QStringLiteral("AgentReplyPreview"));
        setFont(uiFont(11));
        setTextFormat(Qt::PlainText);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setWordWrap(true);
        setFixedHeight(2 * (fontMetrics().height() + 1));
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        CrispLabel::resizeEvent(event);
        const auto lines = previewLines(reply, font(), contentsRect().width(), 2);
        setText(lines.join(u'\n'));
        setToolTip(text() == reply ? QString() : reply);
    }

private:
    QString reply;
};

QString timeText(qint64 milliseconds)
{
    const auto seconds = milliseconds / 1000;
    const QLatin1Char zero('0');
    if (seconds >= 3600)
        return QStringLiteral("%1:%2:%3").arg(seconds / 3600)
            .arg(seconds / 60 % 60, 2, 10, zero).arg(seconds % 60, 2, 10, zero);
    return QStringLiteral("%1:%2").arg(seconds / 60).arg(seconds % 60, 2, 10, zero);
}

QString focusCountdown(qint64 remainingMs)
{
    const auto seconds = (qMax<qint64>(0, remainingMs) + 999) / 1000;
    const auto text = timeText(seconds * 1000);
    return seconds < 600 ? u'0' + text : text;
}

QString windowsAccountName()
{
    wchar_t username[UNLEN + 1]{};
    DWORD size = DWORD(std::size(username));
    if (!GetUserNameW(username, &size))
        return {};

    QString displayName;
    LPBYTE data = nullptr;
    if (NetUserGetInfo(nullptr, username, 10, &data) == NERR_Success) {
        const auto *account = reinterpret_cast<const USER_INFO_10 *>(data);
        if (account && account->usri10_full_name)
            displayName = QString::fromWCharArray(account->usri10_full_name).simplified();
    }
    if (data)
        NetApiBufferFree(data);
    return displayName.isEmpty() ? QString::fromWCharArray(username) : displayName;
}

QString timeOfDayGreeting()
{
    const int hour = QTime::currentTime().hour();
    if (hour >= 5 && hour < 12)
        return QStringLiteral("Good Morning");
    if (hour >= 12 && hour < 17)
        return QStringLiteral("Good Afternoon");
    return QStringLiteral("Good Evening");
}

QString asset(const Theme &theme, const QString &name, bool settings = false)
{
    const QString folder = settings ? theme.dark ? QStringLiteral("settings") : QStringLiteral("settingsLight")
                                    : theme.dark ? QStringLiteral("dark") : QStringLiteral("light");
    return QStringLiteral(":/assets/%1/img%2.svg").arg(folder, name);
}

QPixmap designPixmap(const QString &path, qreal dpr, QSize logicalSize = {})
{
    static QCache<QString, QPixmap> cache(2048); // KiB across all themes and display scales
    if (path.isEmpty())
        return {};
    const auto key = QStringLiteral("%1|%2|%3x%4").arg(path).arg(dpr).arg(logicalSize.width()).arg(logicalSize.height());
    if (const auto *found = cache.object(key))
        return *found;
    QSvgRenderer renderer(path);
    if (!renderer.isValid())
        return {};
    QPixmap image((QSizeF(logicalSize.isValid() ? logicalSize : renderer.defaultSize()) * dpr).toSize());
    image.setDevicePixelRatio(dpr);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    renderer.render(&painter, QRectF(QPointF(), image.deviceIndependentSize()));
    painter.end();
    cache.insert(key, new QPixmap(image), 1 + image.width() * image.height() / 256);
    return image;
}

void drawAsset(QPainter &painter, const QString &path, const QPointF &center)
{
    const auto image = designPixmap(path, painter.device()->devicePixelRatioF());
    const auto size = image.deviceIndependentSize();
    painter.drawPixmap(center - QPointF(size.width() / 2, size.height() / 2), image);
}

QLabel *assetLabel(const QString &path)
{
    auto *label = new QLabel;
    label->setPixmap(designPixmap(path, qApp->devicePixelRatio()));
    label->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    return label;
}

QVBoxLayout *column(QWidget *parent, QMargins margins = {}, int spacing = 0)
{
    auto *layout = new QVBoxLayout(parent);
    layout->setContentsMargins(margins);
    layout->setSpacing(spacing);
    return layout;
}

QHBoxLayout *row(QWidget *parent = nullptr, int spacing = 0)
{
    auto *layout = parent ? new QHBoxLayout(parent) : new QHBoxLayout;
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(spacing);
    return layout;
}

void roundRect(QPainter &p, QRectF rect, const QColor &fill, qreal radius, const QColor &line = {})
{
    p.setPen(line.isValid() ? QPen(line, 1) : QPen(Qt::NoPen));
    p.setBrush(fill);
    if (line.isValid())
        rect.adjust(0.5, 0.5, -0.5, -0.5);
    p.drawRoundedRect(rect, radius, radius);
}

enum class Activity { Automatic, Transfer, Agent, Music, Focus, Notice };
constexpr int satelliteWidth = 56;
constexpr int satelliteStride = satelliteWidth + 8;

void paintIslandShadow(QPainter &p, const QRect &damage, const QRectF &box, const Theme &theme,
                       qreal elevation, qreal shadowOpacity, bool silhouette = false)
{
    if (shadowOpacity <= 0)
        return;
    const auto radius = qMin(shellRadius, qMin(box.width(), box.height()) / 2);
    // The opaque shell covers the shadows inside it. Blend only near its edges.
    const auto interior = box.toAlignedRect().adjusted(2, 2, -2, -2);
    const int corner = qCeil(radius);
    auto shadowClip = QRegion(damage).subtracted(QRegion(interior.adjusted(corner, 0, -corner, 0)));
    shadowClip -= QRegion(interior.adjusted(0, corner, 0, -corner));
    p.save();
    if (!silhouette)
        p.setClipRegion(shadowClip, Qt::IntersectClip);
    const auto shadowOffset = 2.0 + 3.0 * elevation;
    for (int layer = 9; layer >= 1; layer -= 2) {
        const qreal spread = layer * (0.85 + 0.15 * elevation);
        const int alpha = qRound(((theme.dark ? 7 : 5) + 3 * elevation) * shadowOpacity);
        roundRect(p, box.adjusted(-spread, -spread + shadowOffset, spread, spread + shadowOffset),
                  QColor(0, 0, 0, alpha), radius + spread);
    }
    p.restore();
}

// Captured only while the compact shell is splitting or joining. The large
// activity stays live and interactive; the moving icons use their native DPI.
struct IslandMotion {
    struct Side {
        QList<QPixmap> left, right;
        bool empty() const { return left.isEmpty() && right.isEmpty(); }
    };
    Side before, after;
    QPixmap previousContent;
    qreal previousOpacity = 0;
    QRectF body;
    qreal progress = 0;

    bool active() const { return !before.empty() || !after.empty(); }

    void advance(const QRectF &box, qreal time)
    {
        const bool joining = before.left.size() + before.right.size() > after.left.size() + after.right.size();
        // Reserve the end of the join for a small horizontal recoil after contact.
        const qreal phase = qBound(0., time / (joining ? .76 : .9), 1.);
        progress = phase * phase * (3 - 2 * phase);
        previousOpacity = 1 - springCloseEase(time * 2);
        const auto inset = [&](int a, int b) { return satelliteStride * std::lerp(qreal(a), qreal(b), progress); };
        body = box.adjusted(inset(before.left.size(), after.left.size()), 0,
                            -inset(before.right.size(), after.right.size()), 0);
        if (joining) {
            const qreal impact = qBound(0., (time - .48) / .52, 1.);
            const qreal ripple = 7 * std::sin(3 * std::numbers::pi * impact) * std::pow(1 - impact, 2);
            if (before.left.size() > after.left.size())
                body.adjust(-ripple, 0, .3 * ripple, 0);
            if (before.right.size() > after.right.size())
                body.adjust(-.3 * ripple, 0, ripple, 0);
        }
    }

    void paint(QPainter &p, const Theme &theme, const QRect &damage, qreal elevation, qreal opacity) const
    {
        paintIslandShadow(p, damage, body, theme, elevation, opacity);
        QPainterPath shape;
        const auto radius = qMin(shellRadius, body.height() / 2);
        shape.addRoundedRect(body.adjusted(.5, .5, -.5, -.5), radius, radius);
        struct Icon { QPointF center; QPixmap image; qreal opacity; };
        QList<Icon> icons;
        const auto side = [&](const QList<QPixmap> &from, const QList<QPixmap> &to, int direction) {
            qreal edge = direction < 0 ? body.left() : body.right();
            for (int i = 0; i < qMax(from.size(), to.size()); ++i) {
                const bool stays = i < from.size() && i < to.size();
                const qreal amount = stays ? 1. : i < to.size() ? progress : 1 - progress;
                if (amount <= 0)
                    continue;
                // Pin the top and bottom. Only the sides compress as the drop pulls free.
                const auto w = satelliteWidth - 15 * std::sin(std::numbers::pi * amount);
                const auto h = qMin(body.height(), 52.);
                const auto anchor = edge;
                edge += direction * satelliteStride * amount;
                const QPointF center(edge - direction * w / 2, body.center().y());
                const QRectF bubble(center.x() - w / 2, center.y() - h / 2, w, h);
                paintIslandShadow(p, damage, bubble, theme, elevation, opacity * amount);
                QPainterPath cap;
                cap.addRoundedRect(bubble.adjusted(.5, .5, -.5, -.5), h / 2, h / 2);
                shape = shape.united(cap);
                const qreal gap = direction * (edge - anchor) - w;
                if (gap > -24 && gap < 7.99) {
                    // Blend the facing curves into a narrowing neck, mirrored for a left badge.
                    const auto neck = qBound(0., (8 - gap) / 32, 1.);
                    const auto half = h * .49;
                    const auto rx = qMin(w, h) * .5;
                    const auto waist = half * std::sqrt(neck) * .85;
                    const auto reach = qMax(2., radius * (.27 + .58 * neck));
                    const auto extent = waist + (half - waist) * (.25 + .5 * neck);
                    const auto point = [&](qreal x, qreal y) {
                        return QPointF(anchor + direction * x, body.center().y() + y);
                    };
                    QPainterPath bridge;
                    bridge.moveTo(point(-reach, -extent));
                    bridge.cubicTo(point(-reach * .45, -extent), point(gap / 2 - 4, -waist), point(gap / 2, -waist));
                    bridge.cubicTo(point(gap / 2 + 4, -waist), point(gap + rx * .45, -extent), point(gap + rx, -extent));
                    bridge.lineTo(point(gap + rx, extent));
                    bridge.cubicTo(point(gap + rx * .45, extent), point(gap / 2 + 4, waist), point(gap / 2, waist));
                    bridge.cubicTo(point(gap / 2 - 4, waist), point(-reach * .45, extent), point(-reach, extent));
                    bridge.closeSubpath();
                    shape = shape.united(bridge);
                }
                icons.append({center, i < to.size() ? to[i] : from[i], qBound(0., (amount - .5) * 2, 1.)});
            }
        };
        side(before.left, after.left, -1);
        side(before.right, after.right, 1);
        p.setPen(QPen(theme.outline, 1));
        p.setBrush(theme.shell);
        p.drawPath(shape);
        p.save();
        p.setClipPath(shape, Qt::IntersectClip);
        if (!previousContent.isNull() && previousOpacity > 0) {
            p.save();
            p.setClipRect(body, Qt::IntersectClip);
            p.setOpacity(previousOpacity);
            const auto size = previousContent.deviceIndependentSize();
            p.drawPixmap(pixelAligned(p, body.center() - QPointF(size.width(), size.height()) / 2), previousContent);
            p.restore();
        }
        for (const auto &icon : icons) {
            p.setOpacity(icon.opacity);
            const auto size = icon.image.deviceIndependentSize();
            p.drawPixmap(pixelAligned(p, icon.center - QPointF(size.width(), size.height()) / 2), icon.image);
        }
        p.restore();
    }
};

void paintIsland(QPainter &p, const QRect &damage, const QRectF &box, const Theme &theme,
                 qreal hover, qreal elevation, bool shadow,
                 const QPainterPath *silhouette = nullptr, qreal shadowOpacity = 1, const QLayout *parts = nullptr,
                 const IslandMotion *motion = nullptr)
{
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(damage, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing);
    if (motion && motion->active()) {
        motion->paint(p, theme, damage, elevation, shadow ? shadowOpacity : 0);
        return;
    }
    if (parts && parts->parentWidget()->width() == qRound(box.width())) {
        // A pending LayoutRequest invalidates QLayout::geometry() for a frame.
        // The child bounds remain valid, so never fill the gap with a single shell.
        // The layout and the paint pass share the same pixel boundaries throughout a drag.
        for (int i = 0; i < parts->count(); ++i) {
            auto *item = parts->itemAt(i);
            if (item->isEmpty())
                continue;
            const auto slot = item->widget()->geometry();
            const auto height = slot.width() == satelliteWidth ? qMin(52., box.height()) : box.height();
            const QRectF part(box.left() + slot.left(), box.center().y() - height / 2, slot.width(), height);
            if (shadow)
                paintIslandShadow(p, damage, part, theme, elevation, shadowOpacity);
            roundRect(p, part, theme.shell, qMin(shellRadius, qMin(part.height(), part.width()) / 2), theme.outline);
        }
        return;
    }
    const qreal radius = qMin(shellRadius, box.height() / 2.0);
    if (shadow)
        paintIslandShadow(p, damage, box, theme, elevation, shadowOpacity, silhouette != nullptr);
    const auto fill = hover <= 0 ? theme.shell : theme.dark ? theme.shell.lighter(100 + qRound(35 * hover))
                                                           : theme.shell.darker(100 + qRound(5 * hover));
    const auto outline = theme.dark ? theme.outline.lighter(100 + qRound(4 * elevation))
                                    : theme.outline.darker(100 + qRound(3 * elevation));
    if (silhouette) {
        p.setBrush(fill);
        p.setPen(QPen(outline, 1));
        p.drawPath(*silhouette);
    } else {
        roundRect(p, box, fill, radius, outline);
    }
}

void paintIdleHotspot(QPainter &painter, const QRect &damage, const QRect &pill)
{
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(damage, Qt::transparent);
    // Windows routes pointer input through zero-alpha pixels in layered windows.
    painter.fillRect(pill.adjusted(6, 5, -6, -5), QColor(0, 0, 0, 1));
}

bool hoveringPill(const QWidget &window, const QRect &pill)
{
    return window.underMouse() && pill.contains(window.mapFromGlobal(QCursor::pos()));
}

void paintWelcomeDrop(QPainter &p, const QRect &damage, const QRectF &pill, const Theme &theme, qreal progress)
{
    constexpr qreal impact = 0.42;
    constexpr qreal settled = 0.69;
    const auto center = pill.center();
    if (progress >= settled) {
        const auto spread = QEasingCurve(QEasingCurve::OutCubic).valueForProgress((progress - settled) / (1.0 - settled));
        const QSizeF size(std::lerp(22.0, pill.width(), spread), std::lerp(22.0, pill.height(), spread));
        paintIsland(p, damage, QRectF(center - QPointF(size.width() / 2, size.height() / 2), size), theme, 0, 0, true);
        return;
    }

    const qreal fall = qMin(progress / impact, 1.0);
    const qreal rebound = qMax(0.0, (progress - impact) / (settled - impact));
    const qreal settle = QEasingCurve(QEasingCurve::OutCubic).valueForProgress(rebound);
    const qreal impactY = center.y() + 24;
    const qreal spring = std::sin(rebound * std::numbers::pi);
    const qreal squash = spring * (1 - rebound);
    const bool falling = progress < impact;
    const qreal release = qMax(0.0, (fall - 0.55) / 0.45);
    const qreal height = 26 - 4 * settle - 11 * squash;
    const qreal y = std::lerp(impactY, center.y(), settle) - 10 * spring;
    const qreal bottom = falling ? std::lerp(25.0, impactY + 13, fall * fall) : y + height / 2;
    const qreal top = falling ? std::lerp(-4.0, bottom - 26, release * release) : y - height / 2;
    const qreal halfWidth = falling ? std::lerp(10.5, 4.5, fall) : (9 + 13 * settle + 12 * squash) / 2;
    const qreal neck = halfWidth * (1 - qMin(1.0, fall / 0.55));
    const qreal x = center.x();
    p.setCompositionMode(QPainter::CompositionMode_Source);
    p.fillRect(damage, Qt::transparent);
    p.setCompositionMode(QPainter::CompositionMode_SourceOver);
    p.setRenderHint(QPainter::Antialiasing);

    QPainterPath drop;
    const qreal shoulder = neck + halfWidth * std::lerp(0.12, 1.33, settle);
    const qreal curve = halfWidth * std::lerp(1.52, 1.33, settle);
    const qreal tip = std::lerp(top, bottom, 0.47 * (1 - settle));
    drop.moveTo(x + neck, top);
    drop.cubicTo(x + shoulder, tip, x + curve, bottom, x, bottom);
    drop.cubicTo(x - curve, bottom, x - shoulder, tip, x - neck, top);
    drop.closeSubpath();
    const int highlight = qRound(100 + 52 * (1 - settle));
    p.setBrush(theme.dark ? theme.shell.lighter(highlight) : theme.shell.darker(highlight));
    p.setPen(QPen(theme.dark ? theme.outline.lighter(highlight) : theme.outline.darker(highlight), 1));
    p.drawPath(drop);
}

void paintShortcutDrop(QPainter &p, const QRect &damage, const QRectF &pill, const Theme &theme, qreal progress)
{
    const auto smooth = [](qreal value) {
        const auto t = qBound(0.0, value, 1.0);
        return t * t * (3 - 2 * t);
    };
    if (progress >= 1) {
        paintIsland(p, damage, pill, theme, 0, 0, true);
        return;
    }

    constexpr qreal landing = .50;
    const auto travel = smooth(progress / landing);
    const auto spread = smooth((progress - .39) / .61);
    const auto impact = smooth((progress - .40) / .12) * (1 - smooth((progress - .53) / .22));
    const QSizeF size(std::lerp(19.0, pill.width(), spread) + 7 * impact,
                      std::lerp(29.0, pill.height(), spread) - 8 * impact);
    const auto center = QPointF(pill.center().x(), std::lerp(-24.0, pill.center().y(), travel) - 3 * impact);
    const QRectF box(center - QPointF(size.width() / 2, size.height() / 2), size);
    const auto edge = box.adjusted(.5, .5, -.5, -.5);
    const auto radius = std::min({shellRadius, edge.width() / 2, edge.height() / 2});
    const auto inset = std::lerp(edge.width() / 2, radius, spread);
    const auto shoulder = std::lerp(.67 * edge.height(), radius, spread);
    constexpr qreal arc = .55228475;
    const auto left = edge.left(), right = edge.right(), top = edge.top(), bottom = edge.bottom();
    const auto bottomShoulder = qMax(top + shoulder, bottom - radius);

    QPainterPath shape;
    shape.moveTo(left + inset, top);
    shape.lineTo(right - inset, top);
    shape.cubicTo(right - inset * (1 - arc * spread), top,
                  right, top + shoulder * (1 - arc), right, top + shoulder);
    shape.lineTo(right, bottomShoulder);
    shape.cubicTo(right, std::lerp(bottomShoulder, bottom, arc),
                  right - radius * (1 - arc), bottom, right - radius, bottom);
    shape.lineTo(left + radius, bottom);
    shape.cubicTo(left + radius * (1 - arc), bottom,
                  left, std::lerp(bottomShoulder, bottom, arc), left, bottomShoulder);
    shape.lineTo(left, top + shoulder);
    shape.cubicTo(left, top + shoulder * (1 - arc),
                  left + inset * (1 - arc * spread), top, left + inset, top);
    shape.closeSubpath();
    const auto shadow = smooth((spread - .45) / .55);
    paintIsland(p, damage, box, theme, 0, 0, shadow > 0, &shape, shadow);
}

void drawOffSwitch(QPainter &p, const QRectF &bounds, const Theme &theme)
{
    roundRect(p, bounds, theme.track, 11, theme.outline);
    p.setPen(Qt::NoPen);
    p.setBrush(theme.subtle);
    p.drawEllipse(bounds.topLeft() + QPointF(11, 11), 7.5, 7.5);
}

void animateTo(QVariantAnimation &animation, qreal amount, int duration)
{
    if (animation.endValue().toReal() == amount && animation.state() == QAbstractAnimation::Running)
        return;
    const auto current = animation.currentValue().toReal();
    if (qFuzzyCompare(current + 1, amount + 1)) {
        animation.stop();
        return;
    }
    animation.stop();
    animation.setStartValue(current);
    animation.setEndValue(amount);
    animation.setDuration(windowsAnimationsEnabled() ? duration : 0);
    animation.setEasingCurve(QEasingCurve::OutCubic);
    animation.start();
}

void animateTo(Spring &spring, qreal amount, int duration, qreal damping = 1.0)
{
    if (!windowsAnimationsEnabled())
        spring.jumpTo(amount);
    else
        spring.animateTo(amount, duration * 1.25 / 1000.0, damping);
}

class Surface : public QWidget {
public:
    Surface(QColor fill, int radius, QColor outline = {})
        : fill(std::move(fill)), outline(std::move(outline)), radius(radius)
    {
        hover.onChange([this] { update(); });
    }
    void enableHover() { interactive = true; }
protected:
    void enterEvent(QEnterEvent *) override
    {
        if (interactive)
            animateTo(hover, 1, 145);
    }
    void leaveEvent(QEvent *) override
    {
        if (interactive)
            animateTo(hover, 0, 165);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        roundRect(painter, rect(), fill, radius, outline);
        const int alpha = qRound(13 * hover.currentValue().toReal());
        if (alpha > 0) {
            const auto highlight = fill.lightness() < 128 ? QColor(255, 255, 255, alpha) : QColor(0, 0, 0, alpha);
            roundRect(painter, rect(), highlight, radius);
        }
    }
private:
    QColor fill, outline;
    int radius;
    bool interactive = false;
    Spring hover;
};

class ClipboardImagePreview final : public QWidget {
public:
    ClipboardImagePreview(QImage image, QColor background)
        : image(std::move(image)), background(std::move(background))
    {
        setObjectName(QStringLiteral("ClipboardHistoryDetailImage"));
        setAccessibleName(QStringLiteral("Saved clipboard image"));
        setMaximumWidth(320);
        setFixedHeight(216);
    }

    QSize sizeHint() const override { return QSize(320, 216); }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        const QRectF area(rect());
        roundRect(painter, area, background, 14);
        const QSizeF fitted = QSizeF(image.size()).scaled(area.size(), Qt::KeepAspectRatio);
        const QRectF target(area.center() - QPointF(fitted.width() / 2, fitted.height() / 2), fitted);
        QPainterPath mask;
        mask.addRoundedRect(target, 14, 14);
        painter.setClipPath(mask);
        painter.drawImage(target, image);
    }

private:
    const QImage image;
    const QColor background;
};

bool uiSoundsEnabled = true;

bool playUiSound(const QResource &sample, DWORD extraFlags = 0)
{
    // Embedded PCM stays in memory throughout asynchronous playback.
    return uiSoundsEnabled && sample.isValid() &&
        PlaySoundW(reinterpret_cast<LPCWSTR>(sample.data()), nullptr,
                   SND_MEMORY | SND_ASYNC | SND_NODEFAULT | extraFlags);
}

class SliderTick {
public:
    SliderTick(const QString &path, UINT32 queueLimit) : resource(path), queueLimit(queueLimit) {}
    ~SliderTick() { reset(); }

    void play()
    {
        if (!uiSoundsEnabled)
            return;
        if (!voice && !initialize())
            return;

        XAUDIO2_VOICE_STATE state{};
        voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (state.BuffersQueued >= queueLimit)
            return;
        if (FAILED(voice->SubmitSourceBuffer(&sample)) || FAILED(voice->Start()))
            reset();
    }

    void stop()
    {
        if (voice) {
            voice->Stop();
            voice->FlushSourceBuffers();
        }
    }

    bool playing() const
    {
        if (!voice)
            return false;
        XAUDIO2_VOICE_STATE state{};
        voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        return state.BuffersQueued != 0;
    }

private:
    bool initialize()
    {
        if (!loadSample())
            return false;
        if (FAILED(XAudio2Create(&engine)) ||
            FAILED(engine->CreateMasteringVoice(&output, XAUDIO2_DEFAULT_CHANNELS,
                                                XAUDIO2_DEFAULT_SAMPLERATE, 0, nullptr, nullptr,
                                                AudioCategory_SoundEffects)) ||
            FAILED(engine->CreateSourceVoice(&voice, &format))) {
            reset();
            return false;
        }
        return true;
    }

    bool loadSample()
    {
        const auto *data = resource.data();
        const auto length = resource.size();
        if (length < 12 || QByteArrayView(reinterpret_cast<const char *>(data), 4) != "RIFF" ||
            QByteArrayView(reinterpret_cast<const char *>(data + 8), 4) != "WAVE")
            return false;
        for (qsizetype offset = 12; offset + 8 <= length;) {
            const QByteArrayView tag(reinterpret_cast<const char *>(data + offset), 4);
            const auto size = qFromLittleEndian<quint32>(data + offset + 4);
            const auto *body = data + offset + 8;
            if (size > length - offset - 8)
                return false;
            if (tag == "fmt " && size >= 16) {
                format.wFormatTag = qFromLittleEndian<quint16>(body);
                format.nChannels = qFromLittleEndian<quint16>(body + 2);
                format.nSamplesPerSec = qFromLittleEndian<quint32>(body + 4);
                format.nAvgBytesPerSec = qFromLittleEndian<quint32>(body + 8);
                format.nBlockAlign = qFromLittleEndian<quint16>(body + 12);
                format.wBitsPerSample = qFromLittleEndian<quint16>(body + 14);
            } else if (tag == "data") {
                sample.AudioBytes = size;
                sample.pAudioData = body;
                sample.Flags = XAUDIO2_END_OF_STREAM;
            }
            offset += 8 + qsizetype(size) + (size & 1);
        }
        return format.wFormatTag == WAVE_FORMAT_PCM && sample.AudioBytes > 0;
    }

    void reset()
    {
        if (voice)
            std::exchange(voice, nullptr)->DestroyVoice();
        if (output)
            std::exchange(output, nullptr)->DestroyVoice();
        if (engine)
            std::exchange(engine, nullptr)->Release();
    }

    const QResource resource;
    const UINT32 queueLimit;
    WAVEFORMATEX format{};
    XAUDIO2_BUFFER sample{};
    IXAudio2 *engine = nullptr;
    IXAudio2MasteringVoice *output = nullptr;
    IXAudio2SourceVoice *voice = nullptr;
};

SliderTick &sliderTick()
{
    static SliderTick sound(QStringLiteral(":/assets/slider-tock.wav"), 2);
    return sound;
}

SliderTick &sliderSwipe()
{
    static SliderTick sound(QStringLiteral(":/assets/slider-swipe.wav"), 1);
    return sound;
}

void playClickSound()
{
    static const QResource click(QStringLiteral(":/assets/button-click.wav"));
    playUiSound(click, SND_NOSTOP);
}

void playToggleSound(bool enabled)
{
    static const QResource on(QStringLiteral(":/assets/toggle-on.wav"));
    static const QResource off(QStringLiteral(":/assets/toggle-off.wav"));
    playUiSound(enabled ? on : off, SND_NOSTOP);
}

void playTransferSound(bool completed)
{
    static const QResource success(QStringLiteral(":/assets/transfer-complete.wav"));
    static const QResource failure(QStringLiteral(":/assets/transfer-failed.wav"));
    playUiSound(completed ? success : failure);
}

void playIncomingTransferSound()
{
    static const QResource incoming(QStringLiteral(":/assets/transfer-incoming.wav"));
    playUiSound(incoming);
}

void enableClickSound(QAbstractButton *button)
{
    QObject::connect(button, &QAbstractButton::clicked, button, [] { playClickSound(); });
}

class PinButton : public QAbstractButton {
public:
    PinButton(const Theme &theme, const QString &title) : theme(theme), title(title)
    {
        setCheckable(true);
        setFixedSize(25, 25);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        connect(this, &QAbstractButton::toggled, this, [this] { updateLabel(); });
        connect(this, &QAbstractButton::clicked, this, [this](bool checked) { playToggleSound(checked); });
        updateLabel();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QColor ink = isChecked() ? theme.inverseInk : theme.subtle;
        const QColor fill = isChecked() ? theme.inverse : underMouse() ? theme.hover : Qt::transparent;
        roundRect(painter, rect(), fill, 8, hasFocus() ? theme.subtle : QColor());
        painter.translate(QRectF(rect()).center());
        painter.rotate(42);
        painter.setPen(QPen(ink, 1.25, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.setBrush(isChecked() ? QBrush(ink) : Qt::NoBrush);
        painter.drawPolygon(QPolygonF({{-3.3, -6}, {3.3, -6}, {2.1, -4.7}, {2.1, -1.2},
                                      {4, 1.1}, {-4, 1.1}, {-2.1, -1.2}, {-2.1, -4.7}}));
        painter.drawLine(QPointF(0, 1.1), QPointF(0, 6));
    }

private:
    void updateLabel()
    {
        const auto label = (isChecked() ? QStringLiteral("Unpin %1") : QStringLiteral("Pin %1")).arg(title);
        setAccessibleName(label);
        setToolTip(label);
        update();
    }

    Theme theme;
    QString title;
};

template<class Button>
class ThemedChoice final : public Button {
public:
    ThemedChoice(const Theme &theme, const QString &label, QWidget *parent)
        : Button(label, parent), theme(theme)
    {
        this->setAccessibleName(label);
        this->setToolTip(label);
        this->setFont(uiFont(13, QFont::DemiBold));
        this->setFixedHeight(36);
        this->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        this->setCursor(Qt::PointingHandCursor);
        this->setAttribute(Qt::WA_Hover);
        enableClickSound(this);
    }

protected:
    bool hitButton(const QPoint &position) const override { return this->rect().contains(position); }

    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setFont(this->font());
        const QRectF area(this->rect());
        const bool checked = this->isChecked();
        const bool focused = this->hasFocus();
        const auto fill = checked ? theme.hover : this->underMouse() ? theme.quick : theme.card;
        roundRect(painter, area, fill, 9, focused ? theme.subtle : QColor());

        constexpr bool single = std::is_same_v<Button, QRadioButton>;
        const QRectF mark(10, area.center().y() - 8, 16, 16);
        roundRect(painter, mark, checked ? theme.inverse : theme.shell,
                  single ? 8 : 4, checked ? QColor() : theme.subtle);
        const auto center = mark.center();
        if (checked && single) {
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme.inverseInk);
            painter.drawEllipse(center, 3.5, 3.5);
        } else if (checked) {
            painter.setPen(QPen(theme.inverseInk, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            painter.drawPolyline(QPolygonF({center + QPointF(-4, 0), center + QPointF(-1, 3), center + QPointF(4, -3)}));
        }
        const auto label = area.adjusted(35, 0, -10, 0);
        drawCrispText(painter, label, Qt::AlignLeft,
            painter.fontMetrics().elidedText(this->text(), Qt::ElideRight, int(label.width())),
            this->isEnabled() ? theme.foreground : theme.subtle);
    }

private:
    Theme theme;
};

class SelectorRow : public QAbstractButton {
public:
    SelectorRow(const Theme &theme, const QString &label, bool selected, const QString &number,
                const QString &icon, bool device = false) : theme(theme), selected(selected), number(number), icon(icon), device(device)
    {
        setText(label);
        setAccessibleName(label);
        setToolTip(label);
        setFixedHeight(device ? 34 : 38);
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        setFocusPolicy(Qt::StrongFocus);
        setAttribute(Qt::WA_Hover);
        setCursor(Qt::PointingHandCursor);
        enableClickSound(this);
        if (selected)
            setAccessibleDescription(QStringLiteral("Current selection"));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF area(rect());
        if (device) {
            roundRect(p, area, underMouse() || hasFocus() ? theme.quick : theme.card, 12,
                      hasFocus() ? theme.subtle : QColor());
            drawAsset(p, icon, QPointF(19, area.center().y()));
            p.setFont(islandFont(12, QFont::DemiBold));
            const auto available = area.adjusted(37, 0, -10, 0);
            drawCrispText(p, available, Qt::AlignLeft, p.fontMetrics().elidedText(text(), Qt::ElideRight,
                          int(available.width())), isEnabled() ? theme.foreground : theme.subtle);
            return;
        }
        if (selected || (isEnabled() && (underMouse() || hasFocus())))
            roundRect(p, area, selected ? theme.hover : theme.quick, 9, hasFocus() ? theme.subtle : QColor());

        int left = 11;
        if (!icon.isEmpty() || !number.isEmpty()) {
            const QRectF badge(7, 6, 26, 26);
            roundRect(p, badge, theme.shell, 7);
            if (!icon.isEmpty())
                drawAsset(p, icon, badge.center());
            else {
                p.setFont(uiFont(10, QFont::Bold));
                drawCrispText(p, badge, Qt::AlignCenter, number, theme.subtle);
            }
            left = 43;
        }
        if (selected) {
            const QPointF center(width() - 18, area.center().y());
            p.setPen(QPen(theme.foreground, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
            p.drawPolyline(QPolygonF({center + QPointF(-4, 0), center + QPointF(-1, 3), center + QPointF(5, -3)}));
        }
        const auto textArea = area.adjusted(left, 0, selected ? -34 : -10, 0);
        p.setFont(uiFont(13, selected ? QFont::Bold : QFont::DemiBold));
        const auto label = p.fontMetrics().elidedText(text(), Qt::ElideRight, qMax(0, int(textArea.width())));
        drawCrispText(p, textArea, Qt::AlignLeft, label, isEnabled() || selected ? theme.foreground : theme.subtle);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter)
            click();
        else if (event->key() == Qt::Key_Down || event->key() == Qt::Key_Up)
            focusNextPrevChild(event->key() == Qt::Key_Down);
        else
            QAbstractButton::keyPressEvent(event);
    }

private:
    Theme theme;
    bool selected;
    QString number, icon;
    bool device;
};

class SelectorPopup : public Surface {
public:
    SelectorPopup(QWidget *owner, QWidget *anchor, const Theme &theme, const QString &title,
                  const QString &detail = {})
        : Surface(theme.card, 17, theme.cardOutline), anchor(anchor), theme(theme)
    {
        setParent(owner, Qt::Popup | Qt::FramelessWindowHint | Qt::NoDropShadowWindowHint);
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_DeleteOnClose);
        setAccessibleName(title);
        setFocusPolicy(Qt::StrongFocus);
        layout = column(this, QMargins(12, 11, 12, 11), 8);
        auto *header = row(nullptr, 8);
        header->setContentsMargins(5, 0, 5, 0);
        header->addWidget(textLabel(title, 16, theme.foreground, QFont::Bold));
        header->addStretch();
        if (!detail.isEmpty())
            header->addWidget(textLabel(detail, 11, theme.subtle));
        layout->addLayout(header);
        connect(anchor, &QObject::destroyed, this, &QWidget::close);
    }

    QVBoxLayout *addList(int count, int visibleRows, QWidget *parent = nullptr)
    {
        auto *list = new QScrollArea;
        list->setFrameShape(QFrame::NoFrame);
        list->setWidgetResizable(true);
        list->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        list->setStyleSheet(QStringLiteral(
            "QScrollArea { background: transparent; border: 0; }"
            "QScrollBar:vertical { background: transparent; width: 6px; margin: 1px; }"
            "QScrollBar::handle:vertical { background: %1; border-radius: 2px; min-height: 20px; }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }")
            .arg(theme.outline.name()));
        auto *items = new QWidget;
        list->setWidget(items);
        items->setAutoFillBackground(false);
        list->viewport()->setAutoFillBackground(false);
        auto *entries = column(items, {}, 3);
        entries->setAlignment(Qt::AlignTop);
        const int height = 41 * qBound(1, count, visibleRows) - 3;
        list->setFixedHeight(height);
        connect(qApp, &QApplication::focusChanged, list, [list, items](QWidget *, QWidget *focus) {
            if (focus && items->isAncestorOf(focus))
                list->ensureWidgetVisible(focus, 0, 1);
        });
        if (parent)
            parent->layout()->addWidget(list);
        else
            layout->addWidget(list);
        return entries;
    }

    void addChoice(QVBoxLayout *entries, const QString &label, std::function<void()> choose = {},
                   bool selected = false, const QString &number = {}, const QString &icon = {})
    {
        auto *choice = new SelectorRow(theme, label, selected, number, icon);
        choice->setEnabled(bool(choose));
        if (choose)
            bind(choice, std::move(choose));
        entries->addWidget(choice);
    }

    void addFooter(const QString &first, std::function<void()> firstAction,
                   const QString &second, std::function<void()> secondAction)
    {
        auto *divider = new Surface(theme.cardOutline, 0);
        divider->setFixedHeight(1);
        layout->addWidget(divider);
        auto *actions = row(nullptr, 6);
        for (auto [label, action] : {std::pair(first, firstAction), std::pair(second, secondAction)}) {
            auto *button = new CrispToolButton(theme.foreground);
            enableClickSound(button);
            button->setText(label);
            button->setFont(uiFont(11, QFont::DemiBold));
            button->setFocusPolicy(Qt::StrongFocus);
            button->setCursor(Qt::PointingHandCursor);
            button->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
            button->setFixedHeight(30);
            button->setEnabled(bool(action));
            button->setStyleSheet(QStringLiteral(
                "QToolButton { color: %1; background: %2; border: 1px solid transparent; border-radius: 8px; }"
                "QToolButton:hover { background: %3; } QToolButton:focus { border-color: %4; }"
                "QToolButton:disabled { color: %4; }")
                .arg(theme.foreground.name(), theme.shell.name(), theme.hover.name(), theme.subtle.name()));
            if (action)
                bind(button, std::move(action));
            actions->addWidget(button);
        }
        layout->addLayout(actions);
    }

    void open(int preferredWidth, Qt::AlignmentFlag horizontal = Qt::AlignLeft)
    {
        alignment = horizontal;
        setFixedWidth(qMin(preferredWidth, anchor->screen()->availableGeometry().width() - 16));
        alignToAnchor();
        show();
        setFocus(Qt::PopupFocusReason);
    }

    bool isAnchoredTo(const QWidget *button) const { return anchor.data() == button; }
    void addContent(QWidget *content) { layout->addWidget(content); }

    std::function<void()> dismissed;
    std::function<void(const QPoint &)> outsidePressed;

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        const bool outside = !rect().contains(event->position().toPoint());
        const auto global = event->globalPosition().toPoint();
        if (outside && event->button() == Qt::LeftButton && anchor &&
            anchor->rect().contains(anchor->mapFromGlobal(global))) {
            // Let the popup close without replaying this press to the button that opened it.
            setAttribute(Qt::WA_NoMouseReplay);
        }
        Surface::mousePressEvent(event);
        if (outside && outsidePressed)
            outsidePressed(global);
    }

    void hideEvent(QHideEvent *event) override
    {
        Surface::hideEvent(event);
        if (auto onDismissed = std::exchange(dismissed, {}))
            onDismissed();
        deleteLater();
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (event->key() == Qt::Key_Escape)
            close();
        else
            Surface::keyPressEvent(event);
    }

private:
    void bind(QAbstractButton *button, std::function<void()> action)
    {
        connect(button, &QAbstractButton::clicked, this, [this, action = std::move(action)] {
            close();
            action();
        });
    }

    void alignToAnchor()
    {
        if (!anchor)
            return;
        layout->activate();
        adjustSize();
        const auto screen = anchor->screen()->availableGeometry().adjusted(8, 8, -8, -8);
        const auto top = anchor->mapToGlobal(QPoint());
        const int below = top.y() + anchor->height() + 6;
        const int above = top.y() - height() - 6;
        const int y = below + height() <= screen.bottom() ? below : above;
        const int x = alignment == Qt::AlignRight ? top.x() + anchor->width() - width() : top.x();
        move(qBound(screen.left(), x, qMax(screen.left(), screen.right() - width() + 1)),
             qBound(screen.top(), y, qMax(screen.top(), screen.bottom() - height() + 1)));
    }

    QPointer<QWidget> anchor;
    Theme theme;
    QVBoxLayout *layout = nullptr;
    Qt::AlignmentFlag alignment = Qt::AlignLeft;
};

class MotionButton : public QAbstractButton {
public:
    MotionButton(const Theme &theme, const QString &name, QSize size, QString icon = {},
                 QColor fill = Qt::transparent, QColor ink = {}, int radius = 16)
        : theme(theme), icon(std::move(icon)), fill(std::move(fill)),
          ink(ink.isValid() ? ink : theme.foreground), radius(radius)
    {
        setAccessibleName(name);
        setToolTip(name);
        setFocusPolicy(Qt::StrongFocus);
        setCursor(Qt::PointingHandCursor);
        connect(this, &QAbstractButton::clicked, this, [this](bool checked) {
            if (sound == Sound::Toggle)
                playToggleSound(checked);
            else if (sound == Sound::Click)
                playClickSound();
        });
        if (size.width() > 0)
            setFixedWidth(size.width());
        if (size.height() > 0)
            setFixedHeight(size.height());
        response.onChange([this] { update(); });
        connect(this, &QAbstractButton::pressed, this, [this] {
            if (pressFeedback)
                animateTo(response, 2, 85);
        });
        connect(this, &QAbstractButton::released, this, [this] {
            if (pressFeedback)
                animateTo(response, hoverFeedback && underMouse() ? 1 : 0, 155);
        });
    }

    void setIconAsset(const QString &path)
    {
        if (icon != path) {
            icon = path;
            update();
        }
    }
    void setSelected(bool value)
    {
        if (selected != value) {
            selected = value;
            update();
        }
    }
    void setStroke(QColor color) { stroke = std::move(color); update(); }
    void setCaption(const QString &value, int pixels = 11)
    {
        caption = value;
        fontSize = pixels;
        if (toolTip() == value)
            setToolTip({});
        update();
    }
    void setSubcaption(const QString &value)
    {
        if (subcaption != value) {
            subcaption = value;
            update();
        }
    }

    void setPlayGlyph(bool enabled)
    {
        if (playGlyph != enabled) {
            playGlyph = enabled;
            update();
        }
    }
    void setSwitchOff(bool value) { switchOff = value; update(); }
    enum class Sound { Click, Toggle, Silent };
    void setSound(Sound value) { sound = value; }
    void setLayoutRow() { layoutRow = true; }
    void setHoverFeedback(bool enabled) { hoverFeedback = enabled; }
    void setPressFeedback(bool enabled) { pressFeedback = enabled; }
    void useCompactCaption() { compactCaption = true; }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QAbstractButton::enterEvent(event);
        if (hoverFeedback)
            animateTo(response, 1, 130);
    }

    void leaveEvent(QEvent *event) override
    {
        QAbstractButton::leaveEvent(event);
        if (!isDown())
            animateTo(response, 0, 155);
    }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF area(rect());
        const auto center = area.center();
        const qreal amount = response.currentValue().toReal();
        const qreal resting = qMin(1.0, amount);
        const qreal compress = qMax(0.0, amount - 1);
        const qreal scale = caption.isEmpty() ? 1.0 - 0.065 * compress : 1.0;
        p.translate(center);
        p.scale(scale, scale);
        p.translate(-center);
        const bool quick = !layoutRow && !subcaption.isEmpty();
        const QColor foreground = quick && selected ? theme.inverseInk : ink;
        const QColor base = selected ? quick ? theme.inverse : theme.hover : fill;
        if (base.alpha() > 0)
            roundRect(p, area, base, radius, stroke);
        if (isEnabled() && amount > 0.0) {
            const bool darkInk = foreground.lightness() < 128;
            const int alpha = qRound(19 * resting);
            roundRect(p, area, darkInk ? QColor(0, 0, 0, alpha) : QColor(255, 255, 255, alpha), radius);
        }
        p.setOpacity(isEnabled() ? 1.0 : 0.38);
        if (layoutRow) {
            drawAsset(p, icon, QPointF(23, center.y()));
            p.setFont(uiFont(13, QFont::DemiBold));
            drawCrispText(p, area.adjusted(44, 0, -82, 0), Qt::AlignLeft, caption, ink);
            const QRectF state(width() - 72, center.y() - 11, 38, 22);
            if (isChecked())
                drawAsset(p, asset(theme, QStringLiteral("EnabledSwitch"), true), state.center());
            else
                drawOffSwitch(p, state, theme);
        } else if (quick) {
            drawAsset(p, icon, QPointF(center.x(), 29));
            p.setPen(foreground);
            p.setFont(uiFont(11, QFont::DemiBold));
            drawCrispText(p, QRectF(5, 50, width() - 10, 20), Qt::AlignCenter, caption, p.pen().color());
            p.setPen(selected ? theme.dark ? QColor("#62625e") : QColor("#d3d3cd") : theme.subtle);
            p.setFont(uiFont(10));
            const auto text = p.fontMetrics().elidedText(subcaption, Qt::ElideRight, width() - 14);
            drawCrispText(p, QRectF(5, 72, width() - 10, 16), Qt::AlignCenter, text, p.pen().color());
        } else if (switchOff) {
            drawOffSwitch(p, area, theme);
        } else if (!caption.isEmpty()) {
            p.setFont(compactCaption ? islandFont(fontSize, QFont::DemiBold) : uiFont(fontSize, QFont::DemiBold));
            p.setPen(foreground);
            if (!icon.isEmpty()) {
                const qreal textWidth = p.fontMetrics().horizontalAdvance(caption);
                drawAsset(p, icon, QPointF(center.x() + textWidth / 2 + 7, center.y()));
                drawCrispText(p, area.adjusted(0, 0, -20, 0), Qt::AlignCenter, caption, foreground);
            } else {
                drawCrispText(p, area, Qt::AlignCenter, caption, foreground);
            }
        } else if (playGlyph) {
            p.setPen(Qt::NoPen);
            p.setBrush(ink);
            p.drawPolygon(QPolygonF({center + QPointF(-4, -7), center + QPointF(7, 0),
                                     center + QPointF(-4, 7)}));
        } else {
            drawAsset(p, icon, center);
        }
        if (hasFocus() && focusVisible) {
            p.setOpacity(1);
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(theme.subtle, 1, Qt::DotLine));
            p.drawRoundedRect(area.adjusted(1, 1, -1, -1), radius, radius);
        }
    }

    void focusInEvent(QFocusEvent *event) override
    {
        focusVisible = event->reason() == Qt::TabFocusReason
            || event->reason() == Qt::BacktabFocusReason || event->reason() == Qt::ShortcutFocusReason;
        QAbstractButton::focusInEvent(event);
        update();
    }

private:
    Theme theme;
    QString icon, caption, subcaption;
    QColor fill, ink, stroke;
    int radius, fontSize = 11;
    bool compactCaption = false;
    bool selected = false;
    bool playGlyph = false;
    bool switchOff = false;
    bool focusVisible = false;
    bool layoutRow = false;
    bool hoverFeedback = true;
    bool pressFeedback = true;
    Sound sound = Sound::Click;
    Spring response;
};

class AlbumArt : public QWidget {
public:
    AlbumArt(QString fallback, int side) : fallback(std::move(fallback))
    {
        setFixedSize(side, side);
    }

    void setArt(const QPixmap &image)
    {
        if (artwork.cacheKey() != image.cacheKey()) {
            artwork = image;
            update();
        }
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        drawContent(p);
    }
public:
    void drawContent(QPainter &p) const
    {
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        if (artwork.isNull()) {
            if (width() == 28)
                drawAsset(p, QStringLiteral(":/assets/MidnightCityRecordArtwork1.svg"), QRectF(rect()).center());
            else
                drawAsset(p, fallback, QRectF(rect()).center());
            return;
        }
        QPainterPath clip;
        const qreal radius = width() <= 36 ? width() * .30 : 14;
        clip.addRoundedRect(QRectF(rect()), radius, radius);
        p.setClipPath(clip);
        const int side = qMin(artwork.width(), artwork.height());
        const QRect source((artwork.width() - side) / 2, (artwork.height() - side) / 2, side, side);
        p.drawPixmap(rect(), artwork, source);
    }

private:
    QString fallback;
    QPixmap artwork;
};

enum class BatteryWave { SoftSwell, DoubleRipple, RollingRibbon };
constexpr std::array batteryWaveNames{"Soft swell", "Double ripple", "Rolling ribbon"};
const QColor batteryChargeFill(QStringLiteral("#60D294"));

constexpr std::array usbIconNames{"USB", "Mouse", "Headphones", "Keyboard"};
constexpr std::array usbIconAssets{"UsbDevice", "UsbMouse", "UsbHeadphones", "UsbKeyboard"};

UsbIcon validUsbIcon(int value)
{
    return value >= 0 && value < int(usbIconAssets.size()) ? UsbIcon(value) : UsbIcon::Generic;
}

QString usbIconAsset(const Theme &theme, UsbIcon icon)
{
    return asset(theme, QString::fromLatin1(usbIconAssets[int(icon)]));
}

QString peripheralIconAsset(const Theme &theme, PeripheralKind kind)
{
    switch (kind) {
    case PeripheralKind::Headphones: return asset(theme, QStringLiteral("UsbHeadphones"));
    case PeripheralKind::Mouse: return asset(theme, QStringLiteral("UsbMouse"));
    case PeripheralKind::Keyboard: return asset(theme, QStringLiteral("UsbKeyboard"));
    case PeripheralKind::Gamepad: return asset(theme, QStringLiteral("UsbGamepad"));
    case PeripheralKind::Stylus: return asset(theme, QStringLiteral("UsbStylus"));
    case PeripheralKind::Generic: return asset(theme, QStringLiteral("BluetoothIcon"));
    }
    return asset(theme, QStringLiteral("BluetoothIcon"));
}

QColor peripheralBatteryColor(const Theme &theme, const PeripheralBatteryInfo &device, int lowThreshold)
{
    if (!device.connected) {
        auto muted = theme.subtle;
        muted.setAlpha(115);
        return muted;
    }
    if (device.power == PeripheralPowerState::Charging || device.power == PeripheralPowerState::Wired)
        return batteryChargeFill;
    const int critical = qMin(10, lowThreshold);
    if (device.percent >= 0 && lowThreshold > 0 && device.percent <= critical)
        return QColor(QStringLiteral("#FA8383"));
    if (device.percent >= 0 && lowThreshold > 0 && device.percent <= lowThreshold)
        return QColor(QStringLiteral("#F3B36C"));
    return batteryChargeFill;
}

class PeripheralBatteryGauge final : public QWidget {
public:
    PeripheralBatteryGauge(const Theme &theme, int percent, QColor fill, QWidget *parent = nullptr)
        : QWidget(parent), theme(theme), percent(qBound(0, percent, 100)), fill(std::move(fill))
    {
        setFixedSize(44, 8);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF track(rect());
        roundRect(painter, track, theme.track, 4);
        const qreal filled = track.width() * percent / 100.0;
        if (filled >= 2.0)
            roundRect(painter, QRectF(track.left(), track.top(), qMax<qreal>(6.0, filled), track.height()), fill, 4);
    }

private:
    Theme theme;
    int percent;
    QColor fill;
};

class ColorSwatchChip final : public QToolButton {
public:
    ColorSwatchChip(const Theme &theme, const QColor &color, const QString &hex, QWidget *parent = nullptr)
        : QToolButton(parent), theme(theme), color(color)
    {
        setCursor(Qt::PointingHandCursor);
        setFixedSize(34, 34);
        setAccessibleName(QStringLiteral("Copy color %1").arg(hex));
        setToolTip(QStringLiteral("%1 · %2").arg(hex, ScreenTools::formatRgb(color)));
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area = QRectF(rect()).adjusted(2, 2, -2, -2);
        const auto border = underMouse() || hasFocus() ? theme.foreground
            : color.lightness() < 128 ? QColor(255, 255, 255, 68) : QColor(0, 0, 0, 56);
        painter.setPen(QPen(border, underMouse() || hasFocus() ? 2.0 : 1.0));
        painter.setBrush(color);
        painter.drawRoundedRect(area, 10, 10);
    }

private:
    Theme theme;
    QColor color;
};

struct PillNotification : WindowsNotification {
    int batteryPercent = -1;
    QColor batteryFill;
    BatteryWave batteryWave = BatteryWave::SoftSwell;
    QString usbPath;
    UsbIcon usbIcon = UsbIcon::Generic;
    QColor swatchColor;
    QString iconAssetPath;
    bool agentNotice = false;
    bool clipboardNotice = false;
    bool isBattery() const { return batteryPercent >= 0; }
    bool isColorSwatch() const { return swatchColor.isValid(); }
    bool isWindows() const
    {
        return !agentNotice && !isBattery() && !isColorSwatch() && usbPath.isEmpty() && iconAssetPath.isEmpty();
    }
};

class NotificationBanner : public QWidget {
    static constexpr int iconSide = 44;
    static constexpr int iconGap = 10;
    static constexpr int leftMargin = 16;
    static constexpr int rightMargin = 15;
    static constexpr int verticalMargin = 10;

public:
    NotificationBanner(const Theme &theme, QWidget *parent)
        : QWidget(parent), theme(theme)
    {
        setObjectName(QStringLiteral("WindowsNotificationBanner"));
        notificationContent = new QWidget(this);
        column(this, {}, 0)->addWidget(notificationContent);
        auto *content = row(notificationContent, iconGap);
        content->setContentsMargins(leftMargin, verticalMargin, rightMargin, verticalMargin);
        art = new QLabel;
        art->setObjectName(QStringLiteral("NotificationAppIcon"));
        art->setFixedSize(iconSide, iconSide);
        art->setAlignment(Qt::AlignCenter);
        content->addWidget(art, 0, Qt::AlignVCenter);
        auto *labels = new QVBoxLayout;
        labels->setSpacing(1);
        app = textLabel({}, 10, theme.subtle, QFont::DemiBold);
        title = textLabel({}, 13, theme.foreground, QFont::Bold);
        body = textLabel({}, 11, theme.subtle);
        body->setWordWrap(true);
        for (auto *label : {app, title, body}) {
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
            labels->addWidget(label);
        }
        content->addLayout(labels, 1);
        batterySweep.setDuration(1150);
        batterySweep.setStartValue(0.0);
        batterySweep.setEndValue(1.0);
        batterySweep.setEasingCurve(QEasingCurve::OutCubic);
        connect(&batterySweep, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            sweep = value.toReal();
            update();
        });
    }

    QSize setNotification(const PillNotification &item, quint64 revision, int availableWidth, bool animate = true)
    {
        const auto scale = devicePixelRatioF();
        if (lastRevision == revision && lastWidth == availableWidth && lastScale == scale)
            return bannerSize;
        const bool newNotice = lastRevision != revision;
        lastRevision = revision;
        lastWidth = availableWidth;
        lastScale = scale;
        notificationContent->setVisible(!item.isBattery() && !item.isColorSwatch());
        if (item.isColorSwatch()) {
            batteryNotice = item;
            setAccessibleName(QStringLiteral("Color copied · %1").arg(item.title));
            const QFontMetrics titleMetrics(uiFont(15, QFont::Bold));
            const QFontMetrics subMetrics(uiFont(10));
            const QFontMetrics badgeMetrics(uiFont(10, QFont::DemiBold));
            const int textBlock = qMax(titleMetrics.horizontalAdvance(item.title), subMetrics.horizontalAdvance(item.body));
            const int badgeWidth = badgeMetrics.horizontalAdvance(QStringLiteral("Copied")) + 22;
            bannerSize = {qMin(availableWidth, qMax(268, leftMargin + 34 + 12 + textBlock + 14 + badgeWidth + rightMargin)), 58};
            if (newNotice) {
                batterySweep.stop();
                batterySweep.setDuration(680);
                sweep = 1;
                if (animate && windowsAnimationsEnabled()) {
                    sweep = 0;
                    batterySweep.start();
                }
            }
            update();
            return bannerSize;
        }
        if (item.isBattery()) {
            batteryNotice = item;
            setAccessibleName(item.title + QStringLiteral(" · ") + item.body);
            const QFontMetrics titleMetrics(uiFont(15, QFont::Bold));
            const QFontMetrics percentMetrics(uiFont(17, QFont::Bold));
            bannerSize = {qMin(availableWidth, qMax(268, titleMetrics.horizontalAdvance(item.title) +
                percentMetrics.horizontalAdvance(item.body) + leftMargin + rightMargin + 22)), 56};
            if (newNotice) {
                batterySweep.stop();
                batterySweep.setDuration(1150);
                sweep = 1;
                if (animate && windowsAnimationsEnabled()) {
                    sweep = 0;
                    batterySweep.start();
                }
            }
            update();
            return bannerSize;
        }
        batteryNotice = {};
        batterySweep.stop();
        setAccessibleName(item.agentNotice ? item.app + QStringLiteral(": ") + item.title : QString());
        constexpr int horizontalSpace = leftMargin + rightMargin + iconGap + iconSide;
        constexpr int maximumLines = 5;
        const int desired = std::max({app->fontMetrics().horizontalAdvance(item.app),
            title->fontMetrics().horizontalAdvance(item.title), body->fontMetrics().horizontalAdvance(item.body)});
        const int width = qMin(availableWidth, qBound(252, desired + horizontalSpace, 460));
        const int textWidth = qMax(1, width - horizontalSpace);
        app->setText(app->fontMetrics().elidedText(item.app, Qt::ElideRight, textWidth));
        title->setText(title->fontMetrics().elidedText(item.title, Qt::ElideRight, textWidth));

        QStringList wrapped;
        int bodyHeight = 0;
        if (!item.body.isEmpty()) {
            QTextLayout layout(item.body, body->font(), this);
            QTextOption options;
            options.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
            layout.setTextOption(options);
            layout.beginLayout();
            for (int i = 0; i < maximumLines; ++i) {
                auto line = layout.createLine();
                if (!line.isValid())
                    break;
                line.setLineWidth(textWidth);
                line.setLeadingIncluded(true);
                const bool truncated = i + 1 == maximumLines &&
                    line.textStart() + line.textLength() < item.body.size();
                wrapped.append(truncated
                    ? body->fontMetrics().elidedText(item.body.sliced(line.textStart()), Qt::ElideRight, textWidth)
                    : item.body.mid(line.textStart(), line.textLength()).trimmed());
                bodyHeight += qCeil(line.height());
            }
            layout.endLayout();
        }
        body->setText(wrapped.join(u'\n'));
        body->setVisible(!wrapped.isEmpty());
        body->setFixedHeight(bodyHeight + 1);
        const auto logo = visibleLogo(item.icon);
        if (!item.usbPath.isEmpty()) {
            art->setPixmap(designPixmap(usbIconAsset(theme, item.usbIcon), scale, QSize(42, 42)));
        } else if (!item.iconAssetPath.isEmpty()) {
            const int pixels = qRound(iconSide * scale);
            QPixmap badge(pixels, pixels);
            badge.setDevicePixelRatio(scale);
            badge.fill(Qt::transparent);
            QPainter painter(&badge);
            painter.setRenderHint(QPainter::Antialiasing);
            const QRect badgeArea(0, 0, iconSide, iconSide);
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme.track);
            painter.drawRoundedRect(badgeArea, 12, 12);
            const auto glyph = designPixmap(item.iconAssetPath, scale, QSize(22, 22));
            const auto glyphSize = glyph.deviceIndependentSize();
            painter.drawPixmap(QPointF((iconSide - glyphSize.width()) / 2.0, (iconSide - glyphSize.height()) / 2.0), glyph);
            painter.end();
            art->setPixmap(badge);
        } else if (logo.isNull()) {
            const int pixels = qRound(iconSide * scale);
            QPixmap badge(pixels, pixels);
            badge.setDevicePixelRatio(scale);
            badge.fill(Qt::transparent);
            QPainter painter(&badge);
            painter.setRenderHint(QPainter::Antialiasing);
            const QRect badgeArea(0, 0, iconSide, iconSide);
            painter.setPen(Qt::NoPen);
            painter.setBrush(theme.track);
            painter.drawRoundedRect(badgeArea, 12, 12);
            painter.setFont(uiFont(21, QFont::Bold));
            drawCrispText(painter, badgeArea, Qt::AlignCenter, item.app.left(1).toUpper(), theme.foreground);
            painter.end();
            art->setPixmap(badge);
        } else {
            const int pixels = qRound((iconSide - 4) * scale);
            auto image = QPixmap::fromImage(logo.scaled(pixels, pixels, Qt::KeepAspectRatio, Qt::SmoothTransformation));
            image.setDevicePixelRatio(scale);
            art->setPixmap(image);
        }
        bannerSize = {width, qMax(iconSide + 2 * verticalMargin,
                                23 + app->fontMetrics().height() + title->fontMetrics().height() + bodyHeight)};
        return bannerSize;
    }

    void previewBatteryWave(BatteryWave wave, bool animate)
    {
        setNotification({{QStringLiteral("Battery"), QStringLiteral("Charging"), QStringLiteral("96%"), {}, {}},
                         96, batteryChargeFill, wave}, lastRevision + 1, width(), animate);
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (batteryNotice.isColorSwatch()) {
            QPainter painter(this);
            painter.setRenderHint(QPainter::Antialiasing);
            const QRectF area(rect());
            const auto radius = qMin(shellRadius, height() / 2.0);
            QPainterPath outline;
            outline.addRoundedRect(area, radius, radius);
            painter.setClipPath(outline);

            // Soft translucent swatch bloom that sweeps across the pill on arrival and settles into a subtle accent tint.
            const QColor swatch = batteryNotice.swatchColor;
            const qreal pulse = std::sin(qBound(0.0, sweep, 1.0) * std::numbers::pi);
            QLinearGradient glow(area.left(), area.center().y(), area.right(), area.center().y());
            QColor leftTint = swatch;
            leftTint.setAlpha(qRound((theme.dark ? 78 : 58) + 88 * pulse));
            QColor midTint = swatch;
            midTint.setAlpha(qRound((theme.dark ? 20 : 16) + 70 * pulse));
            QColor rightTint = swatch;
            rightTint.setAlpha(qRound(36 * pulse));
            glow.setColorAt(0.0, leftTint);
            glow.setColorAt(0.42, midTint);
            glow.setColorAt(1.0, rightTint);
            painter.fillPath(outline, glow);

            constexpr qreal swatchSide = 34.0;
            const QRectF swatchRect(leftMargin, (height() - swatchSide) / 2.0, swatchSide, swatchSide);
            const QColor swatchBorder = swatch.lightness() < 128 ? QColor(255, 255, 255, 84) : QColor(0, 0, 0, 64);
            roundRect(painter, swatchRect, swatch, 10, swatchBorder);

            const auto badgeFont = uiFont(10, QFont::DemiBold);
            const auto badgeText = QStringLiteral("Copied");
            const qreal badgeW = QFontMetrics(badgeFont).horizontalAdvance(badgeText) + 18;
            const qreal badgeH = 24;
            const QRectF badgeRect(width() - rightMargin - badgeW, (height() - badgeH) / 2.0, badgeW, badgeH);
            roundRect(painter, badgeRect, theme.quick, 12, theme.cardOutline);
            painter.setFont(badgeFont);
            drawCrispText(painter, badgeRect, Qt::AlignCenter, badgeText, theme.foreground);

            const qreal textLeft = swatchRect.right() + 12;
            const qreal textWidth = qMax<qreal>(1, badgeRect.left() - textLeft - 10);
            const QRectF hexArea(textLeft, 9, textWidth, 21);
            const QRectF rgbArea(textLeft, 30, textWidth, 18);
            const auto titleFont = uiFont(15, QFont::Bold);
            painter.setFont(titleFont);
            drawCrispText(painter, hexArea, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(titleFont).elidedText(batteryNotice.title, Qt::ElideRight, qFloor(textWidth)),
                          theme.foreground);
            const auto subFont = uiFont(10);
            painter.setFont(subFont);
            drawCrispText(painter, rgbArea, Qt::AlignLeft | Qt::AlignVCenter,
                          QFontMetrics(subFont).elidedText(batteryNotice.body, Qt::ElideRight, qFloor(textWidth)),
                          theme.subtle);
            return;
        }
        if (!batteryNotice.isBattery())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area(rect());
        const auto radius = qMin(shellRadius, height() / 2.0);
        QPainterPath outline;
        outline.addRoundedRect(area, radius, radius);
        painter.setClipPath(outline);
        const auto edge = qBound(0.0, pixelAligned(painter,
            QPointF(width() * sweep * batteryNotice.batteryPercent / 100.0, 0)).x(), qreal(width()));
        const qreal crest = std::min({height() * 0.28, edge * 0.4, (width() - edge) * 0.4}) * 4 * sweep * (1 - sweep);
        const qreal h = height();
        const auto swell = [h](qreal x, qreal curve) {
            QPainterPath shape;
            shape.moveTo(0, 0);
            shape.lineTo(x, 0);
            shape.cubicTo(x + curve, h * 0.2, x + curve, h * 0.34, x, h * 0.5);
            shape.cubicTo(x - curve, h * 0.68, x - curve, h * 0.84, x, h);
            shape.lineTo(0, h);
            shape.closeSubpath();
            return shape;
        };
        const auto wave = batteryNotice.batteryWave;
        QPainterPath fill = swell(edge, crest);
        if (wave == BatteryWave::DoubleRipple && crest > 0.05) {
            const auto ripple = swell(edge + 1.45 * crest, 0.88 * crest);
            painter.fillPath(ripple, batteryNotice.batteryFill.darker(120));
            painter.fillPath(fill, batteryNotice.batteryFill);
            fill = ripple;
        } else if (wave == BatteryWave::RollingRibbon && crest > 0.05) {
            const qreal roll = qMin(crest, edge * 0.14);
            QPainterPath ribbon;
            ribbon.moveTo(0, roll);
            ribbon.cubicTo(edge * .22, 2.3 * roll, edge * .42, -.3 * roll, edge * .65, roll * .55);
            ribbon.quadTo(edge * .95, 2.05 * roll, edge + roll, 1.1 * roll);
            ribbon.cubicTo(edge + roll, h * .42, edge - .2 * roll, h * .72, edge - 1.35 * roll, h);
            ribbon.lineTo(0, h);
            ribbon.closeSubpath();
            QPainterPath backing;
            backing.moveTo(0, 0);
            backing.lineTo(edge - roll, 0);
            backing.cubicTo(edge + 2 * roll, roll * .65, edge + 1.35 * roll, h * .48, edge - 1.35 * roll, h);
            backing.lineTo(0, h);
            backing.closeSubpath();
            fill = backing.united(ribbon);
            painter.fillPath(fill, batteryNotice.batteryFill.darker(120));
            painter.fillPath(ribbon, batteryNotice.batteryFill);
        } else {
            painter.fillPath(fill, batteryNotice.batteryFill);
        }

        const auto percentFont = uiFont(17, QFont::Bold);
        const QRectF content = area.adjusted(leftMargin, 0, -rightMargin, 0);
        const auto titleFont = uiFont(15, QFont::Bold);
        const auto titleArea = content.adjusted(0, 0, -QFontMetrics(percentFont).horizontalAdvance(batteryNotice.body) - 14, 0);
        const auto headline = QFontMetrics(titleFont).elidedText(batteryNotice.title, Qt::ElideRight, qMax(0, qFloor(titleArea.width())));
        const auto drawLabels = [&](const QPainterPath &clip, const QColor &ink) {
            painter.save();
            painter.setClipPath(clip, Qt::IntersectClip);
            painter.setFont(titleFont);
            drawCrispText(painter, titleArea, Qt::AlignLeft, headline, ink);
            painter.setFont(percentFont);
            drawCrispText(painter, content, Qt::AlignRight, batteryNotice.body, ink);
            painter.restore();
        };
        drawLabels(outline.subtracted(fill), theme.foreground);
        drawLabels(fill, QColor(QStringLiteral("#162018")));
    }

private:
    QWidget *notificationContent = nullptr;
    PillNotification batteryNotice;
    QVariantAnimation batterySweep;
    qreal sweep = 0;
    static QImage visibleLogo(const QImage &image)
    {
        if (!image.hasAlphaChannel())
            return image;
        const auto argb = image.convertToFormat(QImage::Format_ARGB32);
        int left = argb.width(), top = argb.height(), right = -1, bottom = -1;
        for (int y = 0; y < argb.height(); ++y) {
            const auto *line = reinterpret_cast<const QRgb *>(argb.constScanLine(y));
            for (int x = 0; x < argb.width(); ++x) {
                if (qAlpha(line[x]) <= 12)
                    continue;
                left = qMin(left, x);
                top = qMin(top, y);
                right = qMax(right, x);
                bottom = qMax(bottom, y);
            }
        }
        if (right < left)
            return {};
        const auto bounds = QRect(QPoint(left, top), QPoint(right, bottom)).adjusted(-1, -1, 1, 1);
        return image.copy(bounds.intersected(image.rect()));
    }

    Theme theme;
    QLabel *art;
    QLabel *app;
    QLabel *title;
    QLabel *body;
    quint64 lastRevision = 0;
    int lastWidth = 0;
    qreal lastScale = 0;
    QSize bannerSize;
};

struct ArtworkPalette {
    QColor leading;
    QColor trailing;
    bool operator==(const ArtworkPalette &) const = default;
};

qreal perceivedLuminance(const QColor &color)
{
    const auto linear = [](qreal channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return .2126 * linear(color.redF()) + .7152 * linear(color.greenF()) + .0722 * linear(color.blueF());
}

QColor blendInk(const QColor &from, const QColor &to, qreal ratio)
{
    const auto blend = [ratio](qreal a, qreal b) { return float(a + (b - a) * ratio); };
    return QColor::fromRgbF(blend(from.redF(), to.redF()), blend(from.greenF(), to.greenF()),
                           blend(from.blueF(), to.blueF()));
}

QColor legibleAccent(QColor color, const QColor &background, const QColor &fallback)
{
    if (!color.isValid())
        return fallback;
    const auto base = perceivedLuminance(background);
    const auto contrast = [base](const QColor &candidate) {
        const auto luminance = perceivedLuminance(candidate);
        return (qMax(base, luminance) + .05) / (qMin(base, luminance) + .05);
    };
    if (contrast(color) >= 3.5)
        return color;
    const auto original = color;
    for (int step = 1; step <= 10; ++step) {
        color = blendInk(original, fallback, step / 10.0);
        if (contrast(color) >= 3.5)
            break;
    }
    return color;
}

ArtworkPalette artworkPalette(const QImage &artwork)
{
    if (artwork.isNull())
        return {};
    struct Swatch {
        qreal weight = 0;
        qreal red = 0, green = 0, blue = 0;
        void add(const QColor &sample, qreal contribution)
        {
            weight += contribution;
            red += contribution * sample.redF();
            green += contribution * sample.greenF();
            blue += contribution * sample.blueF();
        }
        QColor color() const
        {
            if (weight <= 0)
                return {};
            return QColor::fromRgbF(float(red / weight), float(green / weight), float(blue / weight));
        }
    };
    std::array<Swatch, 12> hues;
    Swatch neutral;
    constexpr int samples = 16;
    const int side = qMin(artwork.width(), artwork.height());
    const QRect crop((artwork.width() - side) / 2, (artwork.height() - side) / 2, side, side);
    for (int y = 0; y < samples; ++y) {
        for (int x = 0; x < samples; ++x) {
            const auto color = artwork.pixelColor(crop.x() + (2 * x + 1) * side / (2 * samples),
                                                   crop.y() + (2 * y + 1) * side / (2 * samples));
            if (color.alphaF() < .5 || color.valueF() < .10)
                continue;
            const auto hue = color.hsvHueF();
            const auto saturation = color.hsvSaturationF();
            if (hue < 0 || saturation < .17) {
                neutral.add(color, color.alphaF());
                continue;
            }
            const auto weight = (.3 + saturation) * (.4 + color.valueF()) * color.alphaF();
            const auto bucket = qRound(qreal(hue) * int(hues.size())) % int(hues.size());
            hues[bucket].add(color, weight);
        }
    }
    const auto strongest = std::max_element(hues.begin(), hues.end(),
        [](const auto &a, const auto &b) { return a.weight < b.weight; });
    if (strongest->weight < 4.0)
        return {neutral.color(), {}};
    const auto first = strongest->color();
    const int primary = int(strongest - hues.begin());
    const Swatch *alternate = nullptr;
    for (int index = 0; index < int(hues.size()); ++index) {
        const int distance = qAbs(index - primary);
        if (qMin(distance, int(hues.size()) - distance) < 2 || hues[index].weight < strongest->weight * .18)
            continue;
        if (!alternate || hues[index].weight > alternate->weight)
            alternate = &hues[index];
    }
    return {first, alternate ? alternate->color() : blendInk(first, QColor(Qt::white), .35)};
}

QLinearGradient albumGradient(const QRect &rect, const ArtworkPalette &palette, const QColor &background,
                              const QColor &foreground)
{
    const auto start = legibleAccent(palette.leading, background, foreground);
    const auto end = legibleAccent(palette.trailing, background, blendInk(start, foreground, .48));
    QLinearGradient colors(rect.topLeft(), rect.topRight() + QPoint(1, 0));
    colors.setColorAt(0, start);
    colors.setColorAt(1, end);
    return colors;
}

class Meter : public QWidget {
public:
    Meter(const Theme &theme, bool mini) : theme(theme), mini(mini)
    {
        setFixedSize(mini ? QSize(34, 24) : QSize(20, 14));
        if (mini) {
            fallback.setSingleShot(true);
            connect(&fallback, &QTimer::timeout, this, [this] {
                if (!active || !isVisible() || window()->windowOpacity() <= 0 || !windowsAnimationsEnabled())
                    return;
                // Playback can be active before Windows finds the player's audio session.
                // This motion belongs only to the icon, never to the recorded track data.
                advanceBars(0);
                fallback.start(60);
            });
        }
    }
    void setArtworkPalette(const ArtworkPalette &colors)
    {
        if (palette != colors) {
            palette = colors;
            update();
        }
    }
    void setPlaying(bool playing)
    {
        if (active == playing)
            return;
        active = playing;
        if (!active)
            fallback.stop();
        history.fill(0);
        update();
    }
    void watchCompactWave(bool visible)
    {
        if (!visible || !active)
            fallback.stop();
        else if (!fallback.isActive())
            fallback.start(60);
    }
    void setPeak(float peak)
    {
        if (!active)
            return;
        if (mini) {
            // Live samples normally arrive every 50 ms. Only run the fallback clock if they stop.
            fallback.start(200);
            advanceBars(peak);
            return;
        }
        const auto previous = history;
        std::rotate(history.begin(), history.begin() + 1, history.end());
        history.back() = qMax(qRound(std::sqrt(qBound(0.f, peak, 1.f)) * 20), previous.back() - 4);
        if (history != previous && isVisible())
            update();
    }
protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        drawContent(p);
    }
public:
    void drawContent(QPainter &p) const
    {
        p.setRenderHint(QPainter::Antialiasing);
        if (mini)
            p.setBrush(theme.foreground);
        else if (active)
            p.setBrush(albumGradient(rect(), palette, theme.card, theme.foreground));
        else
            p.setBrush(theme.subtle);
        p.setPen(Qt::NoPen);
        if (mini) {
            for (size_t i = 0; i < history.size(); ++i) {
                const auto h = active ? 3 + history[i] : 7;
                p.drawRoundedRect(QRectF(2 + 5.5 * i, (height() - h) / 2.0, 2.7, h), 1.4, 1.4);
            }
        } else {
            for (size_t i = 0; i < 3; ++i) {
                const auto bar = active ? 3 + history[2 * i + 1] / 2 : 5;
                p.drawRoundedRect(QRectF(9.0 * i, (height() - bar) / 2.0, 2, bar), 1, 1);
            }
        }
    }
private:
    void advanceBars(float peak)
    {
        const auto previous = history;
        phase = std::fmod(phase + .39, 2 * std::numbers::pi);
        const double level = 20 * std::sqrt(qBound(0.f, peak, 1.f));
        for (size_t i = 0; i < history.size(); ++i) {
            const double wave = .5 + .5 * std::sin(phase * 2 - i * 1.25 + .6 * std::sin(phase + i));
            const double target = level > .1 ? level * (.38 + .62 * wave) : 2 + 9 * wave;
            history[i] = qRound(std::lerp(double(history[i]), target, target > history[i] ? .85 : .55));
        }
        if (previous != history)
            update();
    }

    QTimer fallback;
    double phase = 0;
    Theme theme;
    ArtworkPalette palette;
    bool mini, active = false;
    std::array<int, 6> history{};
};

class Timeline : public QWidget {
public:
    static constexpr int maximumBars = 60;

    Timeline(const Theme &theme, std::function<void(qint64)> seek, std::function<void(qint64)> positionChanged)
        : theme(theme), seek(std::move(seek)), positionChanged(std::move(positionChanged))
    {
        setFixedHeight(34);
        setAccessibleName(QStringLiteral("Playback position"));
        hover.setStartValue(0.0);
        hover.setEndValue(0.0);
        connect(&hover, &QVariantAnimation::valueChanged, this, [this] { update(); });
        pendingTimeout.setSingleShot(true);
        connect(&pendingTimeout, &QTimer::timeout, this, [this] { publishPosition(); });
    }

    void setArtworkPalette(const ArtworkPalette &colors)
    {
        if (palette != colors) {
            palette = colors;
            update();
        }
    }

    void setPeak(float peak, bool animate = true)
    {
        const auto measured = amplitudeHeight(peak);
        auto next = fullTrackPeaks.isEmpty() && animate && animatedContour && isVisible()
            ? qMax(measured, pulse * .79) : 0.0;
        if (next < .025)
            next = 0;
        const auto previous = std::exchange(pulse, next);
        if (qAbs(previous - next) >= .012 || (previous > 0 && next == 0))
            update();
    }

    void stopPulse()
    {
        if (pulse > 0) {
            pulse = 0;
            update();
        }
    }

    qint64 displayedPosition() const { return scrub || pendingTimeout.isActive() ? preview : elapsed; }
    bool seeking() const { return scrub || pendingTimeout.isActive(); }

    void setTrack(const QString &key)
    {
        if (track == key)
            return;
        track = key;
        heardPeaks.clear();
        fullTrackPeaks.clear();
        pulse = 0;
        scrub = false;
        pendingTimeout.stop();
        update();
    }

    void setHeardPeaks(const QVector<float> &peaks)
    {
        if (heardPeaks == peaks)
            return;
        heardPeaks = peaks;
        update();
    }

    void setFullTrackPeaks(const QVector<float> &peaks)
    {
        if (fullTrackPeaks == peaks)
            return;
        fullTrackPeaks = peaks;
        update();
    }

    bool acknowledgeSeek(qint64 position, bool accepted)
    {
        if (!accepted && pendingTimeout.isActive() && position == preview) {
            pendingTimeout.stop();
            publishPosition();
            return true;
        }
        return false;
    }

    void setPosition(qint64 position, qint64 duration, bool canSeek, bool playing)
    {
        const bool confirmed = pendingTimeout.isActive() && qAbs(position - preview) < 450;
        if (confirmed)
            pendingTimeout.stop();
        if (!confirmed && position == elapsed && duration == length && canSeek == seekable && playing == animatedContour)
            return;
        elapsed = position;
        length = duration;
        animatedContour = playing;
        if (!playing)
            pulse = 0;
        if (canSeek != seekable) {
            seekable = canSeek;
            if (!seekable) {
                scrub = false;
                pendingTimeout.stop();
            }
            setCursor(seekable ? Qt::PointingHandCursor : Qt::ArrowCursor);
            setFocusPolicy(seekable ? Qt::StrongFocus : Qt::NoFocus);
        }
        publishPosition();
    }

protected:
    void enterEvent(QEnterEvent *) override { animateTo(hover, 1, 145); }
    void leaveEvent(QEvent *) override { animateTo(hover, 0, 160); }

    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setPen(Qt::NoPen);
        const qreal progress = length ? qBound(0.0, double(displayedPosition()) / length, 1.0) : 0;
        const qreal scale = 1 + 0.11 * hover.currentValue().toReal();
        const auto colors = albumGradient(rect(), animatedContour ? palette : ArtworkPalette(),
                                          theme.card, theme.foreground).stops();
        const auto &peaks = fullTrackPeaks.isEmpty() ? heardPeaks : fullTrackPeaks;
        const int bars = qBound(1, width() / 4, maximumBars);
        for (int i = 0; i < bars; ++i) {
            const qreal fraction = qreal(i) / qMax(1, bars - 1);
            float peak = -1.0f;
            if (!peaks.isEmpty()) {
                const auto first = peaks.cbegin() + i * peaks.size() / bars;
                const auto last = qMax(first + 1, peaks.cbegin() + (i + 1) * peaks.size() / bars);
                peak = *std::max_element(first, last);
            }
            const auto sample = amplitudeHeight(qMax(peak, 0.0f));
            const qreal distance = qAbs(fraction - progress) * bars;
            const qreal live = fullTrackPeaks.isEmpty() && animatedContour ? pulse * qMax<qreal>(0, 1 - distance) : 0;
            const qreal h = qMin(34.0, ((peak < 0 && live == 0 ? 2 : 5) + 24 * qMax(live, sample)) * scale);
            const auto accent = blendInk(colors.first().second, colors.last().second, fraction);
            const bool played = length > 0 && fraction <= progress;
            const auto color = played ? accent : palette.leading.isValid() && animatedContour
                ? blendInk(theme.wave, accent, .25) : theme.wave;
            roundRect(p, QRectF(fraction * (width() - 3), (height() - h) / 2, 3, h), color, 1.5);
        }
        if (length) {
            p.setBrush(blendInk(colors.first().second, colors.last().second, progress));
            p.drawRoundedRect(QRectF(progress * (width() - 2), 2, 1.6, height() - 4), 0.8, 0.8);
        }
        if (hasFocus()) {
            p.setPen(QPen(theme.subtle, 1, Qt::DotLine));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5), 5, 5);
        }
    }

    void mousePressEvent(QMouseEvent *event) override
    {
        if (seekable && event->button() == Qt::LeftButton) {
            scrub = true;
            scrubTo(event->position().x());
            event->accept();
        } else {
            event->ignore();
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (scrub)
            scrubTo(event->position().x());
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (scrub && event->button() == Qt::LeftButton) {
            scrubTo(event->position().x());
            scrub = false;
            commitSeek(preview);
            event->accept();
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (seekable && (event->key() == Qt::Key_Left || event->key() == Qt::Key_Right)) {
            const auto step = event->key() == Qt::Key_Left ? -5000 : 5000;
            commitSeek(qBound<qint64>(0, displayedPosition() + step, length));
            event->accept();
            return;
        }
        if (scrub && event->key() == Qt::Key_Escape) {
            scrub = false;
            pendingTimeout.stop();
            publishPosition();
            event->accept();
            return;
        }
        QWidget::keyPressEvent(event);
    }

private:
    void scrubTo(qreal x)
    {
        preview = qRound64(qBound(0.0, x / qMax(1, width() - 1), 1.0) * length);
        publishPosition();
    }
    void commitSeek(qint64 position)
    {
        preview = position;
        pendingTimeout.start(2400);
        publishPosition();
        seek(position);
    }
    void publishPosition()
    {
        const auto current = displayedPosition();
        setAccessibleDescription(length ? QStringLiteral("%1 of %2").arg(timeText(current), timeText(length)) : QString());
        positionChanged(current);
        update();
    }
    static qreal amplitudeHeight(float peak)
    {
        const qreal db = 20 * std::log10(qMax<qreal>(.001, qBound(0.f, peak, 1.f)));
        return qBound<qreal>(0, (db + 54) / 54, 1);
    }
    Theme theme;
    std::function<void(qint64)> seek;
    std::function<void(qint64)> positionChanged;
    QTimer pendingTimeout;
    QString track;
    QVector<float> heardPeaks;
    QVector<float> fullTrackPeaks;
    QVariantAnimation hover;
    ArtworkPalette palette;
    qreal pulse = 0;
    qint64 elapsed = 0, length = 0, preview = 0;
    bool seekable = false, scrub = false;
    bool animatedContour = false;
};

class LevelSlider : public QSlider {
public:
    explicit LevelSlider(const Theme &theme) : QSlider(Qt::Horizontal), theme(theme)
    {
        setRange(0, 100);
        setPageStep(10);
        setSingleStep(3);
        setFixedHeight(30);
        setCursor(Qt::PointingHandCursor);
        response.onChange([this] { update(); });
        dragTickDelay.setSingleShot(true);
        dragTickDelay.setTimerType(Qt::PreciseTimer);
        dragTickDelay.setInterval(SliderDragSound::swipeWindowMs + 1);
        connect(&dragTickDelay, &QTimer::timeout, this, [this] {
            if (isSliderDown())
                recordMovement(dragSound.takeTicks());
        });
        soundWindow.setSingleShot(true);
        soundWindow.setTimerType(Qt::PreciseTimer);
        soundWindow.setInterval(46);
        connect(&soundWindow, &QTimer::timeout, this, [this] {
            if (!uiSoundsEnabled || sliderSwipe().playing()) {
                pendingTicks = 0;
                return;
            }
            if (pendingTicks > 0) {
                --pendingTicks;
                sliderTick().play();
                soundWindow.start();
            }
        });
    }

protected:
    void enterEvent(QEnterEvent *event) override
    {
        QSlider::enterEvent(event);
        if (!isSliderDown())
            animateTo(response, 1, 140);
    }
    void leaveEvent(QEvent *event) override
    {
        QSlider::leaveEvent(event);
        if (!isSliderDown())
            animateTo(response, 0, 140);
    }
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const QRectF groove(rect());
        roundRect(p, groove, theme.track, 15);
        const qreal fraction = (sliderPosition() - minimum()) / double(maximum() - minimum());
        const qreal x = 15 + fraction * (width() - 30);
        const auto amount = isEnabled() ? response.currentValue().toReal() : 0;
        if (!isEnabled())
            p.setOpacity(0.36);
        roundRect(p, QRectF(0, 0, x + 15, height()), theme.fill, 15);
        const qreal radius = 12 + qMin(1.0, amount) * 0.7 - qMax(0.0, amount - 1) * 2;
        p.setPen(Qt::NoPen);
        p.setBrush(QColor(0, 0, 0, theme.dark ? 76 : 35));
        p.drawEllipse(QPointF(x, 16.4), radius + 0.6, radius + 0.6);
        p.setBrush(theme.thumb);
        p.drawEllipse(QPointF(x, 15), radius, radius);
        p.setPen(QPen(theme.tick, 2, Qt::SolidLine, Qt::RoundCap));
        p.drawLine(QPointF(x, 12), QPointF(x, 18));
        if (hasFocus()) {
            p.setBrush(Qt::NoBrush);
            p.setPen(QPen(theme.subtle, 1, Qt::DotLine));
            p.drawRoundedRect(groove.adjusted(1, 1, -1, -1), 15, 15);
        }
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            event->ignore();
            return;
        }
        setSliderDown(true);
        animateTo(response, 2, 90);
        pendingTicks = 0;
        soundWindow.stop();
        dragTickDelay.stop();
        sliderTick().stop();
        dragClock.start();
        dragSound.begin(qMin(qAbs(scrub(event)), singleStep()));
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (isSliderDown())
            recordDrag(scrub(event));
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (isSliderDown() && event->button() == Qt::LeftButton) {
            recordDrag(scrub(event));
            dragTickDelay.stop();
            recordMovement(dragSound.takeTicks());
            setSliderDown(false);
            animateTo(response, underMouse() ? 1 : 0, 150);
        }
    }
    void wheelEvent(QWheelEvent *event) override
    {
        if (hasFocus()) {
            const int previous = value();
            QSlider::wheelEvent(event);
            const int distance = qAbs(value() - previous);
            const auto angle = event->angleDelta();
            const int notches = qMax(qAbs(angle.x()), qAbs(angle.y())) / 120;
            recordMovement(event->pixelDelta().isNull() && notches > 0
                               ? qMin(distance, notches * singleStep()) : distance);
        } else {
            event->ignore();
        }
    }
    void keyPressEvent(QKeyEvent *event) override
    {
        const int previous = value();
        QSlider::keyPressEvent(event);
        recordMovement(qMin(qAbs(value() - previous), singleStep()));
    }

private:
    int scrub(QMouseEvent *event)
    {
        const int previous = sliderPosition();
        const auto fraction = qBound(0.0, (event->position().x() - 15) / qMax(1, width() - 30), 1.0);
        const int target = minimum() + qRound(fraction * (maximum() - minimum()));
        setSliderPosition(target);
        event->accept();
        return target - previous;
    }

    void recordMovement(int distance)
    {
        if (!uiSoundsEnabled || distance == 0)
            return;

        const int ticks = qBound(1, distance / 4, 3);
        if (soundWindow.isActive()) {
            pendingTicks = qMax(pendingTicks, ticks);
            return;
        }
        pendingTicks = ticks - 1;
        sliderSwipe().stop();
        sliderTick().play();
        soundWindow.start();
    }

    void recordDrag(int delta)
    {
        if (!uiSoundsEnabled || !delta)
            return;
        if (dragSound.move(delta, dragClock.elapsed(), maximum() - minimum())) {
            dragTickDelay.stop();
            soundWindow.stop();
            pendingTicks = 0;
            sliderTick().stop();
            sliderSwipe().stop();
            sliderSwipe().play();
        } else if (dragSound.hasPendingTicks() && !dragTickDelay.isActive()) {
            // Give a fast sweep time to cancel the tick, even while the slider is held.
            dragTickDelay.start();
        }
    }

    Theme theme;
    Spring response;
    QTimer soundWindow, dragTickDelay;
    QElapsedTimer dragClock;
    SliderDragSound dragSound;
    int pendingTicks = 0;
};

class OverlayScrollArea : public QScrollArea {
public:
    explicit OverlayScrollArea(const Theme &theme, QWidget *parent, bool smoothWheel)
        : QScrollArea(parent), rail(new QScrollBar(Qt::Vertical, this)), smoothWheel(smoothWheel)
    {
        setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        rail->setFocusPolicy(Qt::NoFocus);
        rail->setStyleSheet(QStringLiteral(
            "QScrollBar:vertical { background: transparent; width: 7px; margin: 0; }"
            "QScrollBar::handle:vertical { background: %1; min-height: 25px; border-radius: 3px; }"
            "QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }"
            "QScrollBar::add-page:vertical, QScrollBar::sub-page:vertical { background: transparent; }")
            .arg(theme.track.name()));
        auto *scroll = verticalScrollBar();
        connect(scroll, &QScrollBar::rangeChanged, this, [this] {
            // QScrollArea sets the page step after it sets the new range.
            QTimer::singleShot(0, this, [this] { updateRail(); });
        });
        connect(scroll, &QScrollBar::valueChanged, rail, &QScrollBar::setValue);
        connect(rail, &QScrollBar::valueChanged, scroll, &QScrollBar::setValue);
        rail->hide();
        scrollFrames.setTimerType(Qt::PreciseTimer);
        connect(&scrollFrames, &QChronoTimer::timeout, this, [this] { advanceWheel(); });
        connect(scroll, &QScrollBar::valueChanged, this, [this] {
            if (!applyingFrame)
                scrollFrames.stop();
        });
    }

protected:
    void wheelEvent(QWheelEvent *event) override
    {
        if (!smoothWheel || !windowsAnimationsEnabled() || !event->pixelDelta().isNull() ||
            event->phase() != Qt::NoScrollPhase || event->modifiers() != Qt::NoModifier ||
            event->angleDelta().y() == 0) {
            scrollFrames.stop();
            QScrollArea::wheelEvent(event);
            return;
        }
        auto *bar = verticalScrollBar();
        const int step = qMin(bar->pageStep(), bar->singleStep() * QApplication::wheelScrollLines());
        const qreal base = scrollFrames.isActive() ? wheelTarget : bar->value();
        wheelTarget = qBound(qreal(bar->minimum()), base - event->angleDelta().y() * step / 120.0,
                             qreal(bar->maximum()));
        wheelStart = bar->value();
        if (qRound(wheelTarget) == wheelStart) {
            scrollFrames.stop();
            event->ignore();
            return;
        }

        const auto *screen = window()->screen();
        const auto hz = qBound(60.0, screen ? screen->refreshRate() : 60.0, 240.0);
        const auto interval = std::chrono::nanoseconds(qRound64(1'000'000'000 / hz));
        wheelClock.restart();
        if (!scrollFrames.isActive() || scrollFrames.interval() != interval)
            scrollFrames.setInterval(interval);
        if (!scrollFrames.isActive())
            scrollFrames.start();
        event->accept();
    }

    void hideEvent(QHideEvent *event) override
    {
        scrollFrames.stop();
        QScrollArea::hideEvent(event);
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QScrollArea::resizeEvent(event);
        updateRail();
    }

private:
    void advanceWheel()
    {
        const auto progress = qBound(0.0, wheelClock.elapsed() / 128.0, 1.0);
        const auto eased = QEasingCurve(QEasingCurve::OutCubic).valueForProgress(progress);
        applyingFrame = true;
        verticalScrollBar()->setValue(qRound(std::lerp(qreal(wheelStart), wheelTarget, eased)));
        applyingFrame = false;
        if (progress >= 1)
            scrollFrames.stop();
    }

    void updateRail()
    {
        const auto *scroll = verticalScrollBar();
        const QSignalBlocker blocker(rail);
        rail->setRange(scroll->minimum(), scroll->maximum());
        rail->setPageStep(scroll->pageStep());
        rail->setSingleStep(scroll->singleStep());
        rail->setValue(scroll->value());
        const auto area = viewport()->geometry();
        constexpr int railWidth = 7;
        constexpr int cornerInset = 14;
        rail->setGeometry(area.right() - railWidth - 3, area.top() + cornerInset,
                          railWidth, qMax(0, area.height() - 2 * cornerInset));
        rail->setVisible(scroll->maximum() > scroll->minimum());
        rail->raise();
    }

    QScrollBar *rail;
    const bool smoothWheel;
    QChronoTimer scrollFrames;
    QElapsedTimer wheelClock;
    int wheelStart = 0;
    qreal wheelTarget = 0;
    bool applyingFrame = false;
};

class DisplayDimming {
public:
    QVector<DisplayLevel> prepare(const QVector<DisplayLevel> &detected);
    void setDim(const QString &id, int percent);
private:
    struct Dimmer {
        QPointer<QScreen> screen;
        std::unique_ptr<QWidget> overlay;
        int percent = 100;
    };
    std::map<QString, Dimmer> dimmers;
};

QVector<DisplayLevel> DisplayDimming::prepare(const QVector<DisplayLevel> &detected)
{
    auto result = detected;
    QSet<QString> supported;
    const auto screens = QGuiApplication::screens();
    for (auto &display : result) {
        if (display.percent >= 0 || display.screen.isEmpty())
            continue;
        auto found = std::find_if(screens.begin(), screens.end(), [&](const QScreen *screen) {
            return screen->name().compare(display.screen, Qt::CaseInsensitive) == 0;
        });
        if (found == screens.end()) {
            found = std::find_if(screens.begin(), screens.end(), [&](const QScreen *screen) {
                return screen->model().compare(display.name, Qt::CaseInsensitive) == 0;
            });
        }
        if (found == screens.end())
            continue;
        supported.insert(display.id);
        auto &dimmer = dimmers[display.id];
        if (dimmer.screen != *found) {
            dimmer.overlay.reset();
            dimmer.screen = *found;
            setDim(display.id, dimmer.percent);
        }
        display.software = true;
        display.percent = dimmer.percent;
    }
    std::erase_if(dimmers, [&](const auto &entry) { return !supported.contains(entry.first); });
    return result;
}

void DisplayDimming::setDim(const QString &id, int percent)
{
    const auto found = dimmers.find(id);
    if (found == dimmers.end() || !found->second.screen)
        return;
    auto &dimmer = found->second;
    dimmer.percent = qBound(30, percent, 100);
    if (dimmer.percent == 100) {
        if (dimmer.overlay)
            dimmer.overlay->hide();
        return;
    }
    if (!dimmer.overlay) {
        dimmer.overlay = std::make_unique<QWidget>(nullptr, Qt::Tool | Qt::FramelessWindowHint
            | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput);
        auto &overlay = *dimmer.overlay;
        overlay.setWindowTitle(QStringLiteral("WinLook · Software dimming"));
        overlay.setAttribute(Qt::WA_ShowWithoutActivating);
        overlay.setAutoFillBackground(true);
        auto palette = overlay.palette();
        palette.setColor(QPalette::Window, Qt::black);
        overlay.setPalette(palette);
        overlay.setScreen(dimmer.screen);
        overlay.setGeometry(dimmer.screen->geometry());
        QObject::connect(dimmer.screen.data(), &QScreen::geometryChanged, &overlay,
                         [&overlay](const QRect &geometry) { overlay.setGeometry(geometry); });
        QObject::connect(dimmer.screen.data(), &QObject::destroyed, &overlay, &QWidget::hide);
    }
    dimmer.overlay->setWindowOpacity((100 - dimmer.percent) / 100.0);
    dimmer.overlay->show();
}

class TileHandle : public QLabel {
public:
    using QLabel::QLabel;
    std::function<void()> dropped;

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            offset = event->globalPosition().toPoint() - window()->pos();
            setCursor(Qt::ClosedHandCursor);
        }
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (event->buttons() & Qt::LeftButton)
            window()->move(event->globalPosition().toPoint() - offset);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton) {
            setCursor(Qt::OpenHandCursor);
            if (dropped)
                dropped();
        }
    }

private:
    QPoint offset;
};

struct PinTile {
    QWidget *slot = nullptr;
    QWidget *content = nullptr;
    QWidget *shell = nullptr;
    PinButton *pin = nullptr;
    QString title;
};

struct LevelRow {
    LevelSlider *slider = nullptr;
    QLabel *readout = nullptr;
    int awaiting = -1;
    QString pinId;
};

void clearLayout(QLayout *layout)
{
    while (auto *item = layout->takeAt(0)) {
        delete item->widget();
        delete item;
    }
}

constexpr std::array<const char *, 8> quickNames{
    "Wi-Fi", "Bluetooth", "Focus", "LanDrop", "Bookmark", "Microphone", "Eyedropper", "OCR"};
constexpr std::array<const char *, 8> quickAssets{
    "WiFiIcon", "BluetoothIcon", "FocusIcon", "LanDrop", "Bookmark", "Microphone", "Eyedropper", "Ocr"};
constexpr int lanDropTile = 3;
constexpr int bookmarkTile = 4;
constexpr int microphoneTile = 5;
constexpr int eyedropperTile = 6;
constexpr int ocrTile = 7;
enum PanelSection {
    Music, QuickActions, Volume, Brightness, FocusTimer, WeatherSection, LyricsSection, ChromeSection,
    NetworkSection, PeripheralBatterySection, DownloadSection
};
constexpr std::array<const char *, 11> sectionNames{
    "Music", "Quick actions", "Volume", "Brightness", "Focus timer", "Weather", "Desktop lyrics",
    "Chrome companion", "Network Meter", "Peripheral Battery", "YouTube Downloader"};
constexpr std::array<const char *, 11> sectionAssets{
    "MusicQueue", "Settings", "VolumeIcon", "BrightnessIcon", "FocusIcon", "WeatherIcon",
    "MusicQueue", "Settings", "LanDrop", "Battery", "MusicQueue"};
enum class ReceiveState { Unknown, Stopped, Paused, Receiving };

// Move the live controls, including grouped rows, so the rounded corners and
// text are painted against their actual background at the current display scale.
class LayoutOrderEditor : public QWidget {
public:
    explicit LayoutOrderEditor(int columns) : columns(columns)
    {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    }

    void append(QWidget *card)
    {
        card->setParent(this);
        card->setFixedHeight(qMax(card->minimumHeight(), card->sizeHint().height()));
        cards.append(card);
        auto *motion = new QPropertyAnimation(card, "pos", this);
        motion->setDuration(220);
        QEasingCurve curve;
        curve.setCustomType(springOpenEase);
        motion->setEasingCurve(curve);
        motions.insert(card, motion);
        setFixedHeight(target(cards.size() - 1).y() + card->height());
    }

    std::function<void(const QStringList &)> orderChanged;

    void begin(QWidget *card, QPoint press)
    {
        original = cards.indexOf(card);
        moving = card;
        motions[card]->stop();
        offset = card->mapFromGlobal(press);
        card->raise();
    }

    void drag(QPoint global)
    {
        if (!moving)
            return;
        const QPoint pos = mapFromGlobal(global) - offset;
        moving->move(columns == 1 ? 0 : qBound(0, pos.x(), width() - moving->width()),
                     qBound(0, pos.y(), height() - moving->height()));
        const int from = cards.indexOf(moving);
        int to = from;
        // Compare with logical slots, never the interpolated sibling positions.
        // Each step moves the card by the adjacent row's height plus the gap.
        if (columns == 1) {
            int y = target(from).y();
            while (to + 1 < cards.size() && 2 * (pos.y() - y) > cards[to + 1]->height() + gap)
                y += cards[++to]->height() + gap;
            while (to > 0 && 2 * (y - pos.y()) > cards[to - 1]->height() + gap)
                y -= cards[--to]->height() + gap;
        } else {
            auto distance = [&](int i) {
                const auto d = target(i).topLeft() - pos;
                return QPoint::dotProduct(d, d);
            };
            for (int i = 0; i < cards.size(); ++i)
                if (distance(i) < distance(to))
                    to = i;
        }
        if (from != to) {
            cards.move(from, to);
            arrange(true);
        }
    }

    void finish(bool commit)
    {
        if (!moving)
            return;
        const int from = cards.indexOf(moving);
        moving = nullptr;
        if (!commit)
            cards.move(from, original);
        arrange(true);
        if (commit && from != original)
            save();
    }

    void step(QWidget *card, int delta)
    {
        const int from = cards.indexOf(card);
        if (moving || from + delta < 0 || from + delta >= cards.size())
            return;
        cards.move(from, from + delta);
        arrange(true);
        save();
    }

protected:
    void resizeEvent(QResizeEvent *) override { arrange(false); }

private:
    QRect target(int i) const
    {
        const int col = i % columns;
        const int x = col * (width() + gap) / columns;
        const int right = (col + 1) * (width() + gap) / columns - gap;
        int y = 0;
        for (int row = 0; row < i / columns; ++row)
            y += cards[row * columns]->height() + gap;
        return {x, y, right - x, cards[i]->height()};
    }

    void arrange(bool animate)
    {
        const bool smooth = animate && windowsAnimationsEnabled();
        for (int i = 0; i < cards.size(); ++i) {
            auto *card = cards[i];
            if (card == moving)
                continue;
            const auto box = target(i);
            card->resize(box.size());
            auto *motion = motions[card];
            if (smooth && motion->state() == QAbstractAnimation::Running && motion->endValue().toPoint() == box.topLeft())
                continue;
            motion->stop();
            if (smooth && card->pos() != box.topLeft()) {
                motion->setStartValue(card->pos());
                motion->setEndValue(box.topLeft());
                motion->start();
            } else {
                card->move(box.topLeft());
            }
        }
    }

    void save()
    {
        QStringList order;
        for (auto *card : cards)
            order.append(card->property("layoutIndex").toString());
        orderChanged(order);
    }

    static constexpr int gap = 7;
    const int columns;
    QList<QWidget *> cards;
    QHash<QWidget *, QPropertyAnimation *> motions;
    QWidget *moving = nullptr;
    QPoint offset;
    int original = 0;
};

class LayoutTile : public MotionButton {
public:
    LayoutTile(const Theme &theme, const QString &title, bool quick, LayoutOrderEditor *editor, bool grouped = false)
        : MotionButton(theme, title, QSize(0, quick ? 104 : 46), {},
                       grouped ? QColor(Qt::transparent) : theme.quick, {}, quick ? 18 : 13),
          theme(theme), editor(editor), quick(quick)
    {
        setPressFeedback(false);
        setCheckable(true);
        setSound(Sound::Toggle);
        setCaption(title);
        setStroke(theme.cardOutline);
        if (grouped)
            setHoverFeedback(false);
        if (!quick)
            setLayoutRow();
    }

    void setVisibleInPanel(bool visible, const QString &iconName)
    {
        setChecked(visible);
        setSelected(quick && visible);
        if (quick)
            setSubcaption(visible ? QStringLiteral("Shown") : QStringLiteral("Hidden"));
        setAccessibleDescription(visible ? QStringLiteral("Shown in Control Center") : QStringLiteral("Hidden from Control Center"));
        const bool wifi = quick && iconName == QStringLiteral("WiFiIcon");
        setIconAsset(asset(quick && visible && !wifi ? paletteFor(!theme.dark) : theme,
                           iconName, wifi && !visible));
    }

    QWidget *card = nullptr;

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton)
            start = event->globalPosition().toPoint();
        MotionButton::mousePressEvent(event);
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const auto cursor = event->globalPosition().toPoint();
        if (event->buttons().testFlag(Qt::LeftButton) && (dragging ||
            (isDown() && (cursor - start).manhattanLength() >= QApplication::startDragDistance()))) {
            if (!dragging) {
                dragging = true;
                setDown(false);
                editor->begin(card, start);
            }
            editor->drag(cursor);
            return;
        }
        MotionButton::mouseMoveEvent(event);
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (dragging && event->button() == Qt::LeftButton) {
            dragging = false;
            editor->finish(true);
            return;
        }
        MotionButton::mouseReleaseEvent(event);
    }

    bool event(QEvent *event) override
    {
        if (dragging && (event->type() == QEvent::UngrabMouse || event->type() == QEvent::WindowDeactivate)) {
            dragging = false;
            editor->finish(false);
        }
        return MotionButton::event(event);
    }

    void paintEvent(QPaintEvent *event) override
    {
        MotionButton::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const auto gripColor = quick && isChecked() ? theme.inverseInk : theme.subtle;
        p.setPen(Qt::NoPen);
        p.setBrush(gripColor);
        const QPointF grip(width() - 16, quick ? 16 : height() / 2.0);
        for (const int dy : {-4, 0, 4}) {
            p.drawEllipse(grip + QPointF(-2, dy), 1, 1);
            p.drawEllipse(grip + QPointF(2, dy), 1, 1);
        }
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (dragging && event->key() == Qt::Key_Escape) {
            dragging = false;
            editor->finish(false);
            event->accept();
            return;
        }
        if (event->modifiers() == Qt::AltModifier) {
            int offset = 0;
            if (event->key() == Qt::Key_Up)
                offset = quick ? -quickColumns : -1;
            else if (event->key() == Qt::Key_Down)
                offset = quick ? quickColumns : 1;
            else if (quick && event->key() == Qt::Key_Left)
                offset = -1;
            else if (quick && event->key() == Qt::Key_Right)
                offset = 1;
            if (offset) {
                editor->step(card, offset);
                event->accept();
                return;
            }
        }
        MotionButton::keyPressEvent(event);
    }

private:
    Theme theme;
    LayoutOrderEditor *const editor;
    const bool quick;
    QPoint start;
    bool dragging = false;
};

struct CompactPillContext {
    QString key;
    QString prompt;
};

// Blend the real control with its other presentation using the same width
// that drives the strip. Reversing a drag therefore reverses the fade exactly.
class ActivityBlend final : public QGraphicsEffect {
public:
    std::function<void(QPainter &, const QRectF &)> alternate;
    qreal mix = 0;
    void setMix(qreal amount) { mix = amount; update(); }
protected:
    void draw(QPainter *p) override
    {
        const auto bounds = sourceBoundingRect(Qt::LogicalCoordinates);
        p->save();
        p->setClipRect(bounds, Qt::IntersectClip);
        const auto opacity = p->opacity();
        if (mix < .68) {
            QPoint offset;
            const auto image = sourcePixmap(Qt::LogicalCoordinates, &offset, NoPad);
            p->setOpacity(opacity * (1 - mix / .68));
            p->setRenderHint(QPainter::SmoothPixmapTransform, false);
            p->drawPixmap(pixelAligned(*p, offset), image);
        }
        if (mix > .32) {
            p->setOpacity(opacity * ((mix - .32) / .68));
            alternate(*p, bounds);
        }
        p->restore();
    }
};

class ActivityBadge final : public MotionButton {
public:
    ActivityBadge(const Theme &theme, const QString &name, const QString &asset)
        : MotionButton(theme, name, QSize(satelliteWidth, 0), asset, Qt::transparent, {}, 28)
    {
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Expanding);
        setHoverFeedback(false);
        setPressFeedback(false);
        resizeSpring.onChange([this] { setSpan(qRound(resizeSpring.value())); });
    }

    std::function<void()> promote;
    std::function<void(QPainter &, const QRectF &, bool)> drawAlternate;
    QWidget *mainSlot = nullptr;
    bool canPromote = true;
    void settle(int from)
    {
        availableSpan = parentWidget()->width() - parentWidget()->layout()->spacing();
        for (int i = 0; i < parentWidget()->layout()->count(); ++i) {
            auto *other = parentWidget()->layout()->itemAt(i)->widget();
            if (other != this && other != mainSlot && !other->isHidden())
                availableSpan -= satelliteStride;
        }
        resizeSpring.jumpTo(from);
        animateTo(resizeSpring, satelliteWidth, 240);
    }
    void resetSpan()
    {
        resizeSpring.jumpTo(satelliteWidth);
        setSpan(satelliteWidth);
        dragging = false;
    }
protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        resizeSpring.stop();
        start = event->globalPosition().x();
        startSpan = width();
        availableSpan = startSpan + mainSlot->width();
        direction = x() < mainSlot->x() ? 1 : -1;
        dragging = false;
        MotionButton::mousePressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (canPromote && (event->buttons() & Qt::LeftButton)) {
            const int delta = qRound(direction * (event->globalPosition().x() - start));
            if (dragging || delta >= QApplication::startDragDistance()) {
                dragging = true;
                resizeSpring.stop();
                setSpan(qBound(satelliteWidth, startSpan + delta, availableSpan - satelliteWidth));
                return;
            }
        }
        MotionButton::mouseMoveEvent(event);
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (dragging && event->button() == Qt::LeftButton) {
            dragging = false;
            setDown(false);
            emit released();
            if (2 * width() > availableSpan)
                promote();
            else
                settle(width());
            event->accept();
            return;
        }
        if (width() != satelliteWidth)
            settle(width());
        MotionButton::mouseReleaseEvent(event);
    }
private:
    QPointer<ActivityBlend> badgeFade, mainFade;
    void blend(int span)
    {
        if (span <= satelliteWidth) {
            if (badgeFade) setGraphicsEffect(nullptr);
            if (mainFade) mainSlot->setGraphicsEffect(nullptr);
            return;
        }
        if (!badgeFade || !mainFade) {
            badgeFade = new ActivityBlend;
            mainFade = new ActivityBlend;
            badgeFade->alternate = [this](auto &p, auto area) { drawAlternate(p, area, true); };
            mainFade->alternate = [this](auto &p, auto area) { drawAlternate(p, area, false); };
            setGraphicsEffect(badgeFade);
            mainSlot->setGraphicsEffect(mainFade);
        }
        const auto t = qBound(0., double(span - satelliteWidth) / qMax(1, availableSpan - 2 * satelliteWidth), 1.);
        const auto fade = [](double width) {
            const auto x = qBound(0., width / .43, 1.);
            return x * x * (3 - 2 * x);
        };
        badgeFade->setMix(fade(t));
        mainFade->setMix(1 - fade(1 - t));
    }
    int startSpan = satelliteWidth;
    int availableSpan = 2 * satelliteWidth;
    void setSpan(int span)
    {
        const int nextWidth = qMax(satelliteWidth, span);
        blend(nextWidth);
        if (width() == nextWidth)
            return;
        setFixedWidth(nextWidth);
        if (auto *strip = parentWidget()) {
            strip->layout()->activate();
            strip->layout()->setGeometry(strip->rect());
            window()->update(strip->geometry());
        }
    }
    Spring resizeSpring{satelliteWidth};
    qreal start = 0;
    int direction = 1;
    bool dragging = false;
};

class ActivityDetail final : public CrispLabel {
public:
    explicit ActivityDetail(QColor color) : CrispLabel({}, color), color(color) {}
    void highlightWorking(bool enabled)
    {
        if (std::exchange(highlight, enabled) != enabled)
            update();
    }
protected:
    void paintEvent(QPaintEvent *event) override
    {
        const auto prefix = QStringLiteral("Working");
        if (!highlight || !text().startsWith(prefix) || wordWrap() || fontMetrics().horizontalAdvance(text()) > width())
            return CrispLabel::paintEvent(event);
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        p.setFont(font());
        drawCrispText(p, rect(), Qt::AlignLeft, prefix, QColor("#30d158"));
        drawCrispText(p, QRectF(rect()).adjusted(QFontMetricsF(font()).horizontalAdvance(prefix), 0, 0, 0),
                      Qt::AlignLeft, text().mid(prefix.size()), color);
    }
private:
    QColor color;
    bool highlight = false;
};

class PillHoldProgress : public QWidget {
public:
    PillHoldProgress(QWidget *parent, const Theme &theme) : QWidget(parent), theme(theme)
    {
        setObjectName(QStringLiteral("PillHoldProgress"));
        setAttribute(Qt::WA_TransparentForMouseEvents);
        hide();
    }

    void setProgress(qreal value)
    {
        progress = value;
        setGeometry(parentWidget()->property("primaryRect").toRect());
        raise();
        show();
        update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        QPainterPath clip;
        const auto radius = qMin(shellRadius, height() / 2.0);
        clip.addRoundedRect(rect(), radius, radius);
        painter.setClipPath(clip);
        painter.fillRect(rect(), theme.shell);
        QColor fill = theme.foreground;
        fill.setAlphaF(0.25);
        painter.fillRect(QRectF(0, 0, width() * progress, height()), fill);
        painter.setFont(uiFont(13, QFont::DemiBold));
        const QRectF label = QRectF(rect()).adjusted(16, 0, -16, 0);
        const auto prompt = painter.fontMetrics().elidedText(accessibleName(), Qt::ElideRight, qMax(0, width() - 32));
        drawCrispText(painter, label, Qt::AlignCenter, prompt, theme.foreground);
    }

private:
    Theme theme;
    qreal progress = 0;
};

class CompactPillButton : public MotionButton {
public:
    explicit CompactPillButton(const Theme &theme)
        : MotionButton(theme, QStringLiteral("Open control center"), QSize(), {}, Qt::transparent, {}, 32),
          progress(new PillHoldProgress(this, theme))
    {
        setHoverFeedback(false);
        setPressFeedback(false);
        hold.setStartValue(0.0);
        hold.setEndValue(1.0);
        hold.setDuration(560);
        connect(this, &QAbstractButton::pressed, this, [this] {
            if (holdActivated || !contextForHold)
                return;
            const auto context = contextForHold();
            if (context.key.isEmpty())
                return;
            pendingContext = context.key;
            progress->setAccessibleName(context.prompt);
            animateFill = windowsAnimationsEnabled();
            hold.start();
        });
        connect(this, &QAbstractButton::released, this, [this] { cancelHold(); });
        connect(&hold, &QVariantAnimation::valueChanged, this, [this](const QVariant &value) {
            constexpr qreal feedbackDelay = 0.2;
            const qreal fraction = value.toReal();
            if (hold.state() == QAbstractAnimation::Running && fraction >= feedbackDelay)
                progress->setProgress(animateFill ? (fraction - feedbackDelay) / (1.0 - feedbackDelay) : 0.0);
        });
        connect(&hold, &QVariantAnimation::finished, this, [this] {
            const bool stillHolding = isDown() && isVisible() && contextForHold && contextForHold().key == pendingContext;
            cancelHold();
            if (stillHolding && openContext) {
                holdActivated = true;
                openContext();
            }
        });
    }

    std::function<CompactPillContext()> contextForHold;
    std::function<void()> openContext;
    bool tookHoldAction() { return std::exchange(holdActivated, false); }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() == Qt::LeftButton)
            holdActivated = false;
        MotionButton::mousePressEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        if (!event->isAutoRepeat() && (event->key() == Qt::Key_Space || event->key() == Qt::Key_Select))
            holdActivated = false;
        MotionButton::keyPressEvent(event);
    }

    void hideEvent(QHideEvent *event) override
    {
        cancelHold();
        MotionButton::hideEvent(event);
    }

private:
    void cancelHold()
    {
        hold.stop();
        pendingContext.clear();
        progress->hide();
    }

    PillHoldProgress *progress;
    QVariantAnimation hold;
    QString pendingContext;
    bool animateFill = true;
    bool holdActivated = false;
};

class CompactNetworkRates : public QWidget {
public:
    explicit CompactNetworkRates(const Theme &theme)
    {
        setObjectName(QStringLiteral("CompactNetworkRates"));
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
        for (auto **slot : {&download, &upload, &disconnected}) {
            auto *label = textLabel({}, 11, theme.foreground, QFont::DemiBold);
            label->setFont(islandFont(11));
            *slot = label;
            label->setAlignment(Qt::AlignCenter);
            label->setParent(this);
        }
        download->setObjectName(QStringLiteral("CompactDownloadRate"));
        upload->setObjectName(QStringLiteral("CompactUploadRate"));
        disconnected->setObjectName(QStringLiteral("CompactNetworkDisconnected"));
        disconnected->setText(QStringLiteral("Disconnected"));
    }

    int singleRowWidth() const
    {
        const auto metrics = download->fontMetrics();
        const int reserved = qMax(metrics.horizontalAdvance(QStringLiteral("↓ 1000 Mbps")),
                                  metrics.horizontalAdvance(QStringLiteral("↑ 1000 Mbps")));
        return 2 * (margin + reserved) + gutter;
    }

    int rowHeight() const { return download->fontMetrics().height(); }

    void setRates(const QString &down, const QString &up, bool stack)
    {
        const bool connected = !down.isEmpty();
        if (std::exchange(stacked, stack) != stack)
            placeRates();
        download->setVisible(connected);
        upload->setVisible(connected);
        disconnected->setVisible(!connected);
        download->setText(connected ? QStringLiteral("↓ %1").arg(down) : QString());
        upload->setText(connected ? QStringLiteral("↑ %1").arg(up) : QString());
    }

protected:
    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        placeRates();
    }

private:
    void placeRates()
    {
        disconnected->setGeometry(rect());
        if (stacked) {
            const int inset = qMin(margin, width() / 8);
            const int lineHeight = height() / 2;
            download->setGeometry(inset, 0, width() - 2 * inset, lineHeight);
            upload->setGeometry(inset, lineHeight, width() - 2 * inset, lineHeight);
        } else {
            const int slotWidth = qMax(0, (width() - 2 * margin - gutter) / 2);
            download->setGeometry(margin, 0, slotWidth, height());
            upload->setGeometry(width() - margin - slotWidth, 0, slotWidth, height());
        }
    }

    static constexpr int margin = 12;
    static constexpr int gutter = 8;
    bool stacked = false;
    QLabel *download = nullptr, *upload = nullptr, *disconnected = nullptr;
};

class CompactPeripheralBattery final : public QWidget {
public:
    explicit CompactPeripheralBattery(const Theme &theme) : theme(theme)
    {
        setObjectName(QStringLiteral("CompactPeripheralBattery"));
        setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);
    }

    QSize setDevices(const QList<PeripheralBatteryInfo> &connected, int lowThreshold, int maxWidth)
    {
        shown.clear();
        for (const auto &device : connected) {
            if (device.connected && device.percent >= 0) {
                shown.append(device);
                if (shown.size() == 2)
                    break;
            }
        }
        threshold = lowThreshold;
        const QFont font = uiFont(11, QFont::DemiBold);
        const QFontMetrics metrics(font);
        int desired = 192;
        if (shown.size() == 1) {
            const auto text = QStringLiteral("%1 · %2").arg(shown.first().name, shown.first().percentLabel());
            desired = qBound(192, 18 + 18 + 8 + metrics.horizontalAdvance(text) + 18, 300);
        } else if (shown.size() >= 2) {
            const int w1 = 18 + 6 + metrics.horizontalAdvance(shown[0].percentLabel());
            const int w2 = 18 + 6 + metrics.horizontalAdvance(shown[1].percentLabel());
            desired = qBound(204, 18 + w1 + 18 + w2 + 18, 288);
        }
        update();
        return {qMin(maxWidth, desired), networkPill.height()};
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        if (shown.isEmpty())
            return;
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const qreal dpr = devicePixelRatioF();
        const QFont font = uiFont(11, QFont::DemiBold);
        painter.setFont(font);
        const QFontMetrics metrics(font);

        if (shown.size() == 1) {
            const auto &device = shown.first();
            const auto icon = designPixmap(peripheralIconAsset(theme, device.kind), dpr, QSize(16, 16));
            const QString pct = device.percentLabel();
            const int pctWidth = metrics.horizontalAdvance(pct);
            const int innerLeft = 18;
            const int innerRight = width() - 18;
            const qreal iconY = (height() - icon.deviceIndependentSize().height()) / 2.0;
            painter.drawPixmap(QPointF(innerLeft, iconY), icon);

            const int nameLeft = innerLeft + 24;
            const int nameWidth = qMax(0, innerRight - pctWidth - 10 - nameLeft);
            const auto name = metrics.elidedText(device.name, Qt::ElideRight, nameWidth);
            drawCrispText(painter, QRectF(nameLeft, 0, nameWidth, height()),
                          Qt::AlignLeft | Qt::AlignVCenter, name, theme.foreground);
            const QColor ink = peripheralBatteryColor(theme, device, threshold);
            drawCrispText(painter, QRectF(innerRight - pctWidth, 0, pctWidth, height()),
                          Qt::AlignRight | Qt::AlignVCenter, pct, ink);
            return;
        }

        const int half = width() / 2;
        for (int i = 0; i < 2; ++i) {
            const auto &device = shown[i];
            const auto icon = designPixmap(peripheralIconAsset(theme, device.kind), dpr, QSize(16, 16));
            const QString pct = device.percentLabel();
            const int pctWidth = metrics.horizontalAdvance(pct);
            const int totalW = 16 + 6 + pctWidth;
            const int slotX = i == 0 ? 14 : half + 4;
            const int slotW = half - 18;
            const qreal startX = slotX + qMax(0.0, (slotW - totalW) / 2.0);
            const qreal iconY = (height() - icon.deviceIndependentSize().height()) / 2.0;
            painter.drawPixmap(QPointF(startX, iconY), icon);
            const QColor ink = peripheralBatteryColor(theme, device, threshold);
            drawCrispText(painter, QRectF(startX + 22, 0, pctWidth, height()),
                          Qt::AlignLeft | Qt::AlignVCenter, pct, ink);
        }
        painter.setPen(QPen(theme.outline, 1));
        painter.drawLine(QPointF(half, 10), QPointF(half, height() - 10));
    }

private:
    Theme theme;
    QList<PeripheralBatteryInfo> shown;
    int threshold = 20;
};

struct PillWidgets {
    QWidget *compact = nullptr;
    QWidget *mainSlot = nullptr;
    ActivityBadge *agentBadge = nullptr;
    ActivityBadge *transferBadge = nullptr;
    ActivityBadge *musicBadge = nullptr;
    ActivityBadge *focusBadge = nullptr;
    Meter *musicBars = nullptr;
    Activity primary = Activity::Automatic;
    int satellites = 0;
    IslandMotion motion;

    static QPixmap captureContent(QWidget *widget)
    {
        QPixmap image((QSizeF(widget->size()) * widget->devicePixelRatioF()).toSize());
        image.setDevicePixelRatio(widget->devicePixelRatioF());
        image.fill(Qt::transparent);
        widget->render(&image, {}, {}, QWidget::DrawChildren);
        return image;
    }

    IslandMotion::Side captureBadges()
    {
        IslandMotion::Side result;
        compact->layout()->activate();
        for (auto *badge : {transferBadge, agentBadge, musicBadge, focusBadge}) {
            if (badge->isHidden())
                continue;
            const auto image = captureContent(badge);
            if (badge->x() < mainSlot->x())
                result.left.prepend(image);
            else
                result.right.append(image);
        }
        return result;
    }

    void advanceSplit(const QRectF &box, qreal time)
    {
        if (!motion.active())
            return;
        motion.advance(box, time);
        const auto clip = motion.body.toAlignedRect().translated(-compact->pos()).intersected(mainSlot->geometry());
        compact->setMask(clip.isEmpty() ? QRegion(-1, -1, 1, 1) : QRegion(clip));
        compact->window()->update(box.toAlignedRect().adjusted(-padding, -padding, padding, padding));
    }

    void resetSplit()
    {
        if (motion.active()) {
            motion = {};
            compact->clearMask();
            compact->window()->update();
        }
    }

    QWidget *incomingCard = nullptr;
    QLabel *incomingHeading = nullptr;
    QLabel *incomingFile = nullptr;
    QLabel *incomingDetails = nullptr;
    MotionButton *incomingAccept = nullptr;
    MotionButton *incomingDecline = nullptr;
    AlbumArt *miniArt = nullptr;
    Meter *miniMeter = nullptr;
    QLabel *miniTitle = nullptr;
    ActivityDetail *miniArtist = nullptr;
    CompactNetworkRates *miniNetwork = nullptr;
    CompactPeripheralBattery *miniPeripherals = nullptr;
    QLabel *miniTransferIcon = nullptr;
    QProgressBar *miniProgress = nullptr;
    QWidget *miniHeader = nullptr;
    NotificationBanner *miniNotification = nullptr;
    QWidget *permission = nullptr;
    QLabel *permissionTitle = nullptr, *permissionAction = nullptr;
    CrispLabel *permissionText = nullptr;
    QScrollArea *permissionScroll = nullptr;
    QToolButton *back = nullptr, *confirm = nullptr;
    QToolButton *once = nullptr, *always = nullptr, *deny = nullptr, *review = nullptr;
    AgentSession request;
    QWidget *miniLyrics = nullptr;
    QLabel *miniLyricsStatus = nullptr;
    QProgressBar *miniLyricsProgress = nullptr;
    MotionButton *miniCancelTransfer = nullptr;
    QToolButton *miniInstallUpdate = nullptr;
    QToolButton *miniCancelUpdate = nullptr;

    bool protectingCompactAction() const
    {
        const auto cursor = QCursor::pos();
        for (const auto *button : {static_cast<QAbstractButton *>(agentBadge),
                                   static_cast<QAbstractButton *>(musicBadge),
                                   static_cast<QAbstractButton *>(focusBadge),
                                   static_cast<QAbstractButton *>(transferBadge),
                                   static_cast<QAbstractButton *>(miniCancelTransfer),
                                   static_cast<QAbstractButton *>(miniInstallUpdate),
                                   static_cast<QAbstractButton *>(miniCancelUpdate)}) {
            if (button && button->isVisible() &&
                (button->isDown() || button->visibleRegion().contains(button->mapFromGlobal(cursor))))
                return true;
        }
        return false;
    }
};

class TransferCard : public Surface {
public:
    explicit TransferCard(const Theme &theme) : Surface(theme.card, 22, theme.cardOutline)
    {
        setAccessibleName(QStringLiteral("Transfer details"));
        auto *content = column(this, QMargins(15, 12, 15, 13), 6);
        auto *header = new QWidget;
        header->setFixedHeight(26);
        auto *heading = row(header, 8);
        heading->addWidget(assetLabel(asset(theme, QStringLiteral("LanDrop"))));
        peer = textLabel({}, 12, theme.subtle, QFont::DemiBold);
        heading->addWidget(peer, 1);
        cancel = new MotionButton(theme, QStringLiteral("Cancel transfer"), QSize(64, 26),
                                  {}, theme.quick, {}, 10);
        cancel->setCaption(QStringLiteral("Cancel"));
        heading->addWidget(cancel);
        content->addWidget(header);

        filename = textLabel({}, 16, theme.foreground, QFont::Bold);
        content->addWidget(filename);
        progress = new QProgressBar;
        progress->setAccessibleName(QStringLiteral("Transfer progress"));
        progress->setRange(0, 100);
        progress->setTextVisible(false);
        progress->setFixedHeight(5);
        progress->setStyleSheet(QStringLiteral(
            "QProgressBar { border: 0; border-radius: 2px; background: %1; }"
            "QProgressBar::chunk { border-radius: 2px; background: %2; }")
            .arg(theme.track.name(), theme.foreground.name()));
        content->addWidget(progress);

        auto *counts = row(nullptr, 8);
        bytes = textLabel({}, 12, theme.foreground);
        counts->addWidget(bytes, 1);
        percentage = textLabel({}, 12, theme.foreground, QFont::Bold);
        counts->addWidget(percentage);
        content->addLayout(counts);
        status = textLabel({}, 11, theme.subtle);
        content->addWidget(status);
        for (auto *label : {peer, filename, bytes, status})
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        hide();
    }

    void updateDetails(const QJsonObject &transfer, bool canCancel, bool canceling)
    {
        const int contentWidth = qMax(panelColumnWidth - 30, width() - 30);
        const bool incoming = transfer.value(QStringLiteral("direction")) == QStringLiteral("incoming");
        const auto device = transfer.value(QStringLiteral("peerName")).toString().trimmed();
        const auto direction = device.isEmpty() ? (incoming ? QStringLiteral("Incoming transfer")
                                                             : QStringLiteral("Outgoing transfer"))
            : (incoming ? QStringLiteral("From %1") : QStringLiteral("To %1")).arg(device);
        fitText(peer, direction, contentWidth - 33 - (canCancel ? 72 : 0));
        cancel->setVisible(canCancel);
        cancel->setEnabled(!canceling);

        const auto state = transfer.value(QStringLiteral("status")).toString();
        auto name = transfer.value(QStringLiteral("displayName")).toString();
        if (name.isEmpty() && state == QStringLiteral("transferring"))
            name = QFileInfo(transfer.value(QStringLiteral("currentFile")).toString()).fileName();
        fitText(filename, name.isEmpty() ? QStringLiteral("Files") : name, contentWidth);
        const int percent = int(qBound(0.0, transfer.value(QStringLiteral("progressPct")).toDouble(), 100.0));
        progress->setValue(percent);
        percentage->setText(QStringLiteral("%1%").arg(percent));

        const auto total = qMax<qint64>(0, transfer.value(QStringLiteral("totalBytes")).toInteger());
        const auto done = qBound<qint64>(0, transfer.value(QStringLiteral("completedBytes")).toInteger(), total);
        const QLocale locale;
        const auto size = !total && state == QStringLiteral("scanning") ? QStringLiteral("Calculating size…")
            : QStringLiteral("%1 / %2").arg(locale.formattedDataSize(done, 1), locale.formattedDataSize(total, 1));
        fitText(bytes, size, contentWidth - 45);

        QStringList info{canceling ? QStringLiteral("Canceling…") : phase(transfer, state, incoming)};
        const auto files = transfer.value(QStringLiteral("fileCount")).toInt();
        if (files > 1)
            info.append(QStringLiteral("%1 files").arg(files));
        if (!canceling && state == QStringLiteral("transferring") && done < total) {
            const auto speed = transfer.value(QStringLiteral("speedMbps")).toDouble();
            const auto seconds = transfer.value(QStringLiteral("etaSeconds")).toInteger();
            if (speed > 0)
                info.append(QStringLiteral("%1 Mbps").arg(locale.toString(speed, 'f', 1)));
            if (seconds > 0 && seconds <= 86400)
                info.append(QStringLiteral("%1 left").arg(timeText(seconds * 1000)));
        }
        fitText(status, info.join(QStringLiteral(" · ")), contentWidth);
    }

    MotionButton *cancel = nullptr;

private:
    static QString phase(const QJsonObject &transfer, const QString &state, bool incoming)
    {
        const auto detail = transfer.value(QStringLiteral("detail")).toString();
        if (!detail.isEmpty())
            return detail;
        if (state == QStringLiteral("scanning"))
            return QStringLiteral("Connecting to device…");
        if (state == QStringLiteral("awaiting_accept")) {
            const auto code = transfer.value(QStringLiteral("verificationCode")).toString();
            return code.isEmpty() ? QStringLiteral("Waiting for acceptance")
                                  : QStringLiteral("Waiting for acceptance · Code %1").arg(code);
        }
        if (state == QStringLiteral("accepted"))
            return QStringLiteral("Getting ready to transfer…");
        if (state == QStringLiteral("paused"))
            return QStringLiteral("Paused");
        return incoming ? QStringLiteral("Receiving") : QStringLiteral("Sending");
    }

    QLabel *peer = nullptr;
    QLabel *filename = nullptr;
    QLabel *bytes = nullptr;
    QLabel *percentage = nullptr;
    QLabel *status = nullptr;
    QProgressBar *progress = nullptr;
};

FileDropAction fileDropAction(const std::optional<FileDropMode> &mode, bool right)
{
    if (!mode || *mode == FileDropMode::Share)
        return FileDropAction::Share;
    if (*mode == FileDropMode::Ask)
        return FileDropAction::Ask;
    return *mode == FileDropMode::Convert || right ? FileDropAction::Convert : FileDropAction::Share;
}

class FileDropOverlay final : public QWidget {
public:
    explicit FileDropOverlay(QWidget *parent) : QWidget(parent)
    {
        setAttribute(Qt::WA_TransparentForMouseEvents);
        setObjectName(QStringLiteral("FileDropOverlay"));
    }

    static void updateOverlay(FileDropOverlay *&overlay, QWidget *host, const QRectF &shell, const Theme &palette,
                              const std::optional<FileDropMode> &mode, bool active, bool onRight)
    {
        if (!active || !mode) {
            if (overlay)
                overlay->hide();
            return;
        }
        if (!overlay)
            overlay = new FileDropOverlay(host);
        overlay->theme = palette;
        overlay->dropMode = *mode;
        overlay->right = onRight;
        overlay->setGeometry(shell.toAlignedRect().adjusted(2, 2, -2, -2));
        overlay->show();
        overlay->raise();
        overlay->update();
    }

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter painter(this);
        painter.setRenderHint(QPainter::Antialiasing);
        const QRectF area = QRectF(rect()).adjusted(.5, .5, -.5, -.5);
        const qreal radius = qMin(shellRadius, area.height() / 2);
        QPainterPath clip;
        clip.addRoundedRect(area, radius, radius);
        painter.setClipPath(clip);
        painter.fillRect(area, theme.shell);
        const auto fillChoice = [&](const QRectF &target, const QString &label, bool active) {
            painter.fillRect(target, active ? theme.inverse : theme.quick);
            painter.setFont(uiFont(12, QFont::DemiBold));
            drawCrispText(painter, target, Qt::AlignCenter, label, active ? theme.inverseInk : theme.foreground);
        };
        if (dropMode == FileDropMode::Split) {
            const QRectF left(area.topLeft(), QSizeF(area.width() / 2, area.height()));
            const QRectF rightArea(QPointF(left.right(), left.top()), left.size());
            fillChoice(left, QStringLiteral("Share"), !right);
            fillChoice(rightArea, QStringLiteral("Convert"), right);
        } else {
            const auto label = dropMode == FileDropMode::Convert ? QStringLiteral("Convert")
                : dropMode == FileDropMode::Share ? QStringLiteral("Share") : QStringLiteral("Share or convert");
            fillChoice(area, label, true);
        }
    }

private:
    Theme theme;
    FileDropMode dropMode = FileDropMode::Ask;
    bool right = false;
};

class MonitorPill : public QWidget {
public:
    MonitorPill(QWidget *owner, QScreen *display, const Theme &theme)
        : QWidget(owner, Qt::Tool | Qt::FramelessWindowHint), display(display), theme(theme)
    {
        setWindowTitle(QStringLiteral("WinLook · Pill"));
        setAttribute(Qt::WA_TranslucentBackground);
        setAttribute(Qt::WA_ShowWithoutActivating);
        setAcceptDrops(true);
        setContextMenuPolicy(Qt::CustomContextMenu);
        setScreen(display);
        connect(display, &QScreen::availableGeometryChanged, this, [this] { place(layoutSize); });
        hoverDelay.setSingleShot(true);
        hoverDelay.setInterval(280);
        connect(&hoverDelay, &QTimer::timeout, this, [this] {
            if (!dragEntered && underMouse() && hoverOpened)
                hoverOpened();
        });
    }

    void deferHoverOpen() { hoverDelay.start(); }
    void stopHoverOpen() { hoverDelay.stop(); }
    void setOledMode(bool enabled)
    {
        if (oledMode == enabled)
            return;
        oledMode = enabled;
        update();
    }

    void place(const QSize &pillSize, const QSize &contentSize = {})
    {
        if (!display)
            return;
        layoutSize = pillSize;
        const auto area = display->availableGeometry();
        const auto width = qMin(area.width(), 480 + padding * 2);
        setGeometry(area.left() + (area.width() - width) / 2, area.top() + 12 - padding,
                    width, 200 + padding * 2);
        box = QRect(QPoint((width - pillSize.width()) / 2, padding), pillSize);
        const auto content = contentSize.isValid() ? contentSize : pillSize;
        controls.compact->setGeometry((width - content.width()) / 2, padding,
                                      content.width(), content.height());
        controls.incomingCard->setGeometry(box);
        update();
    }

    PillWidgets controls;
    QPixmap closingNotification;
    qreal closingOpacity = 0;
    qreal retractProgress = -1;
    qreal shortcutProgress = -1;
    std::function<void()> hoverOpened;
    std::function<bool()> canDrop;
    std::function<std::optional<FileDropMode>()> dropMode;
    std::function<void(QStringList, FileDropAction)> filesDropped;

protected:
    void paintEvent(QPaintEvent *event) override
    {
        QPainter painter(this);
        if (shortcutProgress >= 0 || retractProgress >= 0) {
            paintShortcutDrop(painter, event->rect(), box, theme, qMax(shortcutProgress, retractProgress));
            return;
        }
        if (oledMode && layoutSize == idlePill && !hoveringPill(*this, box) && !dragEntered) {
            paintIdleHotspot(painter, event->rect(), box);
            return;
        }
        paintIsland(painter, event->rect(), box, islandTheme(theme), dragOver ? 1 : 0, 0, true, nullptr, 1, !dragOver && controls.satellites ? controls.compact->layout() : nullptr,
                    dragOver ? nullptr : &controls.motion);
        if (!closingNotification.isNull()) {
            QPainterPath clip;
            const auto radius = qMin(shellRadius, box.height() / 2.0);
            clip.addRoundedRect(box, radius, radius);
            painter.setClipPath(clip, Qt::IntersectClip);
            painter.setOpacity(closingOpacity);
            const auto width = closingNotification.deviceIndependentSize().width();
            const auto body = controls.motion.active() ? controls.motion.body : QRectF(box);
            painter.setClipRect(body, Qt::IntersectClip);
            painter.drawPixmap(pixelAligned(painter, QPointF(body.center().x() - width / 2, box.top())), closingNotification);
        }
    }

    void enterEvent(QEnterEvent *event) override
    {
        QWidget::enterEvent(event);
        if (oledMode && layoutSize == idlePill)
            update();
        deferHoverOpen();
    }

    void leaveEvent(QEvent *event) override
    {
        QWidget::leaveEvent(event);
        stopHoverOpen();
        if (oledMode && layoutSize == idlePill)
            update();
    }

    void dragEnterEvent(QDragEnterEvent *event) override
    {
        dragEntered = canDrop() && event->possibleActions().testFlag(Qt::CopyAction) &&
            !localDropPaths(event->mimeData()).isEmpty();
        if (dragEntered) {
            if (oledMode && layoutSize == idlePill)
                update();
            event->setDropAction(Qt::CopyAction);
            event->accept();
        }
    }

    void dragMoveEvent(QDragMoveEvent *event) override
    {
        dragOver = dragEntered && canDrop() && box.contains(event->position().toPoint());
        FileDropOverlay::updateOverlay(dropOverlay, this, box, theme, dropMode(), dragOver,
                                       event->position().x() >= box.center().x());
        update();
        if (dragOver) {
            event->setDropAction(Qt::CopyAction);
            event->accept();
        } else {
            event->ignore();
        }
    }

    void dragLeaveEvent(QDragLeaveEvent *event) override
    {
        dragEntered = dragOver = false;
        if (dropOverlay)
            dropOverlay->hide();
        update();
        event->accept();
    }

    void dropEvent(QDropEvent *event) override
    {
        dragEntered = dragOver = false;
        if (dropOverlay)
            dropOverlay->hide();
        update();
        if (!canDrop() || !box.contains(event->position().toPoint()) ||
            !event->possibleActions().testFlag(Qt::CopyAction))
            return;
        auto paths = localDropPaths(event->mimeData());
        if (paths.isEmpty())
            return;
        event->setDropAction(Qt::CopyAction);
        event->accept();
        const auto action = fileDropAction(dropMode(), event->position().x() >= box.center().x());
        filesDropped(std::move(paths), action);
    }

private:
    QPointer<QScreen> display;
    Theme theme;
    QSize layoutSize;
    QRect box;
    QTimer hoverDelay;
    bool oledMode = false;
    bool dragEntered = false;
    bool dragOver = false;
    FileDropOverlay *dropOverlay = nullptr;
};
}

struct ControlCenter::State {
    ControlCenter *window;
    QSettings &settings;
    std::unique_ptr<DownloadEngine> engine;
    std::unique_ptr<YouTubeDownloader> downloaderInstaller;
    QList<YouTubeDownloader::Tool> downloaderSetupQueue;
    bool downloaderSetupActive = false;
    int downloaderSetupTotal = 0;
    QString downloaderPillTitle, downloaderPillDetail;
    int downloaderPillPercent = -1;
    bool mediaDownloading = false, mediaReceiptVisible = false, mediaBanner = false;
    QString mediaTitle, mediaDetail, mediaPath;
    int mediaPercent = -1;
    qint64 mediaStarted = 0;
    QTimer mediaReceiptTimer;
    bool downloaderSetupReinstall = false;
    QPointer<QLabel> downloaderToolLabels[3];
    QString downloaderSetupStatus;
    QPointer<QLabel> downloaderSetupLabel;
    QPointer<QProgressBar> downloaderSetupProgress;
    QString downloadLink;
    QPointer<QLineEdit> panelDownloadLink;
    NetworkMeter networkMeter;
    QTimer networkTimer;
    QPointer<QLabel> networkAdapterLabel, networkRatesLabel, networkDownloaded, networkUploaded, networkDuration;
    QPointer<QToolButton> panelNetworkAdapter, settingsNetworkAdapter;
    ScreenTools screenTools{window};
    bool screenCapturePending = false;
    bool ocrRunning = false;
    QStringList recentColors;
    QString lastOcrText;
    QPointer<MotionButton> eyedropperButton, ocrButton;
    PeripheralBatteryMonitor peripheralBattery{window};
    QTimer peripheralRefreshDebounce;
    QPointer<QVBoxLayout> peripheralPanelRows;
    QPointer<QLabel> peripheralPanelSummary;
    QPointer<QToolButton> peripheralPanelRefresh;
    DesktopWidgets desktopWidgets{settings, window};
    QString selectedWidget;
    int widgetCatalogScroll = 0;
    bool pluginSearchOpen = false;
    QString pluginSearchQuery;
    QPointer<QLineEdit> pluginSearchInput;
    bool widgetSearchOpen = false;
    QString widgetSearchQuery;
    QPointer<QLineEdit> widgetSearchInput;
    VideoBookmarks videoBookmarks{settings};
    QPointer<MotionButton> bookmarkButton;
    QPointer<QLabel> bookmarkFeedback;
    QString bookmarkTileStatus;
    QTimer bookmarkTileFeedback;
    bool bookmarkPending = false;
    std::optional<VideoBookmark> deletedBookmark;
    Theme theme;
    QString themeMode;
    View view = View::Compact;
    bool oledMode = false;
    Onboarding onboarding;
    QVariantAnimation welcomeDrop;
    HWND sessionWindow = nullptr;
    quintptr usbSubscription = 0;
    quint64 usbArrival = 0;
    struct UsbConnection { quint64 arrival = 0; QString id; };
    QHash<QString, UsbConnection> connectedUsb;
    QSet<QString> usbRemovedDuringScan;
    bool scanningUsbDevices = false;
    bool sessionLocked = false;
    QTimer wakeDelay;
    QTimer wakeDuration;
    QElapsedTimer lastWakeGreeting;
    QString wakeTitle;
    QString wakeName;
    PillWidgets primaryPill;
    QHash<QScreen *, MonitorPill *> monitorPills;
    QHash<QString, MonitorIdentity> monitorIdentities;
    QJsonObject incomingOffer;
    QString incomingFolder;
    QString acknowledgedOffer;
    QQueue<QString> notifiedOffers;
    QString incomingError;
    bool incomingResponding = false;
    QScrollArea *panel = nullptr;
    QScrollArea *preferences = nullptr;
    QWidget *moduleArea = nullptr;
    int settingsVisualColumns = 0;
    QWidget *settingsFooter = nullptr;
    QLabel *settingsStatus = nullptr;
    QToolButton *settingsReceipt = nullptr;
    QAction *automaticUpdates = nullptr;
    QAction *startupUpdateCheck = nullptr;
    QAction *unsignedUpdates = nullptr;
    QAction *checkUpdates = nullptr;
    QPointer<QAction> installUpdate, cancelUpdateDownload;
    struct PanelRow {
        std::array<QWidget *, maxPanelColumns> columns{};
        std::array<QVBoxLayout *, maxPanelColumns> layouts{};
    };
    std::array<PanelRow, 2> moduleRows{};
    QGridLayout *moduleGrid = nullptr;
    QBoxLayout *networkDetails = nullptr;
    int packedPanelColumns = 0;
    int packingCapacity = 0;
    TransferCard *transferCard = nullptr;
    std::array<QWidget *, sectionNames.size()> sections{};
    QGridLayout *quickLayout = nullptr;
    QWidget *displayLevels = nullptr;
    QVBoxLayout *displayLayout = nullptr;
    AlbumArt *albumArt = nullptr;
    Meter *playingMeter = nullptr;
    QToolButton *focusButton = nullptr;
    LevelSlider *focusSlider = nullptr;
    QLabel *focusReadout = nullptr;
    QToolButton *outputButton = nullptr;
    QToolButton *weatherCity = nullptr;
    QLabel *weatherSummary = nullptr;
    QWidget *weatherHours = nullptr;
    struct WeatherHourTile { QWidget *card; QLabel *time; QLabel *temperature; };
    std::array<WeatherHourTile, Weather::hourCount> weatherHourTiles{};
    QLabel *panelStatus = nullptr;
    QToolButton *panelReceipt = nullptr;
    QHash<QString, PinTile> tiles;
    QPointer<QWidget> audioMenuAnchor;
    QPointer<MotionButton> microphonePicker;
    QPointer<QWidget> microphoneMenuAnchor;
    Weather weather;
    QTimer statusTimer;
    struct PendingNotification {
        PillNotification content;
        QDeadlineTimer expires;
    };
    WindowsNotifications windowsNotifications;
    // Agent alerts must work independently of Windows toast access and its queue.
    WindowsNotifications agentIcons;
    QQueue<PendingNotification> notificationQueue;
    PillNotification currentNotification;
    QTimer notificationDuration;
    QPointer<QLabel> notificationPermission;
    QPointer<QToolButton> notificationPrivacy;
    QPointer<QToolButton> notificationBanners;
    QPointer<QToolButton> notificationHistoryLink, historyClear, notificationHistoryMore;
    QPointer<QWidget> notificationHistoryRows;
    QJsonObject selectedNotification;
    int historyVisibleLimit = 10, notificationHistoryScroll = 0;
    ClipboardHistory clipboardHistory{settings};
    QPointer<QGridLayout> clipboardRows;
    std::optional<ClipboardHistory::Entry> selectedClipboardEntry;
    int clipboardHistoryScroll = 0;
    QPointer<QToolButton> clipboardClear;
    quint64 notificationRevision = 0;
    bool notificationShowing = false;
    QTimer updateStatusTimer;
    QTimer lyricsResultTimer;
    QVariantAnimation lyricsFade;
    DesktopLyrics::LookupFeedback lyricsFeedback = DesktopLyrics::LookupFeedback::Idle;
    DesktopLyrics::LookupFeedback lyricsFadeTarget = DesktopLyrics::LookupFeedback::Idle;
    qreal lyricsOpacity = 1;
    QString transientStatus;
    QString updateStatus;
    bool updateOffered = false;
    bool updateInProgress = false;
    ReleaseUpdate offeredRelease, installedRelease;
    struct UpdateCard {
        QWidget *root = nullptr;
        QLabel *title = nullptr;
        QLabel *notes = nullptr;
        QProgressBar *progress = nullptr;
        QToolButton *install = nullptr, *cancel = nullptr, *details = nullptr, *done = nullptr;
        QWidget *approval = nullptr;
    };
    UpdateCard panelUpdate, settingsUpdate;
    AgentStatus agentStatus{window};
    QHash<QString, qint64> notifiedAgentEndStates;
    bool agentEndNotificationsReady = false;
    std::optional<AgentSession> compactAgent, reviewedRequest;
    bool confirmingScope = false;
    QTimer agentClock;
    QList<QPair<QPointer<QLabel>, AgentSession>> agentTimes;
    QPointer<QWidget> agentCard;
    QPointer<QVBoxLayout> agentRows;
    QWidget *updatePreferences = nullptr;
    QString offeredNotes, installedNotes;
    int updateDownloadPercent = -1;
    QQueue<QString> queuedStatuses;
    Activity preferredActivity = Activity::Automatic;
    QSize compactSize = idlePill;
    QVariantAnimation compactResize;
    bool notificationResize = false;
    bool notificationClosing = false;
    bool notificationRetracting = false;
    QPixmap closingNotification;
    QSize notificationResizeFrom;
    QSize notificationResizeTo;
    bool fileDragEntered = false;
    bool dragOver = false;
    FileDropOverlay *dropOverlay = nullptr;
    LanDropBridge lanDrop;
    LanDropPlugin lanDropPlugin;
    PluginCatalog pluginCatalog;
    SettingsPage settingsPage = SettingsPage::Overview;
    QString selectedPlugin;
    QJsonArray cachedTransferHistory, helperTransferHistory;
    QList<qsizetype> historyPageStarts;
    QString transferHistoryStatus, retryingHistory;
    bool historyLoading = false;
    QString pluginDownloadId, pluginDownloadStatus;
    bool converterInstalling = false;
    int pluginDownloadPercent = 0;
    QPointer<QLabel> pluginDownloadLabel;
    QPointer<QProgressBar> pluginProgressBar;
    int overviewScroll = 0;
    int catalogScroll = 0;
    bool settingsRefreshPending = false;
    bool pageLayoutPending = false;
    QTimer shortcutIdle, fullscreenCheck;
    QVariantAnimation shortcutDrop;
    QKeySequence registeredShortcut;
    HWND shortcutReceiver = nullptr;
    bool shortcutSession = false;
    bool hideAfterShortcutCollapse = false;
    bool notificationOnTop = false;
    bool openedViaShortcut = false;
    bool activatedInCurrentView = false;
    QElapsedTimer viewOpenedAt;
    QElapsedTimer lastShortcutTrigger;
    bool primaryFullscreen = false;
    bool lanDropChanging = false;
    bool lanDropRemoving = false;
    QString pluginStatus;
    QPointer<QLabel> pluginStatusLabel;
    QJsonObject lanDropSettings;
    bool lanDropSettingsPending = false;
    QTimer receiveRefresh;
    ReceiveState receiveState = ReceiveState::Unknown;
    bool receiveProbePending = false;
    bool receiveChanging = false;
    quint64 receiveRevision = 0;
    QWidget *sharePanel = nullptr;
    QWidget *convertPanel = nullptr;
    QLabel *shareFiles = nullptr;
    QLabel *shareStatus = nullptr;
    QScrollArea *shareDevices = nullptr;
    QVBoxLayout *shareDeviceRows = nullptr;
    QWidget *sharePairForm = nullptr;
    QLabel *sharePairTitle = nullptr;
    QLineEdit *shareCode = nullptr;
    QToolButton *shareSendButton = nullptr;
    QToolButton *shareRefresh = nullptr;
    QStringList sharePaths;
    QJsonArray sharePeers;
    QJsonObject shareTarget;
    bool shareQuickShareAvailable = false;
    bool shareQuickShareBluetoothNearby = false;
    QString shareMessage;
    QTimer shareDiscovery;
    QElapsedTimer shareSearch;
    int shareSession = 0;
    bool discoveryPending = false;
    bool triedBackground = false;
    bool shareSending = false;
    bool shareConnected = false;
    QTimer transferUpdates;
    QTimer transferProgressUpdates;
    QTimer transferSoundTimer;
    QQueue<bool> transferSounds;
    const qint64 transferSoundsSince = QDateTime::currentMSecsSinceEpoch();
    QString transferSoundInstance;
    qint64 lastTransferOutcome = 0;
    QString transferReceiptFolder;
    QTimer transferReceiptTimer;
    QJsonObject activeTransfer;
    QJsonObject helperTransfer;
    QString cancelingTransfer;
    QString canceledTransfer;
    QStringList dismissedQuickShareTransfers;
    QSet<QString> requestedQuickShareCancellations;
    QSet<QString> unconfirmedQuickShareCancellations;
    bool transferProgressPending = false;
    int transferProgressFailures = 0;
    struct ShareTransfer {
        QString name;
        QStringList paths;
        QJsonObject summary;
        int failures = 0;
        bool pending = false;
    };
    QHash<QString, ShareTransfer> shareTransfers;
    SystemStatus lastAlerts;
    BatteryStatus lastBattery;
    int batterySessionExtreme = 0;
    bool haveAlertSample = false;
    bool rainAnnounced = false;
    QToolButton *sourceLabel = nullptr;
    bool sourceListOnly = false;
    QLabel *trackTitle = nullptr;
    QLabel *trackArtist = nullptr;
    QLabel *elapsed = nullptr;
    QLabel *total = nullptr;
    QLabel *battery = nullptr;
    QWidget *batteryGroup = nullptr;
    MotionButton *previous = nullptr;
    MotionButton *play = nullptr;
    MotionButton *next = nullptr;
    QToolButton *musicLyrics = nullptr;
    MotionButton *queue = nullptr;
    std::array<MotionButton *, quickNames.size()> connections{};
    Timeline *timeline = nullptr;
    QFutureWatcher<TrackWaveform> *waveformLoader = nullptr;
    QString waveformTrack;
    qint64 fallbackMediaDuration = 0;
    qint64 fallbackMediaPosition = 0;
    qint64 fallbackMediaObservedAt = 0;
    QVector<float> waveformPeaks;
    QCache<QString, QVector<float>> heardWaveforms{12};
    QCache<QString, QVector<float>> fullWaveforms{12};
    bool triedAutomaticWaveform = false;
    QPointer<SelectorPopup> selector;
    BrowserBridge *browser = nullptr;
    DesktopLyrics *desktopLyrics = nullptr;
    LevelRow volume;
    QHash<QString, LevelRow> brightnessRows;
    QHash<QString, QLabel *> displayDescriptions;
    QVector<DisplayLevel> displays;
    DisplayDimming dimming;
    Playback playback;
    SystemStatus system;
    QByteArray artworkBytes;
    QPixmap artwork;
    ArtworkPalette coverPalette;
    QVariantAnimation dropHighlight;
    Spring shellElevation;
    QVariantAnimation reveal;
    QVariantAnimation layoutResize;
    QRectF resizeStart;
    View positionedView = View::Compact;
    QTimer openDelay;
    QTimer closeDelay;
    QTimer focusTimer;
    QPointer<QScreen> display;
    QMetaObject::Connection displayGeometryChanged;
    QRect shell;
    QRectF revealStart;
    QRect revealDamage;
    QRect previousRevealBounds;
    View revealContent = View::Panel;
    QPixmap panelFrame, revealEdges;
    int edgeLevel = -1;

    // The shadow and corners are independent of the panel dimensions. Rasterize
    // them on a small surface and stretch only the straight runs during reveal.
    void drawPanelShell(QPainter &p, QRectF box, const QRect &damage)
    {
        constexpr int side = 112, edge = 48;
        const auto ratio = p.device()->devicePixelRatioF();
        const int level = qBound(0, qRound(shellElevation.value() * 8), 8);
        if (level != edgeLevel || revealEdges.isNull() || revealEdges.devicePixelRatio() != ratio) {
            edgeLevel = level;
            revealEdges = QPixmap(qRound(side * ratio), qRound(side * ratio));
            revealEdges.setDevicePixelRatio(ratio);
            QPainter tile(&revealEdges);
            paintIsland(tile, QRect(0, 0, side, side),
                QRectF(padding, padding, side - 2 * padding, side - 2 * padding), theme, 0, level / 8., true);
        }
        p.save();
        p.setCompositionMode(QPainter::CompositionMode_Source);
        p.fillRect(damage, Qt::transparent);
        const auto frame = box.adjusted(-padding, -padding, padding, padding);
        const qreal x[] = {frame.left(), frame.left() + edge, frame.right() - edge, frame.right()};
        const qreal y[] = {frame.top(), frame.top() + edge, frame.bottom() - edge, frame.bottom()};
        const qreal cut = qRound(edge * ratio);
        const qreal src[] = {0., cut, revealEdges.width() - cut, qreal(revealEdges.width())};
        for (int j = 0; j < 3; ++j) {
            for (int i = 0; i < 3; ++i) {
                const QRectF dest(x[i], y[j], x[i+1] - x[i], y[j+1] - y[j]);
                if (i == 1 && j == 1)
                    p.fillRect(dest, theme.shell);
                else
                    p.drawPixmap(dest, revealEdges, QRectF(src[i], src[j], src[i+1] - src[i], src[j+1] - src[j]));
            }
        }
        p.restore();
    }
    bool revealClosing = false;
    qreal revealStartOpacity = 0;
    QString meterSource;
    static constexpr int focusDuration = 25 * 60 * 1000;
    qint64 focusSelected = focusDuration;
    bool focusRequiresStart = false;
    QElapsedTimer focusClock;
    bool hoverOpened = false;
    bool resizingBackingWindow = false;
    bool clickOpened = false;
    bool haveSourceRequest = false;

    State(ControlCenter *owner, QSettings &preferencesStore)
        : window(owner), settings(preferencesStore),
          onboarding(option(QStringLiteral("OnboardingComplete"), false).toBool() ? Onboarding::Complete : Onboarding::Pending),
          weather(settings, owner)
    {
        uiSoundsEnabled = option(QStringLiteral("InterfaceSounds"), true).toBool();
        cachedTransferHistory = QJsonDocument::fromJson(
            option(QStringLiteral("TransferHistory"), {}).toByteArray()).array();
        dismissedQuickShareTransfers = option(QStringLiteral("DismissedQuickShareTransfers"), {}).toStringList();
        while (dismissedQuickShareTransfers.size() > 32)
            dismissedQuickShareTransfers.removeFirst();
        oledMode = option(QStringLiteral("OledMode"), false).toBool();
        themeMode = option(QStringLiteral("Theme"), QStringLiteral("System")).toString();
        theme = appearancePalette(wantsDark(), themeMode);
        openDelay.setSingleShot(true);
        openDelay.setInterval(280);
        welcomeDrop.setStartValue(0.0);
        welcomeDrop.setEndValue(1.0);
        welcomeDrop.setDuration(1080);
        QObject::connect(&welcomeDrop, &QVariantAnimation::valueChanged, window,
                         [this] { window->update(welcomeDamage()); });
        QObject::connect(&welcomeDrop, &QVariantAnimation::finished, window, [this] {
            finishWelcomeDrop();
            updateCompactStatus();
            if (window->underMouse() && shell.contains(window->mapFromGlobal(QCursor::pos())))
                openDelay.start();
        });
        wakeDelay.setSingleShot(true);
        wakeDelay.setInterval(450);
        QObject::connect(&wakeDelay, &QTimer::timeout, window, [this] {
            if (sessionLocked || !window->isVisible() || onboarding == Onboarding::Falling ||
                view == View::Share || view == View::Settings || !welcomeUnobstructed() ||
                (lastWakeGreeting.isValid() && lastWakeGreeting.elapsed() < 6000))
                return;
            wakeTitle = timeOfDayGreeting();
            wakeName = windowsAccountName();
            lastWakeGreeting.start();
            wakeDuration.start();
            updateCompactStatus();
        });
        wakeDuration.setSingleShot(true);
        wakeDuration.setInterval(3500);
        QObject::connect(&wakeDuration, &QTimer::timeout, window, [this] {
            wakeName.clear();
            updateCompactStatus();
        });
        closeDelay.setSingleShot(true);
        closeDelay.setInterval(430);
        focusTimer.setInterval(250);
        focusTimer.setTimerType(Qt::CoarseTimer);
        statusTimer.setSingleShot(true);
        statusTimer.setInterval(4100);
        QObject::connect(&statusTimer, &QTimer::timeout, window, [this] {
            transientStatus = queuedStatuses.isEmpty() ? QString() : queuedStatuses.dequeue();
            updateCompactStatus();
            if (!transientStatus.isEmpty())
                statusTimer.start();
        });
        notificationDuration.setSingleShot(true);
        QObject::connect(&notificationDuration, &QTimer::timeout, window, [this] {
            currentNotification = {};
            updateCompactStatus();
        });
        agentIcons.received = [this](WindowsNotification notification) {
            PillNotification notice{std::move(notification), -1, {}};
            notice.agentNotice = true;
            enqueueNotification(std::move(notice));
        };
        windowsNotifications.received = [this](WindowsNotification notification) {
            enqueueNotification({std::move(notification), -1, {}});
        };
        windowsNotifications.accessChanged = [this](WindowsNotifications::Access status) {
            if (status != WindowsNotifications::Access::Allowed)
                clearWindowsNotifications();
            syncNotificationSettings();
        };
        mediaReceiptTimer.setSingleShot(true);
        QObject::connect(&mediaReceiptTimer, &QTimer::timeout, window, [this] {
            mediaTitle.clear();
            mediaPath.clear();
            updateCompactStatus();
        });
        transferReceiptTimer.setSingleShot(true);
        transferReceiptTimer.setInterval(10000);
        QObject::connect(&transferReceiptTimer, &QTimer::timeout, window, [this] {
            transferReceiptFolder.clear();
            updateCompactStatus();
        });
        updateStatusTimer.setSingleShot(true);
        QObject::connect(&updateStatusTimer, &QTimer::timeout, window,
                         [this] { window->showUpdateStatus({}); });
        lyricsResultTimer.setSingleShot(true);
        lyricsFade.setEasingCurve(QEasingCurve::InOutCubic);
        QObject::connect(&lyricsResultTimer, &QTimer::timeout, window, [this] { fadeLyricsOut(DesktopLyrics::LookupFeedback::Idle); });
        QObject::connect(&lyricsFade, &QVariantAnimation::valueChanged, window, [this](const QVariant &value) {
            lyricsOpacity = value.toReal();
            forEachPill([this](PillWidgets &pill) {
                if (auto *effect = static_cast<QGraphicsOpacityEffect *>(pill.miniLyrics->graphicsEffect()))
                    effect->setOpacity(lyricsOpacity);
            });
        });
        QObject::connect(&lyricsFade, &QVariantAnimation::finished, window, [this] {
            if (lyricsFade.endValue().toReal() > 0)
                return;
            lyricsFeedback = lyricsFadeTarget;
            updateCompactStatus();
            if (lyricsFeedback != DesktopLyrics::LookupFeedback::Idle)
                animateLyrics(1, 180);
        });
        compactResize.setDuration(235);
        compactResize.setEasingCurve(QEasingCurve::OutCubic);
        QObject::connect(&compactResize, &QVariantAnimation::valueChanged, window, [this] {
            clipCompact();
            if (notificationResize)
                applyNotificationOpacity();
            if (notificationResize || primaryPill.motion.active()) {
                for (auto *mirror : std::as_const(monitorPills))
                    mirror->place(paintedShell().size().toSize(), compactSize);
            }
            window->update(QRect((window->width() - 480) / 2 - 2 * padding, 0, 480 + 4 * padding,
                                 std::max({incomingPill.height(), compactSize.height(),
                                           notificationResizeFrom.height()}) + 3 * padding));
        });
        QObject::connect(&compactResize, &QVariantAnimation::finished, window, [this] {
            forEachPill([](PillWidgets &pill) { pill.resetSplit(); });
            finishNotificationResize();
            if (view == View::Compact && reveal.state() != QAbstractAnimation::Running)
                sizeWindow(false);
            clipCompact();
        });
        shareDiscovery.setInterval(650);
        bookmarkTileFeedback.setSingleShot(true);
        QObject::connect(&bookmarkTileFeedback, &QTimer::timeout, window, [this] { setBookmarkTileStatus({}); });
        QObject::connect(&shareDiscovery, &QTimer::timeout, window, [this] { scanShareDevices(false); });
        receiveRefresh.setInterval(3000);
        QObject::connect(&receiveRefresh, &QTimer::timeout, window, [this] { refreshReceiving(); });
        transferUpdates.setInterval(1500);
        QObject::connect(&transferUpdates, &QTimer::timeout, window, [this] { pollShareTransfers(); });
        transferProgressUpdates.setInterval(1200);
        QObject::connect(&transferProgressUpdates, &QTimer::timeout, window, [this] { pollActiveTransfers(); });
        if (pluginEnabled(QStringLiteral("landrop"))) {
            const auto resumeAfterUpdate = QStringLiteral("Updates/ResumeLanDropReceiving");
            if (settings.value(resumeAfterUpdate, false).toBool()) {
                settings.remove(resumeAfterUpdate);
                QTimer::singleShot(0, window, [this] { setReceiving(true, false, 0); });
            } else if (option(QStringLiteral("ResumeLanDropReceiving"), false).toBool()) {
                QTimer::singleShot(0, window, [] { LanDropBridge::startBackground(); });
            }
        }
        lanDropPlugin.progress = [this](const QString &status, int percent) {
            pluginStatus = percent >= 0 ? QStringLiteral("%1 %2%").arg(status).arg(percent) : status;
            if (pluginStatusLabel) {
                pluginStatusLabel->setText(pluginStatus);
                pluginStatusLabel->show();
            }
            if (pluginProgressBar && !pluginCatalog.downloading())
                pluginProgressBar->setRange(0, 0);
        };
        lanDropPlugin.finished = [this](const QString &error) {
            pluginStatus = error;
            lanDropSettings = {};
            if (error.isEmpty())
                window->showStatus(LanDropPlugin::removable() ? QStringLiteral("LanDrop plugin is ready")
                                                             : QStringLiteral("LanDrop plugin removed"));
            receiveState = ReceiveState::Unknown;
            if (error.isEmpty())
                applyPluginState(QStringLiteral("landrop"), !lanDropRemoving, !lanDropRemoving);
            lanDropRemoving = false;
            refreshReceiving();
            updateLanDropTile();
            refreshSettingsPage();
        };
        pluginCatalog.changed = [this] {
            if (settingsPage == SettingsPage::Plugins || settingsPage == SettingsPage::PluginDetails)
                refreshSettingsPage();
        };
        shortcutIdle.setSingleShot(true);
        shortcutIdle.setTimerType(Qt::PreciseTimer);
        shortcutIdle.setInterval(8000);
        QObject::connect(&shortcutIdle, &QTimer::timeout, window, [this] {
            if (!shortcutSession || view != View::Compact)
                return;
            if (pillVisibility() == PillVisibility::Always) {
                stopShortcutSession();
                applyPillVisibility();
            } else {
                hideShortcutPill();
            }
        });
        shortcutDrop.setStartValue(0.0);
        shortcutDrop.setEndValue(1.0);
        QObject::connect(&shortcutDrop, &QVariantAnimation::valueChanged, window, [this] {
            syncMirrorShortcutAnimation();
            window->update();
        });
        QObject::connect(&shortcutDrop, &QVariantAnimation::stateChanged, window, [this] {
            syncMirrorShortcutAnimation();
        });
        QObject::connect(&shortcutDrop, &QVariantAnimation::finished, window, [this] {
            if (shortcutDrop.direction() == QAbstractAnimation::Backward)
                stopShortcutSession();
            setPageVisibility(view);
            applyPillVisibility();
            window->update();
        });
        fullscreenCheck.setInterval(350);
        QObject::connect(&fullscreenCheck, &QTimer::timeout, window, [this] {
            const bool fullscreen = foregroundFullscreenOnPrimary();
            if (primaryFullscreen != fullscreen) {
                primaryFullscreen = fullscreen;
                updateCompactStatus();
                applyPillVisibility();
            }
        });
        transferSoundTimer.setSingleShot(true);
        transferSoundTimer.setInterval(200);
        QObject::connect(&transferSoundTimer, &QTimer::timeout, window, [this] { playQueuedTransferSound(); });
        weather.updated = [this] {
            updateWeather();
            if (panel && view == View::Panel) {
                arrangeModules();
                place();
            }
            if (weather.rainMinutes() < 0)
                rainAnnounced = false;
            else if (!rainAnnounced && window->isVisible()) {
                rainAnnounced = true;
                const int minutes = weather.rainMinutes();
                window->showStatus(minutes < 10 ? QStringLiteral("Rain soon")
                                                : QStringLiteral("Rain in ~%1 min").arg(minutes));
            }
        };
        QObject::connect(&focusTimer, &QTimer::timeout, window, [this] { advanceFocus(); });
        QObject::connect(&openDelay, &QTimer::timeout, window, [this] {
            if (!window->underMouse() || view != View::Compact || !incomingOffer.isEmpty() ||
                fileDragEntered || !shouldOpenOnHover())
                return;
            if (!pointerInShell() || reveal.state() == QAbstractAnimation::Running ||
                primaryPill.protectingCompactAction()) {
                openDelay.start();
                return;
            }
            changeView(View::Panel, true);
        });
        QObject::connect(&closeDelay, &QTimer::timeout, window, [this] {
            if (!window->isVisible() || !dismissOnLeave())
                return;
            if (pointerInShell()) {
                openedViaShortcut = false;
                closeDelay.start(430);
                return;
            }
            if (reveal.state() == QAbstractAnimation::Running ||
                selector || QApplication::activePopupWidget() || QApplication::activeModalWidget() ||
                (volume.slider && volume.slider->isSliderDown()) || (focusSlider && focusSlider->isSliderDown()) ||
                std::any_of(brightnessRows.cbegin(), brightnessRows.cend(),
                            [](const LevelRow &level) { return level.slider->isSliderDown(); })) {
                closeDelay.start(430);
                return;
            }
            changeView(View::Compact);
        });
        dropHighlight.setStartValue(0.0);
        dropHighlight.setEndValue(0.0);
        const auto repaintShell = [this] {
            window->update(paintedShell().toAlignedRect().adjusted(-padding, -padding, padding, padding));
        };
        QObject::connect(&dropHighlight, &QVariantAnimation::valueChanged, window, repaintShell);
        shellElevation.onChange([this, repaintShell] {
            if (reveal.state() != QAbstractAnimation::Running)
                repaintShell();
        });
        layoutResize.setDuration(250);
        layoutResize.setStartValue(0.0);
        layoutResize.setEndValue(1.0);
        QObject::connect(&layoutResize, &QVariantAnimation::valueChanged, window, [this] {
            if (layoutResize.state() == QAbstractAnimation::Running)
                resizeFrame();
        });
        QObject::connect(&layoutResize, &QVariantAnimation::finished, window, [this] {
            clearRevealMasks();
            if (view == View::Settings && settingsFooter)
                settingsFooter->move(shell.left(), shell.bottom() + 1 - settingsFooter->height());
            window->update();
        });
        reveal.setStartValue(0.0);
        reveal.setEndValue(1.0);
        QObject::connect(&reveal, &QVariantAnimation::valueChanged, window, [this] {
            if (reveal.state() != QAbstractAnimation::Running)
                return;
            setPageOpacity(revealedOpacity());
            clipRevealedContent();
            clipCompact();
            const auto bounds = paintedShell().toAlignedRect();
            window->update(previousRevealBounds.united(bounds).adjusted(-padding, -padding, padding, padding));
            previousRevealBounds = bounds;
        });
        QObject::connect(&reveal, &QVariantAnimation::finished, window, [this] {
            clearRevealMasks();
            if (view == View::Compact)
                sizeWindow(false);
            clipCompact();
            finishShortcutCollapse();
            setPageVisibility(view);
            finishPageFade();
            applyPillVisibility();
            if (view != View::Settings && preferences)
                discardSettings();
            if (view != View::Convert)
                discardConverter();
            if (std::exchange(settingsRefreshPending, false))
                refreshSettingsPage();
            window->update(revealDamage);
            startOnboarding();
        });
        QObject::connect(qApp->styleHints(), &QStyleHints::colorSchemeChanged, window,
                         [this] { applyTheme(); });
        clipboardHistory.copied = [this](const ClipboardHistory::Entry &entry) { showClipboardCopied(entry); };
        clipboardHistory.changed = [this] { refreshClipboardHistory(); };
        clipboardHistory.setEnabled(clipboardCaptureEnabled());
    }

    QVariant option(const QString &name, const QVariant &fallback) const
    {
        return settings.value(QStringLiteral("Island/") + name, fallback);
    }

    void store(const QString &name, const QVariant &value)
    {
        settings.setValue(QStringLiteral("Island/") + name, value);
    }

    bool windowsNotificationsEnabled() const
    {
        return option(QStringLiteral("ShowWindowsNotifications"), false).toBool();
    }

    void clearWindowsNotifications()
    {
        notificationQueue.removeIf([](const PendingNotification &item) { return item.content.isWindows(); });
        if (currentNotification.app.isEmpty() || !currentNotification.isWindows())
            return;
        currentNotification = {};
        notificationDuration.stop();
        updateCompactStatus();
    }

    bool usbAlertsEnabled() const
    {
        return option(QStringLiteral("UsbConnectionAlerts"), true).toBool();
    }

    void syncUsbAlerts()
    {
        if (usbAlertsEnabled() && window->isVisible()) {
            if (!usbSubscription && QGuiApplication::platformName() == QStringLiteral("windows")) {
                usbSubscription = watchUsbDevices(window->internalWinId());
                if (usbSubscription)
                    scanUsbDevices();
            }
            return;
        }
        unwatchUsbDevices(std::exchange(usbSubscription, 0));
        connectedUsb.clear();
        notificationQueue.removeIf([](const PendingNotification &item) { return !item.content.usbPath.isEmpty(); });
        if (!currentNotification.usbPath.isEmpty()) {
            currentNotification = {};
            notificationDuration.stop();
            updateCompactStatus();
        }
    }

    void handleUsbChange(UsbDeviceChange change)
    {
        if (change.path.isEmpty())
            return;
        const auto key = change.path.toCaseFolded();
        if (!change.connected) {
            if (scanningUsbDevices)
                usbRemovedDuringScan.insert(key);
            const auto connection = connectedUsb.take(key);
            if (!connection.id.isEmpty() && usbAlertsEnabled() && window->isVisible())
                showUsbAlert(key, connection.id, false);
            return;
        }
        if (!usbAlertsEnabled() || !window->isVisible() || sessionLocked || connectedUsb.contains(key))
            return;
        const auto arrival = ++usbArrival;
        connectedUsb.insert(key, {arrival, {}});
        QTimer::singleShot(250, window, [this, key, arrival, path = std::move(change.path)] {
            if (connectedUsb.value(key).arrival != arrival)
                return;
            auto *watcher = new QFutureWatcher<UsbDevice>(window);
            QObject::connect(watcher, &QFutureWatcher<UsbDevice>::finished, window, [this, watcher, key, arrival] {
                const auto device = watcher->result();
                watcher->deleteLater();
                auto connection = connectedUsb.find(key);
                if (connection == connectedUsb.end() || connection->arrival != arrival)
                    return;
                connection->id = device.id;
                const bool changed = rememberUsbDevices({device});
                showUsbAlert(key, device.id, true);
                if (changed)
                    refreshDevicesPage();
            });
            QPromise<UsbDevice> promise;
            watcher->setFuture(promise.future());
            QThreadPool::globalInstance()->start([promise = std::move(promise), path]() mutable {
                promise.start();
                promise.addResult(describeUsbDevice(path));
                promise.finish();
            });
        });
    }

    void showUsbAlert(const QString &path, const QString &id, bool connected)
    {
        if (sessionLocked)
            return;
        notificationQueue.removeIf([&](const PendingNotification &item) { return item.content.usbPath == path; });
        if (currentNotification.usbPath == path) {
            currentNotification = {};
            notificationDuration.stop();
        }
        const auto profile = usbProfiles().value(id).toMap();
        const auto title = connected ? QStringLiteral("Device connected") : QStringLiteral("Device disconnected");
        enqueueNotification({{title, usbDisplayName(profile), {}, {}, {}},
            -1, {}, BatteryWave::SoftSwell, path, usbDisplayIcon(profile)});
    }

    QVariantMap usbProfiles() const
    {
        return option(QStringLiteral("UsbDevices"), QVariantMap{}).toMap();
    }

    static QString usbDisplayName(const QVariantMap &profile)
    {
        const auto custom = profile.value(QStringLiteral("customName")).toString();
        const auto name = profile.value(QStringLiteral("name")).toString();
        return !custom.isEmpty() ? custom : name.isEmpty() ? QStringLiteral("USB device") : name;
    }

    static UsbIcon usbDisplayIcon(const QVariantMap &profile)
    {
        const auto custom = profile.value(QStringLiteral("customIcon"), -1).toInt();
        return validUsbIcon(custom >= 0 ? custom : profile.value(QStringLiteral("icon")).toInt());
    }

    bool rememberUsbDevices(const QVector<UsbDevice> &devices)
    {
        auto profiles = usbProfiles();
        const auto previousProfiles = profiles;
        for (const auto &device : devices) {
            auto profile = profiles.value(device.id).toMap();
            if (device.interfaceId != device.id) {
                // An early arrival can expose the interface before its persistent instance ID is ready.
                const auto provisional = profiles.take(device.interfaceId).toMap();
                for (auto it = provisional.cbegin(); it != provisional.cend(); ++it)
                    if (!profile.contains(it.key()))
                        profile.insert(it.key(), it.value());
            }
            if (!device.name.isEmpty())
                profile.insert(QStringLiteral("name"), device.name.left(200));
            if (device.icon != UsbIcon::Generic || !profile.contains(QStringLiteral("icon")))
                profile.insert(QStringLiteral("icon"), int(device.icon));
            profiles.insert(device.id, profile);
        }
        if (profiles == previousProfiles)
            return false;
        store(QStringLiteral("UsbDevices"), profiles);
        return true;
    }

    void changeUsbProfile(const QString &id, const QString &key, const QVariant &value)
    {
        auto profiles = usbProfiles();
        auto profile = profiles.value(id).toMap();
        profile.insert(key, value);
        profiles.insert(id, profile);
        store(QStringLiteral("UsbDevices"), profiles);
    }

    void refreshDevicesPage()
    {
        auto *editing = qobject_cast<QLineEdit *>(QApplication::focusWidget());
        if (view == View::Settings && settingsPage == SettingsPage::Devices &&
            (!editing || !editing->isModified()))
            refreshSettingsPage();
    }

    void scanUsbDevices()
    {
        if (scanningUsbDevices)
            return;
        scanningUsbDevices = true;
        usbRemovedDuringScan.clear();
        const auto subscription = usbSubscription;
        auto *watcher = new QFutureWatcher<QVector<UsbDevice>>(window);
        QObject::connect(watcher, &QFutureWatcher<QVector<UsbDevice>>::finished, window, [this, watcher, subscription] {
            const auto devices = watcher->result();
            rememberUsbDevices(devices);
            if (subscription == usbSubscription && usbAlertsEnabled() && window->isVisible()) {
                for (const auto &device : devices) {
                    if (!usbRemovedDuringScan.contains(device.interfaceId) && !connectedUsb.contains(device.interfaceId))
                        connectedUsb.insert(device.interfaceId, {0, device.id});
                }
            }
            watcher->deleteLater();
            scanningUsbDevices = false;
            refreshDevicesPage();
            if (usbSubscription && subscription != usbSubscription)
                scanUsbDevices();
        });
        QPromise<QVector<UsbDevice>> promise;
        watcher->setFuture(promise.future());
        QThreadPool::globalInstance()->start([promise = std::move(promise)]() mutable {
            promise.start();
            promise.addResult(presentUsbDevices());
            promise.finish();
        });
    }

    static constexpr int notificationHistoryLimit = 100;
    static constexpr int notificationHistoryBytes = 768 * 1024;
    static constexpr int notificationPageSize = 10;

    bool notificationHistoryEnabled() const
    {
        return option(QStringLiteral("KeepNotificationHistory"), false).toBool();
    }

    QJsonArray notificationHistory() const
    {
        const auto payload = option(QStringLiteral("NotificationHistory"), {}).toByteArray();
        if (payload.size() > notificationHistoryBytes)
            return {};
        return QJsonDocument::fromJson(payload).array();
    }

    static QString notificationHistoryMeta(const QJsonObject &record)
    {
        const auto date = QDateTime::fromString(record.value(QStringLiteral("time")).toString(), Qt::ISODate);
        const auto app = record.value(QStringLiteral("app")).toString();
        return date.isValid() ? app + QStringLiteral(" · ") +
            QLocale().toString(date.toLocalTime(), QLocale::ShortFormat) : app;
    }

    QLabel *notificationHistoryText(const QString &value, int size, const QColor &color, bool wrap = false)
    {
        auto *label = static_cast<CrispLabel *>(textLabel(value, size, color));
        label->setTextFormat(Qt::PlainText);
        if (wrap) {
            label->wrapToWidth();
            label->setWordWrap(true);
        } else {
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            label->elideWhenNarrow();
        }
        return label;
    }

    void refreshNotificationHistory()
    {
        const auto records = notificationHistory();
        if (notificationHistoryLink)
            notificationHistoryLink->setText(records.isEmpty() ? QStringLiteral("View history") :
                QStringLiteral("View history · %1").arg(records.size()));
        if (historyClear)
            historyClear->setVisible(!records.isEmpty());
        if (notificationHistoryMore) {
            notificationHistoryMore->setVisible(records.size() > historyVisibleLimit);
            notificationHistoryMore->setText(QStringLiteral("Show %1 more").arg(
                qMin(qsizetype(notificationPageSize), qMax(qsizetype(0), records.size() - historyVisibleLimit))));
        }
        if (!notificationHistoryRows || settingsPage != SettingsPage::NotificationHistory)
            return;
        auto *rows = static_cast<QGridLayout *>(notificationHistoryRows->layout());
        clearLayout(rows);
        const int columns = settingsPageColumns();
        rows->setColumnStretch(0, 1);
        rows->setColumnStretch(1, columns == 2 ? 1 : 0);
        const auto count = qMin(records.size(), qsizetype(historyVisibleLimit));
        for (qsizetype i = 0; i < count; ++i) {
            const auto record = records.at(i).toObject();
            auto *entry = new SelectorRow(theme, {}, false, {}, {});
            entry->setFixedHeight(62);
            const auto title = record.value(QStringLiteral("title")).toString();
            const auto bodyPreview = record.value(QStringLiteral("body")).toString().simplified();
            const auto preview = title + (bodyPreview.isEmpty() ? QString() : QStringLiteral(" · ") + bodyPreview);
            entry->setAccessibleName(QStringLiteral("Open notification: %1").arg(title));
            entry->setToolTip(QStringLiteral("Open full notification"));
            entry->setObjectName(QStringLiteral("NotificationHistoryEntry"));
            auto *line = row(entry, 12);
            line->setContentsMargins(11, 5, 11, 5);
            auto *labels = column(nullptr, {}, 3);
            labels->addWidget(notificationHistoryText(notificationHistoryMeta(record), 11, theme.subtle));
            labels->addWidget(notificationHistoryText(preview, 13, theme.foreground));
            line->addLayout(labels, 1);
            auto *dots = textLabel(QStringLiteral("\u2026"), 13, theme.subtle);
            dots->setObjectName(QStringLiteral("NotificationHistoryDisclosure"));
            // Keep room for the full glyph and fractional-DPI pixel snapping.
            dots->setFixedWidth(qMax(22, qCeil(QFontMetricsF(dots->font()).horizontalAdvance(dots->text())) + 4));
            dots->setAlignment(Qt::AlignCenter);
            line->addWidget(dots);
            for (auto *label : entry->findChildren<QLabel *>())
                label->setAttribute(Qt::WA_TransparentForMouseEvents);
            rows->addWidget(entry, int(i / columns), int(i % columns));
            QObject::connect(entry, &QAbstractButton::clicked, window, [this, record] {
                selectedNotification = record;
                notificationHistoryScroll = preferences->verticalScrollBar()->value();
                openSettingsPage(SettingsPage::NotificationDetail, 0);
            });
        }
        notificationHistoryRows->setVisible(count > 0);
    }

    void rememberNotification(const PillNotification &notice)
    {
        if (!notificationHistoryEnabled())
            return;
        const auto app = notice.app.simplified().left(100);
        const auto title = notice.title.simplified().left(512);
        if (app.isEmpty() || title.isEmpty())
            return;
        auto records = notificationHistory();
        QJsonObject record{{QStringLiteral("time"), QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs)},
                          {QStringLiteral("app"), app}, {QStringLiteral("title"), title}};
        // Existing title-only users must choose whether to retain Windows message text.
        if (notice.isWindows() && !notice.body.isEmpty() &&
            option(QStringLiteral("SaveNotificationMessageText"), false).toBool())
            record.insert(QStringLiteral("body"), notice.body.left(4096));
        records.prepend(record);
        while (records.size() > notificationHistoryLimit)
            records.removeLast();
        auto payload = QJsonDocument(records).toJson(QJsonDocument::Compact);
        while (payload.size() > notificationHistoryBytes && records.size() > 1) {
            records.removeLast();
            payload = QJsonDocument(records).toJson(QJsonDocument::Compact);
        }
        store(QStringLiteral("NotificationHistory"), payload);
        refreshNotificationHistory();
    }

    void addNotificationHistorySettings(QVBoxLayout &cards)
    {
        auto *group = settingsGroup(&cards, QStringLiteral("Notification history"),
            QStringLiteral("Keep up to 100 recent alerts on this PC."), true);
        group->addWidget(settingsToggle(QStringLiteral("Keep notification history"), {}, {},
            QStringLiteral("EnabledSwitch"), notificationHistoryEnabled(), [this](bool enabled) {
                store(QStringLiteral("KeepNotificationHistory"), enabled);
                return true;
            }));
        notificationHistoryLink = actionButton(QStringLiteral("View history"));
        notificationHistoryLink->setAccessibleName(QStringLiteral("View notification history"));
        group->addWidget(notificationHistoryLink, 0, Qt::AlignLeft);
        QObject::connect(notificationHistoryLink, &QToolButton::clicked, window, [this] {
            historyVisibleLimit = notificationPageSize;
            this->openSettingsPage(SettingsPage::NotificationHistory, 0);
        });
        refreshNotificationHistory();
    }

    void addNotificationHistoryPage(QVBoxLayout &cards)
    {
        auto *group = settingsGroup(&cards, QStringLiteral("History options"), {}, true);
        group->addWidget(settingsToggle(QStringLiteral("Save notification message text"),
            QStringLiteral("Save future Windows notification text on this PC. Off by default."), {},
            QStringLiteral("EnabledSwitch"),
            option(QStringLiteral("SaveNotificationMessageText"), false).toBool(), [this](bool enabled) {
                store(QStringLiteral("SaveNotificationMessageText"), enabled);
                return true;
            }, true));
        historyClear = actionButton(QStringLiteral("Clear notification history"));
        historyClear->setAccessibleName(QStringLiteral("Clear notification history"));
        group->addWidget(historyClear, 0, Qt::AlignLeft);
        QObject::connect(historyClear, &QToolButton::clicked, window, [this] {
            settings.remove(QStringLiteral("Island/NotificationHistory"));
            refreshNotificationHistory();
        });

        notificationHistoryRows = new QWidget;
        notificationHistoryRows->setObjectName(QStringLiteral("NotificationHistoryEntries"));
        auto *entries = new QGridLayout(notificationHistoryRows);
        entries->setContentsMargins(0, 0, 0, 0);
        entries->setHorizontalSpacing(10);
        entries->setVerticalSpacing(4);
        group->addWidget(notificationHistoryRows);
        notificationHistoryMore = actionButton(QStringLiteral("Show more"));
        notificationHistoryMore->setAccessibleName(QStringLiteral("Show older notifications"));
        group->addWidget(notificationHistoryMore, 0, Qt::AlignLeft);
        QObject::connect(notificationHistoryMore, &QToolButton::clicked, window, [this] {
            historyVisibleLimit += notificationPageSize;
            refreshNotificationHistory();
            if (notificationHistoryMore->isVisible())
                notificationHistoryMore->setFocus();
        });
        refreshNotificationHistory();
    }

    void addNotificationHistoryDetail(QVBoxLayout &cards)
    {
        if (selectedNotification.isEmpty())
            return;
        auto *content = settingsGroup(&cards, {}, {}, true);
        content->addWidget(notificationHistoryText(notificationHistoryMeta(selectedNotification), 11, theme.subtle));
        auto *fullTitle = notificationHistoryText(selectedNotification.value(QStringLiteral("title")).toString(),
                                                  17, theme.foreground, true);
        fullTitle->setObjectName(QStringLiteral("NotificationHistoryFullTitle"));
        content->addWidget(fullTitle);
        const auto body = selectedNotification.value(QStringLiteral("body")).toString();
        if (!body.isEmpty()) {
            auto *fullText = notificationHistoryText(body, 13, theme.foreground, true);
            fullText->setObjectName(QStringLiteral("NotificationHistoryFullText"));
            content->addWidget(fullText);
        }
        auto *remove = actionButton(QStringLiteral("Delete notification"));
        remove->setAccessibleName(QStringLiteral("Delete notification"));
        content->addWidget(remove, 0, Qt::AlignLeft);
        QObject::connect(remove, &QToolButton::clicked, window, [this] {
            auto records = notificationHistory();
            for (qsizetype i = 0; i < records.size(); ++i) {
                if (records.at(i).toObject() != selectedNotification)
                    continue;
                records.removeAt(i);
                if (records.isEmpty())
                    settings.remove(QStringLiteral("Island/NotificationHistory"));
                else
                    store(QStringLiteral("NotificationHistory"), QJsonDocument(records).toJson(QJsonDocument::Compact));
                break;
            }
            selectedNotification = {};
            returnToParentSettingsPage();
        });
    }

    void enqueueNotification(PillNotification notification)
    {
        if (sessionLocked)
            return;
        if (notification.clipboardNotice) {
            notificationQueue.removeIf([](const PendingNotification &item) { return item.content.clipboardNotice; });
            if (currentNotification.clipboardNotice) {
                currentNotification = {};
                notificationDuration.stop();
            }
        } else {
            rememberNotification(notification);
            if (notification.isWindows())
                notification.body = notification.body.simplified().left(1024);
        }
        if (notification.isBattery()) {
            notificationQueue.removeIf([](const PendingNotification &item) { return item.content.isBattery(); });
            if (currentNotification.isBattery()) {
                currentNotification = {};
                notificationDuration.stop();
            }
        } else if (!notification.clipboardNotice && (notification.isColorSwatch() || !notification.iconAssetPath.isEmpty())) {
            notificationQueue.removeIf([](const PendingNotification &item) {
                return !item.content.clipboardNotice && (item.content.isColorSwatch() || !item.content.iconAssetPath.isEmpty());
            });
            if (!currentNotification.clipboardNotice &&
                (currentNotification.isColorSwatch() || !currentNotification.iconAssetPath.isEmpty())) {
                currentNotification = {};
                notificationDuration.stop();
            }
        }
        if (notificationQueue.size() == 8)
            notificationQueue.dequeue();
        notificationQueue.enqueue({std::move(notification), QDeadlineTimer(30000)});
        updateCompactStatus();
    }

    bool updateBatteryNotice(const BatteryStatus &power)
    {
        if (power.percent < 0 || power.source == PowerSource::Unknown)
            return false;
        const auto previousPower = std::exchange(lastBattery, power);
        const bool onAC = power.source == PowerSource::AC;
        const bool sourceChanged = previousPower.source != PowerSource::Unknown && previousPower.source != power.source;
        const int extreme = previousPower.source == power.source ? batterySessionExtreme : onAC ? power.percent : 101;
        batterySessionExtreme = onAC ? qMax(extreme, power.percent) : qMin(extreme, power.percent);
        const int low = qBound(0, option(QStringLiteral("BatteryLowAlert"), 20).toInt(), 50);
        const int target = qBound(0, option(QStringLiteral("BatteryChargeAlert"), 100).toInt(), 100);
        const int critical = qMin(10, low);
        const bool isCritical = low > 0 && power.percent <= critical;
        QString title;
        const QColor fill = onAC ? batteryChargeFill : QColor(isCritical ? QStringLiteral("#FA8383")
                                                                        : QStringLiteral("#F3B36C"));
        if (sourceChanged && option(QStringLiteral("ChargerAlerts"), true).toBool()) {
            title = onAC ? power.charging ? QStringLiteral("Charging") : QStringLiteral("Charger connected")
                         : QStringLiteral("Charger disconnected");
        } else if (onAC && target > 0 && extreme < 100 && power.percent == 100) {
            title = QStringLiteral("Battery fully charged");
        } else if (onAC && target > 0 && extreme < target && power.percent >= target) {
            title = QStringLiteral("Charge target reached");
        } else if (!onAC && isCritical && extreme > critical) {
            title = QStringLiteral("Battery critical");
        } else if (!onAC && low > 0 && extreme > low && power.percent <= low) {
            title = QStringLiteral("Battery low");
        }
        if (title.isEmpty())
            return false;
        const auto percent = QStringLiteral("%1%").arg(power.percent);
        enqueueNotification({{QStringLiteral("Battery"), title, percent, {}, {}}, power.percent, fill, batteryWave()});
        return true;
    }

    BatteryWave batteryWave() const
    {
        return BatteryWave(qBound(0, option(QStringLiteral("BatteryWave"), 0).toInt(), int(batteryWaveNames.size()) - 1));
    }

    void syncNotificationSettings()
    {
        if (!notificationPermission)
            return;
        const auto status = windowsNotifications.access();
        const bool enabled = windowsNotificationsEnabled();
        const bool accessNeeded = enabled && (status == WindowsNotifications::Access::Unavailable ||
                                                status == WindowsNotifications::Access::Denied);
        notificationPermission->setText(status == WindowsNotifications::Access::Unavailable
            ? QStringLiteral("Windows notification access is unavailable on this PC.")
            : QStringLiteral("Allow notification access in Windows to show app banners here."));
        notificationPermission->setVisible(accessNeeded);
        notificationPrivacy->setVisible(accessNeeded);
        notificationBanners->setVisible(enabled);
    }

    void addWindowsNotificationSettings(QVBoxLayout &cards)
    {
        auto *group = settingsGroup(&cards, QStringLiteral("Notifications"), {});
        group->addWidget(settingsToggle(QStringLiteral("Show Windows notifications in the pill"), {}, {},
            QStringLiteral("EnabledSwitch"), windowsNotificationsEnabled(), [this](bool enabled) {
                store(QStringLiteral("ShowWindowsNotifications"), enabled);
                windowsNotifications.setEnabled(enabled, enabled);
                syncNotificationSettings();
                return true;
            }));
        group->addWidget(settingsToggle(QStringLiteral("USB device alerts"), QStringLiteral("Shows connections and disconnections"), {},
            QStringLiteral("EnabledSwitch"), usbAlertsEnabled(), [this](bool enabled) {
                store(QStringLiteral("UsbConnectionAlerts"), enabled);
                syncUsbAlerts();
                return true;
            }));
        const auto addVisibility = [this, group](const QString &label, const QString &detail,
                                                const QString &key, bool fallback) {
            group->addWidget(settingsToggle(label, detail, {}, QStringLiteral("EnabledSwitch"),
                option(key, fallback).toBool(), [this, key](bool enabled) {
                    store(key, enabled);
                    updateCompactStatus();
                    applyPillVisibility();
                    applyCapturePreference();
                    return true;
                }));
        };
        addVisibility(QStringLiteral("Always show notification banners"),
            QStringLiteral("Show above other windows, even when hidden or in fullscreen"),
            QStringLiteral("AlwaysShowNotificationBanners"), false);
        addVisibility(QStringLiteral("Show when the pill is hidden"),
            QStringLiteral("Reveals the pill in shortcut modes"),
            QStringLiteral("NotifyWhenPillHidden"), true);
        addVisibility(QStringLiteral("Show in fullscreen"),
            QStringLiteral("Overrides the fullscreen hide setting"),
            QStringLiteral("NotifyInFullscreen"), false);
        addVisibility(QStringLiteral("Include in screenshots and recordings"),
            QStringLiteral("Overrides the pill’s capture exclusion"),
            QStringLiteral("CaptureNotificationBanners"), false);
        notificationPermission = textLabel({}, 11, theme.subtle);
        notificationPermission->setWordWrap(true);
        group->addWidget(notificationPermission);
        notificationPrivacy = actionButton(QStringLiteral("Notification access settings"));
        group->addWidget(notificationPrivacy, 0, Qt::AlignLeft);
        QObject::connect(notificationPrivacy, &QToolButton::clicked, window, [] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:privacy-notifications")));
        });
        notificationBanners = actionButton(QStringLiteral("Set up Do not disturb"));
        notificationBanners->setToolTip(QStringLiteral("Silence Windows banners while keeping notifications available to WinLook."));
        group->addWidget(notificationBanners, 0, Qt::AlignLeft);
        QObject::connect(notificationBanners, &QToolButton::clicked, window, [] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:notifications")));
        });
        syncNotificationSettings();
    }

    bool hoverEnabled() const { return option(QStringLiteral("OpenOnHover"), false).toBool(); }

    PanelCloseMode panelCloseMode() const
    {
        return PanelCloseMode(qBound(0, option(QStringLiteral("PanelCloseMode"), hoverEnabled() ? 2 : 1).toInt(), 2));
    }

    static QStringList panelCloseModeLabels()
    {
        return {QStringLiteral("Minimize button"), QStringLiteral("Click outside"), QStringLiteral("Leave window")};
    }

    bool dismissOnOutsideClick() const
    {
        const bool close = option(QStringLiteral("PanelCloseMode"), {}).isValid()
            ? panelCloseMode() == PanelCloseMode::ClickOutside : clickOpened && !hoverEnabled();
        return close && (view == View::Panel || view == View::Settings);
    }

    bool dismissOnLeave() const
    {
        if (view != View::Panel && view != View::Settings)
            return false;
        if (option(QStringLiteral("PanelCloseMode"), {}).isValid())
            return panelCloseMode() == PanelCloseMode::LeaveWindow;
        return hoverOpened && view == View::Panel;
    }
    bool alwaysOnTop() const { return option(QStringLiteral("AlwaysOnTop"), true).toBool(); }

    static QKeySequence defaultPillShortcut()
    {
        return QKeySequence(QKeyCombination(Qt::ControlModifier | Qt::AltModifier, Qt::Key_Space));
    }

    QKeySequence pillShortcut() const
    {
        return QKeySequence::fromString(option(QStringLiteral("PillShortcut"),
            defaultPillShortcut().toString(QKeySequence::PortableText)).toString(), QKeySequence::PortableText);
    }

    bool setPillShortcut(const QKeySequence &shortcut)
    {
        if (QGuiApplication::platformName() != QStringLiteral("windows"))
            return false;
        if (!shortcutReceiver) {
            const auto instance = GetModuleHandleW(nullptr);
            WNDCLASSW receiverClass{};
            receiverClass.hInstance = instance;
            receiverClass.lpszClassName = L"WinLook.PillShortcutReceiver";
            receiverClass.lpfnWndProc = shortcutWindowProc;
            if (!RegisterClassW(&receiverClass) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS)
                return false;
            shortcutReceiver = CreateWindowExW(0, receiverClass.lpszClassName, L"", 0, 0, 0, 0, 0,
                                               HWND_MESSAGE, nullptr, instance, this);
            if (!shortcutReceiver)
                return false;
        }
        if (!registeredShortcut.isEmpty() && registeredShortcut == shortcut)
            return true;
        if (!registeredShortcut.isEmpty())
            UnregisterHotKey(shortcutReceiver, pillShortcutId);
        if (!registerPillShortcut(shortcutReceiver, shortcut)) {
            if (!registeredShortcut.isEmpty() && !registerPillShortcut(shortcutReceiver, registeredShortcut))
                registeredShortcut = {};
            return false;
        }
        registeredShortcut = shortcut;
        return true;
    }

    static LRESULT CALLBACK shortcutWindowProc(HWND handle, UINT message, WPARAM key, LPARAM data)
    {
        if (message == WM_NCCREATE) {
            const auto *creation = reinterpret_cast<const CREATESTRUCTW *>(data);
            SetWindowLongPtrW(handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(creation->lpCreateParams));
        } else if (message == WM_HOTKEY && key == pillShortcutId) {
            auto *state = reinterpret_cast<State *>(GetWindowLongPtrW(handle, GWLP_USERDATA));
            if (state && !state->sessionLocked && !QApplication::activeModalWidget())
                state->triggerPillShortcut();
            return 0;
        }
        return DefWindowProcW(handle, message, key, data);
    }

    PillVisibility pillVisibility() const
    {
        return PillVisibility(qBound(0, option(QStringLiteral("PillVisibility"), 0).toInt(), 2));
    }

    bool captureExcluded() const { return option(QStringLiteral("ExcludePillFromCapture"), false).toBool(); }

    bool hidesWithoutShortcutSession() const
    {
        bool shortcutRegistered = !registeredShortcut.isEmpty();
#ifdef WINLOOK_TEST_FIXTURE
        // The offscreen fixture delivers WM_HOTKEY directly without a native window.
        shortcutRegistered = shortcutRegistered || QGuiApplication::platformName() == QStringLiteral("offscreen");
#endif
        return shortcutRegistered && pillVisibility() != PillVisibility::Always;
    }

    bool alwaysShowBanners() const
    {
        return option(QStringLiteral("AlwaysShowNotificationBanners"), false).toBool();
    }

    bool pillHidden(QScreen *screen, bool mirror, bool forNotification) const
    {
        const bool animatingShortcut = shortcutDrop.state() == QAbstractAnimation::Running;
        const bool shortcutOnly = hidesWithoutShortcutSession() && !shortcutSession &&
            (mirror || view == View::Compact) &&
            (forNotification || (!animatingShortcut && (mirror || reveal.state() != QAbstractAnimation::Running)));
        const bool fullscreen = screen && screen == QGuiApplication::primaryScreen() && primaryFullscreen &&
            !shortcutSession && (forNotification || !animatingShortcut);
        const bool showInShortcutMode = forNotification && option(QStringLiteral("NotifyWhenPillHidden"), true).toBool();
        const bool showInFullscreen = forNotification && option(QStringLiteral("NotifyInFullscreen"), false).toBool();
        return (shortcutOnly && !showInShortcutMode) || (fullscreen && !showInFullscreen);
    }

    bool notificationCanReachDisplay() const
    {
        return alwaysShowBanners() || !pillHidden(display, false, true) ||
            std::any_of(monitorPills.keyBegin(), monitorPills.keyEnd(),
                [this](QScreen *screen) { return !pillHidden(screen, true, true); });
    }

    bool pillCaptureExcluded() const
    {
        return captureExcluded() && (!(notificationShowing || notificationClosing) ||
            !option(QStringLiteral("CaptureNotificationBanners"), false).toBool());
    }

    void applyPillVisibility()
    {
        const auto setHidden = [](QWidget *pill, bool hidden) {
            const qreal opacity = hidden ? 0 : 1;
            if (pill->windowOpacity() == opacity)
                return;
            pill->setAttribute(Qt::WA_TransparentForMouseEvents, hidden);
            pill->setWindowOpacity(opacity);
        };
        const bool banner = notificationShowing || notificationClosing;
        const bool raiseBanner = banner && alwaysShowBanners() && !sessionLocked;
        if (std::exchange(notificationOnTop, raiseBanner) != raiseBanner)
            applyPillStacking();
        setHidden(window, screenCapturePending || (!raiseBanner && pillHidden(display, false, banner || mediaBanner)));
        for (auto it = monitorPills.cbegin(); it != monitorPills.cend(); ++it)
            setHidden(it.value(), screenCapturePending || (!raiseBanner && pillHidden(it.key(), true, banner || mediaBanner)));
        syncAudioMeter();
    }

    void syncFullscreenCheck()
    {
        const bool enabled = option(QStringLiteral("HidePillFullscreen"), false).toBool();
        primaryFullscreen = enabled && foregroundFullscreenOnPrimary();
        updateCompactStatus();
        if (enabled)
            fullscreenCheck.start();
        else
            fullscreenCheck.stop();
        applyPillVisibility();
    }

    void applyCapturePreference()
    {
        if (window->internalWinId())
            setPillCaptureExcluded(window->internalWinId(), pillCaptureExcluded());
        for (auto *mirror : std::as_const(monitorPills))
            if (mirror->internalWinId())
                setPillCaptureExcluded(mirror->internalWinId(), pillCaptureExcluded());
        if (selector && selector->internalWinId())
            setPillCaptureExcluded(selector->internalWinId(), captureExcluded());
        desktopWidgets.setCaptureExcluded(captureExcluded());
    }

    void syncMirrorShortcutAnimation()
    {
        const bool animating = shortcutDrop.state() == QAbstractAnimation::Running;
        for (auto *mirror : std::as_const(monitorPills)) {
            mirror->shortcutProgress = animating ? shortcutDrop.currentValue().toReal() : -1;
            mirror->controls.compact->setVisible(!animating && !notificationClosing && incomingOffer.isEmpty());
            mirror->update();
        }
    }

    void finishShortcutCollapse()
    {
        if (view != View::Compact || !shortcutSession)
            return;
        if (std::exchange(hideAfterShortcutCollapse, false)) {
            stopShortcutSession();
            applyPillVisibility();
        } else if (pillVisibility() != PillVisibility::ShortcutToggle) {
            shortcutIdle.start();
        }
    }

    void stopShortcutSession()
    {
        hideAfterShortcutCollapse = false;
        const bool wasActive = shortcutSession;
        shortcutSession = false;
        shortcutIdle.stop();
        if (wasActive)
            applyPillStacking();
    }

    void applyPillStacking()
    {
        const bool topmost = notificationOnTop || shortcutSession || alwaysOnTop();
        if (window->internalWinId())
            setWindowAlwaysOnTop(window->internalWinId(), topmost);
        for (auto *mirror : std::as_const(monitorPills))
            if (mirror->internalWinId())
                setWindowAlwaysOnTop(mirror->internalWinId(), topmost);
    }

    void startShortcutDrop(QAbstractAnimation::Direction direction)
    {
        const bool reversing = shortcutDrop.state() == QAbstractAnimation::Running;
        shortcutDrop.setDirection(direction);
        if (!reversing) {
            shortcutDrop.setDuration(direction == QAbstractAnimation::Forward ? 190 : 250);
            shortcutDrop.start();
        }
        setPageVisibility(view);
        applyPillVisibility();
        window->update();
    }

    void hideShortcutPill()
    {
        shortcutIdle.stop();
        if (onboarding == Onboarding::Complete && windowsAnimationsEnabled() &&
            !notificationShowing && !notificationClosing && incomingOffer.isEmpty()) {
            startShortcutDrop(QAbstractAnimation::Backward);
        } else {
            shortcutDrop.stop();
            stopShortcutSession();
            applyPillVisibility();
        }
    }

    void activateWindowForOutsideClick()
    {
        if (!dismissOnOutsideClick())
            return;
        if (QGuiApplication::platformName() == QStringLiteral("windows") && window->internalWinId())
            SetForegroundWindow(reinterpret_cast<HWND>(window->internalWinId()));
        window->raise();
        window->activateWindow();
        if (window->isActiveWindow())
            activatedInCurrentView = true;
    }

    void triggerPillShortcut()
    {
        if (lastShortcutTrigger.isValid() && lastShortcutTrigger.elapsed() < 180)
            return;
        lastShortcutTrigger.start();
        const auto mode = pillVisibility();
        const bool openPanel = option(QStringLiteral("ShortcutOpensControlCenter"), false).toBool();
        if (view != View::Compact) {
            changeView(View::Compact, false, true);
            return;
        }
        const bool retracting = shortcutDrop.state() == QAbstractAnimation::Running &&
            shortcutDrop.direction() == QAbstractAnimation::Backward;
        if (mode == PillVisibility::ShortcutToggle && shortcutSession && !retracting) {
            hideShortcutPill();
            return;
        }
        const bool dropIn = mode != PillVisibility::Always && (!shortcutSession || retracting) &&
            onboarding == Onboarding::Complete && windowsAnimationsEnabled() &&
            !notificationShowing && !notificationClosing && incomingOffer.isEmpty();
        shortcutSession = true;
        if (!window->isVisible())
            window->show();
        // Raise the shortcut reveal above other topmost windows without taking focus.
        applyPillStacking();
        if (openPanel) {
            applyPillVisibility();
            changeView(View::Panel, false, true);
            return;
        }
        if (dropIn)
            startShortcutDrop(QAbstractAnimation::Forward);
        if (mode != PillVisibility::ShortcutToggle)
            shortcutIdle.start();
        applyPillVisibility();
    }

    bool oledIdle() const { return oledMode && view == View::Compact && compactSize == idlePill; }

    void updateIdlePill()
    {
        if (oledIdle())
            window->update(shell.adjusted(-padding, -padding, padding, padding));
    }

    bool welcomeUnobstructed() const
    {
        return incomingOffer.isEmpty() && activeTransfer.isEmpty() && transferReceiptFolder.isEmpty() &&
            transientStatus.isEmpty() && updateStatus.isEmpty();
    }

    bool pointerInShell() const
    {
        return paintedShell().contains(window->mapFromGlobal(QCursor::pos()));
    }

    bool shouldOpenOnHover() const
    {
        return (!primaryPill.permission || primaryPill.permission->isHidden()) &&
            !(notificationShowing && !currentNotification.appId.isEmpty()) &&
            !mediaBanner && !showTransferReceipt() && onboarding != Onboarding::Falling && (hoverEnabled() ||
            (onboarding == Onboarding::Welcome && welcomeUnobstructed()));
    }

    QRect welcomeDamage() const
    {
        return QRect((window->width() - welcomePill.width()) / 2 - padding, 0,
                     welcomePill.width() + 2 * padding, padding + welcomePill.height() + 54);
    }

    void startOnboarding()
    {
        if (onboarding != Onboarding::Pending || view != View::Compact || !window->isVisible() ||
            reveal.state() == QAbstractAnimation::Running)
            return;
        if (welcomeUnobstructed() && windowsAnimationsEnabled()) {
            onboarding = Onboarding::Falling;
            welcomeDrop.start();
        } else {
            onboarding = Onboarding::Welcome;
        }
        updateCompactStatus();
    }

    void finishWelcomeDrop()
    {
        if (onboarding != Onboarding::Falling)
            return;
        onboarding = Onboarding::Welcome;
        welcomeDrop.stop();
        window->update(welcomeDamage());
    }

    void completeOnboarding()
    {
        onboarding = Onboarding::Complete;
        store(QStringLiteral("OnboardingComplete"), true);
        settings.sync();
    }

    QString pillDisplayId(const QScreen *screen) const
    {
        const auto name = screen->name().toCaseFolded();
        const auto monitor = monitorIdentities.value(name);
        return monitor.id.isEmpty() ? name : monitor.id;
    }

    QList<QScreen *> pillDisplays() const
    {
        const auto saved = option(QStringLiteral("PillDisplays"), QStringList{}).toStringList();
        QList<QScreen *> selected;
        for (auto *screen : QGuiApplication::screens()) {
            if (saved.contains(pillDisplayId(screen)))
                selected.append(screen);
        }
        if (selected.isEmpty()) {
            if (auto *primary = QGuiApplication::primaryScreen())
                selected.append(primary);
        }
        return selected;
    }

    bool setPillDisplay(QScreen *screen, bool enabled)
    {
        if (!screen)
            return false;
        const auto selected = pillDisplays();
        if (!enabled && selected.size() == 1 && selected.contains(screen))
            return false;
        auto saved = option(QStringLiteral("PillDisplays"), QStringList{}).toStringList();
        for (auto *current : selected)
            saved.append(pillDisplayId(current));
        const auto id = pillDisplayId(screen);
        if (enabled)
            saved.append(id);
        else
            saved.removeAll(id);
        saved.removeDuplicates();
        store(QStringLiteral("PillDisplays"), saved);
        place();
        return true;
    }

    template<class F>
    void forEachPill(F update)
    {
        update(primaryPill);
        for (auto *mirror : std::as_const(monitorPills))
            update(mirror->controls);
    }

    bool quickVisible(int index) const
    {
        return option(QStringLiteral("QuickVisible/%1").arg(index), true).toBool();
    }

    QString sectionVisibilityKey(int index) const { return QStringLiteral("SectionVisible/%1").arg(index); }
    bool sectionVisible(int index) const { return option(sectionVisibilityKey(index), true).toBool(); }

    QList<int> layoutOrder(bool quickActions) const
    {
        QList<int> defaults = quickActions ? QList<int>{0, 1, lanDropTile, 2}
            : QList<int>{Music, QuickActions, Volume, FocusTimer, Brightness, LyricsSection, ChromeSection,
                         NetworkSection, PeripheralBatterySection};
        if (!quickActions && pluginInstalled(downloadId))
            defaults.append(DownloadSection);
        if (quickActions && pluginInstalled(videoBookmarksPluginId))
            defaults.append(bookmarkTile);
        if (quickActions)
            defaults.append(microphoneTile);
        if (quickActions && pluginInstalled(screenToolsPluginId)) {
            defaults.append(eyedropperTile);
            defaults.append(ocrTile);
        }
        const auto legacy = quickActions ? QStringLiteral("BluetoothFirst") : QStringLiteral("QuickFirst");
        if (option(legacy, false).toBool())
            defaults.swapItemsAt(0, 1);
        if (!quickActions)
            defaults.prepend(WeatherSection);
        const auto key = quickActions ? QStringLiteral("QuickActionOrder") : QStringLiteral("SectionOrder");
        QList<int> order;
        for (const auto &entry : option(key, QStringList{}).toStringList()) {
            bool valid = false;
            const int index = entry.toInt(&valid);
            if (valid && defaults.contains(index) && !order.contains(index))
                order.append(index);
        }
        if (!quickActions && !order.contains(LyricsSection) && !order.contains(ChromeSection) && order.removeOne(WeatherSection))
            order.prepend(WeatherSection);
        for (const int index : defaults)
            if (!order.contains(index))
                order.append(index);
        return order;
    }

    QString displayKey(const QString &id) const
    {
        return QStringLiteral("DisplayVisible/") + QString::fromLatin1(id.toUtf8().toBase64(QByteArray::Base64UrlEncoding));
    }

    bool wantsDark() const
    {
        if (themeMode == QStringLiteral("Dark") || themeMode == QStringLiteral("True Black"))
            return true;
        if (themeMode == QStringLiteral("Light"))
            return false;
        return qApp->styleHints()->colorScheme() != Qt::ColorScheme::Light;
    }

    DesktopWidgetTheme desktopWidgetTheme() const
    {
        return {theme.dark, theme.shell, theme.outline, theme.card, theme.cardOutline,
                theme.quick, theme.foreground, theme.subtle, theme.track};
    }

    void applyTheme()
    {
        const bool dark = wantsDark();
        const auto colors = appearancePalette(dark, themeMode);
        if (theme.shell == colors.shell)
            return;
        theme = colors;
        desktopWidgets.setTheme(desktopWidgetTheme());
        build();
        place();
        updateTrack();
        updateCompactStatus();
    }

    QScrollArea *scroller(bool smoothWheel = false)
    {
        auto *scroll = new OverlayScrollArea(theme, window, smoothWheel);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setFocusPolicy(Qt::NoFocus);
        scroll->setWidgetResizable(true);
        scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        scroll->setAlignment(Qt::AlignTop | Qt::AlignHCenter);
        scroll->setStyleSheet(QStringLiteral("QScrollArea { background: transparent; }"));
        scroll->viewport()->setAutoFillBackground(false);
        scroll->hide();
        return scroll;
    }

    void buildCompact(PillWidgets &pill, QWidget *host, QScreen *screen = nullptr)
    {
        const auto compactTheme = islandTheme(theme);
        auto *target = new CompactPillButton(compactTheme);
        target->setParent(host);
        pill.compact = target;
        auto *strip = row(target, 8);
        strip->setDirection(QBoxLayout::LeftToRight);
        strip->setSizeConstraint(QLayout::SetNoConstraint);
        pill.primary = Activity::Automatic;
        pill.satellites = 0;
        pill.motion = {};
        pill.mainSlot = new QWidget(target);
        pill.mainSlot->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Expanding);
        auto *body = column(pill.mainSlot, {}, 0);
        body->setSizeConstraint(QLayout::SetNoConstraint);
        strip->addWidget(pill.mainSlot, 1);
        body->setAlignment(Qt::AlignTop);
        pill.miniHeader = new QWidget(target);
        auto *layout = row(pill.miniHeader, 10);
        layout->setSizeConstraint(QLayout::SetNoConstraint);
        layout->setContentsMargins(16, 0, 15, 0);
        body->addWidget(pill.miniHeader, 1);
        pill.miniArt = new AlbumArt(theme.dark
            ? QStringLiteral(":/assets/MidnightCityRecordArtwork.svg")
            : QStringLiteral(":/assets/compactLight/imgMidnightCityRecordArtwork1.svg"), 36);
        layout->addWidget(pill.miniArt);
        pill.miniTransferIcon = assetLabel(theme.dark ? QStringLiteral(":/assets/FileTransferArrows.svg") : asset(theme, QStringLiteral("LanDrop")));
        layout->addWidget(pill.miniTransferIcon);
        auto *information = new QVBoxLayout;
        information->setAlignment(Qt::AlignVCenter);
        information->setSpacing(0);
        pill.miniTitle = textLabel({}, 14, compactTheme.foreground, QFont::DemiBold);
        pill.miniArtist = new ActivityDetail(compactTheme.subtle);
        static_cast<CrispLabel *>(pill.miniTitle)->elideWhenNarrow();
        pill.miniArtist->elideWhenNarrow();
        pill.miniArtist->setTextFormat(Qt::PlainText);
        information->setSpacing(2);
        pill.miniTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        pill.miniArtist->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        information->addWidget(pill.miniTitle);
        information->addWidget(pill.miniArtist);
        pill.miniProgress = new QProgressBar;
        pill.miniProgress->setTextVisible(false);
        pill.miniProgress->setFixedHeight(3);
        pill.miniProgress->setStyleSheet(QStringLiteral(
            "QProgressBar { border: 0; border-radius: 1px; background: %1; }"
            "QProgressBar::chunk { border-radius: 1px; background: %2; }")
            .arg(theme.track.name(), theme.foreground.name()));
        information->addWidget(pill.miniProgress);
        layout->addLayout(information, 1);
        pill.miniMeter = new Meter(theme, true);
        pill.miniMeter->setObjectName(QStringLiteral("CompactAudioMeter"));
        layout->addWidget(pill.miniMeter);
        pill.miniLyrics = new QWidget(target);
        auto *lyricsEffect = new QGraphicsOpacityEffect(pill.miniLyrics);
        lyricsEffect->setOpacity(lyricsOpacity);
        pill.miniLyrics->setGraphicsEffect(lyricsEffect);
        auto *lookup = row(pill.miniLyrics, 10);
        lookup->setContentsMargins(16, 0, 15, 8);
        pill.miniLyricsStatus = textLabel({}, 10, theme.foreground, QFont::DemiBold);
        pill.miniLyricsStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        lookup->addWidget(pill.miniLyricsStatus, 1);
        pill.miniLyricsProgress = new QProgressBar;
        pill.miniLyricsProgress->setRange(0, 0);
        pill.miniLyricsProgress->setTextVisible(false);
        pill.miniLyricsProgress->setFixedSize(54, 3);
        pill.miniLyricsProgress->setAccessibleName(QStringLiteral("Searching for lyrics"));
        pill.miniLyricsProgress->setStyleSheet(pill.miniProgress->styleSheet());
        lookup->addWidget(pill.miniLyricsProgress);
        pill.miniLyrics->setFixedHeight(lyricsStatusHeight);
        pill.miniLyrics->hide();
        body->addWidget(pill.miniLyrics);
        pill.miniNetwork = new CompactNetworkRates(compactTheme);
        pill.miniNetwork->hide();
        body->addWidget(pill.miniNetwork);
        pill.miniPeripherals = new CompactPeripheralBattery(theme);
        pill.miniPeripherals->hide();
        body->addWidget(pill.miniPeripherals);
        pill.miniNotification = new NotificationBanner(compactTheme, target);
        auto *notificationEffect = new QGraphicsOpacityEffect(pill.miniNotification);
        notificationEffect->setOpacity(1);
        notificationEffect->setEnabled(false);
        pill.miniNotification->setGraphicsEffect(notificationEffect);
        pill.miniNotification->hide();
        body->addWidget(pill.miniNotification, 1);
        for (auto *child : target->findChildren<QWidget *>())
            child->setAttribute(Qt::WA_TransparentForMouseEvents);
        pill.permission = new QWidget;
        pill.permission->setObjectName(QStringLiteral("AgentPermission"));
        auto *prompt = column(pill.permission, QMargins(22, 12, 22, 12), 6);
        pill.permissionTitle = textLabel({}, 12, compactTheme.foreground, QFont::DemiBold);
        pill.permissionAction = textLabel({}, 13, compactTheme.foreground, QFont::DemiBold);
        for (auto *label : {pill.permissionTitle, pill.permissionAction}) {
            label->setTextFormat(Qt::PlainText);
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            prompt->addWidget(label);
        }
        pill.permissionScroll = scroller();
        pill.permissionScroll->setWidgetResizable(false);
        pill.permissionScroll->setAlignment(Qt::AlignTop | Qt::AlignLeft);
        pill.permissionScroll->setFocusPolicy(Qt::StrongFocus);
        pill.permissionText = new CrispLabel({}, compactTheme.subtle);
        pill.permissionText->setFont(islandFont(12));
        pill.permissionText->setTextFormat(Qt::PlainText);
        pill.permissionText->setAlignment(Qt::AlignLeft | Qt::AlignTop);
        pill.permissionText->wrapToWidth();
        pill.permissionScroll->setWidget(pill.permissionText);
        pill.permissionText->setAutoFillBackground(false);
        prompt->addWidget(pill.permissionScroll);
        pill.permissionScroll->show();
        auto *actions = new QHBoxLayout;
        actions->setSpacing(8);
        prompt->addLayout(actions);
        pill.deny = actionButton(QStringLiteral("Deny"));
        pill.review = actionButton(QStringLiteral("Review"));
        pill.always = actionButton(QStringLiteral("Allow always"));
        pill.once = actionButton(QStringLiteral("Allow once"), true);
        pill.back = actionButton(QStringLiteral("Back"));
        pill.confirm = actionButton(QStringLiteral("Confirm always"), true);
        actions->addWidget(pill.back);
        actions->addStretch();
        for (auto *button : {pill.deny, pill.review, pill.always, pill.once, pill.confirm}) {
            actions->addWidget(button);
        }
        for (auto *button : {pill.review, pill.always, pill.once, pill.deny, pill.back, pill.confirm}) {
            QObject::connect(button, &QAbstractButton::clicked, button, [this, &pill, button] {
                const auto session = pill.request;
                if (!button->isVisible() || sessionLocked) return;
                if (button == pill.review || button == pill.always || button == pill.back) {
                    if (button == pill.back && !confirmingScope)
                        reviewedRequest.reset();
                    else
                        reviewedRequest = session;
                    confirmingScope = button == pill.always;
                    updateCompactStatus();
                    return;
                }
                if (!repliesAllowed(session)) return;
                sendAgentDecision(session, button == pill.once ? QStringLiteral("once") :
                    button == pill.confirm ? QStringLiteral("always") : QStringLiteral("reject"));
            });
        }
        pill.permission->hide();
        body->addWidget(pill.permission);
        pill.mainSlot->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        pill.miniHeader->setAttribute(Qt::WA_TransparentForMouseEvents, false);
        pill.miniCancelTransfer = new MotionButton(theme, QStringLiteral("Cancel transfer"),
                                              QSize(60, 26), {}, compactTheme.quick, {}, 13);
        pill.miniCancelTransfer->setCaption(QStringLiteral("Cancel"));
        pill.miniCancelTransfer->hide();
        layout->addWidget(pill.miniCancelTransfer);
        QObject::connect(pill.miniCancelTransfer, &QAbstractButton::clicked, window, [this] {
            openDelay.stop();
            for (auto *mirror : std::as_const(monitorPills))
                mirror->stopHoverOpen();
            cancelActiveTransfer();
        });
        pill.miniInstallUpdate = actionButton(QStringLiteral("Install update"), true);
        pill.miniInstallUpdate->hide();
        layout->addWidget(pill.miniInstallUpdate);
        QObject::connect(pill.miniInstallUpdate, &QAbstractButton::clicked, window, [this, targetScreen = QPointer<QScreen>(screen)] {
            openDelay.stop();
            for (auto *mirror : std::as_const(monitorPills))
                mirror->stopHoverOpen();
            if (pillShowsUpdatedWelcome()) {
                if (targetScreen)
                    activatePillDisplay(targetScreen);
                clickOpened = true;
                changeView(View::Panel);
                if (dismissOnOutsideClick() && !window->isActiveWindow())
                    window->activateWindow();
            } else if (installUpdate && installUpdate->isVisible() && installUpdate->isEnabled()) {
                installUpdate->trigger();
            }
        });
        pill.miniCancelUpdate = actionButton(QStringLiteral("Cancel"));
        pill.miniCancelUpdate->setAccessibleName(QStringLiteral("Cancel update download"));
        pill.miniCancelUpdate->hide();
        layout->addWidget(pill.miniCancelUpdate);
        QObject::connect(pill.miniCancelUpdate, &QAbstractButton::clicked, window, [this] {
            openDelay.stop();
            for (auto *mirror : std::as_const(monitorPills))
                mirror->stopHoverOpen();
            if (mediaDownloading && engine && !downloaderSetupActive && updateStatus.isEmpty())
                return engine->cancelDownload();
            if (downloaderSetupActive && updateStatus.isEmpty())
                return cancelDownloaderSetup();
            if (cancelUpdateDownload && cancelUpdateDownload->isVisible() && cancelUpdateDownload->isEnabled())
                cancelUpdateDownload->trigger();
        });
        const auto badge = [&](Activity activity, const QString &name, const QString &icon = {}) {
            auto *button = new ActivityBadge(compactTheme, name, icon);
            button->mainSlot = pill.mainSlot;
            button->drawAlternate = [this, &pill, activity, compactTheme](QPainter &p, QRectF area, bool big) {
                const auto kind = big ? activity : pill.primary;
                const auto &sessions = agentStatus.sessions();
                QString title, subtitle;
                if (kind == Activity::Agent && !sessions.isEmpty()) {
                    const auto &session = sessions.front();
                    const auto client = session.client == QStringLiteral("DeepSeek Harness") ? QStringLiteral("DeepSeek") : session.client;
                    if (!big) {
                        p.setFont(islandFont(client.size() > 6 ? 9 : 11, QFont::DemiBold));
                        drawCrispText(p, area, Qt::AlignCenter, client, compactTheme.foreground);
                        return;
                    }
                    title = session.title.isEmpty() ? session.project : session.title;
                    subtitle = agentSessionStatus(session);
                    if (title.isEmpty()) title = client;
                    else subtitle.prepend(client + QStringLiteral(" \u00b7 "));
                } else if (kind == Activity::Music) {
                    if (!big) {
                        p.translate(area.center() - QPointF(17, 12));
                        pill.musicBars->drawContent(p);
                        return;
                    }
                    const auto track = browser ? browser->matching(playback) : BrowserTrack{};
                    title = track.songTitle.isEmpty() ? playback.title : track.songTitle;
                    subtitle = trackDetail(track);
                    p.save();
                    p.translate(area.left() + 16, area.center().y() - 14);
                    pill.miniArt->drawContent(p);
                    p.restore();
                    area.adjust(38, 0, 0, 0);
                } else if (kind == Activity::Focus) {
                    title = focusCountdown(focusRemaining());
                    if (!big) {
                        p.setFont(islandFont(title.size() > 5 ? 10 : 12, QFont::DemiBold));
                        drawCrispText(p, area, Qt::AlignCenter, title, compactTheme.foreground);
                        return;
                    }
                    subtitle = QStringLiteral("Focus timer");
                } else if (kind == Activity::Transfer) {
                    if (!big) {
                        drawAsset(p, theme.dark ? QStringLiteral(":/assets/FileTransferArrows.svg") : asset(theme, QStringLiteral("LanDrop")), area.center());
                        return;
                    }
                    title = activeTransfer.value(QStringLiteral("displayName")).toString();
                    subtitle = activeTransfer.value(QStringLiteral("detail")).toString();
                    if (subtitle.isEmpty())
                        subtitle = activeTransfer.value(QStringLiteral("status")).toString() == QStringLiteral("awaiting_accept")
                            ? QStringLiteral("Waiting for acceptance") : QString::number(int(activeTransfer.value(QStringLiteral("progressPct")).toDouble())) + u'%';
                }
                area.adjust(16, 0, -16, 0);
                if (area.width() < 16) return;
                const auto line = [&](const QString &text, int y, QColor ink) {
                    drawCrispText(p, QRectF(area.x(), area.center().y() + y, area.width(), 18), Qt::AlignLeft,
                                  p.fontMetrics().elidedText(text, Qt::ElideRight, int(area.width())), ink);
                };
                p.setFont(islandFont(12, QFont::DemiBold));
                line(title, -17, compactTheme.foreground);
                p.setFont(islandFont(11));
                line(subtitle, 0, compactTheme.subtle);
            };
            button->hide();
            strip->addWidget(button);
            button->promote = [this, activity] {
                openDelay.stop();
                for (auto *mirror : std::as_const(monitorPills))
                    mirror->stopHoverOpen();
                preferredActivity = activity;
                updateCompactStatus();
            };
            QObject::connect(button, &QAbstractButton::clicked, window, [this, activity, screen = QPointer<QScreen>(screen)] {
                openDelay.stop();
                for (auto *mirror : std::as_const(monitorPills))
                    mirror->stopHoverOpen();
                if (activity == Activity::Agent) {
                    const auto &agents = agentStatus.sessions();
                    if (!agents.isEmpty())
                        openAgent(agents.front());
                } else if (activity == Activity::Music) {
                    musicCommand(MediaCommand::Toggle);
                } else {
                    if (screen)
                        activatePillDisplay(screen);
                    clickOpened = true;
                    changeView(View::Panel);
                }
            });
            return button;
        };
        pill.transferBadge = badge(Activity::Transfer, QStringLiteral("Show transfer"),
            theme.dark ? QStringLiteral(":/assets/FileTransferArrows.svg") : asset(theme, QStringLiteral("LanDrop")));
        pill.agentBadge = badge(Activity::Agent, QStringLiteral("Show agent"));
        pill.agentBadge->useCompactCaption();
        pill.musicBadge = badge(Activity::Music, QStringLiteral("Show music"));
        pill.focusBadge = badge(Activity::Focus, QStringLiteral("Show focus timer"));
        pill.focusBadge->useCompactCaption();
        pill.focusBadge->setToolTip(QStringLiteral("Open focus controls"));
        pill.focusBadge->setAccessibleDescription(QStringLiteral("Click to open Control center. Drag toward the larger pill to show the timer."));
        pill.musicBadge->setToolTip(QStringLiteral("Play or pause music"));
        pill.musicBadge->setAccessibleDescription(QStringLiteral("Click to toggle playback. Drag toward the larger pill to show music."));
        pill.agentBadge->setAccessibleDescription(QStringLiteral("Click to focus the agent. Drag toward the larger pill to show details."));
        auto *musicGlyph = pill.musicBars = new Meter(compactTheme, true);
        musicGlyph->setAttribute(Qt::WA_TransparentForMouseEvents);
        row(pill.musicBadge, 0)->addWidget(musicGlyph, 0, Qt::AlignCenter);
        target->contextForHold = [this, &pill] {
            pill.compact->setProperty("primaryRect", pill.mainSlot->geometry());
            return view == View::Compact && !hoverEnabled() ? compactContext() : CompactPillContext{};
        };
        target->openContext = [this] { openCompactContext(); };
        QObject::connect(target, &QAbstractButton::clicked, window, [this, target, targetScreen = QPointer<QScreen>(screen)] {
            if (mediaReceiptVisible && !mediaPath.isEmpty()) {
                const QFileInfo file(mediaPath);
                mediaReceiptTimer.stop();
                mediaTitle.clear();
                mediaPath.clear();
                updateCompactStatus();
                const auto ext = file.suffix().toLower();
                if (!file.isFile())
                    window->showStatus(QStringLiteral("Downloaded file no longer available"));
                else if (ext == QStringLiteral("mp4") || ext == QStringLiteral("mp3") ||
                         ext == QStringLiteral("webm") || ext == QStringLiteral("mkv")) {
                    if (!QDesktopServices::openUrl(QUrl::fromLocalFile(file.absoluteFilePath())))
                        window->showStatus(QStringLiteral("Could not open the download"));
                } else {
                    QProcess::startDetached(QStringLiteral("explorer.exe"),
                        {QStringLiteral("/select,"), QDir::toNativeSeparators(file.absoluteFilePath())});
                }
                return;
            }
            if (target->tookHoldAction() || (hoverEnabled() && openCompactContext()))
                return;
            if (targetScreen)
                activatePillDisplay(targetScreen);
            clickOpened = true;
            changeView(View::Panel);
            if (dismissOnOutsideClick() && !window->isActiveWindow())
                window->activateWindow();
        });
        buildIncomingCard(pill, host);
    }

    CompactPillContext compactContext() const
    {
        if (notificationShowing && !currentNotification.appId.isEmpty()) {
            return {QStringLiteral("notification/%1").arg(notificationRevision), currentNotification.app.isEmpty()
                ? QStringLiteral("Hold to open app") : QStringLiteral("Hold to open %1").arg(currentNotification.app)};
        }
        if (compactAgent)
            return {QStringLiteral("agent/") + compactAgent->key, QStringLiteral("Hold to open %1").arg(compactAgent->client)};
        if (showTransferReceipt())
            return {QStringLiteral("receipt/") + transferReceiptFolder, QStringLiteral("Hold to open folder")};
        return {};
    }

    bool openCompactContext()
    {
        if (compactContext().key.isEmpty())
            return false;
        openDelay.stop();
        for (auto *mirror : std::as_const(monitorPills))
            mirror->stopHoverOpen();
        if (notificationShowing && !currentNotification.appId.isEmpty()) {
            const auto appId = currentNotification.appId;
            currentNotification = {};
            notificationDuration.stop();
            updateCompactStatus();
            if (!WindowsNotifications::openSender(appId))
                window->showStatus(QStringLiteral("Couldn’t open the sending app"));
        } else if (compactAgent) {
            openAgent(*compactAgent);
        } else {
            openTransferReceipt();
        }
        return true;
    }

    void buildIncomingCard(PillWidgets &pill, QWidget *host)
    {
        pill.incomingCard = new QWidget(host);
        pill.incomingCard->hide();
        auto *body = column(pill.incomingCard, QMargins(20, 12, 20, 12), 3);
        auto *header = row(nullptr, 8);
        header->addWidget(assetLabel(asset(theme, QStringLiteral("LanDrop"))));
        pill.incomingHeading = textLabel({}, 12, theme.subtle, QFont::Bold);
        pill.incomingHeading->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        header->addWidget(pill.incomingHeading, 1);
        body->addLayout(header);
        pill.incomingFile = textLabel({}, 15, theme.foreground, QFont::Bold);
        pill.incomingFile->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        body->addWidget(pill.incomingFile);
        auto *actions = row(nullptr, 7);
        pill.incomingDetails = textLabel({}, 12, theme.subtle);
        pill.incomingDetails->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        actions->addWidget(pill.incomingDetails, 1);
        pill.incomingDecline = new MotionButton(theme, QStringLiteral("Decline"), QSize(69, 30), {}, theme.quick, {}, 10);
        pill.incomingAccept = new MotionButton(theme, QStringLiteral("Accept"), QSize(69, 30), {}, theme.inverse, theme.inverseInk, 10);
        pill.incomingDecline->setCaption(QStringLiteral("Decline"));
        pill.incomingAccept->setCaption(QStringLiteral("Accept"));
        actions->addWidget(pill.incomingDecline);
        actions->addWidget(pill.incomingAccept);
        body->addLayout(actions);
        QObject::connect(pill.incomingAccept, &QAbstractButton::clicked, window, [this] { respondToIncoming(true); });
        QObject::connect(pill.incomingDecline, &QAbstractButton::clicked, window, [this] { respondToIncoming(false); });
        updateIncomingCard(pill);
    }

    void updateIncomingCard(PillWidgets &pill)
    {
        if (incomingOffer.isEmpty())
            return;
        const auto sender = incomingOffer.value(QStringLiteral("senderName")).toString();
        const bool quickShare = incomingOffer.value(QStringLiteral("source")) == QStringLiteral("quickShare");
        const auto heading = quickShare ? QStringLiteral("Quick Share from %1").arg(sender)
                                        : QStringLiteral("Incoming from %1").arg(sender);
        fitText(pill.incomingHeading, incomingError.isEmpty() ? heading : incomingError, 320);
        const auto items = incomingOffer.value(QStringLiteral("topLevelItems")).toArray();
        QString filename = items.isEmpty() ? QStringLiteral("Incoming files")
                                           : items.first().toObject().value(QStringLiteral("name")).toString();
        if (items.size() > 1)
            filename += QStringLiteral(" + %1 more").arg(items.size() - 1);
        fitText(pill.incomingFile, filename, 350);
        const auto bytes = qMax<qint64>(0, incomingOffer.value(QStringLiteral("totalBytes")).toInteger());
        auto details = QLocale().formattedDataSize(bytes, 1);
        if (quickShare)
            details += QStringLiteral(" · Match code %1").arg(incomingOffer.value(QStringLiteral("verificationCode")).toString());
        fitText(pill.incomingDetails, details, 200);
        pill.incomingAccept->setEnabled(!incomingResponding);
        pill.incomingDecline->setEnabled(!incomingResponding);
    }

    void updateIncomingCard()
    {
        forEachPill([this](PillWidgets &pill) { updateIncomingCard(pill); });
    }

    void respondToIncoming(bool accept)
    {
        if (incomingResponding || incomingOffer.isEmpty())
            return;
        const auto id = incomingOffer.value(QStringLiteral("transferId")).toString();
        incomingResponding = true;
        incomingError.clear();
        updateIncomingCard();
        QString folder;
        const bool quickShare = incomingOffer.value(QStringLiteral("source")) == QStringLiteral("quickShare");
        if (accept && !quickShare) {
            folder = incomingFolder;
            if (folder.isEmpty() || !QFileInfo(folder).isDir())
                folder = QFileDialog::getExistingDirectory(window, QStringLiteral("Save incoming LanDrop files"),
                                                            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation));
            if (folder.isEmpty() || incomingOffer.value(QStringLiteral("transferId")).toString() != id) {
                incomingResponding = false;
                updateIncomingCard();
                return;
            }
        }
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("respondToIncoming")},
                         {QStringLiteral("transferId"), id}, {QStringLiteral("accept"), accept},
                         {QStringLiteral("savePath"), accept && !quickShare ? QJsonValue(folder) : QJsonValue(QJsonValue::Null)}},
                        [this, id](QJsonObject result, QString error) {
            incomingResponding = false;
            if (incomingOffer.value(QStringLiteral("transferId")).toString() != id) {
                updateIncomingCard();
                return;
            }
            if (result.value(QStringLiteral("responded")).toBool()) {
                acknowledgedOffer = id;
                setIncomingOffer({});
                pollActiveTransfers();
            } else {
                incomingError = result.value(QStringLiteral("error")).toString(error);
                updateIncomingCard();
            }
        });
    }

    void setIncomingOffer(QJsonObject offer)
    {
        if (incomingOffer == offer)
            return;
        incomingOffer = std::move(offer);
        const auto id = incomingOffer.value(QStringLiteral("transferId")).toString();
        if (!id.isEmpty() && !notifiedOffers.contains(id)) {
            notifiedOffers.enqueue(id);
            if (notifiedOffers.size() > 16)
                notifiedOffers.dequeue();
            playIncomingTransferSound();
        }
        incomingError.clear();
        updateIncomingCard();
        updateCompactStatus();
    }

    MotionButton *iconButton(const QString &name, const QString &icon, int size, QColor fill = {},
                             QColor ink = {}, bool inSettings = false)
    {
        return new MotionButton(theme, name, QSize(size, size), asset(theme, icon, inSettings),
                                fill.isValid() ? fill : QColor(Qt::transparent), ink, size / 2);
    }

    QWidget *heading(bool isSettings)
    {
        auto *widget = new QWidget;
        auto *layout = row(widget, 12);
        widget->setFixedHeight(47);
        if (isSettings) {
            auto *back = iconButton(QStringLiteral("Back"), QStringLiteral("BackArrow"), 32, theme.quick, {}, true);
            layout->addWidget(back);
            QObject::connect(back, &QAbstractButton::clicked, window, [this] { changeView(View::Panel); });
        }
        auto *text = new QVBoxLayout;
        text->setSpacing(3);
        text->setAlignment(Qt::AlignVCenter);
        text->addWidget(textLabel(isSettings ? QStringLiteral("All settings") : QStringLiteral("Control center"),
                                  20, theme.foreground, QFont::Bold));
        auto *subtitle = textLabel(isSettings ? QStringLiteral("Make the island feel like you.")
            : transientStatus.isEmpty() ? QStringLiteral("A little more in control.") : transientStatus, 11, theme.subtle);
        text->addWidget(subtitle);
        if (!isSettings)
            panelStatus = subtitle;
        layout->addLayout(text, 1);
        if (!isSettings) {
            panelReceipt = transferReceiptButton();
            layout->addWidget(panelReceipt);
            auto *button = iconButton(QStringLiteral("Collapse island"), QStringLiteral("CollapseChevron"), 32, theme.quick);
            button->setFocusPolicy(Qt::ClickFocus);
            layout->addWidget(button);
            QObject::connect(button, &QAbstractButton::clicked, window, [this] { changeView(View::Compact); });
        }
        return widget;
    }

    void musicCommand(MediaCommand command, qint64 position = 0)
    {
        const auto track = browser ? browser->matching(playback) : BrowserTrack{};
        if (command == MediaCommand::Next && !track.next && !track.queue.isEmpty()) {
            browser->play(track, track.queue.first().id);
            return;
        }
        if ((command == MediaCommand::Next && track.next) ||
            (command == MediaCommand::Toggle && track.canSetPlaying) ||
            (command == MediaCommand::Previous && (track.seek || track.previous)) ||
            (command == MediaCommand::Shuffle && track.shuffle >= 0) ||
            (command == MediaCommand::Repeat && track.repeatMode >= 0)) {
            browser->control(track, command);
            return;
        }
        if (!playback.identity.isEmpty())
            emit window->playbackCommand(playback.identity, command, position);
    }

    QWidget *makeMusic()
    {
        auto *card = new Surface(theme.card, 22, theme.cardOutline);
        card->enableHover();
        card->setFixedHeight(279);
        auto *content = column(card, QMargins(19, 19, 19, 19), 18);
        auto *status = row(nullptr, 7);
        playingMeter = new Meter(theme, false);
        status->addWidget(playingMeter);
        sourceLabel = actionButton(QStringLiteral("Playback source"), false, true);
        sourceLabel->setFont(uiFont(10, QFont::DemiBold));
        sourceLabel->setAccessibleName(QStringLiteral("Choose playback source"));
        sourceLabel->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        QObject::connect(sourceLabel, &QToolButton::clicked, window, [this] {
            sourceListOnly = true;
            haveSourceRequest = true;
            closeDelay.stop();
            emit window->sourcesRequested();
        });
        status->addWidget(sourceLabel, 1, Qt::AlignLeft);
        queue = new MotionButton(theme, QStringLiteral("Playback queue"), QSize(20, 18),
                                 asset(theme, QStringLiteral("MusicQueue")));
        status->addWidget(queue);
        content->addLayout(status);
        QObject::connect(queue, &QAbstractButton::clicked, window, [this] {
            sourceListOnly = false;
            haveSourceRequest = true;
            closeDelay.stop();
            emit window->sourcesRequested();
        });

        auto *details = row(nullptr, 14);
        albumArt = new AlbumArt(asset(theme, QStringLiteral("MidnightCityRecordArtwork")), 62);
        details->addWidget(albumArt);
        auto *info = new QVBoxLayout;
        info->setSpacing(3);
        info->setAlignment(Qt::AlignVCenter);
        trackTitle = textLabel({}, 18, theme.foreground, QFont::Bold);
        trackArtist = textLabel({}, 10, theme.subtle);
        trackTitle->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        trackArtist->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        info->addWidget(trackTitle);
        info->addWidget(trackArtist);
        details->addLayout(info, 1);
        content->addLayout(details);

        auto *transport = row(nullptr, 15);
        transport->addStretch();
        const auto round = theme.shell == Qt::black ? theme.quick : theme.dark ? QColor("#353537") : QColor("#efefed");
        previous = iconButton(QStringLiteral("Previous track"), QStringLiteral("PreviousTrack"), 36, round);
        play = iconButton(QStringLiteral("Play"), QStringLiteral("PauseIcon"), 52, theme.inverse, theme.inverseInk);
        next = iconButton(QStringLiteral("Next track"), QStringLiteral("NextTrack"), 36, round);
        for (auto *button : {previous, play, next})
            transport->addWidget(button, 0, Qt::AlignVCenter);
        musicLyrics = actionButton(QStringLiteral("Lyrics"));
        musicLyrics->setAccessibleName(QStringLiteral("Lyrics controls"));
        musicLyrics->setFixedHeight(next->height());
        transport->addWidget(musicLyrics, 0, Qt::AlignVCenter);
        transport->addStretch();
        content->addLayout(transport);
        QObject::connect(musicLyrics, &QAbstractButton::clicked, window, [this] {
            if (!desktopLyrics || !desktopLyrics->isAvailable())
                return;
            auto *popup = makeSelector(musicLyrics, QStringLiteral("Desktop lyrics"));
            if (!popup)
                return;
            auto *entries = popup->addList(desktopLyrics->hasCurrentSong() ? 2 : 1, 2);
            const bool enabled = desktopLyrics->isEnabledForAllSongs();
            popup->addChoice(entries, enabled ? QStringLiteral("Disable lyrics") : QStringLiteral("Enable lyrics"),
                [this, enabled] { desktopLyrics->setEnabledForAllSongs(!enabled); });
            if (desktopLyrics->hasCurrentSong()) {
                const bool disabled = desktopLyrics->isCurrentSongDisabled();
                popup->addChoice(entries, disabled ? QStringLiteral("Enable lyrics for this song")
                                                   : QStringLiteral("Disable lyrics for this song"),
                    [this, disabled] { desktopLyrics->setCurrentSongDisabled(!disabled); });
            }
            popup->open(245, Qt::AlignRight);
        });
        QObject::connect(previous, &QAbstractButton::clicked, window, [this] { musicCommand(MediaCommand::Previous); });
        QObject::connect(play, &QAbstractButton::clicked, window, [this] { musicCommand(MediaCommand::Toggle); });
        QObject::connect(next, &QAbstractButton::clicked, window, [this] { musicCommand(MediaCommand::Next); });

        auto *progress = new QVBoxLayout;
        progress->setSpacing(7);
        elapsed = textLabel({}, 10, theme.subtle, QFont::DemiBold);
        timeline = new Timeline(theme, [this](qint64 position) { musicCommand(MediaCommand::Seek, position); },
            [this, label = QPointer<QLabel>(elapsed)](qint64 position) {
                if (label)
                    label->setText(timelineDuration() ? timeText(position) : QStringLiteral("—"));
            });
        timeline->setObjectName(QStringLiteral("PlaybackTimeline"));
        progress->addWidget(timeline);
        auto *times = row();
        total = textLabel({}, 10, theme.subtle, QFont::DemiBold);
        times->addWidget(elapsed);
        times->addStretch();
        times->addWidget(total);
        progress->addLayout(times);
        content->addLayout(progress);
        return card;
    }

    QWidget *makeQuick()
    {
        auto *widget = new QWidget;
        auto *outer = column(widget, {}, 10);
        auto *quickTiles = new QWidget(widget);
        outer->addWidget(quickTiles);
        quickLayout = new QGridLayout(quickTiles);
        quickLayout->setContentsMargins(0, 0, 0, 0);
        quickLayout->setSpacing(10);
        for (int column = 0; column < quickColumns; ++column)
            quickLayout->setColumnStretch(column, 1);
        for (int i = 0; i < int(quickNames.size()); ++i) {
            const auto name = QString::fromLatin1(quickNames[i]);
            auto *button = new MotionButton(theme, name, QSize(0, 104), asset(theme, QString::fromLatin1(quickAssets[i])),
                                            theme.quick, {}, 18);
            button->setStroke(theme.cardOutline);
            button->setCaption(name);
            button->setSubcaption(QStringLiteral("Off"));
            button->setSound(MotionButton::Sound::Silent);
            button->setParent(quickTiles);
            connections[i] = button;
            if (i == bookmarkTile) {
                bookmarkButton = button;
                button->setVisible(false);
                button->setSound(MotionButton::Sound::Click);
                updateBookmarkTile();
            }
            if (i == eyedropperTile) {
                eyedropperButton = button;
                button->setVisible(false);
                button->setSound(MotionButton::Sound::Click);
                button->setToolTip(QStringLiteral("Pick any pixel on screen and copy #HEX"));
            }
            if (i == ocrTile) {
                ocrButton = button;
                button->setVisible(false);
                button->setSound(MotionButton::Sound::Click);
                button->setToolTip(QStringLiteral("Drag-select any region to copy text offline"));
            }
            if (i == microphoneTile) {
                auto *controls = column(button, QMargins(0, 5, 6, 0), 0);
                microphonePicker = iconButton(QStringLiteral("Choose microphone input"), QStringLiteral("MicInput"), 24);
                controls->addWidget(microphonePicker, 0, Qt::AlignRight);
                controls->addStretch();
                QObject::connect(microphonePicker, &QAbstractButton::clicked, window, [this] {
                    microphoneMenuAnchor = microphonePicker;
                    emit window->audioInputsRequested();
                });
            }
            QObject::connect(button, &QAbstractButton::clicked, window, [this, i] {
                if (i == lanDropTile) {
                    toggleReceiving();
                } else if (i == bookmarkTile) {
                    bookmarkCurrentPage();
                } else if (i == eyedropperTile) {
                    launchEyedropper();
                } else if (i == ocrTile) {
                    launchInstantOcr();
                } else if (i == microphoneTile) {
                    if (system.microphoneMuted >= 0) {
                        playToggleSound(system.microphoneMuted != 0);
                        emit window->microphoneMuteRequested();
                    } else {
                        microphoneMenuAnchor = microphonePicker;
                        emit window->audioInputsRequested();
                    }
                } else if (i == 2) {
                    playToggleSound(!focusClock.isValid());
                    toggleFocus(true);
                } else {
                    const int status = i == 0 ? system.wifi : system.bluetooth;
                    if (status < 0)
                        playClickSound();
                    else
                        playToggleSound(status == 0);
                    emit window->radioRequested(i == 0 ? RadioControl::Wifi : RadioControl::Bluetooth);
                }
            });
        }
        return widget;
    }

    int preferredPanelColumns() const
    {
        return qBound(1, option(QStringLiteral("PanelColumns"), 2).toInt(), maxPanelColumns);
    }

    int availablePanelColumns() const
    {
        const auto *screen = display ? display.data() : QGuiApplication::primaryScreen();
        const int workWidth = screen ? screen->availableGeometry().width() : panelWidth;
        const int contentWidth = workWidth - 2 * (panelSideMargin + padding);
        return qBound(1, (contentWidth + panelGutter) / (panelColumnWidth + panelGutter),
                      preferredPanelColumns());
    }

    int panelWidthForColumns(int columns) const
    {
        const auto *screen = display ? display.data() : QGuiApplication::primaryScreen();
        const int workWidth = screen ? screen->availableGeometry().width() : panelWidth;
        const int desired = columns == 1 ? panelWidth
            : 2 * panelSideMargin + columns * panelColumnWidth + (columns - 1) * panelGutter;
        return qMax(1, qMin(desired, workWidth - 2 * padding));
    }

    void packPanelModules(int capacity)
    {
        if (!panel)
            return;
        auto *networkSection = sections[NetworkSection];
        QList<QWidget *> active;
        for (const int index : layoutOrder(false)) {
            auto *section = sections[index];
            if (!section)
                continue;
            if (!section->isHidden())
                active.append(section);
            for (const auto &row : moduleRows)
                for (auto *layout : row.layouts)
                    layout->removeWidget(section);
        }
        auto *volumeSection = sections[Volume];
        auto *focusSection = sections[FocusTimer];
        auto *brightnessSection = sections[Brightness];
        const bool pairWithVolume = active.contains(volumeSection) && active.removeOne(focusSection);
        const auto networkIndex = active.indexOf(networkSection);
        const bool showNetwork = networkIndex >= 0;
        const int regularCount = int(active.size()) - int(showNetwork);
        packingCapacity = capacity;
        packedPanelColumns = qMin(qMax(regularCount, showNetwork ? 2 : 0), capacity);
        moduleArea->setVisible(packedPanelColumns != 0);
        moduleGrid->removeWidget(networkSection);
        if (showNetwork) {
            const int span = qMin(2, packedPanelColumns);
            moduleGrid->addWidget(networkSection, 1, 0, 1, span);
            networkSection->show();
            networkDetails->setDirection(span == 2 ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom);
        }
        const bool beforeNetwork = showNetwork ? networkIndex > 0 : regularCount > 0;
        const bool afterNetwork = showNetwork && networkIndex < active.size() - 1;
        std::array<int, maxPanelColumns> heights{};
        for (int column = 0; column < maxPanelColumns; ++column) {
            const bool available = column < packedPanelColumns;
            moduleGrid->setColumnStretch(column, available ? 1 : 0);
            moduleRows[0].columns[column]->setVisible(available && beforeNetwork);
            moduleRows[1].columns[column]->setVisible(available && afterNetwork);
        }
        int moduleRow = 0;
        const auto addSection = [&](QWidget *section, int column) {
            moduleRows[moduleRow].layouts[column]->addWidget(section);
            section->show();
            heights[column] += section->sizeHint().expandedTo(section->minimumSize()).height() + panelGutter;
        };
        int volumeColumn = -1;
        int brightnessColumn = -1;
        for (auto *section : active) {
            if (section == networkSection) {
                ++moduleRow;
                heights.fill(0);
                continue;
            }
            const int avoid = section == volumeSection ? brightnessColumn
                            : section == brightnessSection ? volumeColumn : -1;
            int column = 0;
            for (int candidate = 1; candidate < packedPanelColumns; ++candidate) {
                if (candidate != avoid && (column == avoid || heights[candidate] < heights[column]))
                    column = candidate;
            }
            addSection(section, column);
            if (section == volumeSection && pairWithVolume) {
                volumeColumn = column;
                addSection(focusSection, column);
            } else if (section == brightnessSection && pairWithVolume) {
                brightnessColumn = column;
            }
        }
    }

    void arrangeModules()
    {
        if (!panel)
            return;
        if (!sections[DownloadSection] && sectionVisible(DownloadSection) && pluginEnabled(downloadId))
            sections[DownloadSection] = downloadCard();
        int shownCount = 0;
        for (auto *button : connections)
            quickLayout->removeWidget(button);
        const bool bookmarksAvailable = pluginEnabled(videoBookmarksPluginId);
        const bool screenToolsAvailable = pluginEnabled(screenToolsPluginId);
        if (!bookmarksAvailable)
            connections[bookmarkTile]->hide();
        if (!screenToolsAvailable) {
            connections[eyedropperTile]->hide();
            connections[ocrTile]->hide();
        }
        for (const auto index : layoutOrder(true)) {
            auto *button = connections[index];
            const bool shown = quickVisible(index) &&
                (index != bookmarkTile || bookmarksAvailable) &&
                ((index != eyedropperTile && index != ocrTile) || screenToolsAvailable);
            button->setVisible(shown);
            if (shown) {
                quickLayout->addWidget(button, shownCount / quickColumns, shownCount % quickColumns);
                ++shownCount;
            }
        }
        const bool brightnessVisible = std::any_of(brightnessRows.keyValueBegin(), brightnessRows.keyValueEnd(),
            [this](const auto &entry) {
                return !tiles.value(entry.second.pinId).shell && option(displayKey(entry.first), true).toBool();
            });
        for (const int index : layoutOrder(false)) {
            auto *section = sections[index];
            if (!section)
                continue;
            if (!section->parentWidget())
                section->setParent(index == NetworkSection ? moduleArea : moduleRows[0].columns[0]);
            const bool pinned = (index == Volume && tiles.value(QStringLiteral("volume")).shell) ||
                (index == FocusTimer && tiles.value(QStringLiteral("focus")).shell);
            section->setVisible(sectionVisible(index) &&
                !pinned && (index != QuickActions || shownCount > 0) && (index != Brightness || brightnessVisible) &&
                (index != NetworkSection || networkMeter.isEnabled()) &&
                (index != PeripheralBatterySection || pluginEnabled(peripheralBatteryPluginId)));
        }
        packPanelModules(availablePanelColumns());
    }

    QToolButton *actionButton(const QString &label, bool primary = false, bool flat = false)
    {
        const auto ink = primary ? theme.shell : theme.foreground;
        const auto surface = primary ? theme.foreground : theme.quick;
        const auto hover = primary ? theme.subtle : theme.hover;
        auto *button = new CrispToolButton(ink);
        enableClickSound(button);
        button->setText(label);
        button->setCursor(Qt::PointingHandCursor);
        button->setFont(uiFont(11, QFont::DemiBold));
        button->setStyleSheet(QStringLiteral(
            "QToolButton { color: %1; background: %2; border: 0; border-radius: 8px; padding: 4px 8px; }"
            "QToolButton:hover, QToolButton:focus { background: %3; }")
            .arg(ink.name(), flat ? QStringLiteral("transparent") : surface.name(),
                 flat ? QStringLiteral("transparent") : hover.name()));
        return button;
    }

    void refreshReceiving()
    {
        if (!pluginEnabled(QStringLiteral("landrop")) || receiveProbePending || receiveChanging ||
            !sectionVisible(QuickActions) || !quickVisible(lanDropTile))
            return;
        receiveProbePending = true;
        const auto revision = receiveRevision;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("receiveState")}},
                        [this, revision](QJsonObject result, QString error) {
            receiveProbePending = false;
            if (revision != receiveRevision || receiveChanging)
                return;
            const auto receiving = result.value(QStringLiteral("receiving"));
            if (receiving.isBool())
                receiveState = receiving.toBool() ? ReceiveState::Receiving : ReceiveState::Paused;
            else
                receiveState = error.isEmpty() ? ReceiveState::Unknown : ReceiveState::Stopped;
            updateLanDropTile();
        });
    }

    void toggleReceiving()
    {
        if (receiveChanging)
            return;
        if (!pluginEnabled(QStringLiteral("landrop"))) {
            changeView(View::Settings);
            showPlugins();
            return;
        }
        ++receiveRevision;
        receiveChanging = true;
        updateLanDropTile();
        setReceiving(receiveState != ReceiveState::Receiving, false, 0);
    }

    void setReceiving(bool enabled, bool started, int retries)
    {
        const bool stop = !enabled && option(QStringLiteral("StopLanDropWhenOff"), false).toBool();
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("setReceiving")},
                         {QStringLiteral("enabled"), enabled}, {QStringLiteral("stopBackground"), stop}},
                        [this, enabled, started, retries](QJsonObject result, QString error) {
            if (enabled && !error.isEmpty()) {
                if (!started) {
                    auto launchError = LanDropBridge::startBackground();
                    if (launchError.isEmpty()) {
                        QTimer::singleShot(400, window, [this] { setReceiving(true, true, 15); });
                        return;
                    }
                    error = std::move(launchError);
                }
                if (started && retries > 0) {
                    QTimer::singleShot(400, window, [this, retries] { setReceiving(true, true, retries - 1); });
                    return;
                }
            }
            receiveChanging = false;
            const auto receiving = result.value(QStringLiteral("receiving"));
            if (receiving.isBool()) {
                store(QStringLiteral("ResumeLanDropReceiving"), receiving.toBool());
                receiveState = result.value(QStringLiteral("stopped")).toBool() ? ReceiveState::Stopped
                    : receiving.toBool() ? ReceiveState::Receiving : ReceiveState::Paused;
                playToggleSound(receiving.toBool());
            } else {
                if (error.isEmpty())
                    error = result.value(QStringLiteral("error")).toString(QStringLiteral("Couldn’t update LanDrop"));
                window->showStatus(error);
                refreshReceiving();
            }
            updateLanDropTile();
        }, stop ? 10000 : 5500);
    }

    void buildShare()
    {
        sharePanel = new QWidget(window);
        sharePanel->installEventFilter(window);
        sharePanel->hide();
        const auto colors = islandTheme(theme);
        auto *body = column(sharePanel, QMargins(16, 11, 16, 11), 6);
        const auto capsule = [&](const QString &caption) {
            auto *button = actionButton(caption);
            button->setFont(islandFont(11, QFont::DemiBold));
            button->setFixedHeight(26);
            button->setStyleSheet(QStringLiteral(
                "QToolButton { background: %1; border: none; border-radius: 13px; padding: 0 10px; }"
                "QToolButton:hover, QToolButton:focus { background: %2; }")
                .arg(colors.quick.name(), colors.hover.name()));
            return button;
        };
        auto *heading = row(nullptr, 8);
        heading->addWidget(textLabel(QStringLiteral("Share with LanDrop"), 14, colors.foreground, QFont::DemiBold));
        heading->addStretch();
        auto *cancel = capsule(QStringLiteral("Close"));
        cancel->setFocusPolicy(Qt::StrongFocus);
        QObject::connect(cancel, &QAbstractButton::clicked, window, [this] { changeView(View::Compact); });
        heading->addWidget(cancel);
        body->addLayout(heading);
        shareFiles = textLabel({}, 12, colors.subtle);
        shareFiles->setFont(islandFont(12));
        shareFiles->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        body->addWidget(shareFiles);

        shareDevices = scroller();
        auto *entries = new QWidget;
        shareDeviceRows = column(entries, {}, 3);
        shareDevices->setWidget(entries);
        entries->setAutoFillBackground(false);
        body->addWidget(shareDevices);

        sharePairForm = new QWidget;
        auto *pair = column(sharePairForm, {}, 5);
        sharePairTitle = textLabel({}, 11, theme.foreground, QFont::Bold);
        pair->addWidget(sharePairTitle);
        auto *inputs = row(nullptr, 6);
        shareCode = new CrispLineEdit({}, theme.foreground, theme.subtle);
        shareCode->setAccessibleName(QStringLiteral("Receiving device pair code"));
        shareCode->setPlaceholderText(QStringLiteral("Six-digit pair code"));
        shareCode->setMaxLength(6);
        shareCode->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]{6}")), shareCode));
        shareCode->setEchoMode(QLineEdit::Password);
        shareCode->setFont(uiFont(12));
        shareCode->setStyleSheet(QStringLiteral(
            "QLineEdit { color: %1; background: %2; border: 1px solid %3; border-radius: 8px; padding: 4px 8px; }")
            .arg(theme.foreground.name(), theme.card.name(), theme.outline.name()));
        inputs->addWidget(shareCode, 1);
        shareSendButton = actionButton(QStringLiteral("Send"));
        shareSendButton->setFocusPolicy(Qt::StrongFocus);
        shareSendButton->setEnabled(false);
        inputs->addWidget(shareSendButton);
        pair->addLayout(inputs);
        QObject::connect(shareCode, &QLineEdit::textChanged, window, [this] {
            shareSendButton->setEnabled(shareCode->hasAcceptableInput() && !shareSending);
        });
        QObject::connect(shareCode, &QLineEdit::returnPressed, shareSendButton, &QAbstractButton::click);
        QObject::connect(shareSendButton, &QAbstractButton::clicked, window, [this] {
            sendShare(shareTarget, shareCode->text());
        });
        body->addWidget(sharePairForm);

        auto *bottom = row(nullptr, 8);
        shareStatus = textLabel({}, 12, colors.subtle);
        shareStatus->setFont(islandFont(12));
        shareStatus->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        bottom->addWidget(shareStatus, 1);
        shareRefresh = capsule(QStringLiteral("Refresh"));
        shareRefresh->setFocusPolicy(Qt::StrongFocus);
        QObject::connect(shareRefresh, &QAbstractButton::clicked, window, [this] {
            shareSearch.restart();
            shareMessage.clear();
            triedBackground = false;
            scanShareDevices(true);
            shareDiscovery.start();
            updateShare();
        });
        bottom->addWidget(shareRefresh);
        body->addLayout(bottom);
        renderShareDevices();
        updateShare();
    }

    void renderShareDevices()
    {
        clearLayout(shareDeviceRows);
        for (const auto value : std::as_const(sharePeers)) {
            const auto device = value.toObject();
            auto name = device.value(QStringLiteral("name")).toString();
            if (device.value(QStringLiteral("source")) == QStringLiteral("quickShare"))
                name += device.value(QStringLiteral("bluetoothOnly")).toBool()
                    ? QStringLiteral("  ·  Quick Share (Bluetooth)") : QStringLiteral("  ·  Quick Share");
            const bool needsCode = device.value(QStringLiteral("pairCode")).toBool();
            const auto kind = device.value(QStringLiteral("kind")).toString().toLower();
            const auto id = device.value(QStringLiteral("id")).toString();
            auto type = QStringLiteral("Desktop");
            if (kind == QStringLiteral("laptop"))
                type = QStringLiteral("Laptop");
            else if (kind == QStringLiteral("tablet"))
                type = QStringLiteral("Tablet");
            else if (kind == QStringLiteral("phone") || kind == QStringLiteral("android") ||
                     id.startsWith(QStringLiteral("android-")))
                type = QStringLiteral("Phone");
            auto *choice = new SelectorRow(islandTheme(theme), name, false, {},
                theme.dark && type == QStringLiteral("Phone") ? QStringLiteral(":/assets/Phone.svg")
                                                             : asset(theme, QStringLiteral("Device") + type), true);
            choice->setAccessibleDescription(needsCode ? type + QStringLiteral(" · Pair code required") : type);
            shareDeviceRows->addWidget(choice);
            QObject::connect(choice, &QAbstractButton::clicked, window, [this, device, needsCode] {
                if (needsCode) {
                    shareTarget = device;
                    shareCode->clear();
                    updateShare();
                    shareCode->setFocus(Qt::OtherFocusReason);
                } else {
                    sendShare(device, {});
                }
            });
        }
        shareDevices->setFixedHeight(qBound(1, int(sharePeers.size()), 5) * 37 - 3);
    }

    void updateShare()
    {
        if (!sharePanel)
            return;
        const auto files = sharePaths.size() == 1 ? QFileInfo(sharePaths.constFirst()).fileName()
                                                 : QStringLiteral("%1 items").arg(sharePaths.size());
        fitText(shareFiles, files, shareWidth - 38);
        shareDevices->setVisible(!sharePeers.isEmpty());
        shareDevices->setEnabled(!shareSending);
        shareRefresh->setEnabled(!shareSending);
        sharePairForm->setVisible(!shareTarget.isEmpty() && !shareSending);
        if (!shareTarget.isEmpty())
            fitText(sharePairTitle, QStringLiteral("Pair with %1").arg(shareTarget.value(QStringLiteral("name")).toString()),
                    shareWidth - 38);
        QString message = shareMessage;
        if (message.isEmpty()) {
            if (!sharePeers.isEmpty())
                message = QStringLiteral("Choose a device");
            else if (shareQuickShareBluetoothNearby)
                message = QStringLiteral("Bluetooth detected · No file connection");
            else if (shareConnected && shareSearch.hasExpired(3000))
                message = shareQuickShareAvailable ? QStringLiteral("On phone: Quick Share → Receive")
                                                   : QStringLiteral("No nearby devices ready to receive");
            else
                message = QStringLiteral("Looking for nearby devices…");
        }
        fitText(shareStatus, message, shareWidth - 40 - shareRefresh->sizeHint().width());
        if (view == View::Share) {
            sharePanel->layout()->activate();
            positionChildren();
            window->update();
        }
    }

    FileDropMode configuredFileDropMode() const
    {
        return FileDropMode(qBound(0, option(QStringLiteral("FileDropMode"), 0).toInt(), 3));
    }

    std::optional<FileDropMode> fileDropMode() const
    {
        if (!pluginEnabled(converterPluginId))
            return std::nullopt;
        return pluginEnabled(QStringLiteral("landrop")) ? configuredFileDropMode() : FileDropMode::Convert;
    }

    void discardConverter()
    {
        if (auto *page = std::exchange(convertPanel, nullptr)) {
            page->hide();
            page->deleteLater();
        }
    }

    void styleConverter()
    {
        if (!convertPanel)
            return;
        convertPanel->setFont(uiFont(12));
        convertPanel->setStyleSheet(QStringLiteral(
            "QToolButton:focus { outline: 0 solid transparent; border: 1px solid %3; }"
            "QProgressBar { background: %2; border: 0; border-radius: 2px; max-height: 4px; }"
            "QProgressBar::chunk { background: %1; border-radius: 2px; }")
            .arg(theme.foreground.name(), theme.track.name(), theme.subtle.name()));
    }

    void openDroppedFiles(QStringList paths, FileDropAction action)
    {
        if (action == FileDropAction::Share) {
            openShare(std::move(paths));
            return;
        }
        discardConverter();
        convertPanel = new QWidget(window);
        convertPanel->setObjectName(QStringLiteral("FileConversionPill"));
        convertPanel->installEventFilter(window);
        convertPanel->hide();
        auto *body = column(convertPanel, QMargins(19, 14, 19, 16), 8);
        auto *heading = row(nullptr, 8);
        heading->addWidget(textLabel(action == FileDropAction::Ask ? QStringLiteral("Drop files")
                                                                  : QStringLiteral("Convert files"), 18, theme.foreground, QFont::Bold));
        heading->addStretch();
        auto *close = actionButton(QStringLiteral("Close"));
        QObject::connect(close, &QAbstractButton::clicked, window, [this] { changeView(View::Compact); });
        heading->addWidget(close);
        body->addLayout(heading);
        auto *summary = textLabel({}, 11, theme.subtle);
        summary->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        fitText(summary, paths.size() == 1 ? QFileInfo(paths.first()).fileName()
                                          : QStringLiteral("%1 files").arg(paths.size()), converterWidth - 38);
        body->addWidget(summary);
        if (action == FileDropAction::Ask) {
            auto *buttons = row(nullptr, 8);
            for (const auto choice : {FileDropAction::Share, FileDropAction::Convert}) {
                auto *button = actionButton(choice == FileDropAction::Share ? QStringLiteral("Share") : QStringLiteral("Convert"));
                buttons->addWidget(button, 1);
                QObject::connect(button, &QAbstractButton::clicked, window, [this, paths, choice] {
                    openDroppedFiles(paths, choice);
                });
            }
            body->addLayout(buttons);
        } else {
            const auto light = FileConverter::lightweightExecutable();
            const auto full = fileeExecutable();
            const bool preferFull = !full.isEmpty() && option(QStringLiteral("PreferFileeFormats"), false).toBool();
            const bool useImageEngine = !preferFull && !light.isEmpty() && FileConverter::supportsLightweight(paths);
            const auto native = !preferFull && !useImageEngine && !FileConverter::nativeTargets(paths).isEmpty()
                ? nativeConverterExecutable() : QString{};
            const auto cli = useImageEngine ? light : !native.isEmpty() ? native : full;
            if (!cli.isEmpty()) {
                auto *conversion = FileConverter::createPanel(convertPanel, cli, paths,
                    [this] { changeView(View::Compact); },
                    [this](QWidget *anchor, const QStringList &formats, const QString &current, auto select) {
                        if (auto *popup = makeSelector(anchor, QStringLiteral("Convert to"))) {
                            auto *rows = popup->addList(int(formats.size()), 6);
                            for (const auto &format : formats)
                                popup->addChoice(rows, format.toUpper(), [select, format] { select(format); },
                                                 format == current);
                            popup->open(220, Qt::AlignRight);
                        }
                    }, [this](const QString &text) { return textLabel(text, 12, theme.foreground); },
                    [this](const QString &text, bool primary) { return actionButton(text, primary); });
                body->addWidget(conversion);
            } else {
                addPluginDescription(body, QStringLiteral("These formats need an optional engine. Check File Converter settings."));
                auto *setup = actionButton(QStringLiteral("File Converter settings"));
                body->addWidget(setup, 0, Qt::AlignLeft);
                QObject::connect(setup, &QAbstractButton::clicked, window, [this] {
                    changeView(View::Settings);
                    selectedPlugin = converterPluginId;
                    openSettingsPage(SettingsPage::PluginDetails, 0);
                });
            }
        }
        styleConverter();
        if (view == View::Convert) {
            setPageVisibility(view);
            place();
        } else {
            changeView(View::Convert);
        }
    }

    void openShare(QStringList paths)
    {
        if (!pluginEnabled(QStringLiteral("landrop"))) {
            changeView(View::Settings);
            showPlugins();
            return;
        }
        ++shareSession;
        sharePaths = std::move(paths);
        sharePeers = {};
        shareTarget = {};
        shareMessage.clear();
        shareQuickShareAvailable = false;
        shareQuickShareBluetoothNearby = false;
        discoveryPending = triedBackground = shareSending = shareConnected = false;
        shareSearch.start();
        if (sharePanel) {
            shareCode->clear();
            renderShareDevices();
            updateShare();
        }
        changeView(View::Share);
        shareDiscovery.start();
        scanShareDevices(true);
    }

    void scanShareDevices(bool refresh)
    {
        if (view != View::Share || discoveryPending || shareSending)
            return;
        discoveryPending = true;
        const auto session = shareSession;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("list")}, {QStringLiteral("refresh"), refresh}},
                        [this, session](QJsonObject result, QString error) {
            if (shareSession != session || view != View::Share)
                return;
            discoveryPending = false;
            shareConnected = error.isEmpty() && result.value(QStringLiteral("devices")).isArray();
            if (shareConnected) {
                shareQuickShareAvailable = result.value(QStringLiteral("quickShare")).toBool();
                shareQuickShareBluetoothNearby = result.value(QStringLiteral("bluetoothNearby")).toInt() > 0;
                const auto peers = result.value(QStringLiteral("devices")).toArray();
                if (peers != sharePeers) {
                    sharePeers = peers;
                    renderShareDevices();
                }
            } else if (!triedBackground) {
                triedBackground = true;
                const auto launchError = LanDropBridge::startBackground();
                if (!launchError.isEmpty()) {
                    shareMessage = LanDropBridge::installed() ? launchError
                        : QStringLiteral("Get LanDrop in All settings → Plugins");
                    shareDiscovery.stop();
                }
            } else if (shareSearch.hasExpired(12000)) {
                shareMessage = QStringLiteral("Can’t connect to LanDrop. Try Refresh.");
                shareDiscovery.stop();
            }
            updateShare();
        }, 5500);
    }

    void sendShare(const QJsonObject &device, const QString &code)
    {
        if (view != View::Share || shareSending || device.isEmpty())
            return;
        const auto name = device.value(QStringLiteral("name")).toString();
        const auto session = shareSession;
        shareSending = true;
        shareMessage = QStringLiteral("Preparing files for %1…").arg(name);
        shareCode->clear();
        updateShare();
        const auto paths = sharePaths;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("send")},
                          {QStringLiteral("deviceId"), device.value(QStringLiteral("id"))},
                          {QStringLiteral("paths"), QJsonArray::fromStringList(sharePaths)},
                          {QStringLiteral("pairCode"), code.isEmpty() ? QJsonValue() : QJsonValue(code)}},
                        [this, session, name, paths](QJsonObject result, QString error) {
            const auto id = result.value(QStringLiteral("transferId")).toString();
            if (!id.isEmpty()) {
                trackOutgoingTransfer(id, name, paths, QFileInfo(paths.value(0)).fileName());
                if (session == shareSession)
                    changeView(View::Compact);
                pollActiveTransfers();
            } else {
                queueTransferSound(false);
                if (error.isEmpty())
                    error = result.value(QStringLiteral("error")).toString(QStringLiteral("Couldn’t start the transfer"));
                rememberOutgoing(QStringLiteral("local-%1").arg(QDateTime::currentMSecsSinceEpoch()),
                                 QStringLiteral("failed"), name, paths);
                if (session == shareSession && view == View::Share) {
                    shareSending = false;
                    shareMessage = error;
                    updateShare();
                } else {
                    window->showStatus(error);
                }
            }
        }, 120000);
    }

    void trackOutgoingTransfer(const QString &id, const QString &name, const QStringList &paths, const QString &filename)
    {
        QJsonObject summary{{QStringLiteral("transferId"), id}, {QStringLiteral("direction"), QStringLiteral("outgoing")},
            {QStringLiteral("peerName"), name}, {QStringLiteral("status"),
                quickShareTransfer(id) ? QStringLiteral("connecting") : QStringLiteral("awaiting_accept")},
            {QStringLiteral("displayName"), filename.isEmpty() ? QStringLiteral("Files") : filename}};
        shareTransfers.insert(id, {name, paths, std::move(summary)});
        transferUpdates.start();
        syncActiveTransfer();
    }

    bool syncActiveTransfer()
    {
        const auto current = shareTransfers.constFind(activeTransfer.value(QStringLiteral("transferId")).toString());
        auto selection = helperTransfer;
        // The helper's progress list can omit an offer while the receiver decides.
        if (current != shareTransfers.cend() &&
            current->summary.value(QStringLiteral("transferId")) != selection.value(QStringLiteral("transferId")))
            selection = current->summary;
        if (selection.isEmpty() && !shareTransfers.isEmpty())
            selection = shareTransfers.cbegin()->summary;
        if (selection == activeTransfer)
            return false;
        activeTransfer = std::move(selection);
        updateCompactStatus();
        return true;
    }

    void pollShareTransfers()
    {
        for (const auto &id : shareTransfers.keys()) {
            auto it = shareTransfers.find(id);
            if (it == shareTransfers.end() || it->pending)
                continue;
            it->pending = true;
            lanDrop.request({{QStringLiteral("action"), QStringLiteral("status")}, {QStringLiteral("transferId"), id}},
                            [this, id](QJsonObject result, QString error) {
                auto transfer = shareTransfers.find(id);
                if (transfer == shareTransfers.end())
                    return;
                transfer->pending = false;
                const auto status = result.value(QStringLiteral("status")).toString();
                QString message;
                if (status == QStringLiteral("completed"))
                    message = QStringLiteral("Sent to %1").arg(transfer->name);
                else if (status == QStringLiteral("rejected") || status == QStringLiteral("canceled") ||
                         status == QStringLiteral("failed")) {
                    if (id.startsWith(QStringLiteral("quick-send-")))
                        message = result.value(QStringLiteral("detail")).toString();
                    if (message.isEmpty())
                        message = QStringLiteral("Transfer to %1 %2").arg(transfer->name, status);
                }
                else if (!error.isEmpty() || status.isEmpty()) {
                    if (++transfer->failures >= 4)
                        message = QStringLiteral("Can’t check transfer to %1").arg(transfer->name);
                } else {
                    transfer->failures = 0;
                    if (transferActive(status)) {
                        transfer->summary.insert(QStringLiteral("status"), status);
                        if (result.contains(QStringLiteral("progressPct")))
                            transfer->summary.insert(QStringLiteral("progressPct"), result.value(QStringLiteral("progressPct")));
                        const auto detail = result.value(QStringLiteral("detail")).toString();
                        const auto code = result.value(QStringLiteral("verificationCode")).toString();
                        transfer->summary.insert(QStringLiteral("detail"), detail);
                        transfer->summary.insert(QStringLiteral("verificationCode"), code);
                    }
                }
                if (!message.isEmpty()) {
                    if (transferFinished(status)) {
                        rememberOutgoing(id, status, transfer->name, transfer->paths);
                        clearHelperTransfer(id);
                    }
                    shareTransfers.erase(transfer);
                }
                if (shareTransfers.isEmpty())
                    transferUpdates.stop();
                syncActiveTransfer();
                if (!message.isEmpty())
                    window->showStatus(message);
            }, 5500);
        }
    }

    static bool quickShareTransfer(const QString &id)
    {
        return id.startsWith(QStringLiteral("quick-send-")) || id.startsWith(QStringLiteral("quick-share-"));
    }

    static bool transferActive(const QString &status)
    {
        return status == QStringLiteral("scanning") || status == QStringLiteral("connecting") ||
            status == QStringLiteral("accepted") ||
            status == QStringLiteral("awaiting_accept") || status == QStringLiteral("transferring") ||
            status == QStringLiteral("paused");
    }

    bool canCancelActiveTransfer() const
    {
        return !activeTransfer.value(QStringLiteral("transferId")).toString().isEmpty() &&
            transferActive(activeTransfer.value(QStringLiteral("status")).toString());
    }

    void clearHelperTransfer(const QString &id)
    {
        if (helperTransfer.value(QStringLiteral("transferId")).toString() == id)
            helperTransfer = {};
    }

    void requestQuickShareCancellation(const QString &id, int attempt, bool showResult, const ShareTransfer &send)
    {
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("cancelTransfer")},
                         {QStringLiteral("transferId"), id}}, [this, id, attempt, showResult, send](QJsonObject result, QString) {
            if (result.value(QStringLiteral("canceled")).toBool()) {
                if (!send.paths.isEmpty())
                    rememberOutgoing(id, QStringLiteral("canceled"), send.name, send.paths);
                if (showResult)
                    window->showStatus(QStringLiteral("Transfer canceled"));
            } else if (result.value(QStringLiteral("alreadyStopped")).toBool()) {
                if (showResult)
                    window->showStatus(QStringLiteral("Transfer already ended"));
            } else if (attempt < 2) {
                QTimer::singleShot(300 * (attempt + 1), window, [this, id, attempt, showResult, send] {
                    requestQuickShareCancellation(id, attempt + 1, showResult, send);
                });
                return;
            } else {
                unconfirmedQuickShareCancellations.insert(id);
                if (showResult)
                    window->showStatus(QStringLiteral("LanDrop couldn’t confirm cancellation"));
            }
            pollActiveTransfers();
        }, 5500);
    }

    bool hideDismissedQuickShare(const QString &id)
    {
        if (!quickShareTransfer(id) || !dismissedQuickShareTransfers.contains(id))
            return false;
        if (!requestedQuickShareCancellations.contains(id)) {
            requestedQuickShareCancellations.insert(id);
            requestQuickShareCancellation(id, 0, false, {});
        }
        return true;
    }

    void cancelActiveTransfer()
    {
        const auto id = activeTransfer.value(QStringLiteral("transferId")).toString();
        if (!canCancelActiveTransfer())
            return;
        if (quickShareTransfer(id)) {
            dismissedQuickShareTransfers.removeAll(id);
            dismissedQuickShareTransfers.append(id);
            if (dismissedQuickShareTransfers.size() > 32) {
                const auto oldest = dismissedQuickShareTransfers.takeFirst();
                requestedQuickShareCancellations.remove(oldest);
                unconfirmedQuickShareCancellations.remove(oldest);
            }
            store(QStringLiteral("DismissedQuickShareTransfers"), dismissedQuickShareTransfers);
            settings.sync();
            requestedQuickShareCancellations.insert(id);
            const auto send = shareTransfers.take(id);
            if (shareTransfers.isEmpty())
                transferUpdates.stop();
            clearHelperTransfer(id);
            syncActiveTransfer();
            requestQuickShareCancellation(id, 0, true, send);
            return;
        }
        if (!cancelingTransfer.isEmpty())
            return;
        cancelingTransfer = id;
        updateCompactStatus();
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("cancelTransfer")},
                         {QStringLiteral("transferId"), id}}, [this, id](QJsonObject result, QString error) {
            cancelingTransfer.clear();
            if (result.value(QStringLiteral("canceled")).toBool()) {
                canceledTransfer = id;
                clearHelperTransfer(id);
                if (const auto sent = shareTransfers.constFind(id); sent != shareTransfers.cend())
                    rememberOutgoing(id, QStringLiteral("canceled"), sent->name, sent->paths);
                shareTransfers.remove(id);
                if (shareTransfers.isEmpty())
                    transferUpdates.stop();
                syncActiveTransfer();
                window->showStatus(QStringLiteral("Transfer canceled"));
            } else {
                const auto detail = result.value(QStringLiteral("error")).toString(error);
                window->showStatus(detail.isEmpty() ? QStringLiteral("Couldn’t cancel the transfer") : detail);
            }
            updateCompactStatus();
            pollActiveTransfers();
        }, 5500);
    }

    void pollActiveTransfers()
    {
        if (!pluginEnabled(QStringLiteral("landrop")) || transferProgressPending)
            return;
        transferProgressPending = true;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("activeTransfers")}},
                        [this](QJsonObject result, QString) {
            transferProgressPending = false;
            if (!pluginEnabled(QStringLiteral("landrop")))
                return;
            const auto instance = result.value(QStringLiteral("instanceId")).toString();
            const bool helperRestarted = !instance.isEmpty() && instance != transferSoundInstance;
            const bool receiptChanged = updateTransferOutcomes(result);
            for (const auto &item : result.value(QStringLiteral("quickShareHistory")).toArray())
                rememberTransfer(item.toObject());
            const auto transfers = result.value(QStringLiteral("transfers"));
            if (!transfers.isArray() && ++transferProgressFailures < 2) {
                if (receiptChanged)
                    updateCompactStatus();
                return;
            }
            if (transfers.isArray()) {
                if (transferProgressFailures > 0 || helperRestarted) {
                    requestedQuickShareCancellations.subtract(unconfirmedQuickShareCancellations);
                    unconfirmedQuickShareCancellations.clear();
                }
                transferProgressFailures = 0;
            }
            incomingFolder = result.value(QStringLiteral("receiveFolder")).toString();
            auto pending = result.value(QStringLiteral("incomingOffer")).toObject();
            if (pending.isEmpty())
                acknowledgedOffer.clear();
            const auto pendingId = pending.value(QStringLiteral("transferId")).toString();
            if ((!acknowledgedOffer.isEmpty() && pendingId == acknowledgedOffer) || hideDismissedQuickShare(pendingId))
                pending = {};
            setIncomingOffer(std::move(pending));
            QJsonObject next;
            const auto currentId = activeTransfer.value(QStringLiteral("transferId"));
            const auto lastSend = result.value(QStringLiteral("lastQuickShareSend")).toObject();
            const auto lastReceive = result.value(QStringLiteral("lastQuickShareReceive")).toObject();
            const auto matchesTerminal = [](const QJsonObject &last, const QString &id) {
                return last.value(QStringLiteral("transferId")).toString() == id &&
                    transferFinished(last.value(QStringLiteral("status")).toString());
            };
            for (const auto &transfer : transfers.toArray()) {
                const auto item = transfer.toObject();
                const auto transferId = item.value(QStringLiteral("transferId"));
                const auto id = transferId.toString();
                if (id.isEmpty() || id == canceledTransfer || !transferActive(item.value(QStringLiteral("status")).toString()) ||
                    matchesTerminal(lastSend, id) || matchesTerminal(lastReceive, id) || hideDismissedQuickShare(id))
                    continue;
                if (next.isEmpty() || transferId == currentId)
                    next = item;
            }
            const auto receiveStatus = !currentId.isUndefined() && lastReceive.value(QStringLiteral("transferId")) == currentId
                ? lastReceive.value(QStringLiteral("status")).toString() : QString{};
            helperTransfer = std::move(next);
            if (syncActiveTransfer()) {
                if (receiveStatus == QStringLiteral("failed")) {
                    const auto reason = lastReceive.value(QStringLiteral("detail")).toString();
                    if (!reason.isEmpty())
                        window->showStatus(reason);
                } else if (receiveStatus == QStringLiteral("completed") && transferReceiptFolder.isEmpty()) {
                    window->showStatus(QStringLiteral("Transfer completed"));
                }
            } else if (receiptChanged) {
                updateCompactStatus();
            }
        }, 5500);
    }

    bool updateTransferOutcomes(const QJsonObject &result)
    {
        const auto instance = result.value(QStringLiteral("instanceId")).toString();
        if (instance.isEmpty())
            return false;
        if (transferSoundInstance != instance) {
            transferSoundInstance = instance;
            lastTransferOutcome = 0;
        }
        bool receiptChanged = false;
        for (const auto &entry : result.value(QStringLiteral("outcomes")).toArray()) {
            const auto outcome = entry.toObject();
            const auto sequence = outcome.value(QStringLiteral("sequence")).toInteger();
            if (sequence <= lastTransferOutcome)
                continue;
            lastTransferOutcome = sequence;
            if (outcome.value(QStringLiteral("occurredAtMs")).toInteger() < transferSoundsSince)
                continue;
            const bool completed = outcome.value(QStringLiteral("completed")).toBool();
            queueTransferSound(completed);
            const auto folder = outcome.value(QStringLiteral("receivedFolder")).toString();
            if (completed && QFileInfo(folder).isNativePath() && QDir::isAbsolutePath(folder)) {
                transferReceiptFolder = folder;
                transferReceiptTimer.start();
                receiptChanged = true;
            }
        }
        return receiptChanged;
    }

    bool showTransferReceipt() const
    {
        return !transferReceiptFolder.isEmpty() && incomingOffer.isEmpty() &&
            activeTransfer.isEmpty() && updateStatus.isEmpty();
    }

    void openTransferReceipt()
    {
        if (!showTransferReceipt())
            return;
        const auto path = std::exchange(transferReceiptFolder, {});
        transferReceiptTimer.stop();
        updateCompactStatus();
        const QFileInfo folder(path);
        if (!folder.isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(folder.absoluteFilePath())))
            window->showStatus(QStringLiteral("Couldn’t open the received files location"));
    }

    QToolButton *transferReceiptButton()
    {
        auto *button = actionButton(QStringLiteral("Open file location"));
        if (!showTransferReceipt())
            button->hide();
        QObject::connect(button, &QToolButton::clicked, window, [this] { openTransferReceipt(); });
        return button;
    }

    void queueTransferSound(bool completed)
    {
        if (!uiSoundsEnabled)
            return;
        transferSounds.enqueue(completed);
        if (!transferSoundTimer.isActive())
            playQueuedTransferSound();
    }

    void playQueuedTransferSound()
    {
        if (!transferSounds.isEmpty()) {
            playTransferSound(transferSounds.dequeue());
            transferSoundTimer.start();
        }
    }

    QString pinKey(const QString &id) const
    {
        return QStringLiteral("Pins/") + QString::fromLatin1(QUrl::toPercentEncoding(id));
    }

    void placeTile(PinTile &tile, QScreen *screen, QPoint localPosition)
    {
        if (!screen || !tile.shell)
            return;
        const auto area = screen->availableGeometry();
        tile.shell->setScreen(screen);
        tile.shell->adjustSize();
        const QPoint bounded(qBound(0, localPosition.x(), qMax(0, area.width() - tile.shell->width())),
                             qBound(0, localPosition.y(), qMax(0, area.height() - tile.shell->height())));
        tile.shell->move(area.topLeft() + bounded);
    }

    void restoreTile(const QString &id, PinTile &tile)
    {
        const auto key = pinKey(id);
        const auto savedScreen = option(key + QStringLiteral("/Screen"), {}).toString();
        auto *screen = QGuiApplication::primaryScreen();
        for (auto *candidate : QGuiApplication::screens()) {
            if (candidate->name() == savedScreen) {
                screen = candidate;
                break;
            }
        }
        if (!screen)
            return;
        const auto perScreen = key + QStringLiteral("/Position/") + screen->name();
        const auto saved = option(perScreen, {});
        if (saved.isValid()) {
            placeTile(tile, screen, saved.toPoint());
            return;
        }
        const auto area = screen->availableGeometry();
        QPoint start(22, 94);
        for (const auto &other : std::as_const(tiles)) {
            if (other.shell && other.shell != tile.shell && other.shell->screen() == screen)
                start.setY(qMax(start.y(), other.shell->geometry().bottom() - area.top() + 12));
        }
        placeTile(tile, screen, start);
        if (savedScreen.isEmpty()) {
            store(key + QStringLiteral("/Screen"), screen->name());
            store(perScreen, tile.shell->pos() - area.topLeft());
        }
    }

    void setPinned(const QString &id, bool pinned)
    {
        auto &tile = tiles[id];
        if (pinned == bool(tile.shell))
            return;
        if (pinned) {
            tile.shell = new Surface(theme.shell, 18, theme.outline);
            tile.shell->setParent(window, Qt::Tool | Qt::FramelessWindowHint);
            tile.shell->setAttribute(Qt::WA_ShowWithoutActivating);
            tile.shell->setAttribute(Qt::WA_TranslucentBackground);
            tile.shell->setWindowTitle(QStringLiteral("WinLook · ") + tile.title);
            tile.shell->setFixedWidth(310);
            auto *layout = column(tile.shell, QMargins(14, 12, 14, 14), 9);
            auto *handle = new TileHandle(QStringLiteral("Drag to move"));
            handle->setCursor(Qt::OpenHandCursor);
            handle->setFont(uiFont(10));
            handle->setStyleSheet(QStringLiteral("color: %1;").arg(theme.subtle.name()));
            layout->addWidget(handle);
            layout->addWidget(tile.content);
            tile.content->show();
            tile.slot->hide();
            tile.pin->setChecked(true);
            handle->dropped = [this, id] {
                auto &moved = tiles[id];
                auto *screen = QGuiApplication::screenAt(moved.shell->frameGeometry().center());
                if (!screen)
                    screen = QGuiApplication::screenAt(QCursor::pos());
                if (!screen)
                    screen = window->screen();
                if (!screen)
                    return;
                placeTile(moved, screen, moved.shell->pos() - screen->availableGeometry().topLeft());
                const auto key = pinKey(id);
                store(key + QStringLiteral("/Screen"), screen->name());
                store(key + QStringLiteral("/Position/") + screen->name(),
                      moved.shell->pos() - screen->availableGeometry().topLeft());
            };
            restoreTile(id, tile);
            if (window->isVisible()) {
                tile.shell->show();
                setWindowAlwaysOnTop(tile.shell->winId(), alwaysOnTop());
            }
        } else {
            auto *oldShell = std::exchange(tile.shell, nullptr);
            tile.slot->layout()->addWidget(tile.content);
            tile.slot->show();
            tile.content->show();
            tile.pin->setChecked(false);
            oldShell->hide();
            oldShell->deleteLater();
        }
    }

    QWidget *pinnable(const QString &id, const QString &title, QWidget *content, QBoxLayout *actions,
                      int pinPosition = -1)
    {
        auto *slot = new QWidget;
        column(slot, {}, 0)->addWidget(content);
        auto *pin = new PinButton(theme, title);
        actions->insertWidget(pinPosition, pin);
        tiles.insert(id, {slot, content, nullptr, pin, title});
        QObject::connect(pin, &QAbstractButton::clicked, window, [this, id] {
            const bool pinned = !tiles.value(id).shell;
            store(pinKey(id) + QStringLiteral("/Enabled"), pinned);
            setPinned(id, pinned);
            if (!pinned && id.startsWith(QStringLiteral("brightness/"))) {
                const auto monitorId = id.mid(QStringLiteral("brightness/").size());
                tiles.value(id).slot->setVisible(option(displayKey(monitorId), true).toBool());
            }
            arrangeModules();
            place();
            emit window->pinnedControlsChanged();
        });
        if (option(pinKey(id) + QStringLiteral("/Enabled"), false).toBool())
            setPinned(id, true);
        return slot;
    }

    void removeTile(const QString &id)
    {
        const auto tile = tiles.take(id);
        delete tile.shell;
    }

    void updatePinnedWindows()
    {
        for (auto tile = tiles.begin(); tile != tiles.end(); ++tile) {
            if (!tile->shell)
                continue;
            if (window->isVisible()) {
                if (!tile->shell->isVisible()) {
                    restoreTile(tile.key(), *tile);
                    tile->shell->show();
                }
                setWindowAlwaysOnTop(tile->shell->winId(), alwaysOnTop());
            } else {
                tile->shell->hide();
            }
        }
    }

    QWidget *makeFocus()
    {
        auto *content = new QWidget;
        auto *layout = column(content, {}, 8);
        auto *heading = row(nullptr, 8);
        heading->addWidget(textLabel(QStringLiteral("Focus timer"), 12, theme.foreground, QFont::DemiBold));
        heading->addStretch();
        focusReadout = textLabel({}, 12, theme.subtle, QFont::DemiBold);
        heading->addWidget(focusReadout);
        layout->addLayout(heading);
        focusSlider = new LevelSlider(theme);
        focusSlider->setAccessibleName(QStringLiteral("Focus timer remaining seconds"));
        focusSlider->setRange(0, focusDuration / 1000);
        focusSlider->setSingleStep(15);
        focusSlider->setPageStep(60);
        layout->addWidget(focusSlider);
        auto *actions = row(nullptr, 8);
        actions->addStretch();
        auto *reset = actionButton(QStringLiteral("Reset"));
        reset->setAccessibleName(QStringLiteral("Reset focus timer"));
        QObject::connect(reset, &QToolButton::clicked, window, [this] {
            stopFocus();
            focusRequiresStart = true;
            focusSelected = focusDuration;
            updateFocus();
        });
        actions->addWidget(reset);
        focusButton = actionButton(QStringLiteral("Start"));
        QObject::connect(focusButton, &QToolButton::clicked, window, [this] { toggleFocus(); });
        actions->addWidget(focusButton);
        layout->addLayout(actions);
        QObject::connect(focusSlider, &QSlider::sliderPressed, window, [this] {
            pauseFocus();
            updateFocus();
        });
        QObject::connect(focusSlider, &QSlider::valueChanged, window, [this](int seconds) {
            const bool running = focusClock.isValid();
            pauseFocus();
            focusSelected = qint64(seconds) * 1000;
            if (running) {
                if (seconds > 0)
                    startFocus();
                else
                    stopFocus();
            }
            updateFocus();
        });
        QObject::connect(focusSlider, &QSlider::sliderReleased, window, [this] {
            focusSelected = qint64(focusSlider->value()) * 1000;
            if (focusSelected > 0 && !focusRequiresStart)
                startFocus();
            else
                stopFocus();
            updateFocus();
            if (dismissOnLeave() && !window->underMouse())
                closeDelay.start();
        });
        return pinnable(QStringLiteral("focus"), QStringLiteral("Focus timer"), content, heading);
    }

    QWidget *makeWeather()
    {
        auto *card = new Surface(theme.card, 16, theme.cardOutline);
        auto *layout = column(card, QMargins(13, 10, 13, 10), 7);
        auto *heading = row(nullptr, 6);
        heading->addWidget(assetLabel(asset(theme, QStringLiteral("WeatherIcon"))));
        heading->addWidget(textLabel(QStringLiteral("Weather"), 12, theme.foreground, QFont::Bold));
        heading->addStretch();
        weatherCity = actionButton(QStringLiteral("Choose city"));
        weatherCity->setAccessibleName(QStringLiteral("Weather location"));
        weatherCity->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        weatherCity->setMaximumWidth(125);
        QObject::connect(weatherCity, &QToolButton::clicked, window, [this] { weather.chooseCity(); });
        heading->addWidget(weatherCity);
        layout->addLayout(heading);
        weatherSummary = textLabel({}, 11, theme.subtle);
        weatherSummary->setWordWrap(true);
        layout->addWidget(weatherSummary);
        weatherHours = new QWidget(card);
        auto *strip = row(weatherHours, 4);
        weatherHours->setAccessibleName(QStringLiteral("Next four hours"));
        for (auto &hour : weatherHourTiles) {
            hour.card = new QWidget;
            auto *content = column(hour.card, QMargins(3, 3, 3, 3), 2);
            hour.time = textLabel({}, 9, theme.subtle, QFont::DemiBold);
            hour.temperature = textLabel({}, 11, theme.foreground, QFont::Bold);
            for (auto *label : {hour.time, hour.temperature}) {
                label->setAlignment(Qt::AlignCenter);
                content->addWidget(label);
            }
            strip->addWidget(hour.card, 1);
        }
        layout->addWidget(weatherHours);
        updateWeather();
        return card;
    }

    void updateWeather()
    {
        if (!weatherCity || !weatherSummary)
            return;
        const auto location = weather.place();
        const auto name = location.section(u',', 0, 0);
        weatherCity->setText(location.isEmpty() ? QStringLiteral("Choose city")
            : weatherCity->fontMetrics().elidedText(name, Qt::ElideRight, 106));
        weatherCity->setToolTip(location.isEmpty() ? QStringLiteral("Choose a city") : location);
        weatherSummary->setText(weather.summary());
        weatherSummary->setToolTip(QStringLiteral("Forecast by Open-Meteo"));
        if (!weatherHours)
            return;
        const auto &hours = weather.hourly();
        weatherHours->setVisible(option(QStringLiteral("WeatherHourly"), true).toBool() && !hours.isEmpty());
        for (int i = 0; i < Weather::hourCount; ++i) {
            const auto &tile = weatherHourTiles[i];
            if (i >= hours.size()) {
                tile.card->hide();
                continue;
            }
            const auto &hour = hours[i];
            tile.card->show();
            tile.time->setText(hour.localTime.toString(QStringLiteral("HH:mm")));
            tile.temperature->setText(QStringLiteral("%1°").arg(hour.temperature));
            tile.card->setToolTip(hour.rainChance >= 0 ? QStringLiteral("%1% chance of precipitation").arg(hour.rainChance)
                                                      : QString());
        }
    }

    QWidget *weatherHoursToggle()
    {
        return settingsToggle(QStringLiteral("Hourly weather"), {}, {}, QStringLiteral("EnabledSwitch"),
                              QStringLiteral("WeatherHourly"), [this] {
            updateWeather();
            arrangeModules();
            place();
        });
    }

    QWidget *makeLyricsPanelCard()
    {
        auto *card = new Surface(theme.card, 16, theme.cardOutline);
        auto *layout = column(card, QMargins(13, 10, 13, 10), 7);
        auto *heading = row();
        heading->addWidget(textLabel(QStringLiteral("Desktop lyrics"), 12, theme.foreground, QFont::Bold));
        heading->addStretch();
        auto *open = actionButton(QStringLiteral("Settings"));
        open->setAccessibleName(QStringLiteral("Open desktop lyrics settings"));
        heading->addWidget(open);
        layout->addLayout(heading);
        auto *action = desktopLyrics ? desktopLyrics->settingsControls().status : nullptr;
        auto *status = textLabel(action ? action->text() : QStringLiteral("Desktop lyrics unavailable"), 11, theme.subtle);
        status->setWordWrap(true);
        layout->addWidget(status);
        if (action) {
            QObject::connect(action, &QAction::changed, status, [action, status] { status->setText(action->text()); });
        }
        QObject::connect(open, &QToolButton::clicked, window, [this] {
            changeView(View::Settings);
            if (preferences) {
                if (auto *card = preferences->findChild<QWidget *>(QStringLiteral("DesktopLyricsSettings")))
                    preferences->ensureWidgetVisible(card, 0, 14);
            }
        });
        return card;
    }

    QToolButton *choiceButton(const QString &title, const QStringList &labels, int current,
                              std::function<void(int)> choose)
    {
        auto *button = actionButton(labels.value(current, labels.first()));
        button->setAccessibleName(title);
        QObject::connect(button, &QToolButton::clicked, button, [this, button, title, labels, choose] {
            auto *popup = makeSelector(button, title);
            if (!popup)
                return;
            auto *list = popup->addList(int(labels.size()), 6);
            for (int i = 0; i < labels.size(); ++i) {
                popup->addChoice(list, labels[i], [button, choose, labels, i] {
                    button->setText(labels[i]);
                    choose(i);
                }, labels[i] == button->text());
            }
            popup->open(225, Qt::AlignRight);
        });
        return button;
    }

    struct BrowseOptions {
        int filter = 0;
        int sort = 0;
    } pluginsView, widgetsView;

    template<class Entries, class Rank>
    void browseControls(QVBoxLayout *layout, Entries &entries, bool widgets, Rank rank)
    {
        auto &viewOptions = widgets ? widgetsView : pluginsView;
        const auto noun = widgets ? QStringLiteral("widgets") : QStringLiteral("plugins");
        QStringList filters{QStringLiteral("Default"), QStringLiteral("All"),
            widgets ? QStringLiteral("Active") : QStringLiteral("Installed"),
            widgets ? QStringLiteral("Available") : QStringLiteral("Not installed")};
        if (!widgets)
            filters << QStringLiteral("Enabled") << QStringLiteral("Disabled");
        auto *bar = row(nullptr, 8);
        bar->addWidget(choiceButton(QStringLiteral("Filter %1 by status").arg(noun), filters,
            viewOptions.filter, [this, widgets](int index) {
                (widgets ? widgetsView : pluginsView).filter = index;
                refreshSettingsPage();
            }));
        bar->addWidget(choiceButton(QStringLiteral("Sort %1").arg(noun),
            {QStringLiteral("Sort"), QStringLiteral("Name A–Z"), QStringLiteral("Name Z–A"), QStringLiteral("Status")},
            viewOptions.sort, [this, widgets](int index) {
                (widgets ? widgetsView : pluginsView).sort = index;
                refreshSettingsPage();
            }));
        bar->addStretch();
        layout->insertLayout(1, bar);
        const int filter = viewOptions.filter;
        entries.removeIf([&](const auto &item) {
            const int status = rank(item.id); // enabled, disabled, available
            return (filter == 2 && status == 2) || (filter == 3 && status != 2)
                || (filter == 4 && status != 0) || (filter == 5 && status != 1);
        });
        if (viewOptions.sort)
            std::stable_sort(entries.begin(), entries.end(), [&](const auto &a, const auto &b) {
                if (viewOptions.sort == 3 && rank(a.id) != rank(b.id))
                    return rank(a.id) < rank(b.id);
                const int order = QString::compare(a.name, b.name, Qt::CaseInsensitive);
                return viewOptions.sort == 2 ? order > 0 : order < 0;
            });
    }

    DownloadEngine *downloads()
    {
        if (!pluginEnabled(downloadId))
            return nullptr;
        if (!engine) {
            const auto create = reinterpret_cast<CreateDownloader>(
                LocalPlugin::downloader().resolve("createWinLookDownloaderV1"));
            if (create)
                engine.reset(create(&settings));
            if (engine)
                watchMediaDownloads();
        }
        return engine.get();
    }

    void showMediaProgress(const MediaDownloadProgress &progress)
    {
        mediaReceiptTimer.stop();
        mediaPath.clear();
        mediaDownloading = true;
        const auto title = progress.title.isEmpty() ? QStringLiteral("YouTube Downloader") : progress.title;
        // WLPROG already includes speed, ETA and percentage in the phase.
        auto detail = progress.phase.isEmpty() ? QStringLiteral("Connecting…") : progress.phase;
        if (!progress.postProcessing && progress.percent >= 0 && !detail.contains(u'%'))
            detail += QStringLiteral(" · %1%").arg(progress.percent);
        if (mediaTitle == title && mediaDetail == detail && mediaPercent == progress.percent)
            return;
        mediaTitle = title;
        mediaDetail = detail;
        mediaPercent = progress.postProcessing ? -1 : progress.percent;
        updateCompactStatus();
    }

    void watchMediaDownloads()
    {
        // The card may be discarded while yt-dlp is running. Observe the engine
        // once per instance and let the main window own the notification.
        engine->observe(window, [this] {
            if (!engine)
                return;
            if (engine->downloading()) {
                showMediaProgress(engine->progress());
                return;
            }
            if (!mediaDownloading)
                return;
            // The engine clears progress immediately before updating history.
            QTimer::singleShot(0, window, [this] {
                if (!engine || !mediaDownloading || engine->downloading())
                    return;
                mediaDownloading = false;
                const auto history = engine->history();
                const auto error = engine->lastError();
                if (error.isEmpty() && !history.isEmpty() && history.first().completedAtMs >= mediaStarted &&
                    QFileInfo(history.first().filePath).isFile()) {
                    mediaPath = history.first().filePath;
                    mediaTitle = QStringLiteral("Download complete");
                    mediaDetail = QStringLiteral("Click to open · %1").arg(history.first().title);
                } else {
                    mediaTitle = QStringLiteral("YouTube Downloader");
                    mediaDetail = error.isEmpty() ? QStringLiteral("Download ended without a saved file") : error;
                }
                mediaReceiptTimer.start(9000);
                updateCompactStatus();
            });
        });
    }

    void fillDownloadLink(QLineEdit *field)
    {
        if (browser && engine) {
            const auto url = engine->videoUrl(browser->matching(playback).id);
            if (!url.isEmpty()) {
                field->setText(url);
                return;
            }
        }
        window->showStatus(QStringLiteral("No matching YouTube video. Paste a link instead."));
    }

    using DownloaderTool = YouTubeDownloader::Tool;
    using DownloaderPlan = QList<DownloaderTool>;

    void addDownloaderProgress(QVBoxLayout *card)
    {
        auto *label = static_cast<CrispLabel *>(textLabel(downloaderPillDetail, 11, theme.subtle));
        label->wrapToWidth();
        downloaderSetupLabel = label;
        card->addWidget(label);
        auto *bar = new QProgressBar;
        bar->setAccessibleName(QStringLiteral("YouTube Downloader setup progress"));
        bar->setFixedHeight(4);
        bar->setTextVisible(false);
        bar->setRange(0, downloaderPillPercent < 0 ? 0 : 100);
        bar->setValue(qMax(0, downloaderPillPercent));
        bar->setStyleSheet(primaryPill.miniProgress->styleSheet());
        downloaderSetupProgress = bar;
        card->addWidget(bar);
    }

    void setDownloaderProgress(const QString &title, const QString &detail, int percent)
    {
        downloaderPillTitle = title;
        downloaderPillDetail = detail;
        downloaderPillPercent = percent;
        updateCompactStatus();
    }

    void updateDownloaderStep(const QString &status, int percent)
    {
        if (!downloaderSetupActive || downloaderSetupQueue.isEmpty())
            return;
        const auto step = downloaderSetupTotal - downloaderSetupQueue.size() + 1;
        const auto name = downloaderToolName(downloaderSetupQueue.first());
        const auto detail = percent < 0 ? status :
            QStringLiteral("Downloading %1 · %2%").arg(name).arg(percent);
        setDownloaderProgress(QStringLiteral("YouTube Downloader · %1 of %2").arg(step).arg(downloaderSetupTotal),
                              detail, percent);
    }

    void cancelDownloaderSetup()
    {
        if (!downloaderSetupActive)
            return;
        downloaderSetupActive = false;
        if (downloaderInstaller)
            downloaderInstaller->cancelToolInstall();
        finishDownloaderSetup(QStringLiteral("Setup canceled. Completed tools are kept."));
    }

    YouTubeDownloader &downloadToolInstaller()
    {
        if (!downloaderInstaller) {
            downloaderInstaller = std::make_unique<YouTubeDownloader>(settings);
            QObject::connect(downloaderInstaller.get(), &YouTubeDownloader::stateChanged, window, [this] {
                if (!downloaderSetupActive)
                    return;
                updateDownloaderStep(downloaderInstaller->toolStatus(), downloaderInstaller->toolProgress());
                if (downloaderSetupLabel)
                    downloaderSetupLabel->setText(downloaderPillDetail);
                if (downloaderSetupProgress) {
                    const int percent = downloaderInstaller->toolProgress();
                    downloaderSetupProgress->setRange(0, percent < 0 ? 0 : 100);
                    downloaderSetupProgress->setValue(qMax(0, percent));
                }
            });
            QObject::connect(downloaderInstaller.get(), &YouTubeDownloader::toolInstallFinished, window,
                [this](bool ok, const QString &, const QString &message) {
                    if (!downloaderSetupActive || downloaderSetupQueue.isEmpty())
                        return;
                    const auto completed = downloaderSetupQueue.takeFirst();
                    if (!ok) {
                        finishDownloaderSetup(QStringLiteral("Setup stopped. %1").arg(message));
                        return;
                    }
                    if (completed == DownloaderTool::Ffmpeg &&
                        !YouTubeDownloader::hasFfprobe(downloaderInstaller->customFfmpegPath()) &&
                        !downloaderInstaller->customFfmpegPath().isEmpty()) {
                        // The confirmation discloses use of the managed pair in place of an incomplete custom path.
                        downloaderInstaller->setCustomFfmpegPath({});
                    }
                    QTimer::singleShot(0, window, [this] {
                        advanceDownloaderSetup();
                        if (downloaderSetupActive)
                            refreshSettingsPage();
                    });
                });
            QObject::connect(downloaderInstaller.get(), &YouTubeDownloader::toolInfoChanged, window, [this] {
                if (downloaderSetupActive)
                    return;
                for (const auto tool : YouTubeDownloader::allTools) {
                    if (auto *label = downloaderToolLabels[int(tool)].data()) {
                        const auto info = downloaderInstaller->toolInfo(tool);
                        label->setText(downloaderToolDetail(info));
                        label->setToolTip(QDir::toNativeSeparators(info.path));
                    }
                }
            });
        }
        return *downloaderInstaller;
    }

    static QString downloaderToolName(DownloaderTool tool)
    {
        switch (tool) {
        case DownloaderTool::YtDlp: return QStringLiteral("yt-dlp");
        case DownloaderTool::Ffmpeg: return QStringLiteral("FFmpeg");
        case DownloaderTool::Deno: return QStringLiteral("JavaScript runtime");
        }
        return {};
    }

    static QString downloaderToolDetail(const YouTubeDownloader::ToolInfo &info)
    {
        using Source = YouTubeDownloader::ToolSource;
        if (info.incomplete)
            return QStringLiteral("Incomplete · ffprobe.exe is missing next to ffmpeg.exe");
        if (info.source == Source::Missing)
            return QStringLiteral("Not installed");
        QStringList parts{info.runtimeName.isEmpty() ? QStringLiteral("Installed")
                                                     : QStringLiteral("%1 installed").arg(info.runtimeName)};
        if (!info.version.isEmpty())
            parts << QStringLiteral("Version %1").arg(info.version);
        parts << (info.source == Source::Managed ? QStringLiteral("Managed by WinLook")
            : info.source == Source::Custom ? QStringLiteral("Custom location")
            : QStringLiteral("Installed outside WinLook"));
        return parts.join(QStringLiteral(" · "));
    }

    bool confirmDownloaderSetup(const DownloaderPlan &plan, bool includePlugin)
    {
        if (plan.isEmpty())
            return true;
        QDialog dialog(window);
        dialog.setWindowTitle(QStringLiteral("YouTube Downloader setup"));
        dialog.setFixedWidth(400);
        dialog.setStyleSheet(QStringLiteral("QDialog { background: %1; }").arg(theme.shell.name()));
        auto *layout = column(&dialog, QMargins(18, 18, 18, 18), 11);
        layout->addWidget(textLabel(QStringLiteral("Download tools"), 17, theme.foreground, QFont::Bold));
        addPluginDescription(layout, includePlugin
            ? QStringLiteral("WinLook will install the YouTube Downloader plugin and download these missing tools:")
            : QStringLiteral("WinLook will download these missing tools:"), true);
        for (const auto tool : plan) {
            QString description;
            switch (tool) {
            case DownloaderTool::YtDlp:
                description = QStringLiteral("•  yt-dlp — downloads the video. From the yt-dlp GitHub project."); break;
            case DownloaderTool::Ffmpeg:
                description = QStringLiteral("•  FFmpeg and ffprobe — merge HD video with audio and make MP3s. From yt-dlp’s FFmpeg Builds."); break;
            case DownloaderTool::Deno:
                description = QStringLiteral("•  Deno — JavaScript runtime that unlocks YouTube formats. From its official GitHub project."); break;
            }
            addPluginDescription(layout, description, true);
        }
        if (plan.contains(DownloaderTool::Ffmpeg) && !downloadToolInstaller().customFfmpegPath().isEmpty())
            addPluginDescription(layout, QStringLiteral("WinLook will use its managed FFmpeg pair instead of the incomplete custom selection."), true);
        addPluginDescription(layout, QStringLiteral("Files are checked with SHA-256 and saved for your Windows account. No administrator access or PATH changes."), true);
        auto *actions = row(nullptr, 8);
        actions->addStretch();
        auto *cancel = actionButton(QStringLiteral("Cancel"));
        auto *install = actionButton(includePlugin ? QStringLiteral("Install plugin and tools") : QStringLiteral("Install tools"), true);
        actions->addWidget(cancel);
        actions->addWidget(install);
        layout->addLayout(actions);
        QObject::connect(cancel, &QToolButton::clicked, &dialog, &QDialog::reject);
        QObject::connect(install, &QToolButton::clicked, &dialog, &QDialog::accept);
        cancel->setFocus();
        return dialog.exec() == QDialog::Accepted;
    }

    void refreshDownloaderCard()
    {
        // The installed module has its own DownloadEngine instance. Rebuild the
        // visible download card so it discovers tools from the shared folder.
        if (panel && sectionVisible(DownloadSection) && pluginEnabled(downloadId)) {
            if (auto *old = sections[DownloadSection]) {
                old->hide();
                old->deleteLater();
            }
            sections[DownloadSection] = downloadCard();
            arrangeModules();
            place();
        }
    }

    void finishDownloaderSetup(const QString &message)
    {
        downloaderSetupActive = false;
        downloaderSetupReinstall = false;
        downloaderSetupQueue.clear();
        downloaderSetupStatus = message;
        setDownloaderProgress({}, {}, -1);
        if (view == View::Compact)
            window->showStatus(message);
        refreshSettingsPage();
        refreshDownloaderCard();
    }

    void advanceDownloaderSetup()
    {
        if (!downloaderSetupActive || downloadToolInstaller().toolBusy())
            return;
        auto &installer = downloadToolInstaller();
        // Recheck before each step; never install anything outside the approved list.
        const auto missing = installer.missingTools();
        if (!downloaderSetupReinstall) {
            while (!downloaderSetupQueue.isEmpty() && !missing.contains(downloaderSetupQueue.first()))
                downloaderSetupQueue.removeFirst();
        }
        if (downloaderSetupQueue.isEmpty()) {
            finishDownloaderSetup(!missing.isEmpty()
                ? QStringLiteral("Some tools are still missing. Review and retry setup.")
                : downloaderSetupReinstall ? QStringLiteral("Dependencies are up to date.")
                : QStringLiteral("All dependencies are installed. You’re ready to download."));
            return;
        }
        installer.installTool(downloaderSetupQueue.first());
    }

    void startDownloaderSetup(DownloaderPlan plan, bool reinstall = false)
    {
        if (plan.isEmpty() || downloaderSetupActive)
            return;
        if (engine && (engine->downloading() || engine->toolBusy())) {
            downloaderSetupStatus = QStringLiteral("Finish the current download or tool update, then retry setup.");
            refreshSettingsPage();
            return;
        }
        downloaderSetupTotal = int(plan.size());
        downloaderSetupQueue = std::move(plan);
        downloaderSetupReinstall = reinstall;
        downloaderSetupActive = true;
        downloaderSetupStatus.clear();
        refreshSettingsPage();
        refreshDownloaderCard();
        advanceDownloaderSetup();
    }

    bool downloaderToolsBlocked() const
    {
        return pluginActionBusy() || (engine && (engine->downloading() || engine->toolBusy()));
    }

    QWidget *downloaderChip(const QString &text, bool attention)
    {
        auto *chip = new Surface(attention ? theme.foreground : theme.hover, 9);
        auto *layout = row(chip, 0);
        layout->setContentsMargins(8, 2, 8, 2);
        layout->addWidget(textLabel(text, 10, attention ? theme.shell : theme.foreground, QFont::DemiBold));
        chip->setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        return chip;
    }

    void removeDownloaderTool(DownloaderTool tool)
    {
        if (downloaderToolsBlocked())
            return;
        downloaderSetupStatus = downloadToolInstaller().removeManagedTool(tool)
            ? QStringLiteral("%1 removed.").arg(downloaderToolName(tool))
            : QStringLiteral("Couldn’t remove %1. Close anything that’s using it and try again.").arg(downloaderToolName(tool));
        refreshSettingsPage();
        refreshDownloaderCard();
    }

    void addDownloaderToolRow(QVBoxLayout *group, DownloaderTool tool)
    {
        using Source = YouTubeDownloader::ToolSource;
        auto &installer = downloadToolInstaller();
        const auto info = installer.toolInfo(tool);
        const bool installed = info.source != Source::Missing;
        const bool blocked = downloaderToolsBlocked();

        auto *item = new Surface(theme.card, 14, theme.cardOutline);
        auto *layout = column(item, QMargins(12, 10, 12, 10), 5);
        auto *heading = row(nullptr, 8);
        QString title;
        QString purpose;
        switch (tool) {
        case DownloaderTool::YtDlp:
            title = QStringLiteral("yt-dlp");
            purpose = QStringLiteral("Required. Downloads the video and audio from YouTube.");
            break;
        case DownloaderTool::Ffmpeg:
            title = QStringLiteral("FFmpeg + ffprobe");
            purpose = QStringLiteral("Required. Merges HD video with its audio and converts MP3s.");
            break;
        case DownloaderTool::Deno:
            title = QStringLiteral("JavaScript runtime");
            purpose = QStringLiteral("Required. Unlocks YouTube formats. WinLook installs Deno, or uses Node.js or Bun if you have them.");
            break;
        }
        heading->addWidget(textLabel(title, 12, theme.foreground, QFont::DemiBold));
        heading->addStretch();
        const int queued = downloaderSetupActive ? int(downloaderSetupQueue.indexOf(tool)) : -1;
        heading->addWidget(downloaderChip(queued == 0 ? QStringLiteral("Installing")
            : queued > 0 ? QStringLiteral("Queued")
            : installed ? QStringLiteral("Installed")
            : info.incomplete ? QStringLiteral("Incomplete") : QStringLiteral("Missing"),
            !installed && queued < 0));
        layout->addLayout(heading);

        auto *purposeLabel = static_cast<CrispLabel *>(textLabel(purpose, 10, theme.subtle));
        purposeLabel->wrapToWidth();
        layout->addWidget(purposeLabel);
        auto *detail = static_cast<CrispLabel *>(textLabel(queued == 0 ? QStringLiteral("Installing now…")
            : queued > 0 ? QStringLiteral("Waiting to install…") : downloaderToolDetail(info), 11, theme.foreground));
        detail->wrapToWidth();
        detail->setToolTip(QDir::toNativeSeparators(info.path));
        downloaderToolLabels[int(tool)] = detail;
        layout->addWidget(detail);

        auto *actions = row(nullptr, 6);
        const auto add = [&](const QString &label, bool primary, auto onClick) {
            auto *button = actionButton(label, primary);
            button->setEnabled(!blocked);
            actions->addWidget(button);
            QObject::connect(button, &QToolButton::clicked, window, onClick);
        };
        if (!installed) {
            add(QStringLiteral("Install"), true, [this, tool] {
                if (!downloaderToolsBlocked())
                    startDownloaderSetup({tool}, true);
            });
        } else if (info.source == Source::Managed) {
            add(tool == DownloaderTool::YtDlp ? QStringLiteral("Update") : QStringLiteral("Reinstall"), false, [this, tool] {
                if (!downloaderToolsBlocked())
                    startDownloaderSetup({tool}, true);
            });
            add(QStringLiteral("Remove"), false, [this, tool] { removeDownloaderTool(tool); });
        }
        if (installed) {
            auto *show = actionButton(QStringLiteral("Show file"), false, true);
            actions->addWidget(show);
            QObject::connect(show, &QToolButton::clicked, window, [path = info.path] {
                QProcess::startDetached(QStringLiteral("explorer.exe"),
                    {QStringLiteral("/select,"), QDir::toNativeSeparators(path)});
            });
        }
        actions->addStretch();
        layout->addLayout(actions);
        if (installed && info.source != Source::Managed)
            detail->setToolTip(QStringLiteral("%1\nInstalled outside WinLook. Update or remove it with the app that installed it.")
                .arg(QDir::toNativeSeparators(info.path)));
        group->addWidget(item);
    }

    void addDownloaderDependencies(QVBoxLayout *cards)
    {
        auto &installer = downloadToolInstaller();
        auto *group = settingsGroup(cards, QStringLiteral("Dependencies"),
            QStringLiteral("Downloaded from official GitHub releases, verified with SHA-256, and kept in your user folder. "
                           "No administrator access or PATH changes."), true);
        const auto missing = installer.missingTools();
        bool anyManaged = false;
        for (const auto tool : YouTubeDownloader::allTools)
            anyManaged = anyManaged || installer.toolInfo(tool).source == YouTubeDownloader::ToolSource::Managed;

        if (downloaderSetupActive) {
            addDownloaderProgress(group);
            auto *cancel = actionButton(QStringLiteral("Cancel"));
            group->addWidget(cancel, 0, Qt::AlignLeft);
            QObject::connect(cancel, &QToolButton::clicked, window, [this] {
                cancelDownloaderSetup();
            });
        } else {
            const int toolCount = int(std::size(YouTubeDownloader::allTools));
            auto *summary = static_cast<CrispLabel *>(textLabel(missing.isEmpty()
                ? QStringLiteral("All %1 dependencies are installed. You’re ready to download.").arg(toolCount)
                : QStringLiteral("%1 of %2 installed. Install the missing %3 to start downloading.")
                    .arg(toolCount - missing.size()).arg(toolCount)
                    .arg(missing.size() == 1 ? QStringLiteral("tool") : QStringLiteral("tools")),
                12, theme.foreground, QFont::DemiBold));
            summary->wrapToWidth();
            group->addWidget(summary);
            if (!downloaderSetupStatus.isEmpty())
                addPluginDescription(group, downloaderSetupStatus, true);
            auto *actions = row(nullptr, 6);
            const bool blocked = downloaderToolsBlocked();
            if (!missing.isEmpty()) {
                auto *all = actionButton(QStringLiteral("Install all missing (%1)").arg(missing.size()), true);
                all->setEnabled(!blocked);
                actions->addWidget(all);
                QObject::connect(all, &QToolButton::clicked, window, [this] {
                    if (!downloaderToolsBlocked())
                        startDownloaderSetup(downloadToolInstaller().missingTools());
                });
            }
            if (anyManaged) {
                auto *update = actionButton(QStringLiteral("Update all"));
                update->setToolTip(QStringLiteral("Download the latest version of every tool WinLook manages."));
                update->setEnabled(!blocked);
                actions->addWidget(update);
                QObject::connect(update, &QToolButton::clicked, window, [this] {
                    if (downloaderToolsBlocked())
                        return;
                    DownloaderPlan plan;
                    for (const auto tool : YouTubeDownloader::allTools) {
                        const auto source = downloadToolInstaller().toolInfo(tool).source;
                        if (source == YouTubeDownloader::ToolSource::Managed || source == YouTubeDownloader::ToolSource::Missing)
                            plan.append(tool);
                    }
                    startDownloaderSetup(plan, true);
                });
                auto *removeAll = actionButton(QStringLiteral("Remove all"), false, true);
                removeAll->setToolTip(QStringLiteral("Delete every tool WinLook installed. Tools installed by other apps are kept."));
                removeAll->setEnabled(!blocked);
                actions->addWidget(removeAll);
                QObject::connect(removeAll, &QToolButton::clicked, window, [this] {
                    if (downloaderToolsBlocked())
                        return;
                    downloaderSetupStatus = downloadToolInstaller().removeManagedTools()
                        ? QStringLiteral("Removed every tool WinLook installed.")
                        : QStringLiteral("Some tools couldn’t be removed. Close anything that’s using them and try again.");
                    refreshSettingsPage();
                    refreshDownloaderCard();
                });
            }
            actions->addStretch();
            group->addLayout(actions);
        }
        for (const auto tool : YouTubeDownloader::allTools)
            addDownloaderToolRow(group, tool);
    }

    void addDownloadControls(QVBoxLayout *card, DownloadEngine *api)
    {
        auto *link = settingsField(downloadLink, QStringLiteral("Paste a YouTube link"));
        link->setObjectName(QStringLiteral("DownloadLink"));
        card->addWidget(link);
        if (card->parentWidget()->objectName() == QStringLiteral("YouTubeDownloaderCard"))
            panelDownloadLink = link;
        QObject::connect(link, &QLineEdit::textChanged, link, [this, link](const QString &url) {
            downloadLink = url;
            if (panelDownloadLink && panelDownloadLink != link)
                panelDownloadLink->setText(url);
        });
        auto *choices = row(nullptr, 6);
        auto *current = actionButton(QStringLiteral("Current video"));
        choices->addWidget(current);
        QObject::connect(current, &QToolButton::clicked, link, [this, link] { fillDownloadLink(link); });
        const QStringList formats{QStringLiteral("Best MP4"), QStringLiteral("1080p"), QStringLiteral("720p"),
            QStringLiteral("480p"), QStringLiteral("MP3 128"), QStringLiteral("MP3 192"),
            QStringLiteral("MP3 256"), QStringLiteral("MP3 320")};
        const auto selected = api->defaultFormat() == MediaDownloadFormat::AudioMp3
            ? QStringLiteral("MP3 %1").arg(api->defaultAudioBitrate()) : api->defaultVideoQuality();
        auto *format = choiceButton(QStringLiteral("Video quality or MP3 bitrate"), formats,
            qMax(0, int(formats.indexOf(selected))), [api, formats](int i) {
                api->setDefaultFormat(i < 4 ? MediaDownloadFormat::VideoMp4 : MediaDownloadFormat::AudioMp3);
                if (i >= 4)
                    api->setDefaultAudioBitrate(formats[i].right(3).toInt());
                else
                    api->setDefaultVideoQuality(i ? formats[i] : QStringLiteral("best"));
            });
        choices->addWidget(format);
        choices->addStretch();
        card->addLayout(choices);
        auto *status = textLabel({}, 11, theme.subtle);
        status->setWordWrap(true);
        card->addWidget(status);
        auto *progress = new QProgressBar;
        progress->setFixedHeight(4);
        progress->setTextVisible(false);
        progress->setStyleSheet(QStringLiteral("QProgressBar{border:0;border-radius:2px;background:%1;}"
            "QProgressBar::chunk{border-radius:2px;background:%2;}").arg(theme.track.name(), theme.foreground.name()));
        card->addWidget(progress);
        auto *actions = row(nullptr, 6);
        auto *go = actionButton(QStringLiteral("Download"), true);
        auto *folder = actionButton(QStringLiteral("Open folder"));
        actions->addWidget(go);
        actions->addWidget(folder);
        actions->addStretch();
        card->addLayout(actions);
        const auto refresh = [this, api, status, progress, go, link, current, format, formats] {
            const auto quality = api->defaultVideoQuality();
            format->setText(api->defaultFormat() == MediaDownloadFormat::AudioMp3 ?
                QStringLiteral("MP3 %1").arg(api->defaultAudioBitrate()) :
                quality == QStringLiteral("best") ? formats.first() : quality);
            const auto &p = api->progress();
            const bool busy = api->downloading() || api->toolBusy() || downloaderSetupActive;
            const auto missing = downloadToolInstaller().missingTools();
            go->setEnabled(!downloaderSetupActive);
            format->setEnabled(!busy);
            current->setEnabled(!busy);
            link->setEnabled(!busy);
            const int percent = downloaderSetupActive ? downloadToolInstaller().toolProgress()
                : api->toolBusy() ? api->toolProgress() : p.percent;
            progress->setVisible(busy);
            progress->setRange(0, percent < 0 ? 0 : 100);
            progress->setValue(qMax(0, percent));
            QString message;
            if (downloaderSetupActive)
                message = downloadToolInstaller().toolStatus();
            else if (api->toolBusy())
                message = api->toolStatus();
            else if (api->downloading())
                message = QStringLiteral("%1  %2  %3  %4").arg(p.phase, percent < 0 ? QString{} :
                    QString::number(percent) + u'%', p.speed, p.eta.isEmpty() ? QString{} : QStringLiteral("ETA ") + p.eta);
            else if (!missing.isEmpty()) {
                QStringList names;
                for (const auto tool : missing)
                    names << downloaderToolName(tool);
                message = QStringLiteral("Missing %1. Select Set up downloader to install everything in one step.")
                    .arg(names.join(QStringLiteral(", ")));
            } else if (!api->lastError().isEmpty())
                message = api->lastError();
            else if (const auto history = api->history(); !history.isEmpty())
                message = QStringLiteral("Saved · ") + history.first().title.left(65);
            status->setVisible(!message.isEmpty());
            status->setText(message.left(180));
            go->setText(downloaderSetupActive ? QStringLiteral("Setting up…") : busy ? QStringLiteral("Cancel")
                : !missing.isEmpty() ? QStringLiteral("Set up downloader") : QStringLiteral("Download"));
            queuePageLayout();
        };
        api->observe(go, refresh);
        QObject::connect(&downloadToolInstaller(), &YouTubeDownloader::stateChanged, go, refresh);
        refresh();
        QObject::connect(folder, &QToolButton::clicked, folder, [api] {
            if (QDir().mkpath(api->saveFolder()))
                QDesktopServices::openUrl(QUrl::fromLocalFile(api->saveFolder()));
        });
        QObject::connect(go, &QToolButton::clicked, go, [this, api, link] {
            if (downloaderSetupActive)
                return;
            if (api->toolBusy())
                return api->cancelToolInstall();
            if (api->downloading())
                return api->cancelDownload();
            if (const auto plan = downloadToolInstaller().missingTools(); !plan.isEmpty()) {
                if (!downloaderToolsBlocked() && confirmDownloaderSetup(plan, false))
                    startDownloaderSetup(plan);
                return;
            }
            MediaDownloadRequest request;
            request.url = link->text().trimmed();
            request.format = api->defaultFormat();
            request.videoQuality = api->defaultVideoQuality();
            request.audioBitrateKbps = api->defaultAudioBitrate();
            request.outputFolder = api->saveFolder();
            request.embedMetadata = api->embedMetadata();
            request.allowPlaylist = api->allowPlaylist();
            mediaStarted = QDateTime::currentMSecsSinceEpoch();
            if (!api->startDownload(request) && !api->lastError().isEmpty())
                window->showStatus(api->lastError());
        });
    }

    QWidget *downloadCard()
    {
        auto *surface = new Surface(theme.card, 16, theme.cardOutline);
        surface->setObjectName(QStringLiteral("YouTubeDownloaderCard"));
        auto *card = column(surface, QMargins(13, 10, 13, 10), 8);
        card->addWidget(textLabel(QStringLiteral("YouTube Downloader"), 12, theme.foreground, QFont::Bold));
        if (auto *api = downloads())
            addDownloadControls(card, api);
        else
            addPluginDescription(card, QStringLiteral("Enable the downloader in Plugins."));
        return surface;
    }

    void downloadPreferences(QVBoxLayout *layout, DownloadEngine *api)
    {
        auto *tools = settingsGroup(layout, QStringLiteral("Download"),
            QStringLiteral("Public videos only. No browser cookies are read. Use only for content you have permission to save."), true);
        addDownloadControls(tools, api);
        auto *folder = actionButton(QStringLiteral("Change save folder…"));
        folder->setToolTip(api->saveFolder());
        QObject::connect(folder, &QToolButton::clicked, folder, [this, api] {
            const auto path = QFileDialog::getExistingDirectory(window, QStringLiteral("Save downloads"), api->saveFolder());
            if (!path.isEmpty()) {
                api->setSaveFolder(path);
                refreshSettingsPage();
            }
        });
        tools->addWidget(folder, 0, Qt::AlignLeft);
        tools->addWidget(settingsToggle(QStringLiteral("Embed metadata"), {}, {}, QStringLiteral("EnabledSwitch"),
            api->embedMetadata(), [api](bool value) { api->setEmbedMetadata(value); return true; }));
        tools->addWidget(settingsToggle(QStringLiteral("Allow playlists"), QStringLiteral("May save multiple files"),
            {}, QStringLiteral("EnabledSwitch"), api->allowPlaylist(), [api](bool value) {
                api->setAllowPlaylist(value);
                return true;
            }));
        const auto records = api->history();
        if (!records.isEmpty()) {
            auto *history = settingsGroup(layout, QStringLiteral("Recent downloads"), {});
            for (const auto &record : records)
                addPluginDescription(history, record.title.left(120));
            auto *clear = actionButton(QStringLiteral("Clear history"));
            history->addWidget(clear);
            QObject::connect(clear, &QToolButton::clicked, clear, [this, api] {
                api->clearHistory();
                refreshSettingsPage();
            });
        }
    }

    QWidget *makeChromePanelCard()
    {
        auto *card = new Surface(theme.card, 16, theme.cardOutline);
        auto *layout = column(card, QMargins(13, 10, 13, 10), 7);
        layout->addWidget(textLabel(QStringLiteral("Chrome companion"), 12, theme.foreground, QFont::Bold));
        auto *actions = row(nullptr, 6);
        auto *folder = actionButton(QStringLiteral("Open folder"));
        auto *key = actionButton(QStringLiteral("Copy pairing key"));
        actions->addWidget(folder);
        actions->addWidget(key);
        actions->addStretch();
        layout->addLayout(actions);
        QObject::connect(folder, &QToolButton::clicked, window, &ControlCenter::chromeCompanionFolderRequested);
        QObject::connect(key, &QToolButton::clicked, window, &ControlCenter::chromeCompanionKeyRequested);
        return card;
    }

    QWidget *makeLevel(const QString &name, const QString &icon, LevelRow &level, bool isVolume)
    {
        auto *widget = new QWidget;
        auto *layout = column(widget, {}, 10);
        auto *caption = row(nullptr, 6);
        caption->addWidget(textLabel(name, 11, theme.foreground, QFont::DemiBold));
        caption->addStretch();
        level.readout = textLabel(QStringLiteral("—"), 10, theme.subtle, QFont::DemiBold);
        const auto metrics = level.readout->fontMetrics();
        level.readout->setFixedWidth(qMax(metrics.horizontalAdvance(QStringLiteral("100%")),
                                         metrics.horizontalAdvance(QStringLiteral("Unavailable"))));
        level.readout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        caption->addWidget(level.readout);
        layout->addLayout(caption);
        auto *line = row(nullptr, 13);
        if (isVolume) {
            auto *mute = iconButton(QStringLiteral("Choose audio output"), icon, 19);
            line->addWidget(mute);
            QObject::connect(mute, &QAbstractButton::clicked, window, [this, mute] { requestAudioMenu(mute); });
        } else {
            line->addWidget(assetLabel(asset(theme, icon)), 0, Qt::AlignVCenter);
        }
        level.slider = new LevelSlider(theme);
        level.slider->setAccessibleName(name);
        line->addWidget(level.slider, 1);
        layout->addLayout(line);
        if (isVolume) {
            auto *deviceLine = row();
            outputButton = actionButton(QStringLiteral("Audio output"));
            outputButton->setAccessibleName(QStringLiteral("Choose audio output"));
            QObject::connect(outputButton, &QToolButton::clicked, window, [this] { requestAudioMenu(outputButton); });
            deviceLine->addWidget(outputButton);
            deviceLine->addStretch();
            layout->addLayout(deviceLine);
        }
        return pinnable(isVolume ? QStringLiteral("volume") : level.pinId, name, widget, caption,
                        caption->count() - 1);
    }

    void requestAudioMenu(QWidget *anchor)
    {
        audioMenuAnchor = anchor;
        emit window->audioOutputsRequested();
    }

    void showAudioDeviceMenu(const QVector<AudioEndpoint> &devices, bool input)
    {
        auto &pending = input ? microphoneMenuAnchor : audioMenuAnchor;
        auto *anchor = pending.data();
        pending.clear();
        if (!anchor || !anchor->isVisible())
            return;
        auto *popup = makeSelector(anchor, input ? QStringLiteral("Microphone input") : QStringLiteral("Audio output"));
        if (!popup)
            return;
        auto *list = popup->addList(int(devices.size()), 6);
        const auto icon = asset(theme, input ? QStringLiteral("Microphone") : QStringLiteral("VolumeIcon"));
        for (const auto &device : devices) {
            std::function<void()> select;
            if (!device.current) {
                select = [this, id = device.id, input] {
                    if (input)
                        emit window->audioInputSelected(id);
                    else
                        emit window->audioOutputSelected(id);
                };
            }
            popup->addChoice(list, device.name, std::move(select), device.current, {}, icon);
        }
        if (devices.isEmpty())
            popup->addChoice(list, input ? QStringLiteral("No active microphones") : QStringLiteral("No active audio outputs"));
        std::function<void()> toggleMute;
        if (input ? system.microphoneMuted >= 0 : system.volume >= 0) {
            toggleMute = [this, input] {
                if (input)
                    emit window->microphoneMuteRequested();
                else
                    emit window->muteRequested();
            };
        }
        const bool muted = input ? system.microphoneMuted == 1 : system.muted;
        popup->addFooter(muted ? QStringLiteral("Unmute") : QStringLiteral("Mute"),
                         std::move(toggleMute), QStringLiteral("Sound settings"), [] {
                             QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:sound")));
                         });
        popup->open(320);
    }

    SelectorPopup *makeSelector(QWidget *anchor, const QString &title, const QString &detail = {})
    {
        if (selector) {
            const bool sameButton = selector->isVisible() && selector->isAnchoredTo(anchor);
            selector->close();
            if (sameButton)
                return nullptr;
        }
        auto *popup = new SelectorPopup(window, anchor, theme, title, detail);
        selector = popup;
        popup->installEventFilter(window);
        closeDelay.stop();
        popup->dismissed = [this, popup] {
            if (selector != popup)
                return;
            selector.clear();
            if (dismissOnLeave() && !window->underMouse())
                closeDelay.start();
        };
        popup->outsidePressed = [this](const QPoint &global) {
            if (dismissOnOutsideClick() && !paintedShell().contains(window->mapFromGlobal(global)))
                changeView(View::Compact);
        };
        return popup;
    }

    void setLevel(LevelRow &level, int percent)
    {
        const QSignalBlocker block(level.slider);
        level.slider->setEnabled(percent >= 0);
        if (percent >= 0)
            level.slider->setValue(percent);
        level.readout->setText(percent < 0 ? QStringLiteral("Unavailable") : QStringLiteral("%1%").arg(percent));
    }

    QWidget *makeVolume()
    {
        volume = {};
        auto *widget = makeLevel(QStringLiteral("Volume"), QStringLiteral("VolumeIcon"), volume, true);
        volume.slider->setEnabled(false);
        QObject::connect(volume.slider, &QSlider::valueChanged, window, [this](int value) {
            volume.readout->setText(QStringLiteral("%1%").arg(value));
            requestVolume(value);
        });
        return widget;
    }

    void requestVolume(int value)
    {
        if (volume.awaiting < 0) {
            volume.awaiting = value;
            emit window->volumeRequested(value);
        }
    }

    void requestBrightness(const QString &id, int value)
    {
        auto found = brightnessRows.find(id);
        if (found == brightnessRows.end() || found->awaiting >= 0)
            return;
        found->awaiting = value;
        emit window->brightnessRequested(id, value);
    }

    void arrangeDisplays()
    {
        if (!panel)
            return;
        for (const auto &row : std::as_const(brightnessRows))
            removeTile(row.pinId);
        clearLayout(displayLayout);
        brightnessRows.clear();
        for (int i = 0; i < displays.size(); ++i) {
            const auto &monitor = displays[i];
            const auto id = QStringLiteral("brightness/") + monitor.id;
            const bool pinned = option(pinKey(id) + QStringLiteral("/Enabled"), false).toBool();
            if (!pinned && !option(displayKey(monitor.id), true).toBool())
                continue;
            const auto title = QStringLiteral("Monitor %1 · %2").arg(i + 1).arg(monitor.name);
            LevelRow level;
            level.pinId = id;
            auto *widget = makeLevel(title, QStringLiteral("BrightnessIcon"), level, false);
            displayLayout->addWidget(widget);
            if (monitor.software) {
                level.slider->setMinimum(30);
                level.slider->setToolTip(QStringLiteral("Software dimming"));
                level.slider->setAccessibleName(title + QStringLiteral(" · Software dimming"));
                auto *message = textLabel(QStringLiteral("Software dimming"), 10, theme.subtle);
                static_cast<QVBoxLayout *>(tiles.value(id).content->layout())->insertWidget(1, message);
            } else if (monitor.percent < 0) {
                level.slider->setToolTip(QStringLiteral("Windows could not read this display’s hardware brightness."));
            }
            setLevel(level, monitor.percent);
            brightnessRows.insert(monitor.id, level);
            QObject::connect(level.slider, &QSlider::valueChanged, window,
                         [this, level, id = monitor.id, software = monitor.software](int value) {
                level.readout->setText(QStringLiteral("%1%").arg(value));
                if (software) {
                    dimming.setDim(id, value);
                    storeDisplayLevel(id, value);
                } else {
                    requestBrightness(id, value);
                }
            });
        }
        arrangeModules();
    }

    QWidget *makeFooter()
    {
        auto *widget = new QWidget;
        auto *layout = column(widget, {}, 8);
        auto *line = new QWidget;
        line->setFixedHeight(1);
        line->setStyleSheet(QStringLiteral("background: %1;").arg(theme.dark ? QStringLiteral("#373739") : QStringLiteral("#deded9")));
        layout->addWidget(line);
        auto *actions = row();
        batteryGroup = new QWidget;
        auto *charge = row(batteryGroup, 6);
        charge->addWidget(assetLabel(asset(theme, QStringLiteral("Battery"))));
        battery = textLabel({}, 10, theme.subtle, QFont::DemiBold);
        charge->addWidget(battery);
        actions->addWidget(batteryGroup);
        actions->addStretch();
        auto *button = new MotionButton(theme, QStringLiteral("All settings"), QSize(100, 25),
                                        asset(theme, QStringLiteral("Settings")), Qt::transparent, theme.subtle, 10);
        button->setCaption(QStringLiteral("All settings"), 10);
        actions->addWidget(button);
        QObject::connect(button, &QAbstractButton::clicked, window, [this] { changeView(View::Settings); });
        layout->addLayout(actions);
        return widget;
    }

    bool pillShowsUpdatedWelcome() const
    {
        return !installedRelease.version.isEmpty() && updateStatus.isEmpty() &&
            offeredRelease.version.isEmpty() && activeTransfer.isEmpty() && incomingOffer.isEmpty();
    }

    QString updatedWelcomeTitle() const
    {
        return QStringLiteral("Welcome to WinLook %1").arg(installedRelease.version);
    }

    void buildUpdateCard(QVBoxLayout *parent, UpdateCard &card)
    {
        auto *surface = new Surface(theme.card, 20);
        card.root = surface;
        auto *layout = column(surface, QMargins(18, 14, 16, 14), 10);
        card.title = textLabel({}, 16, theme.foreground, QFont::Bold);
        layout->addWidget(card.title);
        auto *actions = row(nullptr, 8);
        card.install = actionButton(QStringLiteral("Install update"), true);
        card.cancel = actionButton(QStringLiteral("Cancel download"));
        card.details = actionButton(QStringLiteral("Full release notes"));
        card.done = actionButton(QStringLiteral("Done"), true);
        for (auto *button : {card.install, card.cancel, card.done, card.details})
            actions->addWidget(button);
        actions->addStretch();
        QObject::connect(card.install, &QToolButton::clicked, window, [this] {
            if (installUpdate && installUpdate->isVisible() && installUpdate->isEnabled())
                installUpdate->trigger();
        });
        QObject::connect(card.cancel, &QToolButton::clicked, window, [this] {
            if (cancelUpdateDownload && cancelUpdateDownload->isVisible())
                cancelUpdateDownload->trigger();
        });
        QObject::connect(card.details, &QToolButton::clicked, window, [this] {
            const auto &release = offeredRelease.version.isEmpty() ? installedRelease : offeredRelease;
            if (!release.page.isEmpty())
                QDesktopServices::openUrl(release.page);
        });
        QObject::connect(card.done, &QToolButton::clicked, window, [this] {
            installedRelease = {};
            installedNotes.clear();
            refreshUpdateCards();
            updateCompactStatus();
            place();
        });
        if (unsignedUpdates) {
            card.approval = settingsToggle(unsignedUpdates->text(), QStringLiteral("Require the GitHub checksum"),
                {}, QStringLiteral("EnabledSwitch"), unsignedUpdates->isChecked(), [this](bool checked) {
                    unsignedUpdates->setChecked(checked);
                    return true;
                });
            auto *toggle = card.approval->findChild<QAbstractButton *>();
            QObject::connect(unsignedUpdates, &QAction::toggled, toggle, &QAbstractButton::setChecked);
            layout->addWidget(card.approval);
        }
        layout->addLayout(actions);
        card.progress = new QProgressBar;
        card.progress->setAccessibleName(QStringLiteral("Update download progress"));
        card.progress->setFixedHeight(16);
        card.progress->setStyleSheet(QStringLiteral(
            "QProgressBar { border: 0; border-radius: 8px; background: %1; color: %2; text-align: center; }"
            "QProgressBar::chunk { border-radius: 8px; background: %3; }")
            .arg(theme.quick.name(), theme.foreground.name(), theme.hover.name()));
        card.progress->setFont(uiFont(11, QFont::Bold));
        layout->addWidget(card.progress);
        card.notes = textLabel({}, 12, theme.subtle);
        card.notes->setWordWrap(true);
        layout->addWidget(card.notes);
        parent->addWidget(surface);
        refreshUpdateCards();
    }

    void refreshUpdateCards()
    {
        const bool offered = !offeredRelease.version.isEmpty();
        const bool welcomed = !offered && !installedRelease.version.isEmpty();
        const bool busy = updateInProgress;
        if (updatePreferences)
            updatePreferences->setVisible(!offered && !welcomed && !busy);
        for (const auto &card : {panelUpdate, settingsUpdate}) {
            if (!card.root)
                continue;
            card.root->setVisible(offered || welcomed || busy);
            card.title->setText(busy ? updateStatus : offered
                ? QStringLiteral("Update found · WinLook %1").arg(offeredRelease.version) : updatedWelcomeTitle());
            card.install->setVisible(offered && !busy && installUpdate && installUpdate->isVisible());
            card.install->setEnabled(installUpdate && installUpdate->isEnabled());
            card.install->setToolTip(installUpdate ? installUpdate->toolTip() : QString());
            if (card.approval)
                card.approval->setVisible(offered && !busy && installUpdate && !installUpdate->isEnabled() &&
                                          unsignedUpdates && !unsignedUpdates->isChecked());
            card.cancel->setVisible(busy && cancelUpdateDownload && cancelUpdateDownload->isVisible());
            card.done->setVisible(welcomed && !busy);
            const auto &release = offered ? offeredRelease : installedRelease;
            card.details->setVisible(!busy && !release.page.isEmpty());
            const auto &notes = offered ? offeredNotes : installedNotes;
            const auto body = notes.isEmpty() && welcomed
                ? QStringLiteral("Open the full release notes to see what’s new.") : notes;
            card.notes->setVisible(!busy && !body.isEmpty());
            if (card.notes->text() != body)
                card.notes->setText(body);
            card.progress->setVisible(busy && updateDownloadPercent >= 0);
            if (updateDownloadPercent >= 0)
                card.progress->setValue(updateDownloadPercent);
        }
    }

    void styleAgentDialog(QDialog &dialog) const
    {
        auto palette = dialog.palette();
        palette.setColor(QPalette::Window, theme.shell);
        palette.setColor(QPalette::Base, theme.card);
        palette.setColor(QPalette::WindowText, theme.foreground);
        palette.setColor(QPalette::Text, theme.foreground);
        dialog.setPalette(palette);
        dialog.setAutoFillBackground(true);
    }

    std::optional<QJsonArray> answerAgentQuestion(const QJsonObject &question, bool last)
    {
        QDialog prompt(window);
        styleAgentDialog(prompt);
        prompt.setWindowTitle(QStringLiteral("OpenCode question"));
        prompt.setObjectName(QStringLiteral("AgentQuestion"));
        auto *layout = column(&prompt, QMargins(18, 18, 18, 18), 12);
        auto *title = textLabel(question.value(QStringLiteral("question")).toString(), 13, theme.foreground, QFont::Bold);
        title->setWordWrap(true);
        layout->addWidget(title);
        auto *scroll = new QScrollArea(&prompt);
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        auto *body = new QWidget(scroll->viewport());
        auto *choices = column(body, QMargins(8, 8, 8, 8), 6);
        auto *group = new QButtonGroup(&prompt);
        const bool multiple = question.value(QStringLiteral("multiple")).toBool();
        group->setExclusive(!multiple);
        QList<QPair<QAbstractButton *, QString>> options;
        const auto addChoice = [&](const QString &value) {
            QAbstractButton *choice = multiple ? static_cast<QAbstractButton *>(new ThemedChoice<QCheckBox>(theme, value, body))
                                               : static_cast<QAbstractButton *>(new ThemedChoice<QRadioButton>(theme, value, body));
            choices->addWidget(choice);
            group->addButton(choice);
            return choice;
        };
        for (const auto &item : question.value(QStringLiteral("options")).toArray()) {
            const auto value = item.toString();
            options.append({addChoice(value), value});
        }
        QAbstractButton *custom = nullptr;
        QLineEdit *typed = nullptr;
        if (question.value(QStringLiteral("custom")).toBool()) {
            custom = addChoice(QStringLiteral("Type your own answer"));
            typed = settingsField({}, QStringLiteral("Your answer"));
            typed->setObjectName(QStringLiteral("AgentCustomAnswer"));
            typed->setAccessibleName(QStringLiteral("Your answer"));
            typed->setMaxLength(1000);
            typed->setEnabled(false);
            choices->addWidget(typed);
            QObject::connect(custom, &QAbstractButton::toggled, typed, [typed](bool checked) {
                typed->setEnabled(checked);
                if (checked)
                    typed->setFocus();
            });
            if (options.isEmpty())
                custom->setChecked(true);
        }
        choices->addStretch();
        scroll->setWidget(body);
        layout->addWidget(scroll, 1);
        auto *buttons = row(nullptr, 8);
        buttons->addStretch();
        auto *cancel = actionButton(QStringLiteral("Cancel"));
        auto *submit = actionButton(last ? QStringLiteral("Send answer") : QStringLiteral("Next"), true);
        buttons->addWidget(cancel);
        buttons->addWidget(submit);
        layout->addLayout(buttons);
        const auto selection = [&] {
            QJsonArray answers;
            for (const auto &[choice, value] : options)
                if (choice->isChecked())
                    answers.append(value);
            if (custom && custom->isChecked()) {
                const auto value = typed->text().trimmed();
                if (value.isEmpty())
                    return QJsonArray();
                if (!answers.contains(value))
                    answers.append(value);
            }
            return answers;
        };
        const auto validate = [&] { submit->setEnabled(!selection().isEmpty()); };
        QObject::connect(group, &QButtonGroup::buttonToggled, &prompt, validate);
        if (typed)
            QObject::connect(typed, &QLineEdit::textChanged, &prompt, validate);
        QObject::connect(cancel, &QToolButton::clicked, &prompt, &QDialog::reject);
        QObject::connect(submit, &QToolButton::clicked, &prompt, &QDialog::accept);
        validate();
        prompt.resize(480, 370);
        if (prompt.exec() != QDialog::Accepted)
            return std::nullopt;
        return selection();
    }

    bool repliesAllowed(const AgentSession &session) const
    {
        return !session.token.isEmpty() && option(session.client == QStringLiteral("OpenCode")
            ? QStringLiteral("AgentStatusReplies") : QStringLiteral("AgentHookReplies"), false).toBool();
    }

    void sendAgentDecision(AgentSession session, const QString &decision, const QJsonArray &answers = {})
    {
        if (decision == QStringLiteral("always") && (!confirmingScope || !reviewedRequest ||
            *reviewedRequest != session || session.alwaysScope.isEmpty() || session.client != QStringLiteral("OpenCode")))
            return;
        confirmingScope = false;
        reviewedRequest.reset();
        const bool sent = !sessionLocked && pluginEnabled(agentStatusPluginId) &&
            repliesAllowed(session) && agentStatus.sendReply(session, decision, answers);
        window->showStatus(sent ? QStringLiteral("Reply sent to %1").arg(session.client)
                                : QStringLiteral("Request unavailable. Check %1").arg(session.client));
    }

    void replyToAgent(const AgentSession &session)
    {
        if (!pluginEnabled(agentStatusPluginId) ||
            !repliesAllowed(session))
            return;
        if (session.state == QStringLiteral("approval")) {
            reviewedRequest = session;
            confirmingScope = false;
            if (view != View::Compact) changeView(View::Compact);
            else updateCompactStatus();
            return;
        }
        QJsonArray answers;
        for (qsizetype index = 0; index < session.questions.size(); ++index) {
            const auto answer = answerAgentQuestion(session.questions.at(index).toObject(),
                                                    index + 1 == session.questions.size());
            if (!answer || answer->isEmpty()) return;
            answers.append(*answer);
        }
        if (!answers.isEmpty())
            sendAgentDecision(session, QStringLiteral("answer"), answers);
    }

    static QString permissionActionName(const QString &kind)
    {
        const auto key = kind.trimmed().toLower();
        if (key == "external_directory") return QStringLiteral("Access a folder outside the project");
        if (key == "bash" || key == "shell" || key == "powershell") return QStringLiteral("Run a command");
        if (key == "read") return QStringLiteral("Read a file");
        if (key == "edit" || key == "apply_patch") return QStringLiteral("Edit files");
        if (key == "write") return QStringLiteral("Write a file");
        if (key == "glob" || key == "grep") return QStringLiteral("Search files");
        if (key == "webfetch") return QStringLiteral("Read a web page");
        if (key == "websearch") return QStringLiteral("Search the web");
        if (key == "task") return QStringLiteral("Start a subtask");
        if (key == "doom_loop") return QStringLiteral("Repeat a tool call");
        auto name = kind.trimmed().replace(u'_', u' ');
        if (!name.isEmpty()) name[0] = name.at(0).toUpper();
        return name;
    }

    void connectAgentClients()
    {
        if (!pluginEnabled(agentStatusPluginId))
            return;
        QDialog dialog(window);
        styleAgentDialog(dialog);
        dialog.setWindowTitle(QStringLiteral("Connect agent clients"));
        dialog.setObjectName(QStringLiteral("AgentClientSetup"));
        auto *layout = column(&dialog, QMargins(18, 18, 18, 18), 10);
        auto *intro = textLabel(QStringLiteral("Select the clients you want WinLook to connect."), 13, theme.foreground);
        intro->setWordWrap(true);
        layout->addWidget(intro);
        const QList<QPair<QString, QString>> clients{
            {QStringLiteral("codex"), QStringLiteral("Codex")},
            {QStringLiteral("claude"), QStringLiteral("Claude Code")},
            {QStringLiteral("opencode"), QStringLiteral("OpenCode")},
            {QStringLiteral("cursor"), QStringLiteral("Cursor")},
            {QStringLiteral("deepseek"), QStringLiteral("DeepSeek Harness")}};
        QList<QCheckBox *> picks;
        QCheckBox *deepSeekPick = nullptr;
        const auto saved = option(QStringLiteral("AgentStatusClients"), {}).toStringList();
        for (const auto &[id, name] : clients) {
            auto *pick = new ThemedChoice<QCheckBox>(theme, name, &dialog);
            pick->setChecked(saved.contains(id));
            layout->addWidget(pick);
            picks.append(pick);
            if (id == QStringLiteral("deepseek"))
                deepSeekPick = pick;
        }
        auto *profile = settingsField(option(QStringLiteral("AgentStatusDeepSeekProfile"), QStringLiteral("auto")).toString(),
                                      QStringLiteral("auto"));
        profile->setAccessibleName(QStringLiteral("DeepSeek profile"));
        profile->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[a-zA-Z0-9_-]{1,48}")), profile));
        auto *profileRow = new QWidget(&dialog);
        auto *profileLayout = row(profileRow, 8);
        profileLayout->addWidget(textLabel(QStringLiteral("DeepSeek profile"), 12, theme.foreground));
        profileLayout->addWidget(profile, 1);
        layout->addWidget(profileRow);
        auto *result = textLabel({}, 11, theme.subtle);
        result->setWordWrap(true);
        result->setObjectName(QStringLiteral("AgentSetupResult"));
        layout->addWidget(result);
        auto *buttons = row(nullptr, 8);
        auto *copy = actionButton(QStringLiteral("Copy setup instructions"));
        auto *verify = actionButton(QStringLiteral("Verify setup"));
        auto *connectButton = actionButton(QStringLiteral("Connect selected"), true);
        buttons->addWidget(copy);
        buttons->addStretch();
        buttons->addWidget(verify);
        buttons->addWidget(connectButton);
        layout->addLayout(buttons);

        const auto chosen = [&] {
            QStringList ids;
            for (qsizetype i = 0; i < clients.size(); ++i)
                if (picks.at(i)->isChecked())
                    ids.append(clients.at(i).first);
            return ids;
        };
        QProcess process(&dialog);
        process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
            args->flags |= CREATE_NO_WINDOW;
        });
        QTimer timeout;
        timeout.setSingleShot(true);
        QObject::connect(&timeout, &QTimer::timeout, &dialog, [&] { process.kill(); });
        const auto script = QCoreApplication::applicationDirPath() + QStringLiteral("/agent-status/setup.mjs");
        const auto checkReady = [&] {
            const bool available = process.state() == QProcess::NotRunning && !chosen().isEmpty() &&
                (!deepSeekPick->isChecked() || profile->hasAcceptableInput());
            profileRow->setVisible(deepSeekPick->isChecked());
            connectButton->setEnabled(available);
            verify->setEnabled(available);
            copy->setEnabled(available);
        };
        for (auto *pick : picks)
            QObject::connect(pick, &QCheckBox::toggled, &dialog, checkReady);
        QObject::connect(profile, &QLineEdit::textChanged, &dialog, checkReady);
        QObject::connect(&process, &QProcess::stateChanged, &dialog, checkReady);
        QObject::connect(&process, &QProcess::errorOccurred, &dialog, [&](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart)
                result->setText(QStringLiteral("Couldn’t run setup. Copy the instructions for manual setup."));
        });
        QJsonArray setupRows;
        const auto showResults = [&] {
            QStringList lines;
            for (const auto &row : setupRows) {
                const auto entry = row.toObject();
                const auto id = entry.value(QStringLiteral("client")).toString();
                const auto client = std::find_if(clients.cbegin(), clients.cend(), [&](const auto &pair) { return pair.first == id; });
                if (client == clients.cend())
                    continue;
                const bool configured = entry.value(QStringLiteral("ok")).toBool();
                const auto folder = AgentStatus::folder();
                const auto seen = folder.isEmpty() ? QDateTime() :
                    QFileInfo(QDir(folder).filePath(id + QStringLiteral(".connected"))).lastModified();
                const auto message = configured && seen.isValid()
                    ? QStringLiteral("Adapter reported in at %1.").arg(seen.toLocalTime().toString(QStringLiteral("MMM d, HH:mm")))
                    : entry.value(QStringLiteral("message")).toString().left(300);
                lines.append(QStringLiteral("%1 · %2").arg(client->second, message));
            }
            const auto message = lines.isEmpty() ? QStringLiteral("Setup did not finish. Copy the instructions to continue.")
                                                : lines.join(u'\n');
            if (result->text() != message)
                result->setText(message);
        };
        QTimer liveCheck;
        liveCheck.setInterval(1000);
        QObject::connect(&liveCheck, &QTimer::timeout, &dialog, showResults);
        QObject::connect(&process, &QProcess::finished, &dialog, [&](int, QProcess::ExitStatus) {
            timeout.stop();
            setupRows = QJsonDocument::fromJson(process.readAllStandardOutput()).array();
            showResults();
            if (!setupRows.isEmpty())
                liveCheck.start();
        });
        const auto run = [&](const QString &action) {
            liveCheck.stop();
            const auto node = QStandardPaths::findExecutable(QStringLiteral("node.exe"));
            if (node.isEmpty() || !QFileInfo::exists(script)) {
                result->setText(QStringLiteral("Node.js or the setup adapter is missing. Copy the instructions to continue."));
                return;
            }
            store(QStringLiteral("AgentStatusClients"), chosen());
            store(QStringLiteral("AgentStatusDeepSeekProfile"), profile->text());
            result->setText(QStringLiteral("Checking selected clients…"));
            process.start(node, {script, action, chosen().join(u','), profile->text()});
            timeout.start(85000);
        };
        QObject::connect(connectButton, &QToolButton::clicked, &dialog, [&] { run(QStringLiteral("connect")); });
        QObject::connect(verify, &QToolButton::clicked, &dialog, [&] { run(QStringLiteral("verify")); });
        QObject::connect(copy, &QToolButton::clicked, &dialog, [&] {
            liveCheck.stop();
            const auto powerShellQuote = [](QString value) {
                return value.replace(u'\'', QStringLiteral("''"));
            };
            const auto ids = chosen().join(u',');
            const auto instructions = QStringLiteral(
                "Connect these WinLook Agent Status clients only: %1. Run these PowerShell commands:\n"
                "& node.exe '%2' connect '%1' '%3'\n"
                "& node.exe '%2' verify '%1' '%3'\n"
                "If setup reports a conflict, read README.md beside setup.mjs and merge only the WinLook entries "
                "into the existing config. Preserve all existing hooks, plugins, and credentials. If Node.js is missing, "
                "install Node.js before running the commands. "
                "Restart the selected clients. In Codex, open Settings → Hooks (or /hooks in the CLI) and review the WinLook hooks. "
                "Cursor reloads its user hooks for the next agent chat. "
                "Send a short test prompt in each client "
                "and verify that WinLook receives a fresh signal.").arg(ids, powerShellQuote(script),
                    powerShellQuote(deepSeekPick->isChecked() ? profile->text() : QStringLiteral("auto")));
            QApplication::clipboard()->setText(instructions);
            result->setText(QStringLiteral("Setup and verification instructions copied."));
        });
        checkReady();
        dialog.resize(575, 392);
        dialog.exec();
        QObject::disconnect(&process, nullptr, &dialog, nullptr);
        if (process.state() != QProcess::NotRunning) {
            process.kill();
            process.waitForFinished(1000);
        }
    }

    void notifyAgentEndStates()
    {
        const auto now = QDateTime::currentMSecsSinceEpoch();
        notifiedAgentEndStates.removeIf([now](QHash<QString, qint64>::iterator entry) { return now - entry.value() > 60000; });
        for (const auto &session : agentStatus.sessions()) {
            if ((session.client != QStringLiteral("Codex") && session.client != QStringLiteral("OpenCode")) ||
                (session.state != QStringLiteral("usage_limit") && session.state != QStringLiteral("error") &&
                 session.state != QStringLiteral("interrupted")))
                continue;
            const auto when = session.finished > 0 ? session.finished : session.updated.toMSecsSinceEpoch();
            if (when <= 0 || now - when > 60000 || when - now > 10000)
                continue;
            const auto fingerprint = session.key + u':' + session.state + u':' + QString::number(when);
            if (notifiedAgentEndStates.contains(fingerprint))
                continue;
            notifiedAgentEndStates.insert(fingerprint, when);
            if (!agentEndNotificationsReady)
                continue;
            WindowsNotification notice;
            notice.app = session.client;
            notice.title = session.state == QStringLiteral("usage_limit") ? QStringLiteral("Usage limit hit") :
                session.state == QStringLiteral("interrupted") ? QStringLiteral("Run stopped") :
                    QStringLiteral("Run ended with an error");
            notice.body = session.state == QStringLiteral("usage_limit") ? QStringLiteral("Check the app for retry timing.") : QString();
            if (session.client == QStringLiteral("Codex"))
                agentIcons.queueWithAppIcon(QStringLiteral("OpenAI.Codex_2p2nqsd0c76g0!App"), std::move(notice));
            else
                agentIcons.received(std::move(notice));
        }
    }

    QString agentSessionStatus(const AgentSession &session) const
    {
        auto label = AgentStatus::label(session.state);
        if ((session.started > 0 || session.client == QStringLiteral("Codex")) && session.state == QStringLiteral("done"))
            label = QStringLiteral("Task finished");
        if (session.started > 0) {
            const auto end = session.finished > 0 ? session.finished : QDateTime::currentMSecsSinceEpoch();
            if (end >= session.started)
                label += QStringLiteral(" · %1").arg(timeText(end - session.started));
        }
        if (!session.activity.isEmpty())
            label += QStringLiteral(" · ") + session.activity;
        return label;
    }

    QString agentCardStatus(const AgentSession &session) const
    {
        const auto label = agentSessionStatus(session);
        if (session.client == QStringLiteral("OpenCode") && (!session.title.isEmpty() ||
            (session.started > 0 && !session.project.isEmpty())))
            return QStringLiteral("%1 · %2").arg(session.client, label);
        if (session.client != QStringLiteral("Codex") && !session.started && !session.project.isEmpty())
            return QStringLiteral("%1 · %2").arg(label, session.project);
        return label;
    }

    void openAgent(const AgentSession &session)
    {
        if (!focusAgentWindow(session.client, session.processId, session.windowsTerminal, session.title))
            window->showStatus(QStringLiteral("Couldn’t find the %1 window").arg(session.client));
    }

    void refreshAgentCard()
    {
        if (!agentRows || !agentCard)
            return;
        agentTimes.clear();
        while (auto *item = agentRows->takeAt(0)) {
            if (auto *widget = item->widget()) {
                widget->hide();
                widget->deleteLater();
            }
            delete item;
        }
        const auto &sessions = agentStatus.sessions();
        for (const auto &session : sessions.first(qMin<qsizetype>(6, sessions.size()))) {
            auto *entry = new QWidget(agentCard);
            auto *line = row(entry, 10);
            auto *copy = column(nullptr, {}, 2);
            const bool hasChatDetails = session.started > 0 || session.client == QStringLiteral("Codex");
            const auto name = hasChatDetails
                ? (session.title.isEmpty() ? session.project : session.title) : QString();
            const bool openCodeTitle = session.client == QStringLiteral("OpenCode") && !name.isEmpty();
            auto *heading = textLabel(name.isEmpty() ? session.client : openCodeTitle ? name
                : QStringLiteral("%1 · %2").arg(session.client, name),
                                      13, theme.foreground, QFont::Bold);
            heading->setWordWrap(true);
            copy->addWidget(heading);
            auto *stateLabel = textLabel(agentCardStatus(session), 11, theme.subtle);
            stateLabel->setWordWrap(true);
            copy->addWidget(stateLabel);
            if (session.started > 0 && !session.finished)
                agentTimes.append({stateLabel, session});
            if (!session.preview.isEmpty())
                copy->addWidget(new AgentReplyLabel(session.preview.simplified(), theme.subtle));
            if (session.replyFailed)
                copy->addWidget(textLabel(QStringLiteral("OpenCode couldn’t deliver the reply"), 11, theme.subtle));
            line->addLayout(copy, 1);
            if (session.state == QStringLiteral("approval") && !session.detail.isEmpty()) {
                const auto summaryText = session.detail.contains(u'\n')
                    ? permissionActionName(session.detail.section(u'\n', 0, 0)) : session.detail.simplified().left(120);
                auto *summary = textLabel(summaryText, 11, theme.subtle);
                summary->setTextFormat(Qt::PlainText);
                summary->setWordWrap(true);
                copy->addWidget(summary);
            }
            if (repliesAllowed(session)) {
                auto *reply = actionButton(session.state == QStringLiteral("approval")
                                           ? QStringLiteral("Review") : QStringLiteral("Answer"), true);
                line->addWidget(reply);
                QObject::connect(reply, &QToolButton::clicked, window, [this, session] { replyToAgent(session); });
            }
            auto *open = actionButton(QStringLiteral("Open %1").arg(session.client));
            line->addWidget(open);
            QObject::connect(open, &QToolButton::clicked, window, [this, session] { openAgent(session); });
            agentRows->addWidget(entry);
        }
        agentCard->setVisible(!sessions.isEmpty());
        if (view == View::Panel && panel && panel->widget()) {
            positionChildren();
            window->update();
        }
    }

    QToolButton *networkAdapterButton(QVBoxLayout *card)
    {
        auto *choice = actionButton(QStringLiteral("Automatic"));
        choice->setAccessibleName(QStringLiteral("Network meter adapter"));
        auto *selectorRow = row(nullptr, 8);
        selectorRow->addWidget(textLabel(QStringLiteral("Adapter"), 12, theme.foreground), 1);
        selectorRow->addWidget(choice);
        card->addLayout(selectorRow);
        QObject::connect(choice, &QToolButton::clicked, window, [this, choice] {
            const auto selected = option(QStringLiteral("NetworkMeterAdapter"), QString()).toString();
            auto *menu = makeSelector(choice, QStringLiteral("Network adapter"));
            if (!menu)
                return;
            auto *list = menu->addList(int(networkMeter.adapters().size()) + 1, 6);
            const auto select = [this](const QString &id) {
                store(QStringLiteral("NetworkMeterAdapter"), id);
                networkMeter.setAdapter(id);
                refreshNetworkMeter();
            };
            menu->addChoice(list, QStringLiteral("Automatic"), [select] { select({}); }, selected.isEmpty());
            for (const auto &adapter : networkMeter.adapters()) {
                const auto label = adapter.connected ? adapter.name : adapter.name + QStringLiteral(" · Disconnected");
                menu->addChoice(list, label, [select, id = adapter.id] { select(id); }, adapter.id == selected);
            }
            menu->open(340, Qt::AlignRight);
        });
        return choice;
    }

    QWidget *makeNetworkPanelCard()
    {
        auto *surface = new Surface(theme.card, 16, theme.cardOutline);
        surface->setObjectName(QStringLiteral("NetworkMeterCard"));
        auto *card = column(surface, QMargins(13, 10, 13, 10), 7);
        card->addWidget(textLabel(QStringLiteral("Network Meter"), 12, theme.foreground, QFont::Bold));
        networkDetails = new QBoxLayout(QBoxLayout::TopToBottom);
        networkDetails->setSpacing(panelGutter);
        card->addLayout(networkDetails);
        auto *live = column(nullptr, {}, 7);
        auto *session = column(nullptr, {}, 7);
        live->setAlignment(Qt::AlignTop);
        session->setAlignment(Qt::AlignTop);
        networkDetails->addLayout(live, 1);
        networkDetails->addLayout(session, 1);
        auto *description = textLabel(QStringLiteral("Includes local network traffic."), 10, theme.subtle);
        description->setWordWrap(true);
        live->addWidget(description);
        networkAdapterLabel = textLabel({}, 11, theme.subtle);
        networkAdapterLabel->setWordWrap(true);
        live->addWidget(networkAdapterLabel);
        networkRatesLabel = textLabel({}, 14, theme.foreground, QFont::DemiBold);
        networkRatesLabel->setWordWrap(true);
        live->addWidget(networkRatesLabel);
        panelNetworkAdapter = networkAdapterButton(live);
        const auto addStat = [this, session](const QString &title, QPointer<QLabel> &value) {
            auto *stat = row(nullptr, 8);
            stat->addWidget(textLabel(title, 12, theme.foreground), 1);
            value = textLabel({}, 12, theme.subtle);
            stat->addWidget(value);
            session->addLayout(stat);
        };
        addStat(QStringLiteral("Downloaded"), networkDownloaded);
        addStat(QStringLiteral("Uploaded"), networkUploaded);
        addStat(QStringLiteral("Session duration"), networkDuration);
        auto *reset = actionButton(QStringLiteral("Reset session"));
        session->addWidget(reset, 0, Qt::AlignLeft);
        QObject::connect(reset, &QToolButton::clicked, window, [this] {
            networkMeter.reset();
            refreshNetworkMeter();
        });
        refreshNetworkLabels();
        return surface;
    }

    QString networkRates() const
    {
        if (networkMeter.measuredAdapter().isEmpty())
            return QStringLiteral("Disconnected");
        const auto &traffic = networkMeter.session();
        return QStringLiteral("↓ %1   ↑ %2").arg(NetworkMeter::rate(traffic.downloadRate),
                                               NetworkMeter::rate(traffic.uploadRate));
    }

    void refreshNetworkLabels()
    {
        const bool enabled = networkMeter.isEnabled();
        const auto selected = option(QStringLiteral("NetworkMeterAdapter"), QString()).toString();
        const auto &adapters = networkMeter.adapters();
        const auto found = std::find_if(adapters.cbegin(), adapters.cend(), [&selected](const auto &adapter) {
            return adapter.id == selected;
        });
        const auto caption = selected.isEmpty() ? QStringLiteral("Automatic")
            : found != adapters.cend() ? found->name : QStringLiteral("Saved adapter unavailable");
        for (auto *button : {panelNetworkAdapter.data(), settingsNetworkAdapter.data()}) {
            if (button) {
                button->setEnabled(enabled);
                button->setText(button->fontMetrics().elidedText(caption, Qt::ElideRight, 175));
                button->setToolTip(caption);
            }
        }
        const auto set = [](QLabel *label, const QString &value) {
            if (label && label->text() != value)
                label->setText(value);
        };
        const auto measured = networkMeter.measuredAdapter();
        set(networkAdapterLabel, measured.isEmpty() ? QStringLiteral("No connected adapter")
                                                   : QStringLiteral("Measuring %1").arg(measured));
        set(networkRatesLabel, networkRates());
        const auto &traffic = networkMeter.session();
        set(networkDownloaded, NetworkMeter::bytes(traffic.downloaded));
        set(networkUploaded, NetworkMeter::bytes(traffic.uploaded));
        set(networkDuration, NetworkMeter::duration(networkMeter.elapsed()));
    }

    void refreshNetworkMeter()
    {
        refreshNetworkLabels();
        if (view == View::Compact || !monitorPills.isEmpty())
            updateCompactStatus();
    }

    void enableNetworkMeter(bool enabled)
    {
        networkMeter.setEnabled(enabled);
        if (networkMeter.isEnabled())
            networkTimer.start();
        else
            networkTimer.stop();
        refreshNetworkLabels();
        arrangeModules();
        updateCompactStatus();
        place();
    }

    void pauseNetworkMeter(bool suspended)
    {
        networkMeter.setSuspended(suspended);
        if (!networkMeter.isEnabled())
            return;
        if (suspended)
            networkTimer.stop();
        else
            networkTimer.start();
        refreshNetworkMeter();
    }

    void buildNetworkSettings(QVBoxLayout *layout)
    {
        auto *network = settingsGroup(layout, QStringLiteral("Network meter"), {});
        const auto key = QStringLiteral("NetworkMeterEnabled");
        network->addWidget(settingsToggle(QStringLiteral("Show network meter"),
            QStringLiteral("Measure traffic from one Windows network adapter."), {}, QStringLiteral("EnabledSwitch"),
            option(key, false).toBool(), [this, key](bool enabled) {
                enableNetworkMeter(enabled);
                if (enabled && !networkMeter.isEnabled())
                    return false;
                store(key, enabled);
                return true;
            }));
        settingsNetworkAdapter = networkAdapterButton(network);
        refreshNetworkLabels();
    }

    ScreenTools::Palette screenToolsPalette() const
    {
        return {theme.dark, theme.shell, theme.outline, theme.card, theme.foreground, theme.subtle, theme.inverse};
    }

    bool lowercaseHexEnabled() const
    {
        return option(QStringLiteral("ScreenToolsLowercaseHex"), false).toBool();
    }

    QString selectedOcrLanguage() const
    {
        return option(QStringLiteral("ScreenToolsOcrLanguage"), QString()).toString();
    }

    void updateScreenToolsTiles()
    {
        if (eyedropperButton) {
            const auto caption = recentColors.isEmpty() ? QStringLiteral("Pick #HEX") : recentColors.first();
            eyedropperButton->setSubcaption(caption);
            eyedropperButton->setAccessibleDescription(caption);
            eyedropperButton->setIconAsset(asset(theme, QStringLiteral("Eyedropper")));
        }
        if (ocrButton) {
            const auto caption = ocrRunning ? QStringLiteral("Reading…") : QStringLiteral("Copy text");
            ocrButton->setSubcaption(caption);
            ocrButton->setAccessibleDescription(caption);
            ocrButton->setIconAsset(asset(theme, QStringLiteral("Ocr")));
        }
    }

    void launchEyedropper()
    {
        if (!pluginEnabled(screenToolsPluginId) || screenTools.active())
            return;
        screenCapturePending = true;
        if (view != View::Compact)
            changeView(View::Compact);
        applyPillVisibility();
        QTimer::singleShot(110, window, [this] {
            if (!screenCapturePending)
                return;
            screenTools.startEyedropper(screenToolsPalette(), lowercaseHexEnabled());
        });
    }

    void launchInstantOcr()
    {
        if (!pluginEnabled(screenToolsPluginId) || screenTools.active() || ocrRunning)
            return;
        screenCapturePending = true;
        if (view != View::Compact)
            changeView(View::Compact);
        applyPillVisibility();
        QTimer::singleShot(110, window, [this] {
            if (!screenCapturePending)
                return;
            screenTools.startInstantOcr(screenToolsPalette(), selectedOcrLanguage());
        });
    }

    void handleColorPicked(const QColor &color, const QString &hex)
    {
        screenCapturePending = false;
        transientStatus.clear();
        statusTimer.stop();
        applyPillVisibility();
        if (!color.isValid() || hex.isEmpty())
            return;
        QApplication::clipboard()->setText(hex);
        recentColors.removeAll(hex);
        recentColors.prepend(hex);
        while (recentColors.size() > 8)
            recentColors.removeLast();
        settings.setValue(pluginKey(screenToolsPluginId, QStringLiteral("RecentColors")), recentColors);
        updateScreenToolsTiles();
        playClickSound();
        PillNotification notice;
        notice.app = QStringLiteral("Eyedropper");
        notice.title = hex;
        notice.body = ScreenTools::formatRgb(color);
        notice.swatchColor = color;
        enqueueNotification(std::move(notice));
        if (view == View::Settings && settingsPage == SettingsPage::PluginDetails && selectedPlugin == screenToolsPluginId)
            refreshSettingsPage();
    }

    void handleOcrFinished(const OcrResult &result)
    {
        screenCapturePending = false;
        ocrRunning = false;
        transientStatus.clear();
        statusTimer.stop();
        applyPillVisibility();
        updateScreenToolsTiles();
        if (result.ok && !result.text.isEmpty()) {
            QApplication::clipboard()->setText(result.text);
            lastOcrText = result.text.left(4000);
            playClickSound();
            PillNotification notice;
            notice.app = QStringLiteral("Instant OCR");
            notice.title = result.lineCount > 1
                ? QStringLiteral("Copied %1 lines").arg(result.lineCount)
                : QStringLiteral("Copied text");
            notice.body = result.text.simplified().left(240);
            notice.iconAssetPath = asset(theme, QStringLiteral("Ocr"));
            enqueueNotification(std::move(notice));
            if (view == View::Settings && settingsPage == SettingsPage::PluginDetails && selectedPlugin == screenToolsPluginId)
                refreshSettingsPage();
            return;
        }
        window->showStatus(!result.error.isEmpty() ? result.error : QStringLiteral("No text found in selection"));
    }

    bool clipboardCaptureEnabled() const
    {
        return option(QStringLiteral("KeepClipboardHistory"), false).toBool();
    }

    static QString clipboardType(const ClipboardHistory::Entry &entry)
    {
        if (entry.kind == QStringLiteral("text")) return QStringLiteral("Text");
        if (entry.kind == QStringLiteral("link")) return QStringLiteral("Link");
        if (entry.kind == QStringLiteral("files")) return QStringLiteral("Files");
        if (entry.kind == QStringLiteral("image")) return QStringLiteral("Image");
        return QStringLiteral("Other content");
    }

    void showClipboardCopied(const ClipboardHistory::Entry &entry)
    {
        if (!clipboardCaptureEnabled() || sessionLocked)
            return;
        PillNotification notice;
        notice.app = QStringLiteral("Clipboard");
        notice.title = QStringLiteral("Copied %1").arg(clipboardType(entry).toLower());
        notice.body = entry.source.simplified().left(55);
        if (notice.body.isEmpty())
            notice.body = QStringLiteral("Saved to clipboard history");
        notice.iconAssetPath = asset(theme, entry.kind == QStringLiteral("link")
            ? QStringLiteral("Bookmark") : QStringLiteral("Ocr"));
        notice.clipboardNotice = true;
        enqueueNotification(std::move(notice));
    }

    void hideClipboardNotices()
    {
        notificationQueue.removeIf([](const PendingNotification &item) { return item.content.clipboardNotice; });
        if (currentNotification.clipboardNotice) {
            currentNotification = {};
            notificationDuration.stop();
            updateCompactStatus();
        }
    }


    static QStringList clipboardDisplayUrls(const ClipboardHistory::Entry &entry)
    {
        QStringList result;
        for (const auto &url : entry.urls)
            result.append(url.isLocalFile() ? QDir::toNativeSeparators(url.toLocalFile())
                                           : url.toDisplayString(QUrl::RemovePassword));
        return result;
    }

    QString clipboardMetadata(const ClipboardHistory::Entry &entry) const
    {
        return QStringLiteral("%1  \u00b7  %2").arg(entry.source.isEmpty()
            ? QStringLiteral("Unknown app") : entry.source.simplified(),
            QLocale().toString(entry.time.toLocalTime(), QLocale::ShortFormat));
    }

    CrispLabel *clipboardLabel(const QString &value, int size, const QColor &ink)
    {
        auto *label = static_cast<CrispLabel *>(textLabel(value, size, ink));
        label->setTextFormat(Qt::PlainText);
        label->elideWhenNarrow();
        auto policy = label->sizePolicy();
        policy.setHorizontalPolicy(QSizePolicy::Ignored);
        label->setSizePolicy(policy);
        return label;
    }

    void showClipboardDetail(const ClipboardHistory::Entry &entry)
    {
        selectedClipboardEntry = entry;
        clipboardHistoryScroll = preferences->verticalScrollBar()->value();
        openSettingsPage(SettingsPage::ClipboardDetail, 0);
    }

    qsizetype selectedClipboardIndex() const
    {
        if (!selectedClipboardEntry)
            return -1;
        const auto &saved = *selectedClipboardEntry;
        const auto &entries = clipboardHistory.entries();
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto &entry = entries.at(i);
            // New captures can move an item while its details are visible.
            if (entry.time == saved.time && entry.kind == saved.kind && entry.text == saved.text &&
                entry.urls == saved.urls && entry.imagePng == saved.imagePng && entry.formats == saved.formats)
                return i;
        }
        return -1;
    }

    void addClipboardHistoryDetail(QVBoxLayout &cards)
    {
        if (!selectedClipboardEntry)
            return;
        const auto &entry = *selectedClipboardEntry;
        auto *body = settingsGroup(&cards, clipboardType(entry), clipboardMetadata(entry), true);
        if (!entry.imagePng.isEmpty()) {
            body->addWidget(new ClipboardImagePreview(entry.decodedImage(), theme.quick), 0, Qt::AlignHCenter);
            auto *size = clipboardLabel(QStringLiteral("Saved image · %1 × %2 px")
                .arg(entry.imageSize.width()).arg(entry.imageSize.height()), 11, theme.subtle);
            size->setAlignment(Qt::AlignCenter);
            body->addWidget(size);
        }
        QStringList content;
        if (!entry.text.isEmpty())
            content.append(entry.text);
        const auto urls = clipboardDisplayUrls(entry);
        if (!urls.isEmpty() && !(urls.size() == 1 && entry.text == urls.constFirst()))
            content.append(urls.join(u'\n'));
        if (content.isEmpty() && entry.imagePng.isEmpty())
            content.append(QStringLiteral("WinLook can’t preview this clipboard format."));
        if (!content.isEmpty()) {
            auto *text = clipboardLabel(content.join(QStringLiteral("\n\n")), 12, theme.foreground);
            text->setObjectName(QStringLiteral("ClipboardHistoryText"));
            text->setAccessibleName(QStringLiteral("Saved clipboard content"));
            text->wrapToWidth();
            body->addWidget(text);
        }
        auto *actions = row(nullptr, 6);
        if (!entry.imagePng.isEmpty() || !entry.text.isEmpty() || !entry.urls.isEmpty()) {
            auto *copy = actionButton(QStringLiteral("Copy again"));
            QObject::connect(copy, &QToolButton::clicked, window, [this] {
                const auto index = selectedClipboardIndex();
                window->showStatus(index >= 0 && clipboardHistory.copyAgain(index)
                    ? QStringLiteral("Copied again") : QStringLiteral("This item is no longer available"));
            });
            actions->addWidget(copy);
        }
        auto *remove = actionButton(QStringLiteral("Delete"));
        remove->setAccessibleName(QStringLiteral("Delete clipboard item"));
        QObject::connect(remove, &QToolButton::clicked, window, [this, remove] {
            const auto index = selectedClipboardIndex();
            if (index >= 0 && !clipboardHistory.remove(index)) {
                remove->setText(QStringLiteral("Try again"));
                return;
            }
            returnToParentSettingsPage();
        });
        actions->addWidget(remove);
        actions->addStretch();
        body->addLayout(actions);
    }

    void refreshClipboardHistory()
    {
        if (settingsPage != SettingsPage::ClipboardHistory || !clipboardRows || !clipboardClear)
            return;
        clearLayout(clipboardRows);
        const auto &entries = clipboardHistory.entries();
        const int columns = settingsPageColumns();
        clipboardRows->setColumnStretch(0, 1);
        clipboardRows->setColumnStretch(1, columns == 2 ? 1 : 0);
        clipboardClear->setEnabled(!entries.isEmpty());
        if (entries.isEmpty()) {
            clipboardRows->addWidget(clipboardLabel(QStringLiteral("Nothing copied yet"), 11, theme.subtle),
                                     0, 0, 1, columns);
            return;
        }
        for (qsizetype i = 0; i < entries.size(); ++i) {
            const auto &entry = entries.at(i);
            const auto type = clipboardType(entry);
            auto *card = new Surface(theme.quick, 12);
            auto *body = column(card, QMargins(10, 8, 10, 8), 6);
            auto *overview = row(nullptr, 9);
            const auto icon = entry.kind == QStringLiteral("link") ? QStringLiteral("Bookmark") : QStringLiteral("Ocr");
            if (!entry.imagePng.isEmpty()) {
                auto *preview = new QLabel;
                preview->setObjectName(QStringLiteral("ClipboardHistoryImage"));
                preview->setAccessibleName(QStringLiteral("Copied image preview"));
                preview->setFixedSize(56, 46);
                preview->setAlignment(Qt::AlignCenter);
                const auto dpr = window->devicePixelRatioF();
                auto thumbnail = QPixmap::fromImage(entry.decodedImage().scaled(
                    qRound(56 * dpr), qRound(46 * dpr), Qt::KeepAspectRatio, Qt::SmoothTransformation));
                thumbnail.setDevicePixelRatio(dpr);
                preview->setPixmap(thumbnail);
                overview->addWidget(preview, 0, Qt::AlignTop);
            } else {
                auto *glyph = new QLabel;
                glyph->setAlignment(Qt::AlignCenter);
                glyph->setFixedSize(56, 46);
                const auto dpr = window->devicePixelRatioF();
                glyph->setPixmap(QIcon(asset(theme, icon)).pixmap(QSize(17, 17), dpr));
                overview->addWidget(glyph, 0, Qt::AlignTop);
            }
            auto *detail = column(nullptr, {}, 2);
            detail->addWidget(clipboardLabel(type, 12, theme.foreground));
            detail->addWidget(clipboardLabel(clipboardMetadata(entry), 10, theme.subtle));
            const auto urls = clipboardDisplayUrls(entry);
            QString snippet;
            if (!entry.imagePng.isEmpty())
                snippet = QStringLiteral("%1 × %2 px").arg(entry.imageSize.width()).arg(entry.imageSize.height());
            else if (entry.kind == QStringLiteral("files"))
                snippet = QStringLiteral("%1 %2 · %3").arg(urls.size())
                    .arg(urls.size() == 1 ? QStringLiteral("file") : QStringLiteral("files"),
                        urls.isEmpty() ? QString() : urls.constFirst());
            else if (!entry.text.isEmpty())
                snippet = entry.text.left(220).simplified() + (entry.text.size() > 220 ? QStringLiteral("\u2026") : QString());
            else if (!urls.isEmpty())
                snippet = urls.constFirst();
            else
                snippet = entry.formats.isEmpty() ? QStringLiteral("Preview unavailable") : entry.formats.constFirst();
            auto *preview = clipboardLabel(snippet, 11, theme.foreground);
            preview->setObjectName(QStringLiteral("ClipboardHistorySnippet"));
            detail->addWidget(preview);
            overview->addLayout(detail, 1);
            body->addLayout(overview);
            auto *actions = row(nullptr, 5);
            auto *open = actionButton(QStringLiteral("Details"));
            open->setAccessibleName(QStringLiteral("View clipboard details"));
            actions->addWidget(open);
            QObject::connect(open, &QToolButton::clicked, window, [this, i] {
                if (i < clipboardHistory.entries().size())
                    showClipboardDetail(clipboardHistory.entries().at(i));
            });
            if (!entry.imagePng.isEmpty() || !entry.text.isEmpty() || !entry.urls.isEmpty()) {
                auto *copy = actionButton(QStringLiteral("Copy again"));
                copy->setAccessibleName(QStringLiteral("Copy again"));
                actions->addWidget(copy);
                QObject::connect(copy, &QToolButton::clicked, window, [this, i] {
                    const bool copied = clipboardHistory.copyAgain(i);
                    window->showStatus(copied ? QStringLiteral("Copied again") : QStringLiteral("This item is no longer available"));
                });
            }
            auto *remove = actionButton(QStringLiteral("Delete"));
            remove->setAccessibleName(QStringLiteral("Delete clipboard item"));
            actions->addWidget(remove);
            QObject::connect(remove, &QToolButton::clicked, window, [this, i, remove] {
                if (!clipboardHistory.remove(i))
                    remove->setText(QStringLiteral("Try again"));
            });
            actions->addStretch();
            body->addLayout(actions);
            clipboardRows->addWidget(card, int(i / columns), int(i % columns));
        }
    }

    void addClipboardHistorySettings(QVBoxLayout &cards)
    {
        auto *group = settingsGroup(&cards, QStringLiteral("Clipboard history"),
            QStringLiteral("Saves recent copies on this PC only. Sensitive items marked by their apps are skipped, "
                           "but unmarked copies can still contain private information. The pill never shows copied content. "
                           "Turning this off stops recording but keeps saved entries until cleared."), true);
        group->addWidget(settingsToggle(QStringLiteral("Keep clipboard history"), {}, {},
            QStringLiteral("EnabledSwitch"), clipboardCaptureEnabled(), [this](bool enabled) {
                store(QStringLiteral("KeepClipboardHistory"), enabled);
                clipboardHistory.setEnabled(enabled && !sessionLocked);
                if (!enabled)
                    hideClipboardNotices();
                return true;
            }));
        clipboardClear = actionButton(QStringLiteral("Clear clipboard history"));
        clipboardClear->setAccessibleName(QStringLiteral("Clear clipboard history"));
        group->addWidget(clipboardClear, 0, Qt::AlignLeft);
        QObject::connect(clipboardClear, &QToolButton::clicked, window, [this] {
            if (!clipboardHistory.clear()) {
                clipboardClear->setText(QStringLiteral("Could not clear. Try again."));
                return;
            }
            clipboardClear->setText(QStringLiteral("Clear clipboard history"));
            hideClipboardNotices();
        });
        clipboardRows = new QGridLayout;
        clipboardRows->setObjectName(QStringLiteral("ClipboardHistoryGrid"));
        clipboardRows->setContentsMargins(0, 0, 0, 0);
        clipboardRows->setSpacing(8);
        group->addLayout(clipboardRows);
        refreshClipboardHistory();
    }

    void buildScreenToolsSettings(QVBoxLayout *layout)
    {
        auto *launch = settingsGroup(layout, QStringLiteral("Screen tools"),
            QStringLiteral("Also available from Quick actions in Control center."));
        auto *launchRow = row(nullptr, 8);
        auto *pickColor = actionButton(QStringLiteral("Pick color"), true);
        auto *captureOcr = actionButton(QStringLiteral("Instant OCR"));
        launchRow->addWidget(pickColor);
        launchRow->addWidget(captureOcr);
        launchRow->addStretch();
        launch->addLayout(launchRow);
        QObject::connect(pickColor, &QToolButton::clicked, window, [this] { launchEyedropper(); });
        QObject::connect(captureOcr, &QToolButton::clicked, window, [this] { launchInstantOcr(); });

        launch->addWidget(settingsToggle(QStringLiteral("Lowercase #hex codes"),
            QStringLiteral("Copy colors as #60d294 instead of #60D294"), {}, QStringLiteral("EnabledSwitch"),
            lowercaseHexEnabled(), [this](bool enabled) {
                store(QStringLiteral("ScreenToolsLowercaseHex"), enabled);
                return true;
            }));

        const auto languages = ScreenTools::availableOcrLanguages();
        const auto savedTag = selectedOcrLanguage();
        auto languageLabel = QStringLiteral("Automatic");
        for (const auto &language : languages) {
            if (language.tag.compare(savedTag, Qt::CaseInsensitive) == 0) {
                languageLabel = language.displayName;
                break;
            }
        }
        auto *langRow = row(nullptr, 10);
        langRow->addWidget(textLabel(QStringLiteral("OCR language"), 12, theme.foreground, QFont::DemiBold), 1);
        auto *langButton = actionButton(languageLabel);
        langButton->setAccessibleName(QStringLiteral("OCR language"));
        langButton->setToolTip(languageLabel);
        langRow->addWidget(langButton);
        launch->addLayout(langRow);
        QObject::connect(langButton, &QToolButton::clicked, window, [this, langButton, languages] {
            auto *popup = makeSelector(langButton, QStringLiteral("OCR language"));
            if (!popup)
                return;
            const auto current = selectedOcrLanguage();
            auto *entries = popup->addList(int(languages.size()) + 1, 6);
            popup->addChoice(entries, QStringLiteral("Automatic (Windows profile)"), [this, langButton] {
                store(QStringLiteral("ScreenToolsOcrLanguage"), QString());
                langButton->setText(QStringLiteral("Automatic"));
                langButton->setToolTip(QStringLiteral("Automatic (Windows profile)"));
            }, current.isEmpty());
            for (const auto &language : languages) {
                popup->addChoice(entries, language.displayName, [this, langButton, language] {
                    store(QStringLiteral("ScreenToolsOcrLanguage"), language.tag);
                    langButton->setText(langButton->fontMetrics().elidedText(language.displayName, Qt::ElideRight, 170));
                    langButton->setToolTip(language.displayName);
                }, current.compare(language.tag, Qt::CaseInsensitive) == 0);
            }
            popup->open(300, Qt::AlignRight);
        });

        if (!recentColors.isEmpty()) {
            auto *recent = settingsGroup(layout, QStringLiteral("Recent colors"),
                QStringLiteral("Click any swatch to copy its #HEX code again."));
            auto *chips = row(nullptr, 8);
            for (const auto &hex : recentColors) {
                const QColor swatch(hex);
                if (!swatch.isValid())
                    continue;
                auto *chip = new ColorSwatchChip(theme, swatch, hex);
                enableClickSound(chip);
                chips->addWidget(chip);
                QObject::connect(chip, &QToolButton::clicked, window, [this, swatch, hex] {
                    handleColorPicked(swatch, ScreenTools::formatHex(swatch, lowercaseHexEnabled()));
                });
            }
            chips->addStretch();
            recent->addLayout(chips);
            auto *clear = actionButton(QStringLiteral("Clear recent colors"));
            recent->addWidget(clear, 0, Qt::AlignLeft);
            QObject::connect(clear, &QToolButton::clicked, window, [this] {
                recentColors.clear();
                settings.remove(pluginKey(screenToolsPluginId, QStringLiteral("RecentColors")));
                updateScreenToolsTiles();
                refreshSettingsPage();
            });
        }

        if (!lastOcrText.isEmpty()) {
            auto *ocrGroup = settingsGroup(layout, QStringLiteral("Last OCR capture"), {});
            auto *preview = textLabel(lastOcrText.left(320), 11, theme.subtle);
            static_cast<CrispLabel *>(preview)->wrapToWidth();
            ocrGroup->addWidget(preview);
            auto *actions = row(nullptr, 8);
            auto *copyAgain = actionButton(QStringLiteral("Copy text again"));
            auto *clearOcr = actionButton(QStringLiteral("Clear"));
            actions->addWidget(copyAgain);
            actions->addWidget(clearOcr);
            actions->addStretch();
            ocrGroup->addLayout(actions);
            QObject::connect(copyAgain, &QToolButton::clicked, window, [this] {
                QApplication::clipboard()->setText(lastOcrText);
                window->showStatus(QStringLiteral("OCR text copied"));
            });
            QObject::connect(clearOcr, &QToolButton::clicked, window, [this] {
                lastOcrText.clear();
                refreshSettingsPage();
            });
        }
    }

    QWidget *makePeripheralBatteryRow(const PeripheralBatteryInfo &device, bool includeSource = false)
    {
        auto *entry = new QWidget;
        entry->setObjectName(QStringLiteral("PeripheralBatteryRow"));
        auto *line = row(entry, 10);
        auto *icon = new QLabel;
        icon->setPixmap(designPixmap(peripheralIconAsset(theme, device.kind), qApp->devicePixelRatio(), QSize(18, 18)));
        icon->setFixedSize(20, 20);
        icon->setAlignment(Qt::AlignCenter);
        line->addWidget(icon, 0, Qt::AlignVCenter);

        auto *labels = column(nullptr, {}, 1);
        auto *name = textLabel(device.name, 12, device.connected ? theme.foreground : theme.subtle, QFont::DemiBold);
        name->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto status = device.statusLabel(peripheralBattery.lowThreshold());
        if (includeSource && !device.source.isEmpty())
            status += QStringLiteral(" · ") + device.source;
        auto *detail = textLabel(status, 10, theme.subtle);
        detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        labels->addWidget(name);
        labels->addWidget(detail);
        line->addLayout(labels, 1);

        auto *meter = column(nullptr, {}, 3);
        meter->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        const QColor color = peripheralBatteryColor(theme, device, peripheralBattery.lowThreshold());
        auto *pct = textLabel(device.percentLabel(), 12, device.connected ? theme.foreground : theme.subtle, QFont::Bold);
        pct->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        meter->addWidget(pct, 0, Qt::AlignRight);
        if (device.percent >= 0)
            meter->addWidget(new PeripheralBatteryGauge(theme, device.percent, color), 0, Qt::AlignRight);
        line->addLayout(meter);
        return entry;
    }

    QWidget *makePeripheralBatteryPanelCard()
    {
        auto *surface = new Surface(theme.card, 16, theme.cardOutline);
        surface->setObjectName(QStringLiteral("PeripheralBatteryCard"));
        auto *card = column(surface, QMargins(13, 10, 13, 10), 8);
        auto *header = row(nullptr, 6);
        header->addWidget(assetLabel(asset(theme, QStringLiteral("Battery"))));
        header->addWidget(textLabel(QStringLiteral("Peripheral Battery"), 12, theme.foreground, QFont::Bold));
        header->addStretch();
        peripheralPanelRefresh = actionButton(QStringLiteral("Refresh"));
        peripheralPanelRefresh->setAccessibleName(QStringLiteral("Refresh peripheral battery"));
        header->addWidget(peripheralPanelRefresh);
        card->addLayout(header);
        QObject::connect(peripheralPanelRefresh, &QToolButton::clicked, window, [this] {
            peripheralBattery.refresh(true);
            refreshPeripheralBatteryCard();
        });
        auto *rowsHost = new QWidget(surface);
        peripheralPanelRows = column(rowsHost, {}, 8);
        card->addWidget(rowsHost);
        peripheralPanelSummary = textLabel({}, 11, theme.subtle);
        peripheralPanelSummary->setWordWrap(true);
        card->addWidget(peripheralPanelSummary);
        refreshPeripheralBatteryCard();
        return surface;
    }

    void refreshPeripheralBatteryCard()
    {
        if (peripheralPanelRefresh)
            peripheralPanelRefresh->setEnabled(!peripheralBattery.scanning());
        if (peripheralPanelRows) {
            clearLayout(peripheralPanelRows);
            const auto visible = peripheralBattery.visibleDevices();
            for (const auto &device : visible)
                peripheralPanelRows->addWidget(makePeripheralBatteryRow(device));
            if (peripheralPanelSummary) {
                peripheralPanelSummary->setVisible(visible.isEmpty());
                if (visible.isEmpty()) {
                    peripheralPanelSummary->setText(peripheralBattery.scanning()
                        ? QStringLiteral("Scanning connected peripherals…")
                        : QStringLiteral("No battery-reporting peripherals connected."));
                }
            }
        }
        desktopWidgets.setPeripheralDevices(peripheralBattery.devices(), peripheralBattery.lowThreshold());
        if (view == View::Panel && panel && panel->widget()) {
            arrangeModules();
            place();
        }
        if (view == View::Settings &&
            ((settingsPage == SettingsPage::PluginDetails && selectedPlugin == peripheralBatteryPluginId) ||
             (settingsPage == SettingsPage::WidgetDetails && selectedWidget == DesktopWidgets::peripheralBatteryId)))
            refreshSettingsPage();
        if (view == View::Compact || !monitorPills.isEmpty())
            updateCompactStatus();
    }

    void showPeripheralBatteryAlert(const PeripheralBatteryAlert &alert)
    {
        if (!pluginEnabled(peripheralBatteryPluginId) || !window->isVisible() || sessionLocked || alert.device.percent < 0)
            return;
        const int low = peripheralBattery.lowThreshold();
        QColor fill = batteryChargeFill;
        if (alert.kind == PeripheralBatteryAlert::Kind::Critical)
            fill = QColor(QStringLiteral("#FA8383"));
        else if (alert.kind == PeripheralBatteryAlert::Kind::Low)
            fill = QColor(QStringLiteral("#F3B36C"));
        else if (alert.kind == PeripheralBatteryAlert::Kind::Connected)
            fill = peripheralBatteryColor(theme, alert.device, low);
        enqueueNotification({{QStringLiteral("Peripheral Battery"), alert.headline, alert.device.percentLabel(), {}, {}},
                             alert.device.percent, fill, batteryWave()});
    }

    void syncPeripheralBatterySettings()
    {
        peripheralBattery.setAlertsEnabled(option(QStringLiteral("PeripheralBatteryAlerts"), true).toBool());
        peripheralBattery.setLowThreshold(option(QStringLiteral("PeripheralBatteryLowAlert"), 20).toInt());
        peripheralBattery.setIncludeDisconnected(option(QStringLiteral("PeripheralBatteryShowDisconnected"), false).toBool());
        const bool needed = pluginEnabled(peripheralBatteryPluginId);
        desktopWidgets.setPeripheralAvailable(needed);
        if (needed && QGuiApplication::platformName() != QStringLiteral("windows")) {
            // Keep offscreen regression tests deterministic without probing host Bluetooth adapters automatically.
            return;
        }
        peripheralBattery.setEnabled(needed);
    }

    void buildPeripheralBatterySettings(QVBoxLayout *layout)
    {
        auto *prefs = settingsGroup(layout, QStringLiteral("Peripheral battery"),
            QStringLiteral("Reads Bluetooth, Bluetooth LE GATT, Xbox Controller, and external HID batteries."));
        prefs->addWidget(settingsToggle(QStringLiteral("Peripheral battery alerts"),
            QStringLiteral("Show connect, low battery, and full alerts in the pill"), {}, QStringLiteral("EnabledSwitch"),
            option(QStringLiteral("PeripheralBatteryAlerts"), true).toBool(), [this](bool enabled) {
                store(QStringLiteral("PeripheralBatteryAlerts"), enabled);
                peripheralBattery.setAlertsEnabled(enabled);
                return true;
            }));

        const auto levelText = [](int level) { return level ? QStringLiteral("%1%").arg(level) : QStringLiteral("Off"); };
        auto *lowRow = row(nullptr, 10);
        const auto lowLabel = QStringLiteral("Peripheral low battery alert");
        lowRow->addWidget(textLabel(QStringLiteral("Low battery threshold"), 12, theme.foreground, QFont::DemiBold), 1);
        auto *lowButton = actionButton(levelText(option(QStringLiteral("PeripheralBatteryLowAlert"), 20).toInt()));
        lowButton->setAccessibleName(lowLabel);
        lowRow->addWidget(lowButton);
        prefs->addLayout(lowRow);
        QObject::connect(lowButton, &QToolButton::clicked, window, [this, lowButton, lowLabel, levelText] {
            auto *popup = makeSelector(lowButton, lowLabel);
            if (!popup)
                return;
            const int selected = option(QStringLiteral("PeripheralBatteryLowAlert"), 20).toInt();
            auto *list = popup->addList(11, 6);
            const auto add = [&](int value) {
                popup->addChoice(list, levelText(value), [this, lowButton, value, levelText] {
                    store(QStringLiteral("PeripheralBatteryLowAlert"), value);
                    lowButton->setText(levelText(value));
                    peripheralBattery.setLowThreshold(value);
                }, value == selected);
            };
            add(0);
            for (int value = 5; value <= 50; value += 5)
                add(value);
            popup->open(240, Qt::AlignRight);
        });

        prefs->addWidget(settingsToggle(QStringLiteral("Show in compact pill when idle"),
            QStringLiteral("Display connected peripheral percentages when nothing else is active"), {},
            QStringLiteral("EnabledSwitch"), option(QStringLiteral("PeripheralBatteryCompact"), false).toBool(),
            [this](bool enabled) {
                store(QStringLiteral("PeripheralBatteryCompact"), enabled);
                updateCompactStatus();
                return true;
            }));
        prefs->addWidget(settingsToggle(QStringLiteral("Show disconnected devices"),
            QStringLiteral("Include paired peripherals that still expose a last-known percentage"), {},
            QStringLiteral("EnabledSwitch"), option(QStringLiteral("PeripheralBatteryShowDisconnected"), false).toBool(),
            [this](bool enabled) {
                store(QStringLiteral("PeripheralBatteryShowDisconnected"), enabled);
                peripheralBattery.setIncludeDisconnected(enabled);
                return true;
            }));

        if (pluginEnabled(desktopWidgetsPluginId)) {
            auto *desktopGroup = settingsGroup(layout, QStringLiteral("Desktop widget"),
                QStringLiteral("Peripheral Battery is also available as a floating desktop widget."));
            auto *widgetActions = row(nullptr, 8);
            const bool onDesktop = desktopWidgets.isActive(DesktopWidgets::peripheralBatteryId);
            auto *toggleDesktop = actionButton(onDesktop ? QStringLiteral("Remove from desktop")
                                                         : QStringLiteral("Add to desktop"), !onDesktop);
            auto *customizeDesktop = actionButton(QStringLiteral("Customize widget"));
            widgetActions->addWidget(toggleDesktop);
            widgetActions->addWidget(customizeDesktop);
            widgetActions->addStretch();
            desktopGroup->addLayout(widgetActions);
            QObject::connect(toggleDesktop, &QToolButton::clicked, window, [this, onDesktop] {
                desktopWidgets.setActive(DesktopWidgets::peripheralBatteryId, !onDesktop);
                syncPeripheralBatterySettings();
                refreshSettingsPage();
            });
            QObject::connect(customizeDesktop, &QToolButton::clicked, window, [this] {
                openWidgetDetails(DesktopWidgets::peripheralBatteryId);
            });

        }

        auto *detected = settingsGroup(layout, QStringLiteral("Detected peripherals"), {});
        auto *actions = row(nullptr, 8);
        auto *refresh = actionButton(QStringLiteral("Refresh now"));
        refresh->setEnabled(!peripheralBattery.scanning());
        auto *btSettings = actionButton(QStringLiteral("Bluetooth settings"));
        actions->addWidget(refresh);
        actions->addWidget(btSettings);
        actions->addStretch();
        detected->addLayout(actions);
        QObject::connect(refresh, &QToolButton::clicked, window, [this] {
            peripheralBattery.refresh(true);
            refreshSettingsPage();
        });
        QObject::connect(btSettings, &QToolButton::clicked, window, [] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("ms-settings:bluetooth")));
        });
        const auto visible = peripheralBattery.visibleDevices();
        if (visible.isEmpty()) {
            addPluginDescription(detected, peripheralBattery.scanning()
                ? QStringLiteral("Scanning connected peripherals…")
                : QStringLiteral("No battery-reporting peripherals found. Pair a Bluetooth headset, mouse, keyboard, or controller to see its charge here."));
        } else {
            for (const auto &device : visible)
                detected->addWidget(makePeripheralBatteryRow(device, true));
        }
    }

    void buildPanel()
    {
        panel = scroller();
        auto *content = new QWidget;
        auto *layout = column(content, QMargins(panelSideMargin, 24, panelSideMargin, 20), 22);
        layout->addWidget(heading(false));
        moduleArea = new QWidget(content);
        transferCard = new TransferCard(theme);
        QObject::connect(transferCard->cancel, &QAbstractButton::clicked, window, [this] { cancelActiveTransfer(); });
        layout->addWidget(transferCard);
        buildUpdateCard(layout, panelUpdate);
        auto *agents = settingsGroup(layout, QStringLiteral("Agent sessions"), {});
        agentCard = agents->parentWidget();
        auto *entries = new QWidget(agentCard);
        agentRows = column(entries, {}, 8);
        agents->addWidget(entries);
        refreshAgentCard();
        moduleGrid = new QGridLayout(moduleArea);
        moduleGrid->setContentsMargins(0, 0, 0, 0);
        moduleGrid->setSpacing(panelGutter);
        for (int row = 0; row < int(moduleRows.size()); ++row) {
            auto &modules = moduleRows[row];
            for (int index = 0; index < maxPanelColumns; ++index) {
                auto *moduleColumn = new QWidget(moduleArea);
                modules.columns[index] = moduleColumn;
                modules.layouts[index] = column(moduleColumn, {}, panelGutter);
                modules.layouts[index]->setAlignment(Qt::AlignTop);
                moduleGrid->addWidget(moduleColumn, row * 2, index);
            }
        }
        sections[Music] = makeMusic();
        sections[QuickActions] = makeQuick();
        sections[Volume] = makeVolume();
        displayLevels = new QWidget;
        displayLayout = column(displayLevels, {}, 18);
        sections[Brightness] = displayLevels;
        sections[FocusTimer] = makeFocus();
        sections[WeatherSection] = makeWeather();
        sections[LyricsSection] = makeLyricsPanelCard();
        sections[ChromeSection] = makeChromePanelCard();
        sections[NetworkSection] = makeNetworkPanelCard();
        sections[PeripheralBatterySection] = makePeripheralBatteryPanelCard();
        arrangeModules();
        layout->addWidget(moduleArea);
        layout->addWidget(makeFooter());
        panel->setWidget(content);
        content->installEventFilter(window);
        content->setAutoFillBackground(false);
        updateTransferCard();
        arrangeDisplays();
    }

    int preferredSettingsColumns() const
    {
        const int fallback = preferredPanelColumns() == 1 ? 1 : 3;
        return qBound(1, option(QStringLiteral("SettingsColumns"), fallback).toInt(), maxPanelColumns);
    }

    QWidget *panelColumnChoice(bool forSettings)
    {
        const auto title = forSettings ? QStringLiteral("Settings columns") : QStringLiteral("Control center columns");
        const auto key = forSettings ? QStringLiteral("SettingsColumns") : QStringLiteral("PanelColumns");
        const auto preferred = forSettings ? preferredSettingsColumns() : preferredPanelColumns();
        auto *line = new QWidget;
        auto *layout = row(line, 12);
        layout->addWidget(textLabel(title, 12, theme.foreground, QFont::DemiBold));
        layout->addStretch();
        const auto labelFor = [](int count) { return count == 1 ? QStringLiteral("1 column")
                                                             : QStringLiteral("%1 columns").arg(count); };
        auto *button = actionButton(labelFor(preferred));
        button->setAccessibleName(title);
        button->setToolTip(QStringLiteral("Smaller displays use fewer columns when needed."));
        layout->addWidget(button);
        QObject::connect(button, &QToolButton::clicked, button, [this, button, labelFor, forSettings, key, title] {
            auto *popup = makeSelector(button, title);
            if (!popup)
                return;
            auto *entries = popup->addList(maxPanelColumns, maxPanelColumns);
            for (int count = 1; count <= maxPanelColumns; ++count) {
                const auto label = labelFor(count);
                popup->addChoice(entries, label, [this, button, label, count, key] {
                    if (key == QStringLiteral("PanelColumns") && !option(QStringLiteral("SettingsColumns"), {}).isValid())
                        store(QStringLiteral("SettingsColumns"), preferredSettingsColumns());
                    store(key, count);
                    button->setText(label);
                    arrangeModules();
                    updateTrack();
                    place();
                }, (forSettings ? preferredSettingsColumns() : preferredPanelColumns()) == count);
            }
            popup->open(220, Qt::AlignRight);
        });
        return line;
    }

    QVBoxLayout *settingsGroup(QVBoxLayout *parent, const QString &title, const QString &description, bool wrapText = false)
    {
        auto *card = new Surface(theme.card, 20);
        auto *layout = column(card, QMargins(14, 14, 14, 14), 12);
        auto *header = new QVBoxLayout;
        header->setSpacing(3);
        auto *titleLabel = textLabel(title, 13, theme.foreground, QFont::Bold);
        if (wrapText)
            static_cast<CrispLabel *>(titleLabel)->wrapToWidth();
        header->addWidget(titleLabel);
        if (!description.isEmpty()) {
            auto *descriptionLabel = textLabel(description, 10, theme.subtle);
            if (wrapText)
                static_cast<CrispLabel *>(descriptionLabel)->wrapToWidth();
            header->addWidget(descriptionLabel);
        }
        layout->addLayout(header);
        parent->addWidget(card);
        return layout;
    }

    QWidget *segments(const QString &first, const QString &second, bool pickSecond,
                        const QString &key)
    {
        auto *widget = new Surface(theme.hover, 14);
        auto *layout = row(widget, 4);
        layout->setContentsMargins(4, 4, 4, 4);
        const std::array labels{first, second};
        for (int i = 0; i < 2; ++i) {
            const bool selected = i == static_cast<int>(pickSecond);
            auto *button = new MotionButton(theme, labels[i], QSize(0, 32), {},
                selected ? theme.card : QColor(Qt::transparent), selected ? theme.foreground : theme.subtle, 10);
            button->setCaption(labels[i]);
            button->setCheckable(true);
            button->setChecked(selected);
            layout->addWidget(button, 1);
            QObject::connect(button, &QAbstractButton::clicked, window, [this, key, i] {
                const int scrollPosition = preferences->verticalScrollBar()->value();
                store(key, i != 0);
                buildSettings();
                place();
                preferences->verticalScrollBar()->setValue(scrollPosition);
            });
        }
        return widget;
    }

    QWidget *layoutEditor(bool quickActions)
    {
        auto *editor = new LayoutOrderEditor(quickActions ? quickColumns : 1);
        editor->setAccessibleName(quickActions ? QStringLiteral("Quick action order") : QStringLiteral("Panel section order"));
        for (const int index : layoutOrder(quickActions)) {
            const auto title = QString::fromLatin1(quickActions ? quickNames[index] : sectionNames[index]);
            const auto icon = QString::fromLatin1(quickActions ? quickAssets[index] : sectionAssets[index]);
            const bool hasHourlyWeather = !quickActions && index == WeatherSection;
            auto *tile = new LayoutTile(theme, title, quickActions, editor, hasHourlyWeather);
            tile->setVisibleInPanel(quickActions ? quickVisible(index) : sectionVisible(index), icon);
            QWidget *item = tile;
            if (hasHourlyWeather) {
                auto *card = new Surface(theme.quick, 13, theme.cardOutline);
                card->enableHover();
                auto *controls = column(card, QMargins(0, 0, 0, 9), 0);
                controls->addWidget(tile);
                auto *hourlyRow = row();
                hourlyRow->setContentsMargins(44, 0, 34, 0);
                hourlyRow->addWidget(weatherHoursToggle());
                controls->addLayout(hourlyRow);
                item = card;
            }
            tile->card = item;
            item->setProperty("layoutIndex", index);
            editor->append(item);
            QObject::connect(tile, &QAbstractButton::clicked, editor, [this, tile, quickActions, index, icon](bool shown) {
                store(quickActions ? QStringLiteral("QuickVisible/%1").arg(index) : sectionVisibilityKey(index), shown);
                tile->setVisibleInPanel(shown, icon);
                arrangeModules();
                place();
            });
        }
        editor->orderChanged = [this, quickActions](const QStringList &savedOrder) {
            store(quickActions ? QStringLiteral("QuickActionOrder") : QStringLiteral("SectionOrder"), savedOrder);
            arrangeModules();
            place();
        };
        return editor;
    }

    QWidget *settingsToggle(const QString &title, const QString &subtitle, const QString &icon,
                            const QString &switchAsset, bool enabled, std::function<bool(bool)> apply,
                            bool wrapLabels = false)
    {
        auto *widget = new QWidget;
        if (wrapLabels)
            widget->setMinimumHeight(subtitle.isEmpty() ? 24 : 36);
        else
            widget->setFixedHeight(subtitle.isEmpty() ? 24 : 36);
        auto *layout = row(widget, 10);
        if (!icon.isEmpty())
            layout->addWidget(assetLabel(asset(theme, icon, true)));
        auto *labels = new QVBoxLayout;
        labels->setSpacing(1);
        auto *heading = static_cast<CrispLabel *>(textLabel(title, 12, theme.foreground, QFont::DemiBold));
        if (wrapLabels)
            heading->wrapToWidth();
        labels->addWidget(heading);
        if (!subtitle.isEmpty()) {
            auto *description = static_cast<CrispLabel *>(textLabel(subtitle, 10, theme.subtle));
            if (wrapLabels)
                description->wrapToWidth();
            description->setObjectName(QStringLiteral("SettingDescription"));
            labels->addWidget(description);
        }
        layout->addLayout(labels, 1);
        auto *toggle = new MotionButton(theme, title, QSize(38, 22),
            enabled ? asset(theme, switchAsset, true) : QString(), Qt::transparent, {}, 11);
        toggle->setSound(MotionButton::Sound::Toggle);
        toggle->setCheckable(true);
        toggle->setChecked(enabled);
        toggle->setSwitchOff(!enabled);
        layout->addWidget(toggle);
        QObject::connect(toggle, &QAbstractButton::toggled, window, [this, apply, toggle, switchAsset](bool checked) {
            if (!apply(checked)) {
                const QSignalBlocker blocker(toggle);
                toggle->setChecked(!checked);
                return;
            }
            toggle->setIconAsset(checked ? asset(theme, switchAsset, true) : QString());
            toggle->setSwitchOff(!checked);
        });
        return widget;
    }

    void addLyricsSettings(QVBoxLayout *parent)
    {
        const auto &controls = desktopLyrics->settingsControls();
        auto *group = settingsGroup(parent, QStringLiteral("Desktop lyrics"), {});
        group->parentWidget()->setObjectName(QStringLiteral("DesktopLyricsSettings"));
        auto *status = textLabel(controls.status->text(), 10, theme.subtle);
        status->setWordWrap(true);
        group->addWidget(status);
        QObject::connect(controls.status, &QAction::changed, status, [status, action = controls.status] {
            status->setText(action->text());
        });
        const auto addToggle = [this, group](const QString &title, const QString &detail, QAction *action) {
            auto *setting = settingsToggle(title, detail, {}, QStringLiteral("EnabledSwitch"), action->isChecked(),
                                           [action](bool checked) { action->setChecked(checked); return true; });
            auto *toggle = setting->findChild<QAbstractButton *>();
            QObject::connect(action, &QAction::toggled, toggle, &QAbstractButton::setChecked);
            setting->setToolTip(action->toolTip());
            group->addWidget(setting);
        };
        addToggle(QStringLiteral("Show desktop lyrics"), {}, controls.enabled);
        addToggle(QStringLiteral("Online lookup"), QStringLiteral("Sends song details to LRCLIB"), controls.online);
        addToggle(QStringLiteral("Try more lyrics sources"), QStringLiteral("LyricsPlus, Apple catalog and Zarz LRC"), controls.backup);
        addToggle(QStringLiteral("Word lighting"), QStringLiteral("Sung words lift and glow"), controls.lighting);

        const auto addPicker = [this, group](const QString &name, QMenu *choices, bool timing = false) {
            auto *line = new QWidget;
            auto *layout = row(line, 12);
            layout->addWidget(textLabel(name, 12, theme.foreground, QFont::DemiBold));
            layout->addStretch();
            auto *button = actionButton(QString());
            button->setAccessibleName(name);
            layout->addWidget(button);
            const auto updateLabel = [choices, button, timing] {
                auto text = QStringLiteral("Choose");
                for (auto *option : choices->actions()) {
                    if ((timing && !option->isSeparator()) || (option->isCheckable() && option->isChecked())) {
                        text = option->text();
                        break;
                    }
                }
                button->setText(QFontMetrics(button->font()).elidedText(text, Qt::ElideRight, 224));
                button->setToolTip(text);
                button->setEnabled(choices->menuAction()->isEnabled());
            };
            updateLabel();
            if (timing) {
                QObject::connect(choices->actions().first(), &QAction::changed, button, updateLabel);
                QObject::connect(choices->menuAction(), &QAction::changed, button, updateLabel);
            } else {
                for (auto *action : choices->actions())
                    QObject::connect(action, &QAction::toggled, button, updateLabel);
            }
            QObject::connect(button, &QToolButton::clicked, button, [this, button, name, choices, updateLabel] {
                auto *popup = makeSelector(button, name);
                if (!popup)
                    return;
                const auto options = choices->actions();
                auto *entries = popup->addList(int(options.size()), 6);
                for (auto *action : options) {
                    if (action->isSeparator())
                        continue;
                    auto choose = action->isEnabled()
                        ? std::function<void()>([target = QPointer<QAction>(action), updateLabel] {
                              if (target)
                                  target->trigger();
                              updateLabel();
                          })
                        : std::function<void()>();
                    popup->addChoice(entries, action->text(), std::move(choose), action->isChecked());
                }
                popup->open(290, Qt::AlignRight);
            });
            group->addWidget(line);
        };
        addPicker(QStringLiteral("Style"), controls.style);
        addPicker(QStringLiteral("Animation"), controls.animation);
        addPicker(QStringLiteral("Placement"), controls.placement);
        addPicker(QStringLiteral("Text alignment"), controls.alignment);
        addPicker(QStringLiteral("Monitor"), controls.display);
        addPicker(QStringLiteral("Timing"), controls.timing, true);
        auto *import = actionButton(QStringLiteral("Import lyrics…"));
        import->setEnabled(controls.import->isEnabled());
        auto *retry = actionButton(QStringLiteral("Retry lookup"));
        retry->setEnabled(controls.retry->isEnabled());
        auto *actions = row(nullptr, 8);
        actions->addWidget(import);
        actions->addWidget(retry);
        actions->addStretch();
        group->addLayout(actions);
        QObject::connect(import, &QToolButton::clicked, controls.import, &QAction::trigger);
        QObject::connect(controls.import, &QAction::changed, import, [import, action = controls.import] {
            import->setEnabled(action->isEnabled());
        });
        QObject::connect(retry, &QToolButton::clicked, controls.retry, &QAction::trigger);
        QObject::connect(controls.retry, &QAction::changed, retry, [retry, action = controls.retry] {
            retry->setEnabled(action->isEnabled());
        });
    }

    QWidget *settingsToggle(const QString &title, const QString &subtitle, const QString &icon,
                            const QString &switchAsset, const QString &key, std::function<void()> apply)
    {
        return settingsToggle(title, subtitle, icon, switchAsset, option(key, true).toBool(),
                              [this, key, apply](bool checked) {
            store(key, checked);
            apply();
            return true;
        });
    }

    int availableSettingsWidth() const
    {
        const auto *screen = display ? display.data() : QGuiApplication::primaryScreen();
        return screen ? qMax(1, screen->availableGeometry().width() - 2 * padding) : panelWidth;
    }

    static constexpr int settingsGap = 16;
    static constexpr int settingsMargins = 25;

    int availableSettingsColumns() const
    {
        constexpr int minimumCardWidth = 320;
        return qBound(1, (availableSettingsWidth() - 2 * settingsMargins + settingsGap)
                            / (minimumCardWidth + settingsGap), maxPanelColumns);
    }

    int settingsColumns() const { return qMin(availableSettingsColumns(), preferredSettingsColumns()); }

    int settingsWidth(int count) const
    {
        constexpr int comfortableCardWidth = 364;
        const int preferred = count == 1 ? panelWidth
            : 2 * settingsMargins + comfortableCardWidth * count + settingsGap * (count - 1);
        return qMin(availableSettingsWidth(), preferred);
    }

    QWidget *settingsCardGrid(QVBoxLayout &pending, int count)
    {
        auto *cards = new QWidget;
        auto *grid = row(cards, settingsGap);
        std::array<QVBoxLayout *, maxPanelColumns> columns{};
        for (int index = 0; index < count; ++index) {
            auto *stack = new QWidget;
            columns[index] = column(stack, {}, settingsGap);
            grid->addWidget(stack, 1);
        }
        QList<QWidget *> widgets;
        while (auto *item = pending.takeAt(0)) {
            widgets.append(item->widget());
            delete item;
        }
        const int cardWidth = (settingsWidth(count) - 2 * settingsMargins - (count - 1) * settingsGap) / count;
        QList<int> sizes;
        QList<int> order;
        for (int i = 0; i < widgets.size(); ++i) {
            sizes.append(qMax(widgets[i]->heightForWidth(cardWidth), widgets[i]->sizeHint().height()) + settingsGap);
            order.append(i);
        }
        std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return sizes[a] > sizes[b]; });

        QList<int> best(widgets.size(), 0);
        if (count > 1) {
            std::array<int, maxPanelColumns> heights{};
            const auto end = heights.begin() + count;
            for (const int i : order) {
                const auto shortest = std::min_element(heights.begin(), end);
                best[i] = int(shortest - heights.begin());
                *shortest += sizes[i];
            }
            int tallest = *std::max_element(heights.begin(), end);
            heights.fill(0);
            auto candidate = best;
            // Try placements that can improve on the shortest-column layout, skipping equivalent columns.
            const auto balance = [&](auto &&visit, qsizetype index) -> void {
                if (index == order.size()) {
                    tallest = *std::max_element(heights.begin(), end);
                    best = candidate;
                    return;
                }
                const int card = order[index];
                QSet<int> tried;
                for (int column = 0; column < count; ++column) {
                    const int previous = heights[column];
                    if (previous + sizes[card] >= tallest || tried.contains(previous))
                        continue;
                    tried.insert(previous);
                    heights[column] += sizes[card];
                    candidate[card] = column;
                    visit(visit, index + 1);
                    heights[column] = previous;
                }
            };
            balance(balance, 0);
        }
        for (int i = 0; i < widgets.size(); ++i)
            columns[best[i]]->addWidget(widgets[i]);
        for (int index = 0; index < count; ++index)
            columns[index]->addStretch();
        return cards;
    }

    static QStringList pillVisibilityLabels()
    {
        return {QStringLiteral("Always visible"), QStringLiteral("Shortcut · Auto-hide"),
                QStringLiteral("Shortcut · Toggle")};
    }

    void addPillShortcutSettings(QVBoxLayout *layout)
    {
        auto *shortcut = actionButton(pillShortcut().toString(QKeySequence::NativeText));
        shortcut->setAccessibleName(QStringLiteral("Pill shortcut"));
        auto *shortcutRow = row(nullptr, 8);
        shortcutRow->addWidget(textLabel(QStringLiteral("Keyboard shortcut"), 12, theme.foreground), 1);
        shortcutRow->addWidget(shortcut);
        layout->addLayout(shortcutRow);
        QObject::connect(shortcut, &QToolButton::clicked, window, [this, shortcut] {
            QDialog dialog(window);
            dialog.setWindowTitle(QStringLiteral("Pill shortcut"));
            dialog.setMinimumWidth(310);
            dialog.setStyleSheet(QStringLiteral("QDialog { background: %1; }"
                "QLineEdit { background: %2; color: %3; border: 1px solid %4; border-radius: 8px; padding: 8px; }")
                .arg(theme.shell.name(), theme.quick.name(), theme.foreground.name(), theme.outline.name()));
            auto *body = column(&dialog, QMargins(16, 16, 16, 16), 10);
            body->addWidget(textLabel(QStringLiteral("Press a key with Ctrl, Alt, or Windows."), 12, theme.foreground));
            auto *edit = new QKeySequenceEdit(pillShortcut());
            edit->setFont(uiFont(12));
            edit->setMaximumSequenceLength(1);
            body->addWidget(edit);
            auto *feedback = textLabel({}, 11, theme.subtle);
            feedback->hide();
            body->addWidget(feedback);
            auto *buttons = row(nullptr, 8);
            buttons->addStretch();
            auto *cancel = actionButton(QStringLiteral("Cancel"));
            auto *save = actionButton(QStringLiteral("Save"), true);
            buttons->addWidget(cancel);
            buttons->addWidget(save);
            body->addLayout(buttons);
            QObject::connect(cancel, &QAbstractButton::clicked, &dialog, &QDialog::reject);
            QObject::connect(save, &QAbstractButton::clicked, &dialog, [this, edit, feedback, &dialog] {
                if (!setPillShortcut(edit->keySequence())) {
                    feedback->setText(QStringLiteral("That shortcut is unavailable. Try another."));
                    feedback->show();
                    return;
                }
                store(QStringLiteral("PillShortcut"), registeredShortcut.toString(QKeySequence::PortableText));
                dialog.accept();
            });
            if (dialog.exec() == QDialog::Accepted)
                shortcut->setText(registeredShortcut.toString(QKeySequence::NativeText));
        });
        auto *mode = actionButton(pillVisibilityLabels().at(int(pillVisibility())));
        mode->setAccessibleName(QStringLiteral("Pill visibility"));
        auto *modeRow = row(nullptr, 8);
        modeRow->addWidget(textLabel(QStringLiteral("Pill visibility"), 12, theme.foreground), 1);
        modeRow->addWidget(mode);
        layout->addLayout(modeRow);
        const auto directKey = QStringLiteral("ShortcutOpensControlCenter");
        layout->addWidget(settingsToggle(QStringLiteral("Open Control center directly"), {}, {},
            QStringLiteral("EnabledSwitch"), option(directKey, false).toBool(), [this, directKey](bool enabled) {
                store(directKey, enabled);
                return true;
            }));
        auto *hint = textLabel({}, 11, theme.subtle);
        hint->setWordWrap(true);
        layout->addWidget(hint);
        const auto updateHint = [this, hint] {
            const auto visibility = pillVisibility();
            hint->setText(visibility == PillVisibility::Always
                ? QStringLiteral("The pill stays visible.")
                : visibility == PillVisibility::ShortcutAutoHide
                    ? QStringLiteral("The pill hides after 8 seconds in compact view.")
                    : QStringLiteral("Press the shortcut again to hide the pill or close Control center."));
        };
        updateHint();
        QObject::connect(mode, &QToolButton::clicked, window, [this, mode, updateHint] {
            auto *popup = makeSelector(mode, QStringLiteral("Pill visibility"));
            if (!popup)
                return;
            const auto labels = pillVisibilityLabels();
            auto *choices = popup->addList(int(labels.size()), 3);
            for (int index = 0; index < labels.size(); ++index) {
                popup->addChoice(choices, labels.at(index), [this, mode, updateHint, label = labels.at(index), index] {
                    if (index != 0 && registeredShortcut.isEmpty()) {
                        window->showStatus(QStringLiteral("Choose an available pill shortcut first"));
                        return;
                    }
                    stopShortcutSession();
                    store(QStringLiteral("PillVisibility"), index);
                    shortcutSession = index != 0 && view != View::Compact;
                    mode->setText(label);
                    updateHint();
                    applyPillVisibility();
                }, int(pillVisibility()) == index);
            }
            popup->open(275, Qt::AlignRight);
        });
    }

    void addWindowSettings(QVBoxLayout *opening, bool preview = false)
    {
        opening->addWidget(segments(QStringLiteral("Click to open"), QStringLiteral("Hover to open"),
                                    hoverEnabled(), QStringLiteral("OpenOnHover")));
        if (!preview) {
            auto *appearance = row(nullptr, 8);
            appearance->addWidget(textLabel(QStringLiteral("Appearance"), 12, theme.foreground, QFont::DemiBold), 1);
            auto *choice = actionButton(themeMode);
            choice->setAccessibleName(QStringLiteral("Appearance"));
            appearance->addWidget(choice);
            opening->addLayout(appearance);
            QObject::connect(choice, &QToolButton::clicked, window, [this, choice] {
                auto *popup = makeSelector(choice, QStringLiteral("Appearance"));
                if (!popup)
                    return;
                auto *list = popup->addList(4, 4);
                for (const auto &mode : appearanceModes) {
                    popup->addChoice(list, mode, [this, choice, mode] {
                        choice->setText(mode);
                        QTimer::singleShot(0, window, [this, mode] { window->setTheme(mode); });
                    }, mode == themeMode);
                }
                popup->open(220, Qt::AlignRight);
            });
            const auto closeLabels = panelCloseModeLabels();
            auto *closeRow = row(nullptr, 8);
            closeRow->addWidget(textLabel(QStringLiteral("Close control center"), 12, theme.foreground, QFont::DemiBold), 1);
            auto *closeButton = actionButton(closeLabels.at(int(panelCloseMode())));
            closeButton->setAccessibleName(QStringLiteral("Close control center"));
            closeButton->setAccessibleDescription(closeButton->text());
            closeRow->addWidget(closeButton);
            opening->addLayout(closeRow);
            auto *closeHint = textLabel({}, 10, theme.subtle);
            closeHint->setWordWrap(true);
            const auto updateCloseHint = [this, closeHint] {
                const auto mode = panelCloseMode();
                closeHint->setText(mode == PanelCloseMode::MinimizeButton
                    ? QStringLiteral("Stays open until you press the minimize button or Escape.")
                    : mode == PanelCloseMode::ClickOutside
                        ? QStringLiteral("Closes when you click outside WinLook.")
                        : QStringLiteral("Closes shortly after your pointer leaves WinLook."));
            };
            updateCloseHint();
            opening->addWidget(closeHint);
            QObject::connect(closeButton, &QToolButton::clicked, window, [this, closeButton, closeLabels, updateCloseHint] {
                auto *popup = makeSelector(closeButton, QStringLiteral("Close control center"));
                if (!popup)
                    return;
                auto *list = popup->addList(int(closeLabels.size()), int(closeLabels.size()));
                for (int index = 0; index < closeLabels.size(); ++index) {
                    const auto label = closeLabels.at(index);
                    popup->addChoice(list, label, [this, closeButton, label, index, updateCloseHint] {
                        store(QStringLiteral("PanelCloseMode"), index);
                        closeButton->setText(label);
                        closeButton->setAccessibleDescription(label);
                        updateCloseHint();
                        if (dismissOnOutsideClick() && !window->isActiveWindow())
                            activateWindowForOutsideClick();
                        if (!dismissOnLeave())
                            closeDelay.stop();
                    }, int(panelCloseMode()) == index);
                }
                popup->open(240, Qt::AlignRight);
            });
        }
        opening->addWidget(settingsToggle(QStringLiteral("Run at startup"), QStringLiteral("Open WinLook when you sign in"),
            {}, QStringLiteral("EnabledSwitch"), startsAtSignIn(), [this](bool enabled) {
                if (setStartsAtSignIn(enabled))
                    return true;
                window->showStatus(QStringLiteral("Couldn’t update Windows startup"));
                return false;
            }));
        if (preview)
            addPillShortcutSettings(opening);
        if (!preview) {
            opening->addWidget(settingsToggle(QStringLiteral("Hide on the main screen in fullscreen"), {},
                {}, QStringLiteral("EnabledSwitch"), option(QStringLiteral("HidePillFullscreen"), false).toBool(),
                [this](bool enabled) {
                    store(QStringLiteral("HidePillFullscreen"), enabled);
                    syncFullscreenCheck();
                    return true;
                }));
            opening->addWidget(settingsToggle(QStringLiteral("Hide from screenshots and recordings"),
                QStringLiteral("Applies to Windows capture tools that support exclusion"), {},
                QStringLiteral("EnabledSwitch"), captureExcluded(), [this](bool enabled) {
                    if (!setPillCaptureExcluded(window->winId(), enabled)) {
                        window->showStatus(QStringLiteral("Windows couldn’t change capture visibility"));
                        return false;
                    }
                    store(QStringLiteral("ExcludePillFromCapture"), enabled);
                    applyCapturePreference();
                    return true;
                }));
            opening->addWidget(settingsToggle(QStringLiteral("Always on top"), {}, {}, QStringLiteral("EnabledSwitch"),
                QStringLiteral("AlwaysOnTop"), [this] {
                    applyPillStacking();
                    updatePinnedWindows();
                }));
            opening->addWidget(settingsToggle(QStringLiteral("Hide idle pill"), QStringLiteral("Point at the top-center pill to reveal it"),
                {}, QStringLiteral("EnabledSwitch"), oledMode, [this](bool enabled) {
                    oledMode = enabled;
                    store(QStringLiteral("OledMode"), enabled);
                    for (auto *mirror : std::as_const(monitorPills))
                        mirror->setOledMode(enabled);
                    return true;
                }));
        }
        opening->addWidget(settingsToggle(QStringLiteral("WinLook sounds"), QStringLiteral("Button and slider feedback"),
            {}, QStringLiteral("EnabledSwitch"), QStringLiteral("InterfaceSounds"), [this] {
                uiSoundsEnabled = option(QStringLiteral("InterfaceSounds"), true).toBool();
                if (!uiSoundsEnabled) {
                    transferSounds.clear();
                    transferSoundTimer.stop();
                    sliderTick().stop();
                    sliderSwipe().stop();
                    PlaySoundW(nullptr, nullptr, 0);
                }
            }));
        if (!preview) {
            auto *replay = actionButton(QStringLiteral("Replay welcome animation"));
            opening->addWidget(replay, 0, Qt::AlignLeft);
            QObject::connect(replay, &QToolButton::clicked, window, [this] {
                changeView(View::Compact);
                onboarding = Onboarding::Pending;
                startOnboarding();
            });
            auto *replayWake = actionButton(QStringLiteral("Replay wake greeting"));
            opening->addWidget(replayWake, 0, Qt::AlignLeft);
            QObject::connect(replayWake, &QToolButton::clicked, window, [this] {
                changeView(View::Compact);
                lastWakeGreeting.invalidate();
                wakeDelay.start();
            });
        }
    }

    void addLayoutSettings(QVBoxLayout &cards)
    {
        auto *quickGroup = settingsGroup(&cards, QStringLiteral("Quick actions"),
            QStringLiteral("Click to show or hide. Drag to move."));
        quickGroup->addWidget(layoutEditor(true));

        auto *panelGroup = settingsGroup(&cards, QStringLiteral("Panel layout"),
            QStringLiteral("Drag to reorder. Click to show or hide."));
        panelGroup->addWidget(panelColumnChoice(false));
        panelGroup->addWidget(panelColumnChoice(true));
        panelGroup->addWidget(layoutEditor(false));
    }

    void addUpdateSettings(QVBoxLayout &cards)
    {
        if (checkUpdates) {
            auto *group = settingsGroup(&cards, QStringLiteral("Update preferences"), {});
            updatePreferences = group->parentWidget();
            const auto addToggle = [this, group](QAction *action, const QString &detail) {
                auto *line = settingsToggle(action->text(), detail, {}, QStringLiteral("EnabledSwitch"),
                                            action->isChecked(), [action](bool checked) {
                    action->setChecked(checked);
                    return true;
                });
                auto *switchButton = line->findChild<QAbstractButton *>();
                QObject::connect(action, &QAction::toggled, switchButton, &QAbstractButton::setChecked);
                group->addWidget(line);
            };
            addToggle(automaticUpdates, QStringLiteral("Check GitHub once a day"));
            addToggle(startupUpdateCheck, {});
            addToggle(unsignedUpdates, QStringLiteral("Require the GitHub checksum"));
            auto *actions = row(nullptr, 8);
            group->addLayout(actions);
            auto *check = actionButton(checkUpdates->text());
            actions->addWidget(check);
            QObject::connect(check, &QToolButton::clicked, checkUpdates, &QAction::trigger);
            const auto addAction = [&](QAction *action, const QString &caption, bool primary) {
                if (!action)
                    return;
                auto *button = actionButton(caption, primary);
                actions->addWidget(button);
                const auto sync = [button, action] {
                    button->setVisible(action->isVisible());
                    button->setEnabled(action->isEnabled());
                    button->setToolTip(action->toolTip());
                };
                sync();
                QObject::connect(action, &QAction::changed, button, sync);
                QObject::connect(button, &QAbstractButton::clicked, action, &QAction::trigger);
            };
            addAction(installUpdate, QStringLiteral("Install update"), true);
            addAction(cancelUpdateDownload, QStringLiteral("Cancel download"), false);
            actions->addStretch();
        }
    }

    void addDisplaySettings(QVBoxLayout &cards)
    {
        auto *pillGroup = settingsGroup(&cards, QStringLiteral("Pill displays"),
                                        QStringLiteral("Show the pill on one or more displays."));
        const auto selectedPillDisplays = pillDisplays();
        const auto screens = QGuiApplication::screens();
        for (qsizetype i = 0; i < screens.size(); ++i) {
            auto *screen = screens.at(i);
            auto name = monitorIdentities.value(screen->name().toCaseFolded()).name;
            if (name.isEmpty())
                name = screen->model().trimmed();
            if (name.isEmpty())
                name = QStringLiteral("Display %1").arg(i + 1);
            const bool primary = screen == QGuiApplication::primaryScreen();
            const auto description = primary ? QStringLiteral("Monitor %1 · Main display").arg(i + 1)
                                             : QStringLiteral("Monitor %1").arg(i + 1);
            pillGroup->addWidget(settingsToggle(name, description, QStringLiteral("MainDisplayMonitor"),
                primary ? QStringLiteral("EnabledSwitch") : QStringLiteral("EnabledSwitch1"),
                selectedPillDisplays.contains(screen), [this, target = QPointer<QScreen>(screen)](bool enabled) {
                    return setPillDisplay(target, enabled);
                }));
        }

        auto *monitorGroup = settingsGroup(&cards, QStringLiteral("Brightness sliders"),
                                            QStringLiteral("Choose which displays to show."));
        if (displays.isEmpty())
            monitorGroup->addWidget(textLabel(QStringLiteral("Detecting displays…"), 11, theme.subtle));
        for (int i = 0; i < displays.size(); ++i) {
            const auto &monitor = displays[i];
            auto *setting = settingsToggle(monitor.name, displayDescription(i), QStringLiteral("MainDisplayMonitor"),
                i == 0 ? QStringLiteral("EnabledSwitch") : QStringLiteral("EnabledSwitch1"),
                displayKey(monitor.id), [this] { arrangeDisplays(); place(); });
            monitorGroup->addWidget(setting);
            displayDescriptions.insert(monitor.id, setting->findChild<QLabel *>(QStringLiteral("SettingDescription")));
        }
    }

    void addSettingsOverview(QVBoxLayout &cards)
    {
        addLayoutSettings(cards);
        addWindowSettings(settingsGroup(&cards, QStringLiteral("Window and sound"), {}));
        addPillShortcutSettings(settingsGroup(&cards, QStringLiteral("Pill shortcut"), {}));

        auto *more = settingsGroup(&cards, QStringLiteral("More settings"), {});
        auto *entries = column(nullptr, {}, 3);
        more->addLayout(entries);
        const auto addEntry = [&](const QString &title, const QString &icon, std::function<void()> open) {
            auto *entry = new SelectorRow(theme, title, false, {}, asset(theme, icon));
            entry->setAccessibleName(QStringLiteral("Open %1").arg(title.toLower()));
            auto *arrow = textLabel(QStringLiteral("›"), 21, theme.subtle);
            arrow->setAttribute(Qt::WA_TransparentForMouseEvents);
            auto *line = row(entry);
            line->setContentsMargins(0, 0, 12, 0);
            line->addStretch();
            line->addWidget(arrow);
            entries->addWidget(entry);
            QObject::connect(entry, &QAbstractButton::clicked, window, std::move(open));
        };
        for (const auto &destination : settingsDestinations) {
            if (destination.page == SettingsPage::Updates && !checkUpdates)
                continue;
            addEntry(QString::fromLatin1(destination.title), QString::fromLatin1(destination.icon),
                     [this, page = destination.page] { openSettingsPage(page, 0); });
        }
        addEntry(QStringLiteral("Plugins"), QStringLiteral("Settings"), [this] { showPlugins(); });
        if (pluginEnabled(desktopWidgetsPluginId))
            addEntry(QStringLiteral("Widgets"), QStringLiteral("DeviceTablet"), [this] { showWidgets(); });
    }

    void addCategorySettings(QVBoxLayout &cards)
    {
        switch (settingsPage) {
        case SettingsPage::Displays:
            addDisplaySettings(cards);
            break;
        case SettingsPage::NotificationHistory:
            addNotificationHistoryPage(cards);
            break;
        case SettingsPage::NotificationDetail:
            addNotificationHistoryDetail(cards);
            break;
        case SettingsPage::Alerts:
            addWindowsNotificationSettings(cards);
            addNotificationHistorySettings(cards);
            addBatterySettings(cards);
            break;
        case SettingsPage::ClipboardHistory:
            addClipboardHistorySettings(cards);
            break;
        case SettingsPage::ClipboardDetail:
            addClipboardHistoryDetail(cards);
            break;
        case SettingsPage::Devices:
            addDeviceSettings(cards);
            break;
        case SettingsPage::Updates:
            addUpdateSettings(cards);
            break;
        default:
            break;
        }
    }

    void addDeviceSettings(QVBoxLayout &cards)
    {
        const auto profiles = usbProfiles();
        if (profiles.isEmpty()) {
            settingsGroup(&cards, QStringLiteral("USB devices"), scanningUsbDevices
                ? QStringLiteral("Looking for connected devices…") : QStringLiteral("Connect a USB device to customize its alert."), true);
            return;
        }
        auto ids = profiles.keys();
        std::stable_sort(ids.begin(), ids.end(), [&](const QString &left, const QString &right) {
            return QString::localeAwareCompare(usbDisplayName(profiles.value(left).toMap()),
                                               usbDisplayName(profiles.value(right).toMap())) < 0;
        });
        const auto nameForIcon = [](int value) {
            return value < 0 ? QStringLiteral("Automatic") : QString::fromLatin1(usbIconNames[int(validUsbIcon(value))]);
        };
        for (const auto &id : ids) {
            const auto profile = profiles.value(id).toMap();
            const auto detectedName = usbDisplayName({{QStringLiteral("name"), profile.value(QStringLiteral("name"))}});
            auto *group = settingsGroup(&cards, detectedName, {}, true);
            auto *field = settingsField(profile.value(QStringLiteral("customName")).toString(), QStringLiteral("Use device name"));
            field->setFixedHeight(32);
            field->setMaxLength(80);
            field->setAccessibleName(QStringLiteral("Device name"));
            field->setAccessibleDescription(detectedName);
            const auto nameKey = QStringLiteral("customName");
            auto *fields = new QGridLayout;
            fields->setContentsMargins(0, 0, 0, 0);
            fields->setHorizontalSpacing(14);
            fields->setVerticalSpacing(10);
            fields->setColumnStretch(1, 1);
            group->addLayout(fields);
            fields->addWidget(textLabel(QStringLiteral("Alert name"), 12, theme.foreground), 0, 0);
            fields->addWidget(field, 0, 1);
            QObject::connect(field, &QLineEdit::editingFinished, window, [this, field, id, nameKey] {
                if (!field->isModified())
                    return;
                const auto value = field->text().trimmed();
                changeUsbProfile(id, nameKey, value);
                field->setText(value);
                field->setModified(false);
            });

            fields->addWidget(textLabel(QStringLiteral("Alert icon"), 12, theme.foreground), 1, 0);
            const auto iconKey = QStringLiteral("customIcon");
            const int selected = profile.value(iconKey, -1).toInt();
            auto *choice = actionButton(nameForIcon(selected));
            choice->setAccessibleName(QStringLiteral("Alert icon"));
            choice->setAccessibleDescription(choice->text());
            choice->setIcon(QIcon(usbIconAsset(theme, usbDisplayIcon(profile))));
            choice->setIconSize(QSize(18, 18));
            choice->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            const int labelWidth = choice->fontMetrics().horizontalAdvance(QStringLiteral("Headphones"));
            choice->setFixedSize(labelWidth + 46, 32);
            fields->addWidget(choice, 1, 1, Qt::AlignLeft);
            QObject::connect(choice, &QToolButton::clicked, window, [this, choice, id, iconKey, nameForIcon] {
                auto *popup = makeSelector(choice, QStringLiteral("Alert icon"));
                if (!popup)
                    return;
                const auto profile = usbProfiles().value(id).toMap();
                const int selected = profile.value(iconKey, -1).toInt();
                auto *choices = popup->addList(int(usbIconNames.size()) + 1, int(usbIconNames.size()) + 1);
                for (int index = -1; index < int(usbIconNames.size()); ++index) {
                    const auto label = nameForIcon(index);
                    const auto kind = validUsbIcon(index >= 0 ? index : profile.value(QStringLiteral("icon")).toInt());
                    const auto artwork = usbIconAsset(theme, kind);
                    popup->addChoice(choices, label, [this, choice, id, index, iconKey, label, artwork] {
                        changeUsbProfile(id, iconKey, index);
                        choice->setText(label);
                        choice->setIcon(QIcon(artwork));
                        choice->setAccessibleDescription(label);
                    }, index == selected, {}, artwork);
                }
                popup->open(225, Qt::AlignRight);
            });
        }
    }

    void addBatterySettings(QVBoxLayout &cards)
    {
        auto *group = settingsGroup(&cards, QStringLiteral("Battery alerts"), {});
        const auto chargerKey = QStringLiteral("ChargerAlerts");
        group->addWidget(settingsToggle(QStringLiteral("Charger connected or disconnected"), {}, {},
            QStringLiteral("EnabledSwitch"), option(chargerKey, true).toBool(), [this, chargerKey](bool enabled) {
                store(chargerKey, enabled);
                return true;
            }));
        const auto levelText = [](int level) { return level ? QStringLiteral("%1%").arg(level) : QStringLiteral("Off"); };
        const auto addThreshold = [&](const QString &label, const QString &key, int fallback, int first, int last) {
            auto *line = row(nullptr, 10);
            line->addWidget(textLabel(label, 12, theme.foreground, QFont::DemiBold), 1);
            auto *button = actionButton(levelText(option(key, fallback).toInt()));
            button->setAccessibleName(label);
            button->setAccessibleDescription(button->text());
            line->addWidget(button);
            group->addLayout(line);
            QObject::connect(button, &QToolButton::clicked, window, [this, button, label, key, fallback, first, last, levelText] {
                auto *popup = makeSelector(button, label);
                if (!popup)
                    return;
                auto *list = popup->addList((last - first) / 5 + 2, 6);
                const int selected = option(key, fallback).toInt();
                const auto add = [&](int value) {
                    popup->addChoice(list, levelText(value), [this, button, key, value, levelText] {
                        store(key, value);
                        button->setText(levelText(value));
                        button->setAccessibleDescription(levelText(value));
                    }, value == selected);
                };
                add(0);
                for (int value = first; value <= last; value += 5)
                    add(value);
                popup->open(250);
            });
        };
        addThreshold(QStringLiteral("Low battery alert"), QStringLiteral("BatteryLowAlert"), 20, 5, 50);
        addThreshold(QStringLiteral("Charge level alert"), QStringLiteral("BatteryChargeAlert"), 100, 50, 100);

        auto *styleLine = row(nullptr, 10);
        const auto styleTitle = QStringLiteral("Charger wave");
        styleLine->addWidget(textLabel(styleTitle, 12, theme.foreground, QFont::DemiBold), 1);
        const auto waveName = [](BatteryWave wave) { return QString::fromLatin1(batteryWaveNames[int(wave)]); };
        auto *style = actionButton(waveName(batteryWave()));
        style->setAccessibleName(styleTitle);
        style->setAccessibleDescription(style->text());
        styleLine->addWidget(style);
        group->addLayout(styleLine);

        auto *surface = new Surface(theme.shell, 28);
        auto *preview = new NotificationBanner(theme, surface);
        preview->setObjectName(QStringLiteral("BatteryWavePreview"));
        preview->setFixedHeight(56);
        column(surface)->addWidget(preview);
        group->addWidget(surface);
        preview->previewBatteryWave(batteryWave(), false);
        auto *replay = actionButton(QStringLiteral("Preview wave"));
        group->addWidget(replay, 0, Qt::AlignLeft);
        QObject::connect(replay, &QToolButton::clicked, window,
                         [this, preview] { preview->previewBatteryWave(batteryWave(), true); });
        QObject::connect(style, &QToolButton::clicked, window, [this, style, preview, styleTitle, waveName] {
            auto *popup = makeSelector(style, styleTitle);
            if (!popup)
                return;
            auto *choices = popup->addList(int(batteryWaveNames.size()), int(batteryWaveNames.size()));
            for (int index = 0; index < int(batteryWaveNames.size()); ++index) {
                const auto wave = BatteryWave(index);
                const auto label = waveName(wave);
                popup->addChoice(choices, label, [this, style, preview, wave, label] {
                    store(QStringLiteral("BatteryWave"), int(wave));
                    style->setText(label);
                    style->setAccessibleDescription(label);
                    preview->previewBatteryWave(wave, true);
                }, wave == batteryWave());
            }
            popup->open(240, Qt::AlignRight);
        });
    }

    void addChromeSettings(QVBoxLayout *cards)
    {
        auto *chrome = settingsGroup(cards, QStringLiteral("Chrome companion settings"),
            QStringLiteral("In chrome://extensions, load the folder unpacked."));
        auto *chromeActions = new QWidget;
        auto *chromeButtons = row(chromeActions, 8);
        auto *openFolder = actionButton(QStringLiteral("Open extension folder"));
        auto *copyKey = actionButton(QStringLiteral("Copy pairing key"));
        chromeButtons->addWidget(openFolder);
        chromeButtons->addWidget(copyKey);
        chromeButtons->addStretch();
        chrome->addWidget(chromeActions);
        if (pluginEnabled(downloadId)) {
            auto *download = actionButton(QStringLiteral("Download current video"));
            chrome->addWidget(download);
            QObject::connect(download, &QToolButton::clicked, download, [this] {
                auto *api = downloads();
                const auto url = api && browser ? api->videoUrl(browser->matching(playback).id) : QString{};
                if (url.isEmpty()) {
                    window->showStatus(QStringLiteral("No matching YouTube video."));
                    return;
                }
                downloadLink = url;
                if (panelDownloadLink)
                    panelDownloadLink->setText(url);
                selectedPlugin = downloadId;
                openSettingsPage(SettingsPage::PluginDetails, 0);
            });
        }
        QObject::connect(openFolder, &QToolButton::clicked, window, &ControlCenter::chromeCompanionFolderRequested);
        QObject::connect(copyKey, &QToolButton::clicked, window, &ControlCenter::chromeCompanionKeyRequested);
    }

    void bookmarkStatus(const QString &message)
    {
        if (view == View::Settings && settingsPage == SettingsPage::VideoBookmarks && bookmarkFeedback) {
            bookmarkFeedback->setText(message);
            bookmarkFeedback->setVisible(!message.isEmpty());
            place();
            return;
        }
        window->showStatus(message);
    }

    void updateBookmarkTile()
    {
        if (!bookmarkButton)
            return;
        const auto caption = bookmarkPending ? QStringLiteral("Saving…") :
            bookmarkTileStatus.isEmpty() ? QStringLiteral("Save your spot") : bookmarkTileStatus;
        bookmarkButton->setSubcaption(caption);
        bookmarkButton->setAccessibleDescription(caption);
    }

    void setBookmarkTileStatus(const QString &caption)
    {
        bookmarkTileStatus = caption;
        if (caption.isEmpty())
            bookmarkTileFeedback.stop();
        else
            bookmarkTileFeedback.start(3200);
        updateBookmarkTile();
    }

    bool saveBookmarkCapture(const QJsonObject &capture)
    {
        auto item = VideoBookmark::fromCapture(capture);
        if (!item)
            return false;
        item->note = capture.value(QStringLiteral("note")).toString().trimmed().left(500);
        if (!videoBookmarks.save(*item))
            return false;
        setBookmarkTileStatus(QStringLiteral("Saved"));
        auto message = item->kind == VideoBookmark::Kind::Link ? QStringLiteral("Link saved")
            : QStringLiteral("Saved at %1").arg(item->positionLabel());
        if (item->kind == VideoBookmark::Kind::Video && !item->seekable)
            message += QStringLiteral(" · Player can’t seek");
        bookmarkStatus(message);
        return true;
    }

    void showManualBookmark(const QJsonObject &details)
    {
        if (view != View::Panel || !bookmarkButton || !bookmarkButton->isVisible()) {
            bookmarkStatus(QStringLiteral("Open Control center to enter the bookmark manually."));
            return;
        }
        auto *popup = makeSelector(bookmarkButton, QStringLiteral("Save bookmark manually"));
        if (!popup)
            return;
        auto *form = new QWidget(popup);
        auto *fields = column(form, QMargins(4, 0, 4, 0), 6);
        auto *message = textLabel(details.value(QStringLiteral("reason")).toString(), 11, theme.subtle);
        message->setWordWrap(true);
        fields->addWidget(message);
        auto *url = settingsField(details.value(QStringLiteral("url")).toString(), QStringLiteral("Page URL or local PDF path"));
        auto *title = settingsField(details.value(QStringLiteral("title")).toString(), QStringLiteral("Title (optional)"));
        auto *page = settingsField({}, details.value(QStringLiteral("pdf")).toBool() ? QStringLiteral("Page shown in the PDF")
                                                                                    : QStringLiteral("PDF page (optional)"));
        auto *note = settingsField({}, QStringLiteral("Note (optional)"));
        for (const auto &[field, name, limit] : {std::tuple(url, QStringLiteral("Page URL or local PDF path"), 8192),
                 std::tuple(title, QStringLiteral("Title"), 250), std::tuple(page, QStringLiteral("PDF page"), 6),
                 std::tuple(note, QStringLiteral("Note"), 500)}) {
            field->setAccessibleName(name);
            field->setMaxLength(limit);
            fields->addWidget(field);
        }
        auto *actions = row(nullptr, 6);
        if (details.value(QStringLiteral("pairing")).toBool()) {
            auto *pair = actionButton(QStringLiteral("Copy pairing key"));
            actions->addWidget(pair);
            QObject::connect(pair, &QToolButton::clicked, window, &ControlCenter::chromeCompanionKeyRequested);
        }
        actions->addStretch();
        auto *save = actionButton(QStringLiteral("Save bookmark"), true);
        actions->addWidget(save);
        fields->addLayout(actions);
        popup->addContent(form);
        QObject::connect(save, &QToolButton::clicked, popup, [this, popup, url, title, page, note, message, details] {
            const auto raw = url->text().trimmed();
            const QFileInfo local(raw);
            const auto address = local.isAbsolute() && local.suffix().compare(QStringLiteral("pdf"), Qt::CaseInsensitive) == 0
                ? QUrl::fromLocalFile(local.absoluteFilePath()) : QUrl(raw, QUrl::StrictMode);
            const bool pdf = details.value(QStringLiteral("pdf")).toBool() || !page->text().trimmed().isEmpty()
                || address.path().endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive);
            bool numberValid = false;
            const int number = page->text().trimmed().toInt(&numberValid);
            if (pdf && (!numberValid || number < 1 || number > 999999)) {
                message->setText(QStringLiteral("Enter the page number shown in the PDF."));
                page->setFocus();
                return;
            }
            const auto label = title->text().trimmed();
            if (!pluginEnabled(videoBookmarksPluginId) || !saveBookmarkCapture({
                    {QStringLiteral("url"), address.toString()}, {QStringLiteral("title"), label},
                    {QStringLiteral("kind"), pdf ? QStringLiteral("pdf") : QStringLiteral("link")},
                    {QStringLiteral("pageNumber"), number}, {QStringLiteral("note"), note->text()}})) {
                message->setText(QStringLiteral("Enter a valid web URL or a local PDF path."));
                return;
            }
            popup->close();
        });
        popup->open(400);
        (details.value(QStringLiteral("pdf")).toBool() && !url->text().isEmpty() ? page : url)->setFocus();
    }

    void saveBookmarkResult(const QJsonObject &result, const QString &error)
    {
        if (!pluginEnabled(videoBookmarksPluginId))
            return;
        if (const auto manual = result.value(QStringLiteral("manual")).toObject(); !manual.isEmpty()) {
            showManualBookmark(manual);
            return;
        }
        const auto failure = error.isEmpty() ? result.value(QStringLiteral("error")).toString().left(220) : error;
        if (!failure.isEmpty()) {
            setBookmarkTileStatus(QStringLiteral("Try again"));
            bookmarkStatus(failure);
            return;
        }
        const auto capture = result.value(result.contains(QStringLiteral("reading")) ? QStringLiteral("reading")
                                                                                      : QStringLiteral("video")).toObject();
        if (!saveBookmarkCapture(capture)) {
            setBookmarkTileStatus(QStringLiteral("Try again"));
            bookmarkStatus(QStringLiteral("Couldn’t save the bookmark position."));
        }
    }

    void bookmarkCurrentPage()
    {
        if (!pluginEnabled(videoBookmarksPluginId) || bookmarkPending)
            return;
        if (!browser || !pluginEnabled(QStringLiteral("chrome-companion"))) {
            showManualBookmark({{QStringLiteral("reason"), QStringLiteral("Pair the Chrome companion to read a position automatically.")}});
            return;
        }
        bookmarkPending = true;
        setBookmarkTileStatus({});
        browser->requestBookmark({{QStringLiteral("action"), QStringLiteral("discover")}, {QStringLiteral("pages"), true}},
            [this, guard = QPointer<ControlCenter>(window)](QJsonObject result, QString error) {
                if (!guard)
                    return;
                bookmarkPending = false;
                updateBookmarkTile();
                const auto choices = result.value(QStringLiteral("candidates")).toArray();
                if (choices.isEmpty()) {
                    if (result.value(QStringLiteral("notDispatched")).toBool() && !error.isEmpty())
                        showManualBookmark({{QStringLiteral("reason"), error}, {QStringLiteral("pairing"), true}});
                    else
                        saveBookmarkResult(result, error);
                    return;
                }
                if (view != View::Panel || !bookmarkButton || !bookmarkButton->isVisible()) {
                    bookmarkStatus(QStringLiteral("Open Control center to choose a video."));
                    return;
                }
                auto *popup = makeSelector(bookmarkButton, QStringLiteral("Choose a video"));
                if (!popup)
                    return;
                auto *list = popup->addList(int(choices.size()), 6);
                for (const auto &entry : choices) {
                    const auto choice = entry.toObject();
                    const auto token = choice.value(QStringLiteral("choice")).toString().left(80);
                    const auto caption = QStringLiteral("%1 · %2").arg(
                        choice.value(QStringLiteral("title")).toString().left(250), choice.value(QStringLiteral("site")).toString().left(150));
                    popup->addChoice(list, caption, [this, guard, token] {
                        bookmarkPending = true;
                        updateBookmarkTile();
                        browser->requestBookmark({{QStringLiteral("action"), QStringLiteral("capture")},
                            {QStringLiteral("choice"), token}}, [this, guard](QJsonObject video, QString error) {
                            if (guard) {
                                bookmarkPending = false;
                                updateBookmarkTile();
                                saveBookmarkResult(video, error);
                            }
                        });
                    });
                }
                popup->open(420, Qt::AlignLeft);
            });
    }

    void openVideoBookmark(const VideoBookmark &item)
    {
        const auto link = item.shareableLink();
        const bool pdf = item.kind == VideoBookmark::Kind::Pdf;
        if (!link.isEmpty() && !pdf) {
            bookmarkStatus(!QDesktopServices::openUrl(link) ? QStringLiteral("Couldn’t open the bookmarked page.")
                : item.kind == VideoBookmark::Kind::Link ? QStringLiteral("Bookmark opened.")
                : QStringLiteral("Opened the link at %1").arg(item.positionLabel()));
            return;
        }
        const bool article = item.kind == VideoBookmark::Kind::Article;
        if ((!article && !pdf && !item.seekable) || !browser || !pluginEnabled(videoBookmarksPluginId) ||
            !pluginEnabled(QStringLiteral("chrome-companion"))) {
            openBookmarkPage(item);
            return;
        }
        bookmarkStatus(QStringLiteral("Opening in Chrome…"));
        QJsonObject command{{QStringLiteral("action"), QStringLiteral("open")}, {QStringLiteral("url"), item.page},
            {QStringLiteral("seconds"), item.seconds}, {QStringLiteral("sourceKey"), item.sourceKey},
            {QStringLiteral("seekable"), item.seekable}};
        if (article) {
            command.insert(QStringLiteral("kind"), QStringLiteral("article"));
            command.insert(QStringLiteral("progress"), item.readingProgress);
            if (item.sectionOffset) {
                command.insert(QStringLiteral("section"), item.section);
                command.insert(QStringLiteral("sectionOffset"), *item.sectionOffset);
            }
        } else if (pdf) {
            command.insert(QStringLiteral("kind"), QStringLiteral("pdf"));
            command.insert(QStringLiteral("url"), link.toString());
        }
        browser->requestBookmark(command, [this, guard = QPointer<ControlCenter>(window), item](QJsonObject reply, QString error) {
            if (!guard)
                return;
            if (reply.value(QStringLiteral("notDispatched")).toBool() ||
                (item.kind == VideoBookmark::Kind::Pdf && reply.value(QStringLiteral("pdfOpenFailed")).toBool())) {
                openBookmarkPage(item);
                return;
            }
            const auto response = reply.value(QStringLiteral("error")).toString().left(220);
            bookmarkStatus(reply.value(QStringLiteral("opened")).toBool()
                ? QStringLiteral("Opened at %1").arg(item.positionLabel())
                : !error.isEmpty() ? error : !response.isEmpty() ? response
                : QStringLiteral("Chrome couldn’t restore the bookmark position."));
        });
    }

    void openBookmarkPage(const VideoBookmark &item)
    {
        const auto url = QUrl(item.page);
        const auto target = item.kind == VideoBookmark::Kind::Pdf && !url.isLocalFile() ? item.shareableLink() : url;
        bookmarkStatus(QDesktopServices::openUrl(target)
            ? QStringLiteral("Page opened. Saved position: %1.").arg(item.positionLabel())
            : QStringLiteral("Couldn’t open the bookmarked page."));
    }

    void editVideoBookmark(VideoBookmark item)
    {
        QDialog dialog(window);
        dialog.setWindowTitle(QStringLiteral("Edit bookmark"));
        dialog.setMinimumWidth(365);
        dialog.setStyleSheet(QStringLiteral("QDialog { background: %1; }").arg(theme.shell.name()));
        auto *body = column(&dialog, QMargins(16, 16, 16, 16), 8);
        const auto positionLabel = item.kind == VideoBookmark::Kind::Article ? QStringLiteral("Reading progress (%)")
            : item.kind == VideoBookmark::Kind::Pdf ? QStringLiteral("PDF page") : QStringLiteral("Time (HH:MM:SS)");
        const auto originalPosition = item.kind == VideoBookmark::Kind::Article ? QString::number(qRound(item.readingProgress * 100))
            : item.kind == VideoBookmark::Kind::Pdf ? QString::number(item.pdfPage) : VideoBookmark::timestamp(item.seconds);
        auto *title = settingsField(item.title, {});
        auto *position = settingsField(originalPosition, {});
        auto *note = settingsField(item.note, {});
        for (const auto &[label, field, limit] : {std::tuple(QStringLiteral("Title"), title, 250),
                 std::tuple(positionLabel, position, 30), std::tuple(QStringLiteral("Note"), note, 500)}) {
            auto *caption = textLabel(label, 12, theme.foreground);
            caption->setBuddy(field);
            body->addWidget(caption);
            field->setAccessibleName(label);
            field->setMaxLength(limit);
            body->addWidget(field);
            if (field == position && item.kind == VideoBookmark::Kind::Link) {
                caption->hide();
                field->hide();
            }
        }
        auto *feedback = textLabel({}, 11, theme.subtle);
        body->addWidget(feedback);
        auto *actions = row(nullptr, 8);
        actions->addStretch();
        auto *cancel = actionButton(QStringLiteral("Cancel"));
        auto *save = actionButton(QStringLiteral("Save"), true);
        actions->addWidget(cancel);
        actions->addWidget(save);
        body->addLayout(actions);
        QObject::connect(cancel, &QToolButton::clicked, &dialog, &QDialog::reject);
        QObject::connect(save, &QToolButton::clicked, &dialog, [&, this] {
            if (title->text().trimmed().isEmpty()) {
                feedback->setText(QStringLiteral("Enter a title."));
                return;
            }
            item.title = title->text().trimmed();
            item.note = note->text().trimmed();
            const auto value = position->text().trimmed();
            if (item.kind != VideoBookmark::Kind::Link && value != originalPosition) {
                if (item.kind == VideoBookmark::Kind::Video) {
                    const auto time = VideoBookmark::parseTimestamp(value);
                    if (!time) {
                        feedback->setText(QStringLiteral("Enter a time in HH:MM:SS format."));
                        return;
                    }
                    item.seconds = *time;
                } else {
                    bool valid = false;
                    const int number = value.toInt(&valid);
                    const bool pdf = item.kind == VideoBookmark::Kind::Pdf;
                    if (!valid || (pdf ? number < 1 || number > 999999 : number < 0 || number > 100)) {
                        feedback->setText(pdf ? QStringLiteral("Enter a valid PDF page number.")
                                              : QStringLiteral("Enter a percentage from 0 to 100."));
                        return;
                    }
                    if (pdf) {
                        item.pdfPage = number;
                    } else {
                        item.readingProgress = number / 100.0;
                        item.section.clear();
                        item.sectionOffset.reset();
                    }
                }
            }
            if (!videoBookmarks.save(item)) {
                feedback->setText(QStringLiteral("Couldn’t save the changes."));
                return;
            }
            dialog.accept();
        });
        if (dialog.exec() == QDialog::Accepted)
            refreshSettingsPage();
    }

    void buildVideoBookmarks(QVBoxLayout *layout)
    {
        auto *heading = settingsPageHeading(QStringLiteral("Bookmarks"));
        heading->setObjectName(QStringLiteral("BookmarkHeading"));
        layout->addWidget(heading);
        bookmarkFeedback = textLabel({}, 12, theme.subtle);
        bookmarkFeedback->setObjectName(QStringLiteral("BookmarkFeedback"));
        static_cast<CrispLabel *>(bookmarkFeedback.data())->wrapToWidth();
        bookmarkFeedback->hide();
        layout->addWidget(bookmarkFeedback);
        if (deletedBookmark) {
            auto *undo = actionButton(QStringLiteral("Undo deletion"));
            layout->addWidget(undo, 0, Qt::AlignLeft);
            QObject::connect(undo, &QToolButton::clicked, window, [this] {
                if (!deletedBookmark || !videoBookmarks.save(*deletedBookmark)) {
                    bookmarkStatus(QStringLiteral("Couldn’t restore the bookmark."));
                    return;
                }
                deletedBookmark.reset();
                refreshSettingsPage();
            });
        }
        const auto items = videoBookmarks.entries();
        if (items.isEmpty())
            layout->addWidget(textLabel(QStringLiteral("No bookmarks yet"), 12, theme.subtle));
        for (const auto &item : items) {
            const auto position = item.positionLabel();
            auto *card = settingsGroup(layout, item.title, QStringLiteral("%1 · %2 · %3").arg(
                item.site, position, item.saved.toLocalTime().toString(QStringLiteral("yyyy-MM-dd HH:mm"))), true);
            card->parentWidget()->setObjectName(QStringLiteral("BookmarkCard"));
            addPluginDescription(card, item.page, true);
            if (!item.section.isEmpty())
                addPluginDescription(card, item.section, true);
            if (!item.note.isEmpty())
                addPluginDescription(card, item.note, true);
            auto *buttons = new QGridLayout;
            const auto link = item.shareableLink();
            const QString copyLabel = !link.isEmpty() ? QStringLiteral("Copy link")
                : item.kind == VideoBookmark::Kind::Article ? QStringLiteral("Copy URL and position") : QStringLiteral("Copy URL and time");
            const auto openLabel = item.kind == VideoBookmark::Kind::Link ? QStringLiteral("Open link")
                : item.kind == VideoBookmark::Kind::Pdf ? QStringLiteral("Open at page")
                : item.kind == VideoBookmark::Kind::Article ? QStringLiteral("Open at position") : QStringLiteral("Open at time");
            auto *open = actionButton(openLabel, true);
            auto *copy = actionButton(copyLabel);
            auto *edit = actionButton(QStringLiteral("Edit"));
            auto *remove = actionButton(QStringLiteral("Delete"));
            buttons->addWidget(open, 0, 0);
            buttons->addWidget(copy, 0, 1);
            buttons->addWidget(edit, 1, 0);
            buttons->addWidget(remove, 1, 1);
            card->addLayout(buttons);
            QObject::connect(open, &QToolButton::clicked, window, [this, item] { openVideoBookmark(item); });
            QObject::connect(copy, &QToolButton::clicked, window, [this, item, link, position] {
                QApplication::clipboard()->setText(link.isEmpty() ? item.page + QStringLiteral("\nSaved at ") + position : link.toString());
                bookmarkStatus(link.isEmpty() ? QStringLiteral("URL and position copied.") : QStringLiteral("Link copied."));
            });
            QObject::connect(edit, &QToolButton::clicked, window, [this, item] { editVideoBookmark(item); });
            QObject::connect(remove, &QToolButton::clicked, window, [this, item] {
                if (!videoBookmarks.remove(item.id)) {
                    bookmarkStatus(QStringLiteral("Couldn’t delete the bookmark."));
                    return;
                }
                deletedBookmark = item;
                refreshSettingsPage();
            });
        }
        layout->addStretch();
    }

    void refreshSettingsPage()
    {
        if (view != View::Settings || !preferences)
            return;
        if (reveal.state() == QAbstractAnimation::Running && revealContent == View::Settings) {
            settingsRefreshPending = true;
            return;
        }
        const int scrollPosition = preferences->verticalScrollBar()->value();
        buildSettings();
        place();
        preferences->verticalScrollBar()->setValue(scrollPosition);
    }

    static QString pluginKey(const QString &id, const QString &field)
    {
        return QStringLiteral("Plugins/%1/%2").arg(id, field);
    }

    QString converterExecutable() const
    {
        return FileConverter::executable(settings.value(pluginKey(converterPluginId, QStringLiteral("Executable"))).toString());
    }

    QString nativeConverterExecutable() const
    {
        return FileConverter::nativeExecutable(settings.value(
            pluginKey(converterPluginId, QStringLiteral("WinLookConverterExecutable"))).toString());
    }

    QString fileeExecutable() const
    {
        return FileConverter::fileeExecutable(settings.value(pluginKey(converterPluginId, QStringLiteral("Executable"))).toString());
    }

    bool bundledPlugin(const QString &id) const
    {
        const auto appDir = QCoreApplication::applicationDirPath();
        if (id == QStringLiteral("landrop"))
            return QFileInfo(appDir + QStringLiteral("/LanDrop/landrop-desktop.exe")).isExecutable();
        if (id == QStringLiteral("chrome-companion"))
            return QFileInfo(appDir + QStringLiteral("/chrome-extension/manifest.json")).isFile();
        return id == QStringLiteral("desktop-lyrics") || id == agentStatusPluginId;
    }

    static LocalPlugin *optionalPlugin(const QString &id)
    {
        if (id == downloadId)
            return &LocalPlugin::downloader();
        if (id == videoBookmarksPluginId)
            return &LocalPlugin::videoBookmarks();
        if (id == networkMeterPluginId)
            return &LocalPlugin::networkMeter();
        if (id == screenToolsPluginId)
            return &LocalPlugin::screenTools();
        if (id == peripheralBatteryPluginId)
            return &LocalPlugin::peripheralBattery();
        if (id == desktopWidgetsPluginId)
            return &LocalPlugin::desktopWidgets();
        return nullptr;
    }

    bool managedPlugin(const QString &id) const
    {
        return id == QStringLiteral("landrop") || id == QStringLiteral("desktop-lyrics") ||
            id == QStringLiteral("chrome-companion") || id == converterPluginId || id == agentStatusPluginId ||
            optionalPlugin(id);
    }

    bool pluginInstalled(const QString &id) const
    {
        if (auto *plugin = optionalPlugin(id))
            return plugin->installed();
        return !settings.value(pluginKey(id, QStringLiteral("Removed")), id == agentStatusPluginId).toBool() &&
            (bundledPlugin(id) || (id == QStringLiteral("landrop") && LanDropBridge::installed()) ||
                (id == converterPluginId && (!converterExecutable().isEmpty() || !nativeConverterExecutable().isEmpty())));
    }

    bool pluginEnabled(const QString &id) const
    {
        return pluginInstalled(id) && settings.value(pluginKey(id, QStringLiteral("Enabled")), true).toBool();
    }

    void applyPluginState(const QString &id, bool installed, bool enabled)
    {
        settings.setValue(pluginKey(id, QStringLiteral("Removed")), !installed);
        settings.setValue(pluginKey(id, QStringLiteral("Enabled")), enabled);
        if (id == downloadId && panel) {
            if (auto *old = sections[DownloadSection]) {
                old->hide();
                old->deleteLater();
            }
            sections[DownloadSection] = nullptr; // arrangeModules builds visible cards on demand
            arrangeModules();
            place();
        }
        if (id == agentStatusPluginId)
            agentStatus.setEnabled(installed && enabled);
        if (id == videoBookmarksPluginId) {
            if (browser)
                browser->setBookmarksEnabled(installed && enabled);
            arrangeModules();
        }
        if (id == networkMeterPluginId)
            enableNetworkMeter(installed && enabled && option(QStringLiteral("NetworkMeterEnabled"), false).toBool());
        if (id == screenToolsPluginId) {
            if (!installed || !enabled) {
                screenCapturePending = false;
                screenTools.cancel();
                applyPillVisibility();
            }
            arrangeModules();
            place();
        }
        if (id == peripheralBatteryPluginId) {
            syncPeripheralBatterySettings();
            arrangeModules();
            updateCompactStatus();
            place();
        }
        if (id == desktopWidgetsPluginId)
            desktopWidgets.setHostVisible(installed && enabled && window->isVisible());
        if (id == QStringLiteral("desktop-lyrics") && desktopLyrics)
            desktopLyrics->setPluginEnabled(enabled);
        if (id == QStringLiteral("chrome-companion") && browser)
            browser->setPluginEnabled(enabled);
        if (id == QStringLiteral("landrop")) {
            ++receiveRevision;
            receiveState = ReceiveState::Unknown;
            lanDropSettings = {};
            if (enabled) {
                if (!receiveChanging && option(QStringLiteral("ResumeLanDropReceiving"), false).toBool()) {
                    receiveChanging = true;
                    setReceiving(true, false, 0);
                }
                refreshReceiving();
                pollActiveTransfers();
                loadTransferHistory();
            } else {
                setIncomingOffer({});
                activeTransfer = {};
                helperTransfer = {};
                transferReceiptFolder.clear();
                transferReceiptTimer.stop();
                updateCompactStatus();
            }
            updateLanDropTile();
        }
        refreshSettingsPage();
    }

    void changePluginState(const QString &id, bool installed, bool enabled)
    {
        if (id == downloadId && !enabled && engine) {
            engine->cancelDownload();
            engine->cancelToolInstall();
            engine->releaseIdleResources();
        }
        if (auto *plugin = optionalPlugin(id); plugin && !installed) {
            if (id == networkMeterPluginId)
                enableNetworkMeter(false);
            if (!plugin->remove()) {
                if (id == networkMeterPluginId)
                    enableNetworkMeter(pluginEnabled(id) && option(QStringLiteral("NetworkMeterEnabled"), false).toBool());
                pluginDownloadId = id;
                pluginDownloadStatus = QStringLiteral("Couldn’t remove the plugin file.");
                refreshSettingsPage();
                return;
            }
        }
        if (id == converterPluginId && !installed && !FileConverter::removeLightweight()) {
            pluginDownloadId = converterPluginId;
            pluginDownloadStatus = QStringLiteral("Finish the current conversion before removing the plugin.");
            refreshSettingsPage();
            return;
        }
        if (id != QStringLiteral("landrop") || enabled) {
            const bool promptForClients = id == agentStatusPluginId && installed && enabled && !pluginInstalled(id);
            applyPluginState(id, installed, enabled);
            if (promptForClients)
                QTimer::singleShot(0, window, [this] { connectAgentClients(); });
            return;
        }
        if (lanDropChanging || lanDropPlugin.busy())
            return;
        if (!activeTransfer.isEmpty() || !incomingOffer.isEmpty() || shareSending || !shareTransfers.isEmpty()) {
            pluginStatus = QStringLiteral("Finish the active transfer before changing LanDrop.");
            refreshSettingsPage();
            return;
        }
        if (!installed && LanDropPlugin::removable()) {
            lanDropRemoving = true;
            lanDropPlugin.remove();
            refreshSettingsPage();
            return;
        }
        lanDropChanging = true;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("setReceiving")},
                         {QStringLiteral("enabled"), false}, {QStringLiteral("stopBackground"), false}},
                        [this, id, installed](QJsonObject result, QString error) {
            lanDropChanging = false;
            const auto receiving = result.value(QStringLiteral("receiving"));
            if ((receiving.isBool() && !receiving.toBool()) ||
                (receiveState != ReceiveState::Receiving && error == QStringLiteral("Couldn’t connect to the LanDrop helper"))) {
                pluginStatus.clear();
                applyPluginState(id, installed, false);
            } else {
                pluginStatus = result.value(QStringLiteral("error")).toString(error.isEmpty()
                    ? QStringLiteral("Couldn’t pause LanDrop.") : error);
                refreshSettingsPage();
            }
        }, 5500);
        if (lanDropChanging)
            refreshSettingsPage();
    }

    void openSettingsPage(SettingsPage page, int scroll)
    {
        const auto previousShell = paintedShell();
        if (settingsPage == SettingsPage::Overview && page != SettingsPage::Overview)
            overviewScroll = preferences->verticalScrollBar()->value();
        if (selector)
            selector->close();
        layoutResize.stop();
        reveal.stop();
        finishPageFade();
        clearRevealMasks();
        setPageVisibility(View::Settings);
        settingsPage = page;
        if (page == SettingsPage::Devices)
            scanUsbDevices();
        settingsRefreshPending = false;
        buildSettings();
        place();
        preferences->verticalScrollBar()->setValue(scroll);
        showLiveView(View::Settings, previousShell, 0.0);
    }

    void returnToParentSettingsPage()
    {
        if (settingsPage == SettingsPage::ClipboardDetail) {
            selectedClipboardEntry.reset();
            openSettingsPage(SettingsPage::ClipboardHistory, clipboardHistoryScroll);
        } else if (settingsPage == SettingsPage::NotificationDetail)
            openSettingsPage(SettingsPage::NotificationHistory, notificationHistoryScroll);
        else if (settingsPage == SettingsPage::NotificationHistory)
            openSettingsPage(SettingsPage::Alerts, 0);
        else if (settingsPage == SettingsPage::VideoBookmarks)
            openSettingsPage(SettingsPage::PluginDetails, 0);
        else if (settingsPage == SettingsPage::PluginDetails)
            openSettingsPage(SettingsPage::Plugins, catalogScroll);
        else if (settingsPage == SettingsPage::WidgetDetails)
            openSettingsPage(SettingsPage::Widgets, widgetCatalogScroll);
        else
            openSettingsPage(SettingsPage::Overview, overviewScroll);
    }

    static bool transferFinished(const QString &status)
    {
        return status == QStringLiteral("completed") || status == QStringLiteral("failed") ||
            status == QStringLiteral("rejected") || status == QStringLiteral("canceled");
    }

    void rememberTransfer(QJsonObject item)
    {
        const auto id = item.value(QStringLiteral("transferId")).toString();
        if (id.isEmpty() || !transferFinished(item.value(QStringLiteral("status")).toString()))
            return;
        for (qsizetype index = 0; index < cachedTransferHistory.size(); ++index) {
            const auto original = cachedTransferHistory.at(index).toObject();
            if (original.value(QStringLiteral("transferId")) != id)
                continue;
            auto merged = original;
            for (auto field = item.constBegin(); field != item.constEnd(); ++field)
                if (!field.value().isNull())
                    merged.insert(field.key(), field.value());
            if (merged == original)
                return;
            cachedTransferHistory.replace(index, std::move(merged));
            saveTransferHistory();
            return;
        }
        cachedTransferHistory.prepend(item);
        while (cachedTransferHistory.size() > 40)
            cachedTransferHistory.removeLast();
        saveTransferHistory();
    }

    void saveTransferHistory()
    {
        store(QStringLiteral("TransferHistory"), QJsonDocument(cachedTransferHistory).toJson(QJsonDocument::Compact));
        if (viewingTransferHistory())
            refreshSettingsPage();
    }

    void rememberOutgoing(const QString &id, const QString &status, const QString &peer, const QStringList &paths)
    {
        QJsonObject item{{QStringLiteral("transferId"), id}, {QStringLiteral("direction"), QStringLiteral("outgoing")},
                         {QStringLiteral("status"), status}, {QStringLiteral("peerName"), peer},
                         {QStringLiteral("displayName"), QFileInfo(paths.value(0)).fileName()}};
        const auto retryPaths = QJsonArray::fromStringList(paths);
        if (status != QStringLiteral("completed") && QJsonDocument(retryPaths).toJson(QJsonDocument::Compact).size() <= 16384)
            item.insert(QStringLiteral("paths"), retryPaths);
        rememberTransfer(item);
    }

    bool viewingTransferHistory() const
    {
        return view == View::Settings && settingsPage == SettingsPage::PluginDetails &&
            selectedPlugin == QStringLiteral("landrop");
    }

    void loadTransferHistory(bool started = false)
    {
        if (!viewingTransferHistory() || historyLoading || !pluginEnabled(QStringLiteral("landrop")))
            return;
        historyLoading = true;
        transferHistoryStatus = QStringLiteral("Loading transfer history…");
        refreshSettingsPage();
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("transferHistory")}},
                        [this, started](QJsonObject result, QString error) {
            historyLoading = false;
            if (!error.isEmpty() && !started && LanDropBridge::startBackground().isEmpty()) {
                QTimer::singleShot(800, window, [this] { loadTransferHistory(true); });
                return;
            }
            const auto history = result.value(QStringLiteral("history"));
            if (history.isArray()) {
                helperTransferHistory = history.toArray();
                transferHistoryStatus.clear();
            } else {
                transferHistoryStatus = QStringLiteral("Showing transfers saved by WinLook.");
            }
            if (viewingTransferHistory())
                refreshSettingsPage();
        }, 5000);
    }

    void retryHistoryItem(const QJsonObject &item)
    {
        if (!retryingHistory.isEmpty())
            return;
        QStringList paths;
        for (const auto &path : item.value(QStringLiteral("paths")).toArray())
            paths.append(path.toString());
        if (!paths.isEmpty()) {
            if (std::any_of(paths.cbegin(), paths.cend(), [](const QString &path) { return !QFileInfo::exists(path); })) {
                transferHistoryStatus = QStringLiteral("Some files from this transfer have moved or been deleted.");
                refreshSettingsPage();
                return;
            }
            openShare(std::move(paths));
            return;
        }
        const auto id = item.value(QStringLiteral("transferId")).toString();
        retryingHistory = id;
        refreshSettingsPage();
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("retryTransfer")}, {QStringLiteral("transferId"), id}},
                        [this, item](QJsonObject result, QString error) {
            retryingHistory.clear();
            const auto id = result.value(QStringLiteral("transferId")).toString();
            if (!id.isEmpty()) {
                trackOutgoingTransfer(id, item.value(QStringLiteral("peerName")).toString(), {},
                                      item.value(QStringLiteral("displayName")).toString());
                loadTransferHistory();
            } else {
                transferHistoryStatus = error.isEmpty() ? result.value(QStringLiteral("error"))
                    .toString(QStringLiteral("Couldn’t retry the transfer")) : error;
                if (viewingTransferHistory())
                    refreshSettingsPage();
            }
        }, 120000);
    }

    QWidget *transferHistoryCard(const QJsonObject &item, int width)
    {
        constexpr int inset = 14;
        constexpr int gap = 10;
        auto *card = new Surface(theme.card, 16);
        card->setObjectName(QStringLiteral("TransferHistoryCard"));
        auto *body = row(card, gap);
        body->setContentsMargins(inset, 10, inset, 10);
        auto *labels = column(nullptr, {}, 2);
        body->addLayout(labels, 1);
        const auto name = item.value(QStringLiteral("displayName")).toString();
        const bool incoming = item.value(QStringLiteral("direction")) == QStringLiteral("incoming");
        const auto status = item.value(QStringLiteral("status")).toString();
        const auto peer = item.value(QStringLiteral("peerName")).toString(QStringLiteral("Unknown device"));
        const auto folder = item.value(QStringLiteral("receivedFolder")).toString();
        QToolButton *action = nullptr;
        if (incoming && status == QStringLiteral("completed") && QDir::isAbsolutePath(folder)) {
            action = actionButton(QStringLiteral("Open file location"));
            QObject::connect(action, &QToolButton::clicked, window, [this, folder] {
                if (!QFileInfo(folder).isDir() || !QDesktopServices::openUrl(QUrl::fromLocalFile(folder))) {
                    transferHistoryStatus = QStringLiteral("The received files folder is unavailable.");
                    refreshSettingsPage();
                }
            });
        } else if (!incoming && status != QStringLiteral("completed") &&
            (item.value(QStringLiteral("canRetry")).toBool() || !item.value(QStringLiteral("paths")).toArray().isEmpty())) {
            const auto id = item.value(QStringLiteral("transferId")).toString();
            action = actionButton(retryingHistory == id ? QStringLiteral("Retrying…") : QStringLiteral("Retry send"));
            action->setEnabled(retryingHistory.isEmpty() && pluginEnabled(QStringLiteral("landrop")));
            QObject::connect(action, &QToolButton::clicked, window, [this, item] { retryHistoryItem(item); });
        }
        int textWidth = width - 2 * inset;
        if (action) {
            body->addWidget(action);
            textWidth -= gap + action->sizeHint().width();
        }
        auto *title = textLabel({}, 13, theme.foreground, QFont::Bold);
        auto *description = textLabel({}, 10, theme.subtle);
        fitText(title, name.isEmpty() ? (incoming ? QStringLiteral("Received files") : QStringLiteral("Sent files"))
                                     : name, textWidth);
        fitText(description, incoming ? QStringLiteral("From %1 · %2").arg(peer, status)
                                      : QStringLiteral("To %1 · %2").arg(peer, status), textWidth);
        labels->addWidget(title);
        labels->addWidget(description);
        return card;
    }

    static int layoutHeight(const QLayout *layout, int width)
    {
        return layout->hasHeightForWidth() ? layout->heightForWidth(width) : layout->sizeHint().height();
    }

    void buildTransferHistory(QVBoxLayout *layout, int width, int height)
    {
        auto *header = row(nullptr, 8);
        header->addWidget(textLabel(QStringLiteral("Transfer history"), 15, theme.foreground, QFont::Bold), 1);
        auto *refresh = actionButton(QStringLiteral("Refresh history"));
        refresh->setEnabled(!historyLoading && pluginEnabled(QStringLiteral("landrop")));
        QObject::connect(refresh, &QToolButton::clicked, window, [this] { loadTransferHistory(); });
        header->addWidget(refresh);
        layout->addLayout(header);
        if (!transferHistoryStatus.isEmpty())
            addPluginDescription(layout, transferHistoryStatus);
        QSet<QString> shown;
        auto history = cachedTransferHistory;
        for (const auto &item : helperTransferHistory)
            history.append(item);
        QList<QJsonObject> entries;
        for (const auto &value : history) {
            const auto item = value.toObject();
            const auto id = item.value(QStringLiteral("transferId")).toString();
            if (id.isEmpty() || shown.contains(id))
                continue;
            shown.insert(id);
            entries.append(item);
        }
        if (entries.isEmpty()) {
            if (!historyLoading)
                addPluginDescription(layout, QStringLiteral("No completed transfers yet."));
            return;
        }

        while (!historyPageStarts.isEmpty() && historyPageStarts.last() >= entries.size())
            historyPageStarts.removeLast();
        const qsizetype first = historyPageStarts.isEmpty() ? 0 : historyPageStarts.last();
        auto *pager = new QWidget;
        auto *navigation = row(pager, 8);
        auto *newer = actionButton(QStringLiteral("Newer"));
        auto *count = textLabel({}, 10, theme.subtle);
        count->setAlignment(Qt::AlignCenter);
        auto *older = actionButton(QStringLiteral("Load more"));
        navigation->addWidget(newer);
        navigation->addWidget(count, 1);
        navigation->addWidget(older);
        const int pagerHeight = navigation->sizeHint().height() + layout->spacing();
        qsizetype pageEnd = first;
        for (; pageEnd < entries.size(); ++pageEnd) {
            auto *card = transferHistoryCard(entries.at(pageEnd), width);
            layout->addWidget(card);
            const int reserve = first > 0 || pageEnd + 1 < entries.size() ? pagerHeight : 0;
            if (pageEnd > first && layoutHeight(layout, width) + reserve > height) {
                layout->removeWidget(card);
                delete card;
                break;
            }
        }
        if (first == 0 && pageEnd == entries.size()) {
            delete pager;
            return;
        }
        count->setText(QStringLiteral("%1–%2 of %3").arg(first + 1).arg(pageEnd).arg(entries.size()));
        newer->setEnabled(first > 0);
        older->setEnabled(pageEnd < entries.size());
        QObject::connect(newer, &QToolButton::clicked, window, [this] {
            historyPageStarts.removeLast();
            refreshSettingsPage();
        });
        QObject::connect(older, &QToolButton::clicked, window, [this, pageEnd] {
            historyPageStarts.append(pageEnd);
            refreshSettingsPage();
        });
        layout->addWidget(pager);
    }

    void showPlugins()
    {
        catalogScroll = 0;
        pluginSearchOpen = false;
        pluginSearchQuery.clear();
        openSettingsPage(SettingsPage::Plugins, 0);
        if (pluginCatalog.entries().isEmpty())
            pluginCatalog.refresh();
    }

    void showWidgets()
    {
        if (!pluginEnabled(desktopWidgetsPluginId))
            return;
        widgetCatalogScroll = 0;
        widgetSearchOpen = false;
        widgetSearchQuery.clear();
        openSettingsPage(SettingsPage::Widgets, 0);
    }

    void openWidgetDetails(const QString &id)
    {
        if (!pluginEnabled(desktopWidgetsPluginId) ||
            (id == DesktopWidgets::peripheralBatteryId && !pluginEnabled(peripheralBatteryPluginId)))
            return;
        if (settingsPage == SettingsPage::Widgets && preferences)
            widgetCatalogScroll = preferences->verticalScrollBar()->value();
        selectedWidget = id;
        if (view != View::Settings)
            changeView(View::Settings);
        openSettingsPage(SettingsPage::WidgetDetails, 0);
    }

    static PluginEntry bundledPluginListing(const QString &id)
    {
        if (id == downloadId)
            return {id, QStringLiteral("YouTube Downloader"), QStringLiteral("Save public videos as MP4 or MP3. WinLook installs yt-dlp, FFmpeg, and a JavaScript runtime for you."), {}, {}, {}, {}, 0};
        if (id == QStringLiteral("landrop"))
            return {id, QStringLiteral("LanDrop"), QStringLiteral("Share files from the pill with LanDrop, LocalSend, and compatible Quick Share devices."),
                    {}, {}, {}, {}, 0};
        if (id == QStringLiteral("desktop-lyrics"))
            return {id, QStringLiteral("Desktop Lyrics"), QStringLiteral("Show synced lyrics on your desktop and adjust their style, placement, monitor, and timing."),
                    {}, {}, {}, {}, 0};
        if (id == QStringLiteral("chrome-companion"))
            return {id, QStringLiteral("Chrome companion"), QStringLiteral("Add YouTube and YouTube Music metadata and playback controls to WinLook."),
                    {}, {}, {}, {}, 0};
        if (id == agentStatusPluginId)
            return {id, QStringLiteral("Agent Status"), QStringLiteral("See coding agent activity and requests for attention in the pill."),
                    {}, {}, {}, {}, 0};
        if (id == videoBookmarksPluginId)
            return {id, QStringLiteral("Video Bookmarks"), QStringLiteral("Save your spot in videos, articles, and PDFs."),
                    {}, {}, {}, {}, 0};
        if (id == networkMeterPluginId)
            return {id, QStringLiteral("Network Meter"), QStringLiteral("Show live traffic and session totals for one Windows network adapter."),
                    {}, {}, {}, {}, 0};
        if (id == desktopWidgetsPluginId)
            return {id, QStringLiteral("Desktop Widgets"), QStringLiteral("Add a system monitor and clock to the desktop, with a battery widget for supported peripherals."),
                    {}, {}, {}, {}, 0};
        if (id == converterPluginId)
            return {id, QStringLiteral("File Converter"), QStringLiteral("Convert images, documents, and other files offline with a connected converter."),
                    {}, {}, {}, {}, 0};
        if (id == screenToolsPluginId)
            return {id, QStringLiteral("Screen Tools"), QStringLiteral("Pick any pixel on screen to copy its #HEX color, or drag-select a region to copy text offline with Windows OCR."),
                    {}, {}, {}, {}, 0};
        if (id == peripheralBatteryPluginId)
            return {id, QStringLiteral("Peripheral Battery"), QStringLiteral("Show battery percentage, charging status, and low-battery alerts for wireless peripherals."),
                    {}, {}, {}, {}, 0};
        return {id, QStringLiteral("Plugin"), {}, {}, {}, {}, {}, 0};
    }

    PluginEntry pluginEntry(const QString &id) const
    {
        for (const auto &entry : pluginCatalog.entries()) {
            if (entry.id != id)
                continue;
            const auto *plugin = optionalPlugin(id);
            if (!plugin || (entry.asset == plugin->fileName() && plugin->matchesChecksum(entry.checksum)))
                return entry;
            break;
        }
        return bundledPluginListing(id);
    }

    QWidget *settingsPageHeading(const QString &title)
    {
        auto *header = new QWidget;
        auto *layout = row(header, 12);
        header->setFixedHeight(47);
        auto *back = iconButton(QStringLiteral("Back"), QStringLiteral("BackArrow"), 32, theme.quick, {}, true);
        layout->addWidget(back);
        layout->addWidget(textLabel(title, 20, theme.foreground, QFont::Bold), 1);
        QObject::connect(back, &QAbstractButton::clicked, window, [this] { returnToParentSettingsPage(); });
        if (settingsPage == SettingsPage::Plugins) {
            auto *search = actionButton(QStringLiteral("Search"), pluginSearchOpen || !pluginSearchQuery.isEmpty());
            search->setAccessibleName(QStringLiteral("Search plugins"));
            search->setIcon(QIcon(asset(pluginSearchOpen || !pluginSearchQuery.isEmpty() ? paletteFor(!theme.dark) : theme,
                                        QStringLiteral("Search"))));
            search->setIconSize(QSize(15, 15));
            search->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            layout->addWidget(search);
            QObject::connect(search, &QToolButton::clicked, window, [this] {
                if (pluginSearchOpen && !pluginSearchQuery.isEmpty()) {
                    pluginSearchQuery.clear();
                    pluginSearchOpen = false;
                } else {
                    pluginSearchOpen = !pluginSearchOpen;
                }
                refreshSettingsPage();
                if (pluginSearchOpen && pluginSearchInput)
                    pluginSearchInput->setFocus(Qt::OtherFocusReason);
            });
            auto *refresh = actionButton(QStringLiteral("Refresh"));
            refresh->setEnabled(!pluginCatalog.loading());
            layout->addWidget(refresh);
            QObject::connect(refresh, &QToolButton::clicked, window, [this] { pluginCatalog.refresh(); });
        } else if (settingsPage == SettingsPage::Widgets) {
            auto *search = actionButton(QStringLiteral("Search"), widgetSearchOpen || !widgetSearchQuery.isEmpty());
            search->setAccessibleName(QStringLiteral("Search widgets"));
            search->setIcon(QIcon(asset(widgetSearchOpen || !widgetSearchQuery.isEmpty() ? paletteFor(!theme.dark) : theme,
                                        QStringLiteral("Search"))));
            search->setIconSize(QSize(15, 15));
            search->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
            layout->addWidget(search);
            QObject::connect(search, &QToolButton::clicked, window, [this] {
                if (widgetSearchOpen && !widgetSearchQuery.isEmpty()) {
                    widgetSearchQuery.clear();
                    widgetSearchOpen = false;
                } else {
                    widgetSearchOpen = !widgetSearchOpen;
                }
                refreshSettingsPage();
                if (widgetSearchOpen && widgetSearchInput)
                    widgetSearchInput->setFocus(Qt::OtherFocusReason);
            });
            if (pluginEnabled(desktopWidgetsPluginId) && desktopWidgets.hasAnyActive()) {
                auto *hideAll = actionButton(QStringLiteral("Hide all"));
                hideAll->setAccessibleName(QStringLiteral("Hide all desktop widgets"));
                layout->addWidget(hideAll);
                QObject::connect(hideAll, &QToolButton::clicked, window, [this] {
                    desktopWidgets.hideAll();
                    syncPeripheralBatterySettings();
                    refreshSettingsPage();
                });
            }
        } else if (settingsPage == SettingsPage::Devices) {
            auto *refresh = actionButton(QStringLiteral("Refresh"));
            layout->addWidget(refresh);
            QObject::connect(refresh, &QToolButton::clicked, window, [this] { scanUsbDevices(); });
        }
        return header;
    }

    void addPluginDescription(QVBoxLayout *layout, const QString &description, bool wrapLongWords = false)
    {
        auto *label = textLabel(description, 12, theme.subtle);
        if (wrapLongWords) {
            static_cast<CrispLabel *>(label)->wrapToWidth();
        } else {
            label->setWordWrap(true);
            label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        }
        layout->addWidget(label);
    }

    bool pluginActionBusy() const
    {
        return pluginCatalog.downloading() || converterInstalling || lanDropPlugin.busy() ||
            lanDropChanging || receiveChanging || downloaderSetupActive;
    }

    void addPluginActivity(QVBoxLayout *card, const QString &id)
    {
        const bool current = pluginDownloadId == id;
        const bool lanDropEntry = id == QStringLiteral("landrop");
        const bool converter = current && id == converterPluginId && converterInstalling;
        const bool downloading = current && (pluginCatalog.downloading() || (converter && pluginDownloadPercent >= 0));
        const bool installing = (lanDropEntry && lanDropPlugin.busy()) || (converter && !downloading);
        if (id == downloadId && downloaderSetupActive) {
            addDownloaderProgress(card);
            return;
        }
        if (current && !pluginDownloadStatus.isEmpty()) {
            pluginDownloadLabel = textLabel(downloading
                ? QStringLiteral("Downloading · %1%").arg(pluginDownloadPercent) : pluginDownloadStatus, 12, theme.subtle);
            pluginDownloadLabel->setWordWrap(true);
            card->addWidget(pluginDownloadLabel);
        }
        if (lanDropEntry) {
            pluginStatusLabel = textLabel(pluginStatus, 12, theme.subtle);
            pluginStatusLabel->setWordWrap(true);
            pluginStatusLabel->setVisible(!pluginStatus.isEmpty());
            card->addWidget(pluginStatusLabel);
        }
        if (!downloading && !installing)
            return;
        auto *progress = new QProgressBar;
        progress->setAccessibleName(QStringLiteral("Plugin progress"));
        progress->setFixedHeight(5);
        progress->setTextVisible(false);
        progress->setRange(0, downloading ? 100 : 0);
        if (downloading)
            progress->setValue(pluginDownloadPercent);
        progress->setStyleSheet(QStringLiteral(
            "QProgressBar { border: 0; border-radius: 2px; background: %1; }"
            "QProgressBar::chunk { border-radius: 2px; background: %2; }")
            .arg(theme.track.name(), theme.foreground.name()));
        pluginProgressBar = progress;
        card->addWidget(progress);
    }

    void addPluginQuickAction(QHBoxLayout *buttons, const PluginEntry &entry)
    {
        QToolButton *button = nullptr;
        if (optionalPlugin(entry.id) && !entry.asset.isEmpty()) {
            button = actionButton(QStringLiteral("Install"));
            QObject::connect(button, &QToolButton::clicked, window, [this, entry] { downloadPlugin(entry); });
        } else if (optionalPlugin(entry.id)) {
            button = actionButton(QStringLiteral("Install from file…"));
            QObject::connect(button, &QToolButton::clicked, window,
                [this, id = entry.id] { installOptionalPlugin(id); });
        } else if (entry.id == converterPluginId) {
            if (!converterExecutable().isEmpty() || !nativeConverterExecutable().isEmpty()) {
                button = actionButton(QStringLiteral("Use installed converter"));
                QObject::connect(button, &QToolButton::clicked, window, [this] {
                    applyPluginState(converterPluginId, true, true);
                });
            }
        } else if (bundledPlugin(entry.id) || (entry.id == QStringLiteral("landrop") && LanDropBridge::installed())) {
            button = actionButton(QStringLiteral("Install"));
            QObject::connect(button, &QToolButton::clicked, window,
                [this, id = entry.id] { changePluginState(id, true, true); });
        } else if (!entry.asset.isEmpty()) {
            button = actionButton(entry.id == QStringLiteral("landrop") ? QStringLiteral("Install")
                                                                         : QStringLiteral("Download ZIP"));
            QObject::connect(button, &QToolButton::clicked, window, [this, entry] { downloadPlugin(entry); });
        } else if (entry.id == QStringLiteral("landrop")) {
            button = actionButton(QStringLiteral("Install from file…"));
            QObject::connect(button, &QToolButton::clicked, window, [this] { installLanDropFromFile(); });
        }
        if (button) {
            button->setAccessibleName(QStringLiteral("%1 %2").arg(button->text(), entry.name));
            button->setEnabled(!pluginActionBusy());
            buttons->addWidget(button);
        }
    }

    QString installedPluginVersion(const QString &id) const
    {
        if (id == QStringLiteral("landrop"))
            return LanDropBridge::installedVersion();
        if (optionalPlugin(id))
            return QStringLiteral("1.0");
        if (id == QStringLiteral("desktop-lyrics") || id == agentStatusPluginId ||
            id == screenToolsPluginId || id == peripheralBatteryPluginId)
            return QStringLiteral(WINLOOK_VERSION);
        if (id == converterPluginId)
            return !FileConverter::lightweightExecutable().isEmpty() ? QStringLiteral("Image converter installed")
                : !fileeExecutable().isEmpty() ? QStringLiteral("Filee connected")
                : !nativeConverterExecutable().isEmpty() ? QStringLiteral("WinLook converter connected") : QStringLiteral("Connect a converter");
        QFile manifest(QCoreApplication::applicationDirPath() + QStringLiteral("/chrome-extension/manifest.json"));
        return manifest.open(QIODevice::ReadOnly)
            ? QJsonDocument::fromJson(manifest.read(64 * 1024)).object().value(QStringLiteral("version")).toString()
            : QString{};
    }

    void buildPlugins(QVBoxLayout *layout)
    {
        pluginSearchInput.clear();
        layout->addWidget(settingsPageHeading(QStringLiteral("Plugins")));
        QToolButton *clearSearch = nullptr;
        if (pluginSearchOpen || !pluginSearchQuery.isEmpty()) {
            auto *searchRow = new QWidget;
            auto *searchLayout = row(searchRow, 8);
            auto *field = settingsField(pluginSearchQuery, QStringLiteral("Search plugins by name or feature…"));
            field->setObjectName(QStringLiteral("PluginSearchField"));
            field->setAccessibleName(QStringLiteral("Filter plugins"));
            field->setFixedHeight(34);
            pluginSearchInput = field;
            clearSearch = actionButton(QStringLiteral("Clear"));
            clearSearch->setAccessibleName(QStringLiteral("Clear plugin search"));
            clearSearch->setVisible(!pluginSearchQuery.isEmpty());
            searchLayout->addWidget(field, 1);
            searchLayout->addWidget(clearSearch);
            layout->addWidget(searchRow);
        }
        QList<PluginEntry> entries;
        for (const auto &id : {QStringLiteral("landrop"), QStringLiteral("chrome-companion"),
                               QStringLiteral("desktop-lyrics"), converterPluginId, agentStatusPluginId, videoBookmarksPluginId,
                               networkMeterPluginId, screenToolsPluginId, peripheralBatteryPluginId, desktopWidgetsPluginId, downloadId}) {
            entries.append(pluginInstalled(id) ? bundledPluginListing(id) : pluginEntry(id));
        }
        for (const auto &entry : pluginCatalog.entries()) {
            if (!managedPlugin(entry.id))
                entries.append(entry);
        }
        browseControls(layout, entries, false, [this](const QString &id) {
            return !pluginInstalled(id) ? 2 : pluginEnabled(id) ? 0 : 1;
        });
        const bool combined = pluginsView.filter != 0;
        auto *groups = new QWidget;
        const bool sideBySide = settingsPageColumns() == 2;
        auto *split = new QBoxLayout(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, groups);
        split->setContentsMargins(0, 0, 0, 0);
        split->setSpacing(settingsGap);
        auto *installed = new QWidget;
        installed->setObjectName(QStringLiteral("InstalledPlugins"));
        auto *available = new QWidget;
        available->setObjectName(QStringLiteral("AvailablePlugins"));
        auto *installedCards = column(installed, {}, settingsGap);
        auto *availableCards = column(available, {}, settingsGap);
        installedCards->setAlignment(Qt::AlignTop);
        availableCards->setAlignment(Qt::AlignTop);
        if (!combined) {
            installedCards->addWidget(textLabel(QStringLiteral("Installed"), 15, theme.foreground, QFont::Bold));
            availableCards->addWidget(textLabel(QStringLiteral("Available"), 15, theme.foreground, QFont::Bold));
        }
        split->addWidget(installed, sideBySide ? 1 : 0);
        split->addWidget(available, sideBySide ? 1 : 0);
        const auto catalogStatus = pluginCatalog.loading() ? QStringLiteral("Checking GitHub for plugins…")
                                                           : pluginCatalog.error();
        if (!catalogStatus.isEmpty())
            addPluginDescription(availableCards, catalogStatus);

        struct FilterItem {
            QPointer<QWidget> card;
            QString haystack;
            bool installed;
        };
        auto items = std::make_shared<QList<FilterItem>>();
        int installedTotal = 0;
        int availableTotal = 0;
        for (const auto &entry : entries) {
            const bool isInstalled = pluginInstalled(entry.id);
            auto status = isInstalled ? installedPluginVersion(entry.id)
                : bundledPlugin(entry.id) ? QStringLiteral("Bundled")
                : optionalPlugin(entry.id) ? QStringLiteral("Separate plugin file") : entry.version;
            if (isInstalled && !pluginEnabled(entry.id))
                status = QStringLiteral("Disabled");
            auto *card = settingsGroup(isInstalled ? installedCards : availableCards, entry.name, status);
            addPluginDescription(card, entry.description);
            addPluginActivity(card, entry.id);
            auto *actions = new QWidget;
            auto *buttons = row(actions, 8);
            if (!isInstalled)
                addPluginQuickAction(buttons, entry);
            auto *details = actionButton(QStringLiteral("View details"));
            details->setAccessibleName(QStringLiteral("View %1").arg(entry.name));
            buttons->addWidget(details);
            buttons->addStretch();
            card->addWidget(actions);
            QObject::connect(details, &QToolButton::clicked, window, [this, id = entry.id] {
                catalogScroll = preferences->verticalScrollBar()->value();
                selectedPlugin = id;
                historyPageStarts.clear();
                if (!historyLoading)
                    transferHistoryStatus.clear();
                openSettingsPage(SettingsPage::PluginDetails, 0);
                loadTransferHistory();
            });
            if (isInstalled)
                ++installedTotal;
            else
                ++availableTotal;
            items->append({card->parentWidget(),
                (entry.name + u' ' + entry.description + u' ' + entry.id).toCaseFolded(), isInstalled});
        }
        auto *installedEmpty = textLabel(QStringLiteral("No plugins installed."), 12, theme.subtle);
        installedEmpty->setWordWrap(true);
        installedCards->addWidget(installedEmpty);
        auto *availableEmpty = textLabel(QStringLiteral("All available plugins are installed."), 12, theme.subtle);
        availableEmpty->setWordWrap(true);
        availableCards->addWidget(availableEmpty);

        const auto applyFilter = [items, combined, sideBySide, installedCards, availableCards, installedEmpty = QPointer<QLabel>(installedEmpty),
                                  availableEmpty = QPointer<QLabel>(availableEmpty),
                                  installedTotal, availableTotal,
                                  clear = QPointer<QToolButton>(clearSearch)](const QString &raw) {
            const auto query = raw.trimmed().toCaseFolded();
            if (clear)
                clear->setVisible(!query.isEmpty());
            if (combined) {
                int shown = 0;
                for (const auto &item : *items) {
                    if (!item.card)
                        continue;
                    const bool match = item.haystack.contains(query);
                    if (match) {
                        auto *target = sideBySide && (shown % 2) ? availableCards : installedCards;
                        ++shown;
                        if (auto *parent = item.card->parentWidget(); parent && parent->layout())
                            parent->layout()->removeWidget(item.card);
                        target->addWidget(item.card);
                    }
                    item.card->setVisible(match);
                }
                if (installedEmpty) {
                    installedEmpty->setText(QStringLiteral("No matching plugins."));
                    installedEmpty->setVisible(shown == 0);
                }
                if (availableEmpty)
                    availableEmpty->hide();
                return;
            }
            int shownInstalled = 0;
            int shownAvailable = 0;
            for (const auto &item : *items) {
                if (!item.card)
                    continue;
                const bool match = query.isEmpty() || item.haystack.contains(query);
                item.card->setVisible(match);
                if (match) {
                    if (item.installed)
                        ++shownInstalled;
                    else
                        ++shownAvailable;
                }
            }
            if (installedEmpty) {
                installedEmpty->setText(query.isEmpty() ? QStringLiteral("No plugins installed.")
                                                        : QStringLiteral("No matching installed plugins."));
                installedEmpty->setVisible(query.isEmpty() ? installedTotal == 0 : shownInstalled == 0);
            }
            if (availableEmpty) {
                availableEmpty->setText(query.isEmpty() ? QStringLiteral("All available plugins are installed.")
                                                        : QStringLiteral("No matching available plugins."));
                availableEmpty->setVisible(query.isEmpty() ? availableTotal == 0 : shownAvailable == 0);
            }
        };
        applyFilter(pluginSearchQuery);
        if (pluginSearchInput) {
            QObject::connect(pluginSearchInput, &QLineEdit::textChanged, window, [this, applyFilter](const QString &text) {
                pluginSearchQuery = text;
                applyFilter(text);
                queuePageLayout();
            });
        }
        if (clearSearch) {
            QObject::connect(clearSearch, &QToolButton::clicked, window, [this] {
                pluginSearchQuery.clear();
                if (pluginSearchInput) {
                    pluginSearchInput->clear();
                    pluginSearchInput->setFocus(Qt::OtherFocusReason);
                }
            });
        }
        layout->addWidget(groups);
    }

    void buildWidgets(QVBoxLayout *layout)
    {
        widgetSearchInput.clear();
        layout->addWidget(settingsPageHeading(QStringLiteral("Widgets")));
        QToolButton *clearSearch = nullptr;
        if (widgetSearchOpen || !widgetSearchQuery.isEmpty()) {
            auto *searchRow = new QWidget;
            auto *searchLayout = row(searchRow, 8);
            auto *field = settingsField(widgetSearchQuery, QStringLiteral("Search desktop widgets…"));
            field->setObjectName(QStringLiteral("WidgetSearchField"));
            field->setAccessibleName(QStringLiteral("Filter widgets"));
            field->setFixedHeight(34);
            widgetSearchInput = field;
            clearSearch = actionButton(QStringLiteral("Clear"));
            clearSearch->setAccessibleName(QStringLiteral("Clear widget search"));
            clearSearch->setVisible(!widgetSearchQuery.isEmpty());
            searchLayout->addWidget(field, 1);
            searchLayout->addWidget(clearSearch);
            layout->addWidget(searchRow);
        }

        auto entries = DesktopWidgets::catalog();
        browseControls(layout, entries, true, [this](const QString &id) {
            return desktopWidgets.isActive(id) ? 0 : 2;
        });
        const bool combined = widgetsView.filter != 0;
        auto *groups = new QWidget;
        const bool sideBySide = settingsPageColumns() == 2;
        auto *split = new QBoxLayout(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, groups);
        split->setContentsMargins(0, 0, 0, 0);
        split->setSpacing(settingsGap);
        auto *activePane = new QWidget;
        activePane->setObjectName(QStringLiteral("ActiveWidgets"));
        auto *availablePane = new QWidget;
        availablePane->setObjectName(QStringLiteral("AvailableWidgets"));
        auto *activeCards = column(activePane, {}, settingsGap);
        auto *availableCards = column(availablePane, {}, settingsGap);
        activeCards->setAlignment(Qt::AlignTop);
        availableCards->setAlignment(Qt::AlignTop);
        if (!combined) {
            activeCards->addWidget(textLabel(QStringLiteral("Active on desktop"), 15, theme.foreground, QFont::Bold));
            availableCards->addWidget(textLabel(QStringLiteral("Available"), 15, theme.foreground, QFont::Bold));
        }
        split->addWidget(activePane, sideBySide ? 1 : 0);
        split->addWidget(availablePane, sideBySide ? 1 : 0);

        struct WidgetFilterItem {
            QPointer<QWidget> card;
            QString haystack;
            bool active;
        };
        auto items = std::make_shared<QList<WidgetFilterItem>>();
        int activeCount = 0;
        int availableCount = 0;

        for (const auto &entry : entries) {
            if (entry.id == DesktopWidgets::peripheralBatteryId && !pluginEnabled(peripheralBatteryPluginId))
                continue;
            const bool active = desktopWidgets.isActive(entry.id);
            const auto layer = desktopWidgets.layer(entry.id);
            const QString layerText = layer == WidgetLayer::GameOverlay ? QStringLiteral("Game overlay")
                : layer == WidgetLayer::Desktop ? QStringLiteral("On desktop") : QStringLiteral("Above windows");
            QString status = active ? (desktopWidgets.isLocked(entry.id)
                                       ? QStringLiteral("%1 · Locked").arg(layerText) : layerText)
                                    : QStringLiteral("Desktop overlay");
            if (entry.id == DesktopWidgets::peripheralBatteryId)
                status += QStringLiteral(" · Also in Plugins");
            auto *card = settingsGroup(active ? activeCards : availableCards, entry.name, status);
            addPluginDescription(card, entry.description);
            auto *actions = new QWidget;
            auto *buttons = row(actions, 8);
            auto *toggle = actionButton(active ? QStringLiteral("Remove") : QStringLiteral("Add to desktop"), !active);
            toggle->setAccessibleName(QStringLiteral("%1 %2").arg(active ? QStringLiteral("Remove")
                                                                         : QStringLiteral("Add"), entry.name));
            buttons->addWidget(toggle);
            auto *details = actionButton(QStringLiteral("Customize"));
            details->setAccessibleName(QStringLiteral("Customize %1").arg(entry.name));
            buttons->addWidget(details);
            buttons->addStretch();
            card->addWidget(actions);
            QObject::connect(toggle, &QToolButton::clicked, window, [this, id = entry.id, active] {
                desktopWidgets.setActive(id, !active);
                if (id == DesktopWidgets::peripheralBatteryId)
                    syncPeripheralBatterySettings();
                refreshSettingsPage();
            });
            QObject::connect(details, &QToolButton::clicked, window, [this, id = entry.id] {
                openWidgetDetails(id);
            });
            if (active)
                ++activeCount;
            else
                ++availableCount;
            items->append({card->parentWidget(),
                (entry.name + u' ' + entry.description + u' ' + entry.id).toCaseFolded(), active});
        }

        auto *activeEmpty = textLabel(QStringLiteral("No desktop widgets active yet."), 12, theme.subtle);
        activeEmpty->setWordWrap(true);
        activeCards->addWidget(activeEmpty);
        auto *availableEmpty = textLabel(QStringLiteral("All widgets are active on your desktop."), 12, theme.subtle);
        availableEmpty->setWordWrap(true);
        availableCards->addWidget(availableEmpty);

        const auto applyFilter = [items, combined, sideBySide, activeCards, availableCards, activeEmpty = QPointer<QLabel>(activeEmpty),
                                  availableEmpty = QPointer<QLabel>(availableEmpty),
                                  activeCount, availableCount,
                                  clear = QPointer<QToolButton>(clearSearch)](const QString &raw) {
            const auto query = raw.trimmed().toCaseFolded();
            if (clear)
                clear->setVisible(!query.isEmpty());
            if (combined) {
                int shown = 0;
                for (const auto &item : *items) {
                    if (!item.card)
                        continue;
                    const bool match = item.haystack.contains(query);
                    if (match) {
                        auto *target = sideBySide && (shown % 2) ? availableCards : activeCards;
                        ++shown;
                        if (auto *parent = item.card->parentWidget(); parent && parent->layout())
                            parent->layout()->removeWidget(item.card);
                        target->addWidget(item.card);
                    }
                    item.card->setVisible(match);
                }
                if (activeEmpty) {
                    activeEmpty->setText(QStringLiteral("No matching widgets."));
                    activeEmpty->setVisible(shown == 0);
                }
                if (availableEmpty)
                    availableEmpty->hide();
                return;
            }
            int shownActive = 0;
            int shownAvailable = 0;
            for (const auto &item : *items) {
                if (!item.card)
                    continue;
                const bool match = query.isEmpty() || item.haystack.contains(query);
                item.card->setVisible(match);
                if (match) {
                    if (item.active)
                        ++shownActive;
                    else
                        ++shownAvailable;
                }
            }
            if (activeEmpty) {
                activeEmpty->setText(query.isEmpty() ? QStringLiteral("No desktop widgets active yet.")
                                                     : QStringLiteral("No matching active widgets."));
                activeEmpty->setVisible(query.isEmpty() ? activeCount == 0 : shownActive == 0);
            }
            if (availableEmpty) {
                availableEmpty->setText(query.isEmpty() ? QStringLiteral("All widgets are active on your desktop.")
                                                        : QStringLiteral("No matching available widgets."));
                availableEmpty->setVisible(query.isEmpty() ? availableCount == 0 : shownAvailable == 0);
            }
        };
        applyFilter(widgetSearchQuery);
        if (widgetSearchInput) {
            QObject::connect(widgetSearchInput, &QLineEdit::textChanged, window, [this, applyFilter](const QString &text) {
                widgetSearchQuery = text;
                applyFilter(text);
                queuePageLayout();
            });
        }
        if (clearSearch) {
            QObject::connect(clearSearch, &QToolButton::clicked, window, [this] {
                widgetSearchQuery.clear();
                if (widgetSearchInput) {
                    widgetSearchInput->clear();
                    widgetSearchInput->setFocus(Qt::OtherFocusReason);
                }
            });
        }
        layout->addWidget(groups);
    }

    void buildWidgetDetails(QVBoxLayout *layout)
    {
        const auto entry = DesktopWidgets::descriptor(selectedWidget);
        layout->addWidget(settingsPageHeading(entry.name));
        auto *details = new QWidget;
        const bool sideBySide = settingsPageColumns() == 2;
        auto *columns = new QBoxLayout(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, details);
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(settingsGap);

        auto *left = new QWidget;
        left->setObjectName(QStringLiteral("WidgetOverviewPane"));
        left->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *leftCards = column(left, {}, settingsGap);
        leftCards->setAlignment(Qt::AlignTop);
        columns->addWidget(left, 1);

        auto *right = new QWidget;
        right->setObjectName(QStringLiteral("WidgetCustomizePane"));
        right->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *rightCards = column(right, {}, settingsGap);
        rightCards->setAlignment(Qt::AlignTop);
        columns->addWidget(right, 1);
        layout->addWidget(details);

        const bool active = desktopWidgets.isActive(entry.id);
        const bool isClock = entry.id == DesktopWidgets::clockId;
        auto *overlayCard = settingsGroup(leftCards, QStringLiteral("Desktop overlay"),
            active ? (isClock ? QStringLiteral("Shown on desktop · Drag to move, drag edges to resize")
                              : QStringLiteral("Shown on desktop · Drag to reposition"))
                   : QStringLiteral("Not on desktop"));
        addPluginDescription(overlayCard, entry.description);
        auto *actions = row(nullptr, 8);
        auto *toggle = actionButton(active ? QStringLiteral("Remove from desktop") : QStringLiteral("Add to desktop"), !active);
        actions->addWidget(toggle);
        auto *resetPos = actionButton(QStringLiteral("Reset position"));
        actions->addWidget(resetPos);
        if (isClock && desktopWidgets.clockCustomSize().isValid()) {
            auto *resetSize = actionButton(QStringLiteral("Reset size"));
            actions->addWidget(resetSize);
            QObject::connect(resetSize, &QToolButton::clicked, window, [this] {
                desktopWidgets.resetClockSize();
                window->showStatus(QStringLiteral("Clock size reset"));
                refreshSettingsPage();
            });
        }
        actions->addStretch();
        overlayCard->addLayout(actions);
        QObject::connect(toggle, &QToolButton::clicked, window, [this, id = entry.id, active] {
            desktopWidgets.setActive(id, !active);
            if (id == DesktopWidgets::peripheralBatteryId)
                syncPeripheralBatterySettings();
            refreshSettingsPage();
        });
        QObject::connect(resetPos, &QToolButton::clicked, window, [this, id = entry.id] {
            desktopWidgets.resetPosition(id);
            window->showStatus(QStringLiteral("Widget position reset"));
        });

        auto *placementCard = settingsGroup(leftCards, QStringLiteral("Appearance and placement"), {});
        const QStringList layerLabels{
            QStringLiteral("On desktop"),
            QStringLiteral("Above windows"),
            QStringLiteral("On top of everything")
        };
        auto *layerRow = row(nullptr, 10);
        layerRow->addWidget(textLabel(QStringLiteral("Overlay level"), 12, theme.foreground, QFont::DemiBold), 1);
        auto *layerButton = actionButton(layerLabels.at(int(desktopWidgets.layer(entry.id))));
        layerButton->setAccessibleName(QStringLiteral("Widget overlay level"));
        layerButton->setAccessibleDescription(layerButton->text());
        layerRow->addWidget(layerButton);
        placementCard->addLayout(layerRow);
        auto *layerHint = textLabel({}, 10, theme.subtle);
        layerHint->setWordWrap(true);
        const auto updateLayerHint = [this, id = entry.id, layerHint] {
            const auto current = desktopWidgets.layer(id);
            layerHint->setText(current == WidgetLayer::Desktop
                ? QStringLiteral("Stays on your desktop behind normal app windows.")
                : current == WidgetLayer::AboveWindows
                    ? QStringLiteral("Floats above regular desktop windows.")
                    : QStringLiteral("Stays over borderless fullscreen games. Enable Lock position to let game clicks pass through."));
        };
        updateLayerHint();
        placementCard->addWidget(layerHint);
        QObject::connect(layerButton, &QToolButton::clicked, window,
                         [this, id = entry.id, layerButton, layerLabels, updateLayerHint] {
            auto *popup = makeSelector(layerButton, QStringLiteral("Overlay level"));
            if (!popup)
                return;
            auto *list = popup->addList(int(layerLabels.size()), int(layerLabels.size()));
            for (int i = 0; i < layerLabels.size(); ++i) {
                popup->addChoice(list, layerLabels.at(i), [this, id, layerButton, label = layerLabels.at(i), i, updateLayerHint] {
                    desktopWidgets.setLayer(id, WidgetLayer(i));
                    layerButton->setText(label);
                    layerButton->setAccessibleDescription(label);
                    updateLayerHint();
                }, int(desktopWidgets.layer(id)) == i);
            }
            popup->open(250, Qt::AlignRight);
        });

        placementCard->addWidget(settingsToggle(QStringLiteral("Lock position"),
            desktopWidgets.layer(entry.id) == WidgetLayer::GameOverlay
                ? QStringLiteral("Prevent dragging and let mouse clicks pass through in games")
                : QStringLiteral("Prevent accidental dragging on the desktop"),
            {}, QStringLiteral("EnabledSwitch"),
            desktopWidgets.isLocked(entry.id), [this, id = entry.id](bool locked) {
                desktopWidgets.setLocked(id, locked);
                return true;
            }));
        placementCard->addWidget(settingsToggle(QStringLiteral("Compact layout"),
            entry.id == DesktopWidgets::systemMonitorId
                ? QStringLiteral("Use a single-row performance HUD bar")
                : QStringLiteral("Use a smaller single-row strip"),
            {}, QStringLiteral("EnabledSwitch"),
            desktopWidgets.isCompact(entry.id), [this, id = entry.id](bool compact) {
                desktopWidgets.setCompact(id, compact);
                return true;
            }));

        const QStringList backdropLabels{QStringLiteral("Solid card"), QStringLiteral("Translucent"), QStringLiteral("Minimal")};
        auto *styleRow = row(nullptr, 10);
        styleRow->addWidget(textLabel(QStringLiteral("Background style"), 12, theme.foreground, QFont::DemiBold), 1);
        auto *styleButton = actionButton(backdropLabels.at(int(desktopWidgets.backdrop(entry.id))));
        styleButton->setAccessibleName(QStringLiteral("Widget background style"));
        styleRow->addWidget(styleButton);
        placementCard->addLayout(styleRow);
        QObject::connect(styleButton, &QToolButton::clicked, window, [this, id = entry.id, styleButton, backdropLabels] {
            auto *popup = makeSelector(styleButton, QStringLiteral("Background style"));
            if (!popup)
                return;
            auto *list = popup->addList(int(backdropLabels.size()), int(backdropLabels.size()));
            for (int i = 0; i < backdropLabels.size(); ++i) {
                popup->addChoice(list, backdropLabels.at(i), [this, id, styleButton, label = backdropLabels.at(i), i] {
                    desktopWidgets.setBackdrop(id, WidgetBackdrop(i));
                    styleButton->setText(label);
                }, int(desktopWidgets.backdrop(id)) == i);
            }
            popup->open(220, Qt::AlignRight);
        });

        if (entry.id == DesktopWidgets::systemMonitorId) {
            auto *metrics = settingsGroup(rightCards, QStringLiteral("Metrics"),
                QStringLiteral("Choose which system stats appear on the overlay."));
            metrics->addWidget(settingsToggle(QStringLiteral("Show CPU"), {}, {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showCpu(), [this](bool show) { desktopWidgets.setShowCpu(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show CPU temperature"),
                QStringLiteral("Reads Windows thermal sensors or LibreHardwareMonitor"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showCpuTemp(), [this](bool show) { desktopWidgets.setShowCpuTemp(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show RAM"), {}, {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showRam(), [this](bool show) { desktopWidgets.setShowRam(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show GPU"),
                QStringLiteral("Reads active Windows GPU engine counters"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showGpu(), [this](bool show) { desktopWidgets.setShowGpu(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show GPU temperature"),
                QStringLiteral("Reads AMD ADL, NVIDIA NVML, or hardware sensors"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showGpuTemp(), [this](bool show) { desktopWidgets.setShowGpuTemp(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show VRAM usage"),
                QStringLiteral("Dedicated GPU video memory usage"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showVram(), [this](bool show) { desktopWidgets.setShowVram(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show network speed"),
                QStringLiteral("Live download and upload throughput"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showNetwork(), [this](bool show) { desktopWidgets.setShowNetwork(show); return true; }));
            metrics->addWidget(settingsToggle(QStringLiteral("Show active game FPS"),
                QStringLiteral("Anti-cheat-safe read-only RTSS or Windows DXGI trace"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.showFps(), [this](bool show) { desktopWidgets.setShowFps(show); return true; }));

            const QList<QPair<int, QString>> intervals{
                {500, QStringLiteral("0.5 seconds")},
                {1000, QStringLiteral("1 second")},
                {2000, QStringLiteral("2 seconds")},
                {5000, QStringLiteral("5 seconds")}};
            const int currentMs = desktopWidgets.systemMonitorIntervalMs();
            QString intervalText = QStringLiteral("2 seconds");
            for (const auto &[ms, label] : intervals) {
                if (ms == currentMs)
                    intervalText = label;
            }
            auto *intervalRow = row(nullptr, 10);
            intervalRow->addWidget(textLabel(QStringLiteral("Refresh interval"), 12, theme.foreground, QFont::DemiBold), 1);
            auto *intervalBtn = actionButton(intervalText);
            intervalBtn->setAccessibleName(QStringLiteral("System monitor refresh interval"));
            intervalRow->addWidget(intervalBtn);
            metrics->addLayout(intervalRow);
            QObject::connect(intervalBtn, &QToolButton::clicked, window, [this, intervalBtn, intervals] {
                auto *popup = makeSelector(intervalBtn, QStringLiteral("Refresh interval"));
                if (!popup)
                    return;
                auto *list = popup->addList(int(intervals.size()), int(intervals.size()));
                for (const auto &[ms, label] : intervals) {
                    popup->addChoice(list, label, [this, intervalBtn, ms, label] {
                        desktopWidgets.setSystemMonitorIntervalMs(ms);
                        intervalBtn->setText(label);
                    }, desktopWidgets.systemMonitorIntervalMs() == ms);
                }
                popup->open(220, Qt::AlignRight);
            });
        } else if (entry.id == DesktopWidgets::peripheralBatteryId) {
            auto *prefs = settingsGroup(rightCards, QStringLiteral("Peripheral Battery widget"),
                QStringLiteral("Shares live device readings with the Peripheral Battery plugin."));
            prefs->addWidget(settingsToggle(QStringLiteral("Show disconnected devices"),
                QStringLiteral("Include paired offline devices with a saved reading"), {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.peripheralWidgetShowDisconnected(), [this](bool show) {
                    desktopWidgets.setPeripheralWidgetShowDisconnected(show);
                    return true;
                }));
            auto *rowActions = row(nullptr, 8);
            auto *refresh = actionButton(QStringLiteral("Refresh now"));
            auto *openPlugin = actionButton(QStringLiteral("Open plugin settings"));
            rowActions->addWidget(refresh);
            rowActions->addWidget(openPlugin);
            rowActions->addStretch();
            prefs->addLayout(rowActions);
            QObject::connect(refresh, &QToolButton::clicked, window, [this] {
                if (!peripheralBattery.isEnabled() && QGuiApplication::platformName() == QStringLiteral("windows"))
                    peripheralBattery.setEnabled(true);
                peripheralBattery.refresh(true);
                refreshSettingsPage();
            });
            QObject::connect(openPlugin, &QToolButton::clicked, window, [this] {
                selectedPlugin = peripheralBatteryPluginId;
                openSettingsPage(SettingsPage::PluginDetails, 0);
            });
        } else if (entry.id == DesktopWidgets::clockId) {
            auto *clockCard = settingsGroup(rightCards, QStringLiteral("Clock format and typography"),
                QStringLiteral("Drag any edge or corner of the clock on your desktop to resize it."));
            clockCard->addWidget(settingsToggle(QStringLiteral("24-hour clock"), {}, {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.clock24Hour(), [this](bool enabled) { desktopWidgets.setClock24Hour(enabled); return true; }));
            clockCard->addWidget(settingsToggle(QStringLiteral("Show seconds"), {}, {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.clockShowSeconds(), [this](bool enabled) { desktopWidgets.setClockShowSeconds(enabled); return true; }));
            clockCard->addWidget(settingsToggle(QStringLiteral("Show date"), {}, {}, QStringLiteral("EnabledSwitch"),
                desktopWidgets.clockShowDate(), [this](bool enabled) { desktopWidgets.setClockShowDate(enabled); return true; }));

            const auto currentFont = desktopWidgets.clockFontFamily();
            auto *fontRow = row(nullptr, 10);
            fontRow->addWidget(textLabel(QStringLiteral("Font"), 12, theme.foreground, QFont::DemiBold), 1);
            auto *fontBtn = actionButton(currentFont == QStringLiteral("Nunito")
                                         ? QStringLiteral("Nunito (WinLook)") : currentFont);
            fontBtn->setAccessibleName(QStringLiteral("Clock font"));
            fontBtn->setAccessibleDescription(currentFont);
            fontRow->addWidget(fontBtn);
            clockCard->addLayout(fontRow);
            QObject::connect(fontBtn, &QToolButton::clicked, window, [this, fontBtn] {
                auto *popup = makeSelector(fontBtn, QStringLiteral("Clock font"));
                if (!popup)
                    return;
                const QStringList allInstalled = QFontDatabase::families();
                const QStringList curated{
                    QStringLiteral("Nunito"), QStringLiteral("Segoe UI"), QStringLiteral("Segoe UI Variable Display"),
                    QStringLiteral("Bahnschrift"), QStringLiteral("Cascadia Mono"), QStringLiteral("Consolas"),
                    QStringLiteral("Georgia"), QStringLiteral("Trebuchet MS"), QStringLiteral("Impact"),
                    QStringLiteral("Arial")
                };
                QStringList ordered;
                ordered.append(QStringLiteral("Nunito"));
                for (const auto &fav : curated) {
                    if (fav != QStringLiteral("Nunito") &&
                        (allInstalled.size() <= 2 || allInstalled.contains(fav, Qt::CaseInsensitive)) &&
                        !ordered.contains(fav, Qt::CaseInsensitive))
                        ordered.append(fav);
                }
                for (const auto &fam : allInstalled) {
                    if (!fam.startsWith(u'@') && !ordered.contains(fam, Qt::CaseInsensitive))
                        ordered.append(fam);
                }
                const auto selectedFamily = desktopWidgets.clockFontFamily();
                auto *list = popup->addList(int(ordered.size()), 9);
                for (const auto &family : ordered) {
                    const QString displayLabel = family == QStringLiteral("Nunito")
                        ? QStringLiteral("Nunito (WinLook)") : family;
                    popup->addChoice(list, displayLabel, [this, fontBtn, family, displayLabel] {
                        desktopWidgets.setClockFontFamily(family);
                        fontBtn->setText(displayLabel);
                        fontBtn->setAccessibleDescription(family);
                    }, selectedFamily.compare(family, Qt::CaseInsensitive) == 0);
                }
                popup->open(270, Qt::AlignRight);
            });

            if (const auto customSize = desktopWidgets.clockCustomSize(); customSize.isValid()) {
                clockCard->addWidget(textLabel(QStringLiteral("Custom size: %1 × %2 px")
                    .arg(customSize.width()).arg(customSize.height()), 10, theme.subtle));
            }
        }
    }

    void downloadPlugin(PluginEntry plugin)
    {
        const bool launchInstaller = plugin.id == QStringLiteral("landrop");
        auto *module = optionalPlugin(plugin.id);
        if (pluginActionBusy())
            return;
        if (module && (plugin.asset != module->fileName() || !module->matchesChecksum(plugin.checksum)))
            return;
        QString destination;
        if (!launchInstaller && !module) {
            const auto folder = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
            destination = QFileDialog::getSaveFileName(window, QStringLiteral("Save plugin"),
                QDir(folder).filePath(plugin.asset), QStringLiteral("Plugin ZIP (*.zip)"));
            if (destination.isEmpty())
                return;
        }
        const auto tools = plugin.id == downloadId ? downloadToolInstaller().missingTools() : DownloaderPlan{};
        if (!confirmDownloaderSetup(tools, true))
            return;
        pluginDownloadId = plugin.id;
        pluginDownloadStatus = QStringLiteral("Downloading from GitHub…");
        pluginDownloadPercent = 0;
        if (launchInstaller)
            pluginStatus.clear();
        if (plugin.id == downloadId)
            setDownloaderProgress(QStringLiteral("YouTube Downloader"), QStringLiteral("Downloading plugin"), 0);
        pluginCatalog.download(plugin, [this, launchInstaller, destination, module, tools, id = plugin.id](QString path, QString error) {
            if (id == downloadId)
                setDownloaderProgress({}, {}, -1);
            if (module && error.isEmpty()) {
                if (module->install(path)) {
                    pluginDownloadStatus.clear();
                    if (id == downloadId)
                        downloaderSetupStatus.clear();
                    applyPluginState(id, true, true);
                    if (id == downloadId)
                        startDownloaderSetup(tools);
                    return;
                }
                error = QStringLiteral("Couldn’t install the plugin file.");
            }
            if (error.isEmpty() && launchInstaller) {
                pluginDownloadStatus.clear();
                if (pluginDownloadLabel)
                    pluginDownloadLabel->hide();
                lanDropPlugin.installFromFile(path);
            } else if (error.isEmpty()) {
                QFile source(path);
                QSaveFile target(destination);
                if (!source.open(QIODevice::ReadOnly) || !target.open(QIODevice::WriteOnly)) {
                    error = QStringLiteral("Couldn’t save the plugin ZIP.");
                } else {
                    while (!source.atEnd()) {
                        const auto chunk = source.read(64 * 1024);
                        if (chunk.isEmpty() || target.write(chunk) != chunk.size()) {
                            target.cancelWriting();
                            error = QStringLiteral("Couldn’t save the plugin ZIP.");
                            break;
                        }
                    }
                    if (error.isEmpty() && !target.commit())
                        error = QStringLiteral("Couldn’t save the plugin ZIP.");
                }
                pluginDownloadStatus = error.isEmpty() ? QStringLiteral("Plugin ZIP saved") : error;
            } else {
                pluginDownloadStatus = error;
            }
            refreshSettingsPage();
        }, [this](int percent) {
            pluginDownloadPercent = percent;
            if (pluginDownloadId == downloadId)
                setDownloaderProgress(QStringLiteral("YouTube Downloader"), QStringLiteral("Downloading plugin · %1%").arg(percent), percent);
            if (pluginProgressBar)
                pluginProgressBar->setValue(percent);
            if (pluginDownloadLabel)
                pluginDownloadLabel->setText(QStringLiteral("Downloading · %1%").arg(percent));
        });
        refreshSettingsPage();
    }

    void installOptionalPlugin(const QString &id)
    {
        auto *plugin = optionalPlugin(id);
        if (!plugin || pluginActionBusy())
            return;
        const auto source = QFileDialog::getOpenFileName(window, QStringLiteral("Select plugin file"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation), QStringLiteral("WinLook plugin (*.dll)"));
        if (source.isEmpty())
            return;
        const auto tools = id == downloadId ? downloadToolInstaller().missingTools() : DownloaderPlan{};
        if (!confirmDownloaderSetup(tools, true))
            return;
        pluginDownloadId = id;
        if (!plugin->install(source)) {
            pluginDownloadStatus = QStringLiteral("This plugin file doesn’t match this WinLook build or couldn’t be installed.");
            refreshSettingsPage();
            return;
        }
        pluginDownloadStatus.clear();
        if (id == downloadId)
            downloaderSetupStatus.clear();
        applyPluginState(id, true, true);
        if (id == downloadId)
            startDownloaderSetup(tools);
    }

    bool hasPluginSideContent() const
    {
        return selectedPlugin == QStringLiteral("landrop") ||
            (pluginEnabled(selectedPlugin) && (selectedPlugin == QStringLiteral("chrome-companion") ||
                selectedPlugin == converterPluginId || selectedPlugin == downloadId ||
                selectedPlugin == screenToolsPluginId ||
                selectedPlugin == peripheralBatteryPluginId ||
                (selectedPlugin == QStringLiteral("desktop-lyrics") && desktopLyrics)));
    }

    void buildConverterSettings(QVBoxLayout *layout)
    {
        auto *card = settingsGroup(layout, QStringLiteral("File drop"), {});
        const QStringList labels{QStringLiteral("Ask every time"), QStringLiteral("Left to share, right to convert"),
                                 QStringLiteral("Share only"), QStringLiteral("Convert only")};
        auto *mode = actionButton(labels.at(int(configuredFileDropMode())));
        mode->setAccessibleName(QStringLiteral("File drop action"));
        card->addWidget(mode, 0, Qt::AlignLeft);
        QObject::connect(mode, &QToolButton::clicked, window, [this, mode, labels] {
            auto *popup = makeSelector(mode, QStringLiteral("File drop action"), {});
            if (!popup)
                return;
            auto *list = popup->addList(int(labels.size()), int(labels.size()));
            for (int index = 0; index < labels.size(); ++index) {
                popup->addChoice(list, labels.at(index), [this, mode, label = labels.at(index), index] {
                    store(QStringLiteral("FileDropMode"), index);
                    mode->setText(label);
                }, index == int(configuredFileDropMode()));
            }
            popup->open(265, Qt::AlignRight);
        });
        addPluginDescription(card, QStringLiteral("The enabled plugin gets the whole pill when only one is available."));
    }

    void installConverter()
    {
        if (pluginActionBusy())
            return;
        converterInstalling = true;
        pluginDownloadId = converterPluginId;
        pluginDownloadStatus = QStringLiteral("Downloading the image converter…");
        pluginDownloadPercent = 0;
        refreshSettingsPage();
        FileConverter::download(window, [this](QString error) {
            converterInstalling = false;
            pluginDownloadStatus = error.isEmpty() ? QStringLiteral("Image converter installed") : error;
            if (error.isEmpty())
                applyPluginState(converterPluginId, true, true);
            else
                refreshSettingsPage();
        }, [this](int percent) {
            pluginDownloadPercent = percent;
            if (percent < 0) {
                pluginDownloadStatus = QStringLiteral("Installing the image converter…");
                refreshSettingsPage();
            } else {
                if (pluginProgressBar)
                    pluginProgressBar->setValue(percent);
                if (pluginDownloadLabel)
                    pluginDownloadLabel->setText(QStringLiteral("Downloading · %1%").arg(percent));
            }
        });
    }

    void addConverterPackage(QVBoxLayout *package)
    {
        addPluginDescription(package, QStringLiteral("The WinLook converter supports common images, DOCX text, TXT, JSON and JSON Lines."));
        auto *actions = new QWidget;
        auto *buttons = row(actions, 8);
        auto *use = actionButton(nativeConverterExecutable().isEmpty()
            ? QStringLiteral("Connect WinLook converter…") : QStringLiteral("Change converter…"));
        buttons->addWidget(use);
        QObject::connect(use, &QToolButton::clicked, window, [this] {
            const auto path = QFileDialog::getOpenFileName(window, QStringLiteral("Connect WinLook converter"),
                nativeConverterExecutable(), QStringLiteral("WinLook converter (WinLookConverter.exe)"));
            if (path.isEmpty())
                return;
            const auto native = FileConverter::nativeExecutable(path);
            if (native.isEmpty()) {
                window->showStatus(QStringLiteral("Select WinLookConverter.exe from the optional converter download."));
                return;
            }
            settings.setValue(pluginKey(converterPluginId, QStringLiteral("WinLookConverterExecutable")), native);
            applyPluginState(converterPluginId, true, true);
        });
        if (FileConverter::lightweightExecutable().isEmpty()) {
            auto *download = actionButton(QStringLiteral("Install image converter · %1 MB")
                .arg(QString::number(FileConverter::downloadSize() / 1000000.0, 'f', 1)));
            download->setEnabled(!pluginActionBusy());
            buttons->addWidget(download);
            QObject::connect(download, &QToolButton::clicked, window, [this] { installConverter(); });
        }
        buttons->addStretch();
        package->addWidget(actions, 0, Qt::AlignLeft);
        auto *extra = settingsGroup(package, QStringLiteral("More formats with Filee"),
            fileeExecutable().isEmpty() ? QStringLiteral("Connect Filee for documents, audio, video and archives.")
                                       : QStringLiteral("Filee connected"));
        auto *options = row(nullptr, 8);
        auto *locate = actionButton(QStringLiteral("Connect Filee CLI…"));
        auto *locateError = textLabel({}, 11, theme.subtle);
        locateError->setWordWrap(true);
        locateError->hide();
        options->addWidget(locate);
        QObject::connect(locate, &QAbstractButton::clicked, window, [this, error = QPointer<QLabel>(locateError)] {
            const auto path = QFileDialog::getOpenFileName(window, QStringLiteral("Connect Filee CLI"), fileeExecutable(),
                QStringLiteral("Filee CLI (filee-cli.exe);;Filee app (Filee.exe)"));
            if (path.isEmpty() || !error)
                return;
            const auto installed = FileConverter::resolveFileeSelection(path);
            if (installed.isEmpty()) {
                error->setText(QStringLiteral("Select filee-cli.exe in an installed or extracted Filee folder."));
                error->show();
                place();
                return;
            }
            settings.setValue(pluginKey(converterPluginId, QStringLiteral("Executable")), installed);
            applyPluginState(converterPluginId, true, true);
        });
        auto *get = actionButton(QStringLiteral("Get Filee portable"));
        options->addWidget(get);
        options->addStretch();
        extra->addLayout(options);
        extra->addWidget(locateError);
        QObject::connect(get, &QAbstractButton::clicked, window, [] {
            QDesktopServices::openUrl(QUrl(QStringLiteral("https://github.com/KnifeLemon/Filee/releases/download/v2.5.0/Filee-2.5.0-win-Portable.zip")));
        });
        if (!fileeExecutable().isEmpty())
            extra->addWidget(settingsToggle(QStringLiteral("Prefer Filee when available"), {}, {},
                QStringLiteral("EnabledSwitch"), option(QStringLiteral("PreferFileeFormats"), false).toBool(),
                [this](bool enabled) {
                    store(QStringLiteral("PreferFileeFormats"), enabled);
                    return true;
                }));
    }

    void buildPluginDetails(QVBoxLayout *layout)
    {
        const auto entry = pluginEntry(selectedPlugin);
        layout->addWidget(settingsPageHeading(entry.name));
        auto *details = new QWidget;
        const int count = settingsPageColumns();
        const bool sideBySide = count == 2;
        auto *columns = new QBoxLayout(sideBySide ? QBoxLayout::LeftToRight : QBoxLayout::TopToBottom, details);
        columns->setContentsMargins(0, 0, 0, 0);
        columns->setSpacing(settingsGap);
        auto *info = new QWidget;
        info->setObjectName(QStringLiteral("PluginPackagePane"));
        info->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        auto *cards = column(info, {}, settingsGap);
        cards->setAlignment(Qt::AlignTop);
        columns->addWidget(info, 1);
        QVBoxLayout *sideCards = nullptr;
        if (hasPluginSideContent()) {
            auto *side = new QWidget;
            side->setObjectName(QStringLiteral("PluginDetailPane"));
            side->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
            sideCards = column(side, {}, settingsGap);
            sideCards->setAlignment(Qt::AlignTop);
            columns->addWidget(side, 1);
        }
        layout->addWidget(details);
        auto *package = settingsGroup(cards, QStringLiteral("Plugin package"),
            entry.version.isEmpty() ? QString{} : QStringLiteral("Catalog version %1").arg(entry.version));
        addPluginDescription(package, entry.description);
        const bool landDropEntry = entry.id == QStringLiteral("landrop");
        const bool installed = pluginInstalled(entry.id);
        const bool enabled = pluginEnabled(entry.id);
        const bool busy = pluginActionBusy();
        if (managedPlugin(entry.id)) {
            auto *actions = new QWidget;
            auto *buttons = row(actions, 8);
            if (installed) {
                auto *toggle = actionButton(enabled ? QStringLiteral("Disable") : QStringLiteral("Enable"));
                auto *remove = actionButton(QStringLiteral("Remove plugin"));
                toggle->setEnabled(!busy);
                remove->setEnabled(!busy);
                buttons->addWidget(toggle);
                buttons->addWidget(remove);
                QObject::connect(toggle, &QToolButton::clicked, window,
                    [this, id = entry.id, enabled] { changePluginState(id, true, !enabled); });
                QObject::connect(remove, &QToolButton::clicked, window,
                    [this, id = entry.id] { changePluginState(id, false, false); });
            } else if (optionalPlugin(entry.id)) {
                auto *install = actionButton(QStringLiteral("Install from file…"));
                install->setEnabled(!busy);
                buttons->addWidget(install);
                QObject::connect(install, &QToolButton::clicked, window,
                    [this, id = entry.id] { installOptionalPlugin(id); });
            } else if (bundledPlugin(entry.id) || (landDropEntry && LanDropBridge::installed())) {
                auto *install = actionButton(bundledPlugin(entry.id) ? QStringLiteral("Install bundled plugin")
                                                                    : QStringLiteral("Use installed LanDrop"));
                install->setEnabled(!busy);
                buttons->addWidget(install);
                QObject::connect(install, &QToolButton::clicked, window,
                    [this, id = entry.id] { changePluginState(id, true, true); });
            }
            buttons->addStretch();
            package->addWidget(actions);
        }
        if (entry.id == downloadId && sideCards) {
            if (auto *api = downloads()) {
                addDownloaderDependencies(cards);
                downloadPreferences(sideCards, api);
            }
            else
                addPluginDescription(package, QStringLiteral("Could not load the downloader. Reinstall the plugin."));
            return;
        }
        if (entry.id == converterPluginId) {
            addConverterPackage(package);
            addPluginActivity(package, entry.id);
            if (sideCards)
                buildConverterSettings(sideCards);
            return;
        }
        if (!entry.asset.isEmpty()) {
            const auto caption = optionalPlugin(entry.id) ? (installed ? QString{} : QStringLiteral("Download and install"))
                : !landDropEntry ? QStringLiteral("Download ZIP")
                : installed ? QStringLiteral("Download and reinstall") : QStringLiteral("Download and install");
            if (!caption.isEmpty()) {
                auto *get = actionButton(caption);
                get->setEnabled(!busy);
                package->addWidget(get, 0, Qt::AlignLeft);
                QObject::connect(get, &QToolButton::clicked, window, [this, entry] { downloadPlugin(entry); });
            }
        }
        addPluginActivity(package, entry.id);
        if (!landDropEntry) {
            if (entry.id == videoBookmarksPluginId && installed) {
                addPluginDescription(package, QStringLiteral("Allow sites from the paired Chrome companion to save video and article positions. Enter PDF pages and other links manually when Chrome can’t read a position."));
                auto *viewBookmarks = actionButton(QStringLiteral("View bookmarks"), true);
                package->addWidget(viewBookmarks, 0, Qt::AlignLeft);
                QObject::connect(viewBookmarks, &QToolButton::clicked, window,
                    [this] { openSettingsPage(SettingsPage::VideoBookmarks, 0); });
            }
            if (entry.id == networkMeterPluginId && enabled)
                buildNetworkSettings(cards);
            if (entry.id == agentStatusPluginId) {
                addPluginDescription(package, QStringLiteral("Connect your clients, including Cursor, using the included local adapters. "
                    "WinLook receives active session states and pending OpenCode requests."));
                auto *setup = actionButton(QStringLiteral("Open adapter folder"));
                package->addWidget(setup, 0, Qt::AlignLeft);
                QObject::connect(setup, &QToolButton::clicked, window, [] {
                    QDesktopServices::openUrl(QUrl::fromLocalFile(QCoreApplication::applicationDirPath() + QStringLiteral("/agent-status")));
                });
                if (enabled) {
                    auto *connectClients = actionButton(QStringLiteral("Connect clients"), true);
                    package->addWidget(connectClients, 0, Qt::AlignLeft);
                    QObject::connect(connectClients, &QToolButton::clicked, window, [this] { connectAgentClients(); });
                    package->addWidget(settingsToggle(QStringLiteral("Allow OpenCode replies"), {}, {},
                        QStringLiteral("EnabledSwitch"), option(QStringLiteral("AgentStatusReplies"), false).toBool(),
                        [this](bool checked) {
                            store(QStringLiteral("AgentStatusReplies"), checked);
                            updateCompactStatus();
                            refreshAgentCard();
                            return true;
                        }));
                    package->addWidget(settingsToggle(QStringLiteral("Allow Codex and Claude Code replies"),
                        QStringLiteral("Wait up to 15 seconds for a decision in the pill"), {},
                        QStringLiteral("EnabledSwitch"), option(QStringLiteral("AgentHookReplies"), false).toBool(),
                        [this](bool checked) {
                            store(QStringLiteral("AgentHookReplies"), checked);
                            agentStatus.enableHookReplies(checked);
                            updateCompactStatus();
                            refreshAgentCard();
                            return true;
                        }));
                }
            }
            if (entry.id == QStringLiteral("chrome-companion"))
                addPluginDescription(package, QStringLiteral("Extract the ZIP and load the extension folder in Chrome."));
            if (sideCards && entry.id == QStringLiteral("desktop-lyrics"))
                addLyricsSettings(sideCards);
            if (sideCards && entry.id == QStringLiteral("chrome-companion"))
                addChromeSettings(sideCards);
            if (sideCards && entry.id == screenToolsPluginId)
                buildScreenToolsSettings(sideCards);
            if (sideCards && entry.id == peripheralBatteryPluginId)
                buildPeripheralBatterySettings(sideCards);
            if (entry.id == desktopWidgetsPluginId) {
                auto *widgets = actionButton(QStringLiteral("Open widgets"));
                package->addWidget(widgets, 0, Qt::AlignLeft);
                QObject::connect(widgets, &QToolButton::clicked, window, [this] { showWidgets(); });
            }
            return;
        }
        auto *local = actionButton(QStringLiteral("Install from file…"));
        local->setEnabled(!busy);
        package->addWidget(local, 0, Qt::AlignLeft);
        QObject::connect(local, &QToolButton::clicked, window, [this] { installLanDropFromFile(); });
        if (enabled)
            buildLanDropSettings(cards);
        const int width = (settingsWidth(count) - 2 * settingsMargins - (count - 1) * settingsGap) / count;
        buildTransferHistory(sideCards, width, layoutHeight(cards, width));
    }

    QLineEdit *settingsField(const QString &text, const QString &placeholder)
    {
        auto *field = new CrispLineEdit(text, theme.foreground, theme.subtle);
        field->setPlaceholderText(placeholder);
        field->setFont(uiFont(12));
        field->setStyleSheet(QStringLiteral(
            "QLineEdit { color: %1; background: %2; border: 1px solid %3; border-radius: 8px; padding: 4px 8px; }"
            "QLineEdit:disabled { color: %4; }")
            .arg(theme.foreground.name(), theme.quick.name(), theme.outline.name(), theme.subtle.name()));
        return field;
    }

    void buildLanDropSettings(QVBoxLayout *layout)
    {
        auto version = LanDropBridge::installedVersion();
        if (version.isEmpty())
            version = lanDropSettings.value(QStringLiteral("version")).toString();
        auto *group = settingsGroup(layout, QStringLiteral("LanDrop settings"),
            version.isEmpty() ? QString{} : QStringLiteral("Installed version %1").arg(version));
        const bool busy = lanDropPlugin.busy() || pluginCatalog.downloading();
        const bool loaded = !lanDropSettings.isEmpty();
        auto *nameRow = new QWidget;
        auto *nameLayout = row(nameRow, 10);
        nameLayout->addWidget(textLabel(QStringLiteral("Device name"), 12, theme.foreground, QFont::DemiBold));
        auto *name = settingsField(lanDropSettings.value(QStringLiteral("deviceName")).toString(), QStringLiteral("This PC"));
        name->setAccessibleName(QStringLiteral("LanDrop device name"));
        name->setMaxLength(64);
        name->setEnabled(loaded);
        nameLayout->addWidget(name, 1);
        group->addWidget(nameRow);
        QObject::connect(name, &QLineEdit::editingFinished, window, [this, name] {
            const auto value = name->text().trimmed();
            if (!value.isEmpty() && value != lanDropSettings.value(QStringLiteral("deviceName")).toString())
                updateLanDropSettings({{QStringLiteral("deviceName"), value}});
        });

        const auto folder = lanDropSettings.value(QStringLiteral("saveFolder")).toString();
        auto *folderRow = new QWidget;
        auto *folderLayout = row(folderRow, 8);
        auto *folderLabels = new QVBoxLayout;
        folderLabels->setSpacing(1);
        folderLabels->addWidget(textLabel(QStringLiteral("Save received files to"), 12, theme.foreground, QFont::DemiBold));
        auto *folderValue = textLabel({}, 10, theme.subtle);
        folderValue->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
        fitText(folderValue, !loaded ? QStringLiteral("Connecting…")
                             : folder.isEmpty() ? QStringLiteral("Ask every time") : QDir::toNativeSeparators(folder), 200);
        folderLabels->addWidget(folderValue);
        folderLayout->addLayout(folderLabels, 1);
        auto *change = actionButton(QStringLiteral("Change…"));
        change->setEnabled(loaded);
        folderLayout->addWidget(change);
        QObject::connect(change, &QToolButton::clicked, window, [this, folder] {
            const auto chosen = QFileDialog::getExistingDirectory(window, QStringLiteral("Save received LanDrop files"),
                folder.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::DownloadLocation) : folder);
            if (!chosen.isEmpty())
                updateLanDropSettings({{QStringLiteral("saveFolder"), QDir::toNativeSeparators(chosen)}});
        });
        if (!folder.isEmpty()) {
            auto *ask = actionButton(QStringLiteral("Ask"));
            ask->setToolTip(QStringLiteral("Ask for a folder on every transfer"));
            folderLayout->addWidget(ask);
            QObject::connect(ask, &QToolButton::clicked, window, [this] {
                updateLanDropSettings({{QStringLiteral("saveFolder"), QString()}});
            });
        }
        group->addWidget(folderRow);

        if (loaded) {
            const auto code = lanDropSettings.value(QStringLiteral("pairCode")).toString();
            group->addWidget(settingsToggle(QStringLiteral("Require pair code"),
                QStringLiteral("Senders enter %1").arg(code), {}, QStringLiteral("EnabledSwitch"),
                lanDropSettings.value(QStringLiteral("requirePairCode")).toBool(), [this](bool enabled) {
                    updateLanDropSettings({{QStringLiteral("requirePairCode"), enabled}});
                    return true;
                }));
        }

        group->addWidget(textLabel(QStringLiteral("When you turn off the LanDrop tile"), 10, theme.subtle));
        group->addWidget(segments(QStringLiteral("Pause receiving"), QStringLiteral("Stop background"),
            option(QStringLiteral("StopLanDropWhenOff"), false).toBool(), QStringLiteral("StopLanDropWhenOff")));

        auto *actions = new QWidget;
        auto *buttons = row(actions, 8);
        auto *firewall = actionButton(QStringLiteral("Allow through firewall"));
        firewall->setEnabled(loaded && !busy);
        buttons->addWidget(firewall);
        buttons->addStretch();
        group->addWidget(actions);
        QObject::connect(firewall, &QToolButton::clicked, window, [this] {
            window->showStatus(QStringLiteral("Approve the Windows prompt"));
            lanDrop.request({{QStringLiteral("action"), QStringLiteral("allowFirewall")}},
                            [this](QJsonObject result, QString error) {
                if (result.value(QStringLiteral("allowed")).toBool())
                    window->showStatus(QStringLiteral("LanDrop is allowed through the firewall"));
                else
                    window->showStatus(error.isEmpty() ? result.value(QStringLiteral("message"))
                                           .toString(QStringLiteral("The firewall wasn’t changed")) : error);
            }, 120000);
        });
        if (!loaded)
            loadLanDropSettings(4);
    }

    void installLanDropFromFile()
    {
        const auto archive = QFileDialog::getOpenFileName(window, QStringLiteral("Install the LanDrop plugin"),
            QStandardPaths::writableLocation(QStandardPaths::DownloadLocation),
            QStringLiteral("LanDrop plugin (*.zip)"));
        if (archive.isEmpty())
            return;
        lanDropPlugin.installFromFile(archive);
        refreshSettingsPage();
    }

    void loadLanDropSettings(int retries)
    {
        if (settingsPage != SettingsPage::PluginDetails || selectedPlugin != QStringLiteral("landrop") ||
            !pluginEnabled(QStringLiteral("landrop")) ||
            lanDropSettingsPending || lanDropPlugin.busy())
            return;
        lanDropSettingsPending = true;
        lanDrop.request({{QStringLiteral("action"), QStringLiteral("settings")}},
                        [this, retries](QJsonObject result, QString error) {
            lanDropSettingsPending = false;
            if (result.contains(QStringLiteral("deviceName"))) {
                lanDropSettings = result;
                refreshSettingsPage();
                return;
            }
            if (error.isEmpty() && result.contains(QStringLiteral("error"))) {
                if (pluginStatusLabel) {
                    pluginStatusLabel->setText(QStringLiteral("Update LanDrop to manage its settings here"));
                    pluginStatusLabel->show();
                }
                return;
            }
            if (retries > 0 && view == View::Settings && settingsPage == SettingsPage::PluginDetails) {
                if (!error.isEmpty() && retries == 4)
                    LanDropBridge::startBackground();
                QTimer::singleShot(700, window, [this, retries] { loadLanDropSettings(retries - 1); });
            } else if (pluginStatusLabel) {
                pluginStatusLabel->setText(QStringLiteral("LanDrop isn’t responding"));
                pluginStatusLabel->show();
            }
        });
    }

    void updateLanDropSettings(QJsonObject changes)
    {
        changes.insert(QStringLiteral("action"), QStringLiteral("updateSettings"));
        lanDrop.request(changes, [this](QJsonObject result, QString error) {
            if (result.contains(QStringLiteral("deviceName"))) {
                lanDropSettings = result;
                refreshSettingsPage();
            } else {
                window->showStatus(error.isEmpty() ? result.value(QStringLiteral("error"))
                                       .toString(QStringLiteral("Couldn’t update LanDrop")) : error);
            }
        }, 5000);
    }

    bool hasHistoryGrid() const
    {
        return settingsPage == SettingsPage::ClipboardHistory || settingsPage == SettingsPage::NotificationHistory;
    }

    int settingsPageColumns() const
    {
        if (onboarding == Onboarding::Preview)
            return 1;
        if (hasHistoryGrid())
            return qMin(2, availableSettingsColumns());
        if (settingsPage == SettingsPage::NotificationDetail || settingsPage == SettingsPage::ClipboardDetail)
            return 1;
        if (settingsPage == SettingsPage::Plugins || settingsPage == SettingsPage::Widgets ||
            settingsPage == SettingsPage::WidgetDetails ||
            (settingsPage == SettingsPage::PluginDetails && hasPluginSideContent()))
            return qMin(2, availableSettingsColumns());
        if (settingsPage == SettingsPage::PluginDetails || settingsPage == SettingsPage::VideoBookmarks ||
            settingsPage == SettingsPage::Updates || settingsPage == SettingsPage::Devices)
            return 1;
        if (settingsPage != SettingsPage::Overview)
            return qMin(2, settingsColumns());
        return settingsColumns();
    }

    void addOnboardingGuide(QVBoxLayout *cards)
    {
        auto *guide = settingsGroup(cards, QStringLiteral("What you can do"), {});
        const auto addTip = [&](const QString &icon, const QString &title, const QString &description) {
            auto *tip = row(nullptr, 10);
            tip->addWidget(assetLabel(asset(theme, icon)), 0, Qt::AlignTop);
            auto *text = column(nullptr, {}, 3);
            text->addWidget(textLabel(title, 13, theme.foreground, QFont::DemiBold));
            auto *details = textLabel(description, 12, theme.subtle);
            details->setWordWrap(true);
            text->addWidget(details);
            tip->addLayout(text, 1);
            guide->addLayout(tip);
        };
        addTip(QStringLiteral("LanDrop"), QStringLiteral("Share files from the pill"),
               QStringLiteral("Drop files onto the WinLook pill and pick a nearby Quick Share, LocalSend, or LanDrop device. "
                              "For Android, open Quick Share’s Receive screen first. "
                              "To receive on this PC, turn on the LanDrop tile. File sharing requires the LanDrop helper."));
        addTip(QStringLiteral("VolumeIcon"), QStringLiteral("Control your PC"),
               QStringLiteral("Open the pill to adjust volume and monitor brightness, use Wi-Fi and Bluetooth controls, "
                              "start a focus timer, or check the weather."));
        addTip(QStringLiteral("MusicQueue"), QStringLiteral("Control playback"),
               QStringLiteral("Play, pause, or switch between media players from the pill."));
        addTip(QStringLiteral("Settings"), QStringLiteral("Make it yours with plugins"),
               QStringLiteral("Show synced lyrics with Desktop Lyrics or convert dropped images with File Converter. "
                              "Find more in All settings → Plugins."));
    }

    void buildSettings()
    {
        settingsUpdate = {};
        updatePreferences = nullptr;
        pluginDownloadLabel.clear();
        pluginProgressBar.clear();
        pluginStatusLabel.clear();
        displayDescriptions.clear();
        if (!preferences)
            preferences = scroller(true);
        if (auto *prior = preferences->takeWidget()) {
            prior->hide();
            prior->deleteLater();
        }
        auto *content = new QWidget;
        auto *layout = column(content, QMargins(settingsMargins, 24, settingsMargins, 0), settingsGap);
        QVBoxLayout cards;
        const bool preview = onboarding == Onboarding::Preview;
        if (preview) {
            layout->addWidget(textLabel(QStringLiteral("Quick setup"), 20, theme.foreground, QFont::Bold));
            addOnboardingGuide(&cards);
            addWindowSettings(settingsGroup(&cards, QStringLiteral("Window and sound"), {}), true);
        } else if (settingsPage == SettingsPage::Plugins) {
            buildPlugins(layout);
        } else if (settingsPage == SettingsPage::PluginDetails) {
            buildPluginDetails(layout);
        } else if (settingsPage == SettingsPage::Widgets) {
            buildWidgets(layout);
        } else if (settingsPage == SettingsPage::WidgetDetails) {
            buildWidgetDetails(layout);
        } else if (settingsPage == SettingsPage::VideoBookmarks) {
            buildVideoBookmarks(layout);
        } else if (settingsPage == SettingsPage::Overview) {
            layout->addWidget(heading(true));
            buildUpdateCard(layout, settingsUpdate);
            addSettingsOverview(cards);
        } else {
            const auto category = std::find_if(settingsDestinations.cbegin(), settingsDestinations.cend(),
                [this](const auto &destination) { return destination.page == settingsPage; });
            if (category != settingsDestinations.cend())
                layout->addWidget(settingsPageHeading(QString::fromLatin1(category->title)));
            else if (settingsPage == SettingsPage::NotificationHistory)
                layout->addWidget(settingsPageHeading(QStringLiteral("Notification history")));
            else if (settingsPage == SettingsPage::NotificationDetail)
                layout->addWidget(settingsPageHeading(QStringLiteral("Notification")));
            else if (settingsPage == SettingsPage::ClipboardDetail)
                layout->addWidget(settingsPageHeading(QStringLiteral("Clipboard details")));
            buildUpdateCard(layout, settingsUpdate);
            addCategorySettings(cards);
        }
        settingsVisualColumns = settingsPageColumns();
        if (cards.count() > 0) {
            // The history card itself spans the page. Its entries form the responsive grid.
            layout->addWidget(settingsCardGrid(cards, hasHistoryGrid() ? 1 : settingsVisualColumns));
        }
        layout->addStretch();
        preferences->setWidget(content);
        content->installEventFilter(window);
        content->setAutoFillBackground(false);
        refreshUpdateCards();
        if (!settingsFooter) {
            settingsFooter = new QWidget(window);
            settingsFooter->setFixedHeight(70);
            auto *bottom = row(settingsFooter);
            bottom->setContentsMargins(25, 18, 25, 20);
            if (preview) {
                auto *all = actionButton(QStringLiteral("All settings"));
                bottom->addWidget(all);
                QObject::connect(all, &QToolButton::clicked, window, [this] {
                    const auto previousShell = paintedShell();
                    reveal.stop();
                    completeOnboarding();
                    discardSettings();
                    buildSettings();
                    showLiveView(View::Settings, previousShell, 0.0);
                });
            } else {
                settingsStatus = textLabel({}, 10, theme.subtle);
                fitText(settingsStatus, updateStatus.isEmpty() ? QStringLiteral("Changes apply instantly") : updateStatus, 310);
                bottom->addWidget(settingsStatus);
                settingsReceipt = transferReceiptButton();
                bottom->addWidget(settingsReceipt);
            }
            bottom->addStretch();
            auto *done = new MotionButton(theme, QStringLiteral("Done"), QSize(78, 32), {},
                                          theme.inverse, theme.inverseInk, 16);
            done->setCaption(QStringLiteral("Done"));
            bottom->addWidget(done);
            QObject::connect(done, &QAbstractButton::clicked, window, [this, preview] {
                if (!preview && settingsPage != SettingsPage::Overview)
                    returnToParentSettingsPage();
                else
                    changeView(preview ? View::Compact : View::Panel);
            });
            settingsFooter->hide();
        }
    }

    QString displayDescription(int index) const
    {
        const auto &monitor = displays[index];
        QString status = QStringLiteral("Monitor %1").arg(index + 1);
        if (monitor.percent >= 0)
            status += QStringLiteral(" · %1%").arg(monitor.percent);
        if (monitor.software)
            status += QStringLiteral(" · Software dimming");
        return status;
    }

    void storeDisplayLevel(const QString &id, int percent)
    {
        for (int index = 0; index < displays.size(); ++index) {
            if (displays[index].id == id) {
                displays[index].percent = percent;
                if (auto *description = displayDescriptions.value(id))
                    description->setText(displayDescription(index));
                return;
            }
        }
    }



    QString trackDetail(const BrowserTrack &track) const
    {
        auto artist = track.artist.isEmpty() ? playback.artist : track.artist;
        static const QRegularExpression browserSource(QStringLiteral("chrome|youtube|msedge|firefox|brave|opera"),
                                                       QRegularExpression::CaseInsensitiveOption);
        if (!track.provider.isEmpty() || browserSource.match(playback.sourceId + u' ' + playback.source).hasMatch()) {
            static const QRegularExpression topic(QStringLiteral(R"(\s+[-–—]\s*Topic\s*$)"),
                                                  QRegularExpression::CaseInsensitiveOption);
            artist.remove(topic);
        }
        const auto &album = track.album.isEmpty() ? playback.album : track.album;
        if (album.isEmpty())
            return artist;
        return artist.isEmpty() ? album : artist + QStringLiteral(" · ") + album;
    }

    void updateWaveform()
    {
        if (!timeline)
            return;
        timeline->setToolTip(waveformPeaks.isEmpty() ? QStringLiteral("Waveform fills in as the track plays")
                                                    : QStringLiteral("Full-track audio waveform"));
        const auto *heard = heardWaveforms.object(waveformTrack);
        timeline->setHeardPeaks(heard ? *heard : QVector<float>());
        timeline->setFullTrackPeaks(waveformPeaks);
    }

    void rememberWaveformPeak(float peak)
    {
        const auto duration = timelineDuration();
        if (playback.identity.isEmpty() || !playback.playing || duration <= 0 || !waveformPeaks.isEmpty()
            || (timeline && timeline->seeking())) {
            return;
        }
        auto *heard = heardWaveforms.object(waveformTrack);
        if (!heard) {
            // A negative bin marks audio we haven't heard, including gaps from seeking.
            heard = new QVector<float>(480, -1.0f);
            heardWaveforms.insert(waveformTrack, heard);
        }
        const auto bin = qMin(heard->size() - 1,
            qsizetype(double(playbackPosition()) / duration * heard->size()));
        if (peak > heard->at(bin)) {
            (*heard)[bin] = peak;
            if (timeline)
                timeline->setHeardPeaks(*heard);
        }
    }

    void analyzeWaveform(QString title, QString artist, bool appleMusic)
    {
        const auto duration = timelineDuration();
        const auto musicFolder = QStandardPaths::writableLocation(QStandardPaths::MusicLocation);
        auto *watcher = new QFutureWatcher<TrackWaveform>(window);
        waveformLoader = watcher;
        QObject::connect(watcher, &QFutureWatcher<TrackWaveform>::finished, window, [this, watcher] {
            watcher->deleteLater();
            if (waveformLoader != watcher)
                return;
            waveformLoader = nullptr;
            const auto result = watcher->isCanceled() ? TrackWaveform{} : watcher->result();
            if (result.error == WaveformError::None) {
                waveformPeaks = result.peaks;
                fullWaveforms.insert(waveformTrack, new QVector<float>(waveformPeaks));
            }
            updateWaveform();
            syncAudioMeter();
        });
        QPromise<TrackWaveform> promise;
        watcher->setFuture(promise.future());
        promise.start();
        QThreadPool::globalInstance()->start([promise = std::move(promise), duration, title = std::move(title), artist = std::move(artist), musicFolder, appleMusic]() mutable {
            const auto canceled = [&promise] { return promise.isCanceled(); };
            const auto result = findTrackWaveform(title, artist, musicFolder, duration, canceled, appleMusic);
            if (!promise.isCanceled())
                promise.addResult(result);
            promise.finish();
        }, -1);
        updateWaveform();
    }

    void updateTrack()
    {
        const bool hasSession = !playback.identity.isEmpty();
        const auto browserTrack = browser ? browser->matching(playback) : BrowserTrack{};
        fallbackMediaDuration = browserTrack.duration;
        fallbackMediaPosition = browserTrack.position;
        fallbackMediaObservedAt = browserTrack.seen;
        const auto duration = timelineDuration();
        const auto keyForWaveform = QStringList{playback.identity, playback.title, playback.artist, playback.album, browserTrack.id}.join(u'\n');
        if (waveformTrack != keyForWaveform) {
            waveformTrack = keyForWaveform;
            waveformPeaks.clear();
            if (const auto *cached = fullWaveforms.object(waveformTrack))
                waveformPeaks = *cached;
            triedAutomaticWaveform = false;
            if (auto *watcher = std::exchange(waveformLoader, nullptr))
                watcher->cancel();
        }
        if (hasSession && waveformPeaks.isEmpty() && duration > 0 && !browserTrack.waveform.isEmpty() &&
            qAbs(browserTrack.waveformDuration - duration) <= qMax<qint64>(1250, duration / 100)) {
            if (auto *watcher = std::exchange(waveformLoader, nullptr))
                watcher->cancel();
            waveformPeaks = browserTrack.waveform;
            fullWaveforms.insert(waveformTrack, new QVector<float>(waveformPeaks));
        }
        if (hasSession && !playback.title.isEmpty() && duration > 0 && waveformPeaks.isEmpty() &&
                !waveformLoader && !triedAutomaticWaveform) {
            triedAutomaticWaveform = true;
            const bool appleMusic = playback.sourceId.contains(QStringLiteral("AppleMusic"), Qt::CaseInsensitive);
            auto artist = browserTrack.artist.isEmpty() ? playback.artist : browserTrack.artist;
            if (appleMusic && playback.album.isEmpty())
                artist = artist.section(QStringLiteral(" — "), 0, 0);
            analyzeWaveform(browserTrack.songTitle.isEmpty() ? playback.title : browserTrack.songTitle,
                            std::move(artist), appleMusic);
        }
        const auto &songTitle = browserTrack.songTitle.isEmpty() ? playback.title : browserTrack.songTitle;
        const auto title = songTitle.isEmpty()
            ? hasSession ? QStringLiteral("Windows media") : QStringLiteral("Nothing playing")
            : songTitle;
        auto detail = trackDetail(browserTrack);
        if (detail.isEmpty() && !hasSession)
            detail = QStringLiteral("Start music in your player");
        updateCompactStatus(&browserTrack);
        if (artworkBytes != playback.artwork) {
            artworkBytes = playback.artwork;
            artwork = {};
            coverPalette = {};
            if (!artworkBytes.isEmpty()) {
                QBuffer source(&artworkBytes);
                source.open(QIODevice::ReadOnly);
                QImageReader decoder(&source);
                const auto dimensions = decoder.size();
                if (dimensions.isValid() && !dimensions.isEmpty()) {
                    decoder.setScaledSize(dimensions.scaled(140, 140, Qt::KeepAspectRatio));
                    auto image = decoder.read();
                    coverPalette = artworkPalette(image);
                    artwork = QPixmap::fromImage(std::move(image));
                }
            }
        }
        forEachPill([this](PillWidgets &pill) {
            pill.miniMeter->setPlaying(playback.playing);
            pill.musicBars->setPlaying(playback.playing);
            pill.miniMeter->setArtworkPalette(coverPalette);
            pill.miniArt->setArt(artwork);
        });
        if (!panel)
            return;
        timeline->setTrack(waveformTrack);
        updateWaveform();
        albumArt->setArt(artwork);
        const int columns = qMax(1, packedPanelColumns);
        const int musicWidth = (viewWidth(View::Panel) - 2 * panelSideMargin - (columns - 1) * panelGutter) / columns;
        musicLyrics->setVisible(desktopLyrics && desktopLyrics->isAvailable());
        const int metadataWidth = qMax(1, musicWidth - 2 * 19 - 14 - albumArt->width());
        const int sourceWidth = qMax(1, musicWidth - 2 * 19 - 3 * 7 - playingMeter->width() - queue->width());
        fitText(trackTitle, title, metadataWidth);
        const auto playerName = !browserTrack.provider.isEmpty() ? browserTrack.provider
            : !playback.source.isEmpty() ? playback.source
            : hasSession ? QStringLiteral("Windows media") : QStringLiteral("No active player");
        sourceLabel->setText(sourceLabel->fontMetrics().elidedText(playerName, Qt::ElideRight, qMax(1, sourceWidth - 20)));
        sourceLabel->setMinimumWidth(qMin(sourceWidth, sourceLabel->sizeHint().width()));
        sourceLabel->setToolTip(QStringLiteral("Choose playback source · %1").arg(playerName));
        fitText(trackArtist, detail, metadataWidth);
        playingMeter->setPlaying(playback.playing);
        playingMeter->setArtworkPalette(coverPalette);
        timeline->setArtworkPalette(coverPalette);
        previous->setEnabled(browserTrack.seek || browserTrack.previous || playback.previous || playback.seek);
        previous->setToolTip(QStringLiteral("Restart the track, or go to the previous track within 5 seconds"));
        const bool playing = browserTrack.canSetPlaying ? browserTrack.playing : playback.playing;
        play->setEnabled(browserTrack.canSetPlaying || playback.toggle);
        play->setPlayGlyph(!playing);
        play->setAccessibleName(playing ? QStringLiteral("Pause") : QStringLiteral("Play"));
        play->setToolTip(play->accessibleName());
        next->setEnabled(browserTrack.next || !browserTrack.queue.isEmpty() || playback.next);
        updateTime();
    }

    static bool meterVisible(const QWidget *meter)
    {
        return meter && meter->isVisible() && meter->window()->windowOpacity() > 0;
    }

    void syncAudioMeter()
    {
        const bool needWaveform = timelineDuration() > 0 && waveformPeaks.isEmpty();
        bool needMeter = false;
        const bool animate = playback.playing && !sessionLocked && windowsAnimationsEnabled();
        needMeter = animate && panel && meterVisible(playingMeter);
        forEachPill([&](PillWidgets &pill) {
            for (auto *meter : {pill.miniMeter, pill.musicBars}) {
                if (!meter)
                    continue;
                const bool visible = animate && meterVisible(meter);
                meter->watchCompactWave(visible);
                needMeter |= visible;
            }
        });
        const auto source = !sessionLocked && window->isVisible() && playback.playing && (needWaveform || needMeter)
            ? playback.sourceId : QString();
        if (meterSource == source)
            return;
        meterSource = source;
        if (source.isEmpty() && panel)
            timeline->stopPulse();
        emit window->audioMeterRequested(source);
    }

    qint64 focusRemaining() const
    {
        return qMax<qint64>(0, focusSelected - (focusClock.isValid() ? focusClock.elapsed() : 0));
    }

    void updateTransferCard()
    {
        if (!transferCard)
            return;
        const bool visible = !activeTransfer.isEmpty();
        if (visible) {
            const auto id = activeTransfer.value(QStringLiteral("transferId")).toString();
            transferCard->updateDetails(activeTransfer, canCancelActiveTransfer(),
                                        !cancelingTransfer.isEmpty() && cancelingTransfer == id);
        }
        if (transferCard->isHidden() != visible)
            return;
        const auto previousShell = paintedShell().toAlignedRect();
        transferCard->setVisible(visible);
        if (view == View::Panel || (reveal.state() == QAbstractAnimation::Running && revealContent == View::Panel)) {
            positionChildren();
            const auto damage = previousShell.united(shell).adjusted(-padding, -padding, padding, padding);
            if (reveal.state() == QAbstractAnimation::Running) {
                revealDamage = revealDamage.united(damage);
                clipRevealedContent();
            }
            window->update(damage);
        }
    }

    void animateLyrics(qreal target, int duration)
    {
        lyricsFade.stop();
        lyricsFade.setStartValue(lyricsOpacity);
        lyricsFade.setEndValue(target);
        lyricsFade.setDuration(duration);
        lyricsFade.start();
    }

    void fadeLyricsOut(DesktopLyrics::LookupFeedback target)
    {
        if (!windowsAnimationsEnabled()) {
            lyricsFeedback = target;
            updateCompactStatus();
            return;
        }
        lyricsFadeTarget = target;
        animateLyrics(0, target == DesktopLyrics::LookupFeedback::Idle ? 190 : 120);
    }

    void showLyricsFeedback(DesktopLyrics::LookupFeedback feedback)
    {
        using Feedback = DesktopLyrics::LookupFeedback;
        lyricsResultTimer.stop();
        lyricsFade.stop();
        const bool animate = windowsAnimationsEnabled();
        if (feedback != Feedback::Idle && feedback != Feedback::Searching)
            lyricsResultTimer.start(DesktopLyrics::resultDurationMs - (animate ? 190 : 0));
        if (feedback != Feedback::Idle && feedback != Feedback::Searching && lyricsFeedback == Feedback::Searching) {
            fadeLyricsOut(feedback);
            return;
        }
        const bool enter = feedback != Feedback::Idle && animate;
        lyricsOpacity = enter ? 0 : 1;
        forEachPill([this](PillWidgets &pill) {
            if (auto *effect = static_cast<QGraphicsOpacityEffect *>(pill.miniLyrics->graphicsEffect()))
                effect->setOpacity(lyricsOpacity);
        });
        lyricsFeedback = feedback;
        updateCompactStatus();
        if (enter)
            animateLyrics(1, 180);
    }

    void updateCompactStatus(const BrowserTrack *match = nullptr)
    {
        updateTransferCard();
        if (!welcomeUnobstructed())
            finishWelcomeDrop();
        const bool falling = onboarding == Onboarding::Falling;
        const bool welcome = (onboarding == Onboarding::Welcome || falling) && welcomeUnobstructed();
        const bool hasIncoming = !incomingOffer.isEmpty();
        const bool hasTransfer = !activeTransfer.isEmpty() &&
            !(reviewedRequest && agentStatus.sessions().contains(*reviewedRequest));
        const bool receipt = showTransferReceipt();
        const auto receiptTitle = QStringLiteral("Transfer completed");
        const bool updateAlert = !hasIncoming && !hasTransfer && !updateStatus.isEmpty();
        const bool offerInstall = updateAlert && updateOffered && installUpdate && installUpdate->isVisible();
        const bool setup = !downloaderPillTitle.isEmpty() && !hasIncoming && !hasTransfer && !receipt &&
            !updateAlert && !welcome && !sessionLocked;
        const bool media = !setup && !mediaTitle.isEmpty() && !hasIncoming && !hasTransfer && !receipt &&
            !updateAlert && !welcome && !sessionLocked;
        mediaReceiptVisible = media && !mediaPath.isEmpty();
        const bool mediaChanged = std::exchange(mediaBanner, media || setup) != (media || setup);
        const bool mediaProgress = media && mediaDownloading;
        const bool updatedWelcome = !setup && !media && pillShowsUpdatedWelcome();
        const bool continueWelcome = updatedWelcome && !hoverEnabled();
        const bool updating = updateAlert && updateDownloadPercent >= 0;
        const bool offerCancelUpdate = mediaProgress || (setup && downloaderSetupActive) ||
            (updating && cancelUpdateDownload && cancelUpdateDownload->isVisible());
        const bool wakeGreeting = !setup && !media && wakeDuration.isActive() && welcomeUnobstructed();
        const bool alert = media || setup || updateAlert || updatedWelcome || receipt || (!transientStatus.isEmpty() && !hasTransfer);

        auto agents = agentStatus.sessions();
        // Quota is shown once by the notice queue, not pinned as a compact activity.
        // Keep the terminal entry in Agent Status so the user can inspect it.
        agents.removeIf([](const AgentSession &session) {
            return session.client == QStringLiteral("Codex") && session.state == QStringLiteral("usage_limit");
        });
        if (reviewedRequest) {
            const auto index = agents.indexOf(*reviewedRequest);
            if (index < 0 || sessionLocked) {
                reviewedRequest.reset();
                confirmingScope = false;
            } else if (index > 0) {
                agents.move(index, 0);
            }
        }
        const bool needsDecision = !agents.isEmpty() && agents.front().state == QStringLiteral("approval") &&
            !agents.front().detail.isEmpty();
        const bool focus = !welcome && focusClock.isValid() && !needsDecision;
        const bool canShowNotification = !needsDecision && view == View::Compact && window->isVisible() &&
            !sessionLocked && !hasIncoming && !hasTransfer && !alert && !welcome && !wakeGreeting &&
            notificationCanReachDisplay();
        if (!canShowNotification && !currentNotification.app.isEmpty()) {
            currentNotification = {};
            notificationDuration.stop();
        }
        if (canShowNotification && currentNotification.app.isEmpty()) {
            while (!notificationQueue.isEmpty() && notificationQueue.head().expires.hasExpired())
                notificationQueue.dequeue();
            if (!notificationQueue.isEmpty()) {
                currentNotification = notificationQueue.dequeue().content;
                ++notificationRevision;
                if (!currentNotification.isWindows()) {
                    notificationDuration.start(currentNotification.isColorSwatch() ? 3400
                        : !currentNotification.iconAssetPath.isEmpty() ? 4500 : 4200);
                } else {
                    static const QResource chime(QStringLiteral(":/assets/notification-chime.wav"));
                    playUiSound(chime);
                    notificationDuration.start(qBound(4200, 3200 + 14 *
                        int(currentNotification.title.size() + currentNotification.body.size()), 8500));
                }
            }
        }
        const bool showNotification = canShowNotification && !currentNotification.app.isEmpty();
        const bool notificationVisibilityChanged = std::exchange(notificationShowing, showNotification) != showNotification;
        if (showNotification && shortcutDrop.state() == QAbstractAnimation::Running) {
            if (shortcutDrop.direction() == QAbstractAnimation::Backward)
                stopShortcutSession();
            shortcutDrop.stop();
        }
        const bool animateNotification = notificationVisibilityChanged && view == View::Compact && window->isVisible() &&
            reveal.state() != QAbstractAnimation::Running && !hasIncoming && !sessionLocked && windowsAnimationsEnabled();
        const auto closingImage = animateNotification && !showNotification ? PillWidgets::captureContent(primaryPill.miniNotification) : QPixmap{};
        const auto *screen = display ? display.data() : QGuiApplication::primaryScreen();
        const auto notificationWidth = screen ? qMax(80, screen->availableGeometry().width() - padding * 2) : 460;
        const bool activities = !sessionLocked && !hasIncoming && !showNotification && !wakeGreeting &&
            !welcome && !alert;
        const bool agentActive = activities && !agents.isEmpty();
        const bool permission = agentActive && !hasTransfer && needsDecision;
        const bool musicActive = activities && playback.playing && !permission;
        const bool focusActive = activities && focus;
        const bool noticeWithMusic = showNotification && playback.playing && notificationWidth >= 320;
        const bool noticeWithFocus = showNotification && focus &&
            notificationWidth >= 320 + (noticeWithMusic ? satelliteStride : 0);
        const int noticeBadges = int(noticeWithMusic) + int(noticeWithFocus);
        const int bannerWidth = noticeBadges ? qMin(480, notificationWidth) - noticeBadges * satelliteStride : notificationWidth;
        const int satellites = noticeBadges ? noticeBadges :
            qMax(0, int(agentActive) + int(musicActive) + int(hasTransfer) + int(focusActive) - 1);
        if (!satellites || (preferredActivity == Activity::Transfer && !hasTransfer) ||
            (preferredActivity == Activity::Focus && !focusActive) ||
            (preferredActivity == Activity::Music && !musicActive) ||
            (preferredActivity == Activity::Agent && !agentActive))
            preferredActivity = Activity::Automatic;
        auto primary = preferredActivity;
        if (primary == Activity::Automatic)
            primary = hasTransfer ? Activity::Transfer : musicActive ? Activity::Music :
                      agentActive ? Activity::Agent : focusActive ? Activity::Focus : Activity::Automatic;
        if (noticeBadges)
            primary = Activity::Notice;
        const bool transfer = hasTransfer && primary == Activity::Transfer;
        const bool showAgent = agentActive && primary == Activity::Agent;
        const bool showMusic = musicActive && primary == Activity::Music;
        const bool showFocus = focusActive && primary == Activity::Focus;
        const auto countdown = focus ? focusCountdown(focusRemaining()) : QString{};
        const bool canCancel = transfer && canCancelActiveTransfer();
        const bool waiting = transfer && activeTransfer.value(QStringLiteral("status")) == QStringLiteral("awaiting_accept");
        compactAgent.reset();
        if (showAgent && !hasIncoming && (!hoverEnabled() || (agents.front().state != QStringLiteral("approval") &&
            agents.front().state != QStringLiteral("question"))))
            compactAgent = agents.front();
        using LyricState = DesktopLyrics::LookupFeedback;
        const bool showLyrics = showMusic && !satellites && !hasIncoming && lyricsFeedback != LyricState::Idle;
        const bool searchingLyrics = lyricsFeedback == LyricState::Searching;
        const auto lyricsLabel = searchingLyrics ? QStringLiteral("Searching for lyrics…")
            : lyricsFeedback == LyricState::Found ? QStringLiteral("Lyrics found · Placing on desktop…")
            : lyricsFeedback == LyricState::Missing ? QStringLiteral("No timed lyrics found")
            : QStringLiteral("Lyrics search couldn’t finish");
        QSize size = hasIncoming ? incomingPill : wakeGreeting ? wakePill : welcome ? welcomePill
            : alert ? alertPill : transfer ? QSize(288, 52)
            : showNotification ? primaryPill.miniNotification->setNotification(currentNotification, notificationRevision, bannerWidth)
            : showAgent ? agentPill : showFocus ? focusPill : showLyrics ? lyricsStatusPill
            : showMusic ? playingPill : idlePill;
        QString headline, detail;
        int percent = 0;
        if (wakeGreeting) {
            headline = wakeTitle;
            detail = wakeName;
        } else if (welcome) {
            headline = QStringLiteral("Welcome to WinLook");
            detail = QStringLiteral("Hover over me");
        } else if (receipt) {
            headline = receiptTitle;
            detail = QStringLiteral("Open file location");
        } else if (updatedWelcome) {
            headline = updatedWelcomeTitle();
            detail = hoverEnabled() ? QStringLiteral("Hover to see what’s new") : QString();
        } else if (media) {
            headline = mediaTitle;
            detail = mediaDetail;
        } else if (setup) {
            headline = downloaderPillTitle;
            detail = downloaderPillDetail;
        } else if (alert) {
            headline = updateAlert ? updateStatus : transientStatus;
            if (updating)
                detail = QStringLiteral("%1%").arg(updateDownloadPercent);
            else if (focus)
                detail = QStringLiteral("Focus · %1").arg(timeText(focusRemaining() + 999));
        } else if (transfer) {
            headline = activeTransfer.value(QStringLiteral("displayName")).toString(QStringLiteral("LanDrop transfer"));
            percent = int(qBound(0.0, activeTransfer.value(QStringLiteral("progressPct")).toDouble(), 100.0));
            const auto status = activeTransfer.value(QStringLiteral("status")).toString();
            const auto action = status == QStringLiteral("paused")
                ? QStringLiteral("Paused")
                : activeTransfer.value(QStringLiteral("direction")).toString() == QStringLiteral("incoming")
                    ? QStringLiteral("Receiving") : QStringLiteral("Sending");
            detail = QStringLiteral("%1 · %2%").arg(action).arg(percent);
            const auto code = activeTransfer.value(QStringLiteral("verificationCode")).toString();
            const auto phase = activeTransfer.value(QStringLiteral("detail")).toString();
            if (!phase.isEmpty())
                detail = phase;
            else if (status == QStringLiteral("scanning") || status == QStringLiteral("connecting"))
                detail = QStringLiteral("Connecting to device…");
            else if (status == QStringLiteral("awaiting_accept"))
                detail = code.isEmpty() ? QStringLiteral("Waiting for acceptance")
                                        : QStringLiteral("Match Quick Share code %1").arg(code);
        } else if (showAgent) {
            const auto &session = agents.front();
            const bool hasChatDetails = session.started > 0 || session.client == QStringLiteral("Codex");
            const auto title = session.title.isEmpty() && hasChatDetails ? session.project : session.title;
            const bool clientInDetail = (satellites || session.client == QStringLiteral("OpenCode")) && !title.isEmpty();
            headline = title.isEmpty() ? session.client : clientInDetail ? title : QStringLiteral("%1 · %2").arg(session.client, title);
            detail = agentSessionStatus(session);
            if (satellites && !session.activity.isEmpty())
                detail.chop(session.activity.size() + 3);
            if (clientInDetail)
                detail.prepend(session.client + QStringLiteral(" · "));
            if (!session.preview.isEmpty())
                detail += QStringLiteral(" · ") + session.preview.simplified();
        } else if (showFocus) {
            headline = countdown;
            detail = QStringLiteral("Focus timer");
        } else if (showMusic) {
            const auto track = match ? *match : browser ? browser->matching(playback) : BrowserTrack{};
            headline = track.songTitle.isEmpty() ? playback.title : track.songTitle;
            if (headline.isEmpty())
                headline = QStringLiteral("Windows media");
            detail = trackDetail(track);
        }
        if (panelStatus) {
            const auto greeting = wakeName.isEmpty() ? wakeTitle : QStringLiteral("%1, %2").arg(wakeTitle, wakeName);
            fitText(panelStatus, updateAlert && !updateOffered && !updateInProgress ? updateStatus : wakeGreeting ? greeting : receipt ? receiptTitle : transientStatus.isEmpty()
                ? QStringLiteral("A little more in control.") : transientStatus, 310);
        }
        if (settingsStatus)
            fitText(settingsStatus, receipt ? receiptTitle : updateStatus.isEmpty()
                    ? QStringLiteral("Changes apply instantly") : updateStatus, 310);
        if (panelReceipt)
            panelReceipt->setVisible(receipt);
        if (settingsReceipt)
            settingsReceipt->setVisible(receipt);
        QStringList agentReplyLines;
        QString permissionText, actionName;
        int contentHeight = 0, viewportHeight = 0;
        bool reviewRequired = false;
        const bool reviewing = reviewedRequest.has_value();
        if (permission) {
            const auto &request = agents.front();
            size.setWidth(qMin(reviewing ? 480 : 456, notificationWidth));
            const auto &rawRequest = request.detail;
            const int split = rawRequest.indexOf(u'\n');
            const auto kind = rawRequest.left(split);
            if (split > 0)
                actionName = permissionActionName(kind);
            permissionText = split > 0 ? rawRequest.mid(split + 1) : rawRequest;
            const auto font = primaryPill.permissionText->font();
            const int available = size.width() - 56;
            reviewRequired = !reviewing && (permissionText.contains(u'\n') ||
                QFontMetrics(font).horizontalAdvance(permissionText) > available ||
                rawRequest.contains(u'\r') || QFontMetrics(font).horizontalAdvance(actionName) > available);
            if (reviewing) {
                // Keep the complete paths and arguments in the scrollable review.
                permissionText = rawRequest;
                if (split > 0) {
                    const auto args = rawRequest.mid(split + 1);
                    permissionText = QStringLiteral("Tool  \u00b7  ") + kind + QStringLiteral("\n\n") + args;
                    if (kind == QStringLiteral("external_directory")) {
                        const int line = args.indexOf(u'\n');
                        permissionText = QStringLiteral("Folder\n") + args.left(line);
                        if (line >= 0) {
                            const auto rest = args.mid(line + 1);
                            const bool morePaths = rest.startsWith(u'/') || rest.startsWith(u'\\') ||
                                (rest.size() > 1 && rest.at(1) == u':');
                            permissionText += (morePaths ? QStringLiteral("\n\nRequest details\n")
                                                        : QStringLiteral("\n\nCommand\n")) + rest;
                        }
                    }
                }
                if (confirmingScope) {
                    actionName = QStringLiteral("Allow future requests in this project?");
                    permissionText = QStringLiteral("OpenCode can reuse this permission for matching requests.\n\nPatterns\n")
                        + request.alwaysScope + QStringLiteral("\n\nCurrent request\n") + rawRequest;
                }
            } else if (reviewRequired) {
                const auto first = permissionText.section(u'\n', 0, 0);
                permissionText = QFontMetrics(font).elidedText(first, Qt::ElideMiddle, available - 2);
            }
            auto *measure = primaryPill.permissionText;
            measure->setText(permissionText);
            contentHeight = qMax(measure->fontMetrics().height(), measure->heightForWidth(available)) + 2;
            const int limit = screen ? qBound(80, screen->availableGeometry().height() - 190, 280) : 240;
            viewportHeight = qMin(contentHeight, limit);
            const int heading = primaryPill.permissionTitle->fontMetrics().height() + 6 +
                (actionName.isEmpty() ? 0 : primaryPill.permissionAction->fontMetrics().height() + 6);
            const int actions = (reviewing || reviewRequired || repliesAllowed(request))
                ? primaryPill.once->sizeHint().height() + 6 : 0;
            size.setHeight(24 + heading + viewportHeight + actions);
        } else if (noticeBadges) {
            size.rwidth() += noticeBadges * satelliteStride;
        } else if (satellites) {
            size = QSize(satellites == 1 ? 288 : 176 + satellites * satelliteStride, 52);
        } else if (showAgent && !hasIncoming && !agents.front().preview.isEmpty()) {
            size = QSize(432, 82);
            constexpr int textMargins = 44;
            const auto font = islandFont(12);
            size.setWidth(qMin(notificationWidth, qBound(size.width(),
                QFontMetrics(font).horizontalAdvance(detail) + textMargins, 480)));
            agentReplyLines = previewLines(detail, font, size.width() - textMargins, 2);
            if (agentReplyLines.size() > 1)
                size.rheight() += QFontMetrics(font).height() + 1;
        }
        const bool showNetwork = networkMeter.isEnabled() && !sessionLocked && !hasIncoming &&
            !showNotification && !welcome && !wakeGreeting && !alert && !transfer && !showMusic && !showAgent && !focus;
        const auto connectedPeripherals = peripheralBattery.visibleDevices();
        const bool showPeripherals = !showNetwork && pluginEnabled(peripheralBatteryPluginId) &&
            option(QStringLiteral("PeripheralBatteryCompact"), false).toBool() &&
            !sessionLocked && !hasIncoming && !showNotification && !welcome && !wakeGreeting &&
            !alert && !transfer && !showMusic && !showAgent && !focus &&
            peripheralBattery.primaryConnected() != nullptr;
        QString downloadRate, uploadRate;
        bool stackRates = false;
        if (showNetwork) {
            const int singleRowWidth = primaryPill.miniNetwork->singleRowWidth();
            size = QSize(qMin(notificationWidth, qMax(networkPill.width(), singleRowWidth)), networkPill.height());
            if (!networkMeter.measuredAdapter().isEmpty()) {
                downloadRate = NetworkMeter::rate(networkMeter.session().downloadRate);
                uploadRate = NetworkMeter::rate(networkMeter.session().uploadRate);
                stackRates = size.width() < singleRowWidth;
                if (stackRates)
                    size.rheight() += primaryPill.miniNetwork->rowHeight() + 1;
            }
        } else if (showPeripherals) {
            size = primaryPill.miniPeripherals->setDevices(connectedPeripherals, peripheralBattery.lowThreshold(), notificationWidth);
        }
        const int primaryWidth = size.width() - satellites * satelliteStride;
        const int inset = showAgent || showFocus ? (satellites ? 17 : 22) : 16;
        const int textWidth = primaryWidth - (showMusic ? (satellites ? 70 : 121) :
            (transfer && !satellites) || receipt ? 65 : 2 * inset)
            - (canCancel ? (satellites ? 36 : 70) : 0) - (offerInstall || continueWelcome ? 122 : 0)
            - (offerCancelUpdate ? primaryPill.miniCancelUpdate->sizeHint().width() + 10 : 0);
        const bool splitChanged = satellites != primaryPill.satellites ||
            (satellites && notificationVisibilityChanged);
        const bool animateSplit = splitChanged && !hasIncoming && !falling && !sessionLocked &&
            view == View::Compact && window->isVisible() && compactSize.isValid() &&
            reveal.state() != QAbstractAnimation::Running && shortcutDrop.state() != QAbstractAnimation::Running &&
            windowsAnimationsEnabled();
        const auto holdPrompt = !hoverEnabled() ? compactContext().prompt : QString{};
        forEachPill([&](PillWidgets &pill) {
            if (splitChanged || size != compactSize || animateNotification)
                pill.resetSplit();
            if (animateSplit && showNotification && notificationVisibilityChanged && pill.mainSlot->isVisible())
                pill.motion.previousContent = PillWidgets::captureContent(pill.mainSlot);
            if (animateSplit && pill.satellites)
                pill.motion.before = pill.captureBadges();
            const auto oldPrimary = pill.primary;
            const bool switching = satellites && pill.satellites == satellites && oldPrimary != primary &&
                oldPrimary != Activity::Notice && primary != Activity::Notice;
            const int oldWidth = pill.mainSlot->width();
            if (pill.satellites != satellites || oldPrimary != primary) {
                for (auto *button : {pill.transferBadge, pill.agentBadge, pill.musicBadge, pill.focusBadge})
                    button->resetSpan();
                auto *strip = static_cast<QHBoxLayout *>(pill.compact->layout());
                strip->removeWidget(pill.mainSlot);
                // Transfer, agent and music retain their left-to-right order even as their widths swap.
                strip->insertWidget(primary == Activity::Notice ? 0 : int(primary) - 1, pill.mainSlot, 1);
                pill.primary = primary;
                pill.satellites = satellites;
            }
            pill.agentBadge->setVisible(agentActive && !showAgent);
            if (agentActive && !showAgent) {
                const auto client = agents.front().client;
                const auto shortName = client == QStringLiteral("DeepSeek Harness") ? QStringLiteral("DeepSeek") : client;
                pill.agentBadge->setCaption(shortName, shortName.size() > 6 ? 9 : 11);
                pill.agentBadge->setToolTip(QStringLiteral("Open %1").arg(client));
            }
            pill.transferBadge->setVisible(hasTransfer && !transfer);
            pill.musicBadge->setVisible(noticeWithMusic || (musicActive && !showMusic));
            const bool smallFocus = noticeWithFocus || (focusActive && !showFocus);
            if (smallFocus && pill.focusBadge->text() != countdown) {
                pill.focusBadge->setText(countdown);
                pill.focusBadge->setCaption(countdown, countdown.size() > 5 ? 10 : 12);
            }
            pill.focusBadge->setVisible(smallFocus);
            pill.musicBadge->canPromote = pill.focusBadge->canPromote = !noticeBadges;
            if (switching) {
                auto *old = oldPrimary == Activity::Focus ? pill.focusBadge :
                            oldPrimary == Activity::Music ? pill.musicBadge :
                            oldPrimary == Activity::Agent ? pill.agentBadge : pill.transferBadge;
                if (!old->isHidden())
                    old->settle(oldWidth);
            }
            pill.miniHeader->layout()->setContentsMargins(inset, 0, inset, 0);
            pill.miniTitle->setFont(islandFont(satellites || transfer ? 12 : 14, QFont::DemiBold));
            pill.miniArtist->setFont(islandFont(satellites || transfer ? 11 : 12));
            pill.compact->setAccessibleName(receipt ? QStringLiteral("Transfer completed. Open file location")
                : showNotification ? QStringLiteral("%1. %2. %3 %4").arg(
                    currentNotification.app, currentNotification.title, currentNotification.body,
                    currentNotification.appId.isEmpty() ? QString() : QStringLiteral("Open sending app"))
                : compactAgent ? QStringLiteral("Open %1").arg(compactAgent->client)
                : welcome ? QStringLiteral("Welcome to WinLook. Open quick setup")
                : showNetwork ? QStringLiteral("%1. Open control center").arg(downloadRate.isEmpty()
                    ? QStringLiteral("Network disconnected") : QStringLiteral("Download %1, Upload %2").arg(downloadRate, uploadRate))
                : showPeripherals ? QStringLiteral("%1 %2. Open control center").arg(
                    peripheralBattery.primaryConnected()->name, peripheralBattery.primaryConnected()->percentLabel())
                : QStringLiteral("Open control center"));
            pill.compact->setAccessibleDescription(holdPrompt.isEmpty() ? QString{}
                : QStringLiteral("Tap to expand. %1.").arg(holdPrompt));
            pill.miniHeader->setVisible(!permission && !showNotification && !showNetwork && !showPeripherals);
            pill.permission->setVisible(permission);
            if (permission) {
                const auto &request = agents.front();
                const bool resetScroll = pill.request != request || pill.back->isHidden() == reviewing ||
                    pill.confirm->isHidden() == confirmingScope;
                if (resetScroll)
                    for (auto *button : {pill.once, pill.always, pill.deny, pill.review, pill.back, pill.confirm})
                        button->setDown(false);
                pill.request = request;
                const bool reply = repliesAllowed(request);
                const auto title = request.client + (reply ? QStringLiteral(" \u00b7 Permission needed")
                                                          : QStringLiteral(" \u00b7 Respond in the app")) +
                    (request.project.isEmpty() ? QString{} : QStringLiteral(" \u00b7 ") + request.project);
                fitText(pill.permissionTitle, title, size.width() - 48);
                pill.permissionAction->setVisible(!actionName.isEmpty());
                fitText(pill.permissionAction, actionName, size.width() - 48);
                pill.permissionText->setText(permissionText);
                pill.permissionText->setFixedSize(size.width() - 56, contentHeight);
                pill.permissionScroll->setFixedHeight(viewportHeight);
                if (resetScroll) pill.permissionScroll->verticalScrollBar()->setValue(0);
                pill.permission->setFixedHeight(size.height());
                pill.once->setVisible(reply && !reviewRequired && !confirmingScope);
                pill.always->setVisible(reply && !reviewRequired && !confirmingScope && !request.alwaysScope.isEmpty());
                pill.deny->setVisible(reply && !confirmingScope);
                pill.review->setVisible(reviewRequired);
                pill.back->setVisible(reviewing);
                pill.confirm->setVisible(reply && confirmingScope);
                pill.compact->setAccessibleName(title + QStringLiteral(". ") + request.detail);
            } else {
                pill.request = {};
            }
            pill.miniNetwork->setVisible(showNetwork);
            if (showNetwork) {
                pill.miniNetwork->setFixedHeight(size.height());
                pill.miniNetwork->setRates(downloadRate, uploadRate, stackRates);
                pill.miniNetwork->setToolTip(networkMeter.measuredAdapter());
            }
            pill.miniPeripherals->setVisible(showPeripherals);
            if (showPeripherals) {
                pill.miniPeripherals->setFixedHeight(size.height());
                pill.miniPeripherals->setDevices(connectedPeripherals, peripheralBattery.lowThreshold(), notificationWidth);
            }
            pill.miniNotification->setVisible(showNotification);
            if (showNotification)
                pill.miniNotification->setNotification(currentNotification, notificationRevision, bannerWidth);
            const auto alignment = welcome || wakeGreeting ? Qt::AlignCenter : Qt::AlignLeft | Qt::AlignVCenter;
            pill.miniTitle->setAlignment(alignment);
            pill.miniArtist->highlightWorking(showAgent && !satellites && theme.dark);
            pill.miniArtist->setAlignment(alignment);
            fitText(pill.miniTitle, headline, textWidth);
            const bool wrapReply = agentReplyLines.size() > 1;
            pill.miniArtist->setWordWrap(wrapReply);
            pill.miniArtist->setMinimumHeight(wrapReply ? 2 * (pill.miniArtist->fontMetrics().height() + 1) : 0);
            if (wrapReply) {
                pill.miniArtist->setText(agentReplyLines.join(u'\n'));
                pill.miniArtist->setToolTip(detail);
            } else {
                fitText(pill.miniArtist, detail, textWidth);
            }
            pill.miniTitle->setVisible(!headline.isEmpty());
            pill.miniArtist->setVisible(!detail.isEmpty());
            // Keep the music row centered within its original height while the background grows below it.
            pill.miniHeader->setFixedHeight(showLyrics ? playingPill.height() : size.height());
            const int artSize = satellites ? 28 : 36;
            pill.miniArt->setFixedSize(artSize, artSize);
            pill.miniArt->setVisible(showMusic);
            pill.miniTransferIcon->setVisible((transfer && !satellites) || receipt);
            pill.miniMeter->setVisible(showMusic && !satellites);
            pill.miniLyrics->setVisible(showLyrics);
            pill.miniLyricsProgress->setVisible(showLyrics && searchingLyrics);
            if (showLyrics)
                fitText(pill.miniLyricsStatus, lyricsLabel, size.width() - (searchingLyrics ? 96 : 32));
            pill.miniProgress->setVisible(mediaProgress || setup || updating || (transfer && !waiting) || showFocus);
            pill.miniCancelUpdate->setVisible(offerCancelUpdate);
            if (offerCancelUpdate) {
                pill.miniCancelUpdate->setAccessibleName(mediaProgress ? QStringLiteral("Cancel video download") : setup ? QStringLiteral("Cancel YouTube Downloader setup")
                                                                : QStringLiteral("Cancel update download"));
                pill.miniCancelUpdate->setEnabled(mediaProgress || setup || cancelUpdateDownload->isEnabled());
            }
            const auto actionText = continueWelcome ? QStringLiteral("Continue") : QStringLiteral("Install update");
            if (pill.miniInstallUpdate->text() != actionText)
                pill.miniInstallUpdate->setText(actionText);
            pill.miniInstallUpdate->setVisible(offerInstall || continueWelcome);
            if (offerInstall || continueWelcome) {
                pill.miniInstallUpdate->setEnabled(continueWelcome || installUpdate->isEnabled());
                pill.miniInstallUpdate->setToolTip(continueWelcome ? QStringLiteral("See what’s new") : installUpdate->toolTip());
            }
            if (canCancel && pill.miniCancelTransfer->width() != (satellites ? 26 : 60)) {
                pill.miniCancelTransfer->setFixedWidth(satellites ? 26 : 60);
                pill.miniCancelTransfer->setCaption(satellites ? QStringLiteral("×") : QStringLiteral("Cancel"));
            }
            pill.miniCancelTransfer->setVisible(canCancel);
            pill.miniCancelTransfer->setEnabled(!canCancel || cancelingTransfer !=
                activeTransfer.value(QStringLiteral("transferId")).toString());
            if (setup || mediaProgress) {
                const int value = setup ? downloaderPillPercent : mediaPercent;
                pill.miniProgress->setAccessibleName(setup ? QStringLiteral("YouTube Downloader setup progress")
                                                           : QStringLiteral("Video download progress"));
                pill.miniProgress->setRange(0, value < 0 ? 0 : 100);
                pill.miniProgress->setValue(qMax(0, value));
            } else if (updating) {
                pill.miniProgress->setAccessibleName(QStringLiteral("Update download progress"));
                pill.miniProgress->setRange(0, 100);
                pill.miniProgress->setValue(updateDownloadPercent);
            } else if (transfer) {
                pill.miniProgress->setAccessibleName(detail);
                pill.miniProgress->setRange(0, 100);
                pill.miniProgress->setValue(percent);
            } else if (showFocus) {
                pill.miniProgress->setAccessibleName(QStringLiteral("Focus timer progress"));
                pill.miniProgress->setRange(0, focusDuration / 1000);
                pill.miniProgress->setValue(static_cast<int>((focusDuration - focusRemaining()) / 1000));
            }
            pill.incomingCard->setVisible(hasIncoming);
            if (switching || satellites != 0) {
                pill.compact->layout()->activate();
                pill.compact->window()->update(pill.compact->geometry());
            }
        });
        for (auto *mirror : std::as_const(monitorPills)) {
            mirror->controls.compact->setVisible(!hasIncoming && !notificationClosing &&
                shortcutDrop.state() != QAbstractAnimation::Running);
            if (!notificationResize && !animateNotification && compactSize != size)
                mirror->place(size);
        }
        if (hasIncoming || falling || (notificationClosing && !notificationVisibilityChanged))
            primaryPill.compact->hide();
        else if (view == View::Compact && reveal.state() != QAbstractAnimation::Running &&
                 shortcutDrop.state() != QAbstractAnimation::Running)
            primaryPill.compact->show();
        syncAudioMeter();
        if (compactSize == size && !animateNotification && !animateSplit) {
            if (notificationVisibilityChanged || mediaChanged) {
                applyCapturePreference();
                applyPillVisibility();
            }
            return;
        }
        const auto from = view == View::Compact ? paintedShell().size().toSize() : compactSize;
        const auto oldBounds = paintedShell().toAlignedRect();
        const bool incomingLayoutChanged = (compactSize == incomingPill) != hasIncoming;
        compactResize.stop();
        finishNotificationResize();
        notificationResize = animateNotification;
        notificationClosing = animateNotification && !showNotification;
        notificationRetracting = notificationClosing && hidesWithoutShortcutSession() &&
            (!shortcutSession || !monitorPills.isEmpty() ||
             (shortcutIdle.isActive() && shortcutIdle.remainingTime() <= notificationCollapseMs));
        closingNotification = closingImage;
        compactSize = size;
        // Expanded pages reserve room for the incoming banner and must move when it appears or clears.
        if (view == View::Compact || incomingLayoutChanged)
            positionChildren();
        else
            positionCompact();
        if (animateSplit) {
            forEachPill([&](PillWidgets &pill) {
                if (satellites)
                    pill.motion.after = pill.captureBadges();
            });
        }
        if (view == View::Compact && !falling && window->isVisible() && from.isValid() && (from != size || animateNotification || animateSplit) &&
            reveal.state() != QAbstractAnimation::Running && windowsAnimationsEnabled()) {
            notificationResizeFrom = from;
            notificationResizeTo = size;
            compactResize.setDuration(!animateNotification ? (animateSplit ? 320 : 235) : !notificationClosing ? 360 :
                notificationCollapseMs + (notificationRetracting ? notificationRetractMs : 0));
            compactResize.setEasingCurve(animateNotification ? QEasingCurve::Linear : QEasingCurve::OutCubic);
            const bool continuous = animateNotification || animateSplit;
            compactResize.setStartValue(continuous ? QVariant(0.0) : QVariant(from));
            compactResize.setEndValue(continuous ? QVariant(1.0) : QVariant(size));
            compactResize.start();
            if (animateNotification)
                applyNotificationOpacity();
        }
        if (view == View::Compact && reveal.state() != QAbstractAnimation::Running &&
            (size.height() > lyricsStatusPill.height() || from.height() > lyricsStatusPill.height()))
            sizeWindow(false);
        if (notificationVisibilityChanged || mediaChanged) {
            applyCapturePreference();
            applyPillVisibility();
        }
        clipCompact();
        const auto damage = oldBounds.united(shell).adjusted(-padding, -padding, padding, padding);
        if (incomingLayoutChanged && reveal.state() == QAbstractAnimation::Running) {
            revealDamage = revealDamage.united(damage);
            clipRevealedContent();
        }
        window->update(damage);
    }

    static constexpr int notificationCollapseMs = 320;
    static constexpr int notificationRetractMs = 250;

    qreal notificationResizeProgress() const
    {
        return notificationRetracting ? qMin(1.0, compactResize.currentTime() / qreal(notificationCollapseMs))
                                      : compactResize.currentValue().toReal();
    }

    qreal notificationRetractProgress() const
    {
        if (!notificationRetracting || compactResize.currentTime() < notificationCollapseMs)
            return -1;
        return qBound(0.0, 1 - (compactResize.currentTime() - notificationCollapseMs) / qreal(notificationRetractMs), 1.0);
    }

    void applyNotificationOpacity()
    {
        const qreal time = notificationResizeProgress();
        if (!notificationClosing) {
            forEachPill([time](PillWidgets &pill) {
                auto *effect = static_cast<QGraphicsOpacityEffect *>(pill.miniNotification->graphicsEffect());
                effect->setEnabled(true);
                effect->setOpacity(easeReveal((time - .15) / .85));
            });
        } else {
            const auto retract = notificationRetractProgress();
            primaryPill.compact->setVisible(retract >= 0 && shortcutSession);
            for (auto *mirror : std::as_const(monitorPills)) {
                mirror->retractProgress = retract;
                mirror->closingNotification = closingNotification;
                mirror->closingOpacity = 1 - easeReveal(time / .72);
                mirror->controls.compact->hide();
            }
        }
    }

    void finishNotificationResize()
    {
        if (!notificationResize)
            return;
        notificationResize = false;
        notificationClosing = false;
        notificationRetracting = false;
        closingNotification = {};
        forEachPill([](PillWidgets &pill) {
            auto *effect = static_cast<QGraphicsOpacityEffect *>(pill.miniNotification->graphicsEffect());
            effect->setOpacity(1);
            effect->setEnabled(false);
        });
        setPageVisibility(view);
        for (auto *mirror : std::as_const(monitorPills)) {
            mirror->closingNotification = {};
            mirror->retractProgress = -1;
            mirror->controls.compact->setVisible(incomingOffer.isEmpty());
            mirror->place(compactSize);
        }
        applyCapturePreference();
        applyPillVisibility();
        window->update();
    }

    void updateFocus()
    {
        updateCompactStatus();
        if (focusSlider) {
            const auto remaining = focusRemaining();
            focusReadout->setText(timeText(remaining + 999));
            if (!focusSlider->isSliderDown()) {
                const QSignalBlocker blocker(focusSlider);
                focusSlider->setValue(int((remaining + 999) / 1000));
            }
            const auto action = focusClock.isValid() ? QStringLiteral("Pause") : QStringLiteral("Start");
            focusButton->setText(action);
            focusButton->setAccessibleName(action + QStringLiteral(" focus timer"));
            focusButton->setEnabled(remaining > 0);
        }
        updateQuick();
    }

    void pauseFocus()
    {
        focusSelected = focusRemaining();
        focusClock.invalidate();
        focusTimer.stop();
    }

    void stopFocus()
    {
        pauseFocus();
        if (focusSlider)
            focusSlider->clearFocus();
    }

    void startFocus()
    {
        if (focusSelected > 0) {
            focusRequiresStart = false;
            focusClock.start();
            focusTimer.start();
        }
    }

    void toggleFocus(bool resetAtZero = false)
    {
        if (focusSlider && focusSlider->isSliderDown())
            return;
        if (focusClock.isValid()) {
            focusRequiresStart = true;
            stopFocus();
        } else {
            if (resetAtZero && focusSelected == 0)
                focusSelected = focusDuration;
            startFocus();
        }
        updateFocus();
    }

    qint64 timelineDuration() const
    {
        return playback.duration > 0 ? playback.duration : fallbackMediaDuration;
    }

    qint64 playbackPosition() const
    {
        const bool useBrowser = playback.duration <= 0;
        const auto observedAt = useBrowser ? fallbackMediaObservedAt : playback.observedAt;
        const auto position = useBrowser ? fallbackMediaPosition : playback.position;
        const auto delta = playback.playing && observedAt
            ? qMax<qint64>(0, QDateTime::currentMSecsSinceEpoch() - observedAt) : 0;
        return qBound<qint64>(0, position + qRound64(delta * playback.rate), timelineDuration());
    }

    void updateTime()
    {
        if (panel && view == View::Panel) {
            const auto duration = timelineDuration();
            total->setText(duration ? timeText(duration) : QStringLiteral("—"));
            timeline->setPosition(playbackPosition(), duration, playback.seek && playback.duration > 0,
                                  playback.playing);
            elapsed->setText(duration ? timeText(timeline->displayedPosition()) : QStringLiteral("—"));
        }
    }

    void advanceFocus()
    {
        if (!focusClock.isValid())
            return;
        if (!focusRemaining()) {
            stopFocus();
            window->showStatus(QStringLiteral("Focus complete"));
            emit window->focusFinished();
        }
        updateFocus();
    }

    void updateQuick()
    {
        if (!panel)
            return;
        connections[0]->setSelected(system.wifi > 0);
        connections[0]->setSubcaption(!system.wifiName.isEmpty() ? system.wifiName : system.wifi > 0
            ? QStringLiteral("On") : system.wifi == 0 ? QStringLiteral("Off") : QStringLiteral("Settings"));
        connections[1]->setSelected(system.bluetooth > 0);
        connections[1]->setSubcaption(system.bluetoothConnected ? QStringLiteral("Connected") : system.bluetooth > 0
            ? QStringLiteral("On") : system.bluetooth == 0 ? QStringLiteral("Off") : QStringLiteral("Settings"));
        connections[2]->setSelected(focusClock.isValid());
        connections[2]->setSubcaption(focusClock.isValid() ? timeText(focusRemaining() + 999)
                                              : QStringLiteral("Off"));
        connections[0]->setIconAsset(asset(theme, QStringLiteral("WiFiIcon"),
                                           system.wifi <= 0));
        for (int i = 1; i < 3; ++i) {
            const bool active = i == 1 ? system.bluetooth > 0 : focusClock.isValid();
            connections[i]->setIconAsset(asset(active ? paletteFor(!theme.dark) : theme,
                                               QString::fromLatin1(quickAssets[i])));
        }
        auto *mic = connections[microphoneTile];
        const bool live = system.microphoneMuted == 0;
        const auto micTheme = live ? paletteFor(!theme.dark) : theme;
        mic->setSelected(live);
        mic->setIconAsset(asset(micTheme, system.microphoneMuted == 1 ? QStringLiteral("MicrophoneMuted")
                                                                    : QStringLiteral("Microphone")));
        mic->setSubcaption(live ? QStringLiteral("On") : system.microphoneMuted == 1
            ? QStringLiteral("Muted") : QStringLiteral("Unavailable"));
        mic->setAccessibleName(live ? QStringLiteral("Mute microphone") : system.microphoneMuted == 1
            ? QStringLiteral("Unmute microphone") : QStringLiteral("Microphone unavailable"));
        mic->setToolTip(live ? QStringLiteral("Mute microphone") : system.microphoneMuted == 1
            ? QStringLiteral("Unmute microphone") : QStringLiteral("Choose microphone input"));
        microphonePicker->setIconAsset(asset(micTheme, QStringLiteral("MicInput")));
        updateScreenToolsTiles();
        updateLanDropTile();
    }

    void updateLanDropTile()
    {
        if (!panel)
            return;
        auto *button = connections[lanDropTile];
        const bool receiving = pluginEnabled(QStringLiteral("landrop")) && receiveState == ReceiveState::Receiving;
        // Keep focus on this tile while toggleReceiving ignores repeat activations.
        button->setSelected(receiving);
        button->setIconAsset(asset(receiving ? paletteFor(!theme.dark) : theme, QStringLiteral("LanDrop")));
        button->setSubcaption(receiveChanging ? QStringLiteral("Updating…") :
            !pluginInstalled(QStringLiteral("landrop")) ? QStringLiteral("Get plugin") :
            !pluginEnabled(QStringLiteral("landrop")) ? QStringLiteral("Disabled") :
            receiving ? QStringLiteral("Receiving") :
            receiveState == ReceiveState::Paused ? QStringLiteral("Paused") :
            receiveState == ReceiveState::Stopped ? QStringLiteral("Off") : QStringLiteral("Checking…"));
    }

    void updateSystem()
    {
        if (!panel)
            return;
        if (!volume.slider->isSliderDown() && volume.awaiting < 0) {
            setLevel(volume, system.volume);
            if (system.muted)
                volume.readout->setText(QStringLiteral("Muted"));
        }
        const auto output = system.outputName.isEmpty() ? QStringLiteral("Audio output") : system.outputName;
        outputButton->setText(outputButton->fontMetrics().elidedText(output, Qt::ElideRight, 235));
        outputButton->setToolTip(output);
        batteryGroup->setVisible(system.battery.percent >= 0);
        if (system.battery.percent >= 0) {
            battery->setText(QStringLiteral("%1%").arg(system.battery.percent));
            batteryGroup->setToolTip(system.battery.source == PowerSource::AC
                ? QStringLiteral("Plugged in") : system.battery.source == PowerSource::Battery ? QStringLiteral("On battery") : QString());
        }
        updateQuick();
    }

    void build()
    {
        layoutResize.stop();
        reveal.stop();
        compactResize.stop();
        finishNotificationResize();
        clearRevealMasks();
        for (auto *mirror : std::as_const(monitorPills)) {
            mirror->hide();
            mirror->deleteLater();
        }
        monitorPills.clear();
        if (primaryPill.compact) {
            primaryPill.compact->hide();
            primaryPill.compact->deleteLater();
        }
        if (primaryPill.incomingCard) {
            primaryPill.incomingCard->hide();
            primaryPill.incomingCard->deleteLater();
        }
        discardSettings();
        discardPanel();
        if (sharePanel) {
            sharePanel->hide();
            sharePanel->deleteLater();
            sharePanel = nullptr;
        }
        buildCompact(primaryPill, window);
        styleConverter();
        prepareView();
        setPageVisibility(view);
    }

    void discardSettings()
    {
        for (auto *widget : {static_cast<QWidget *>(preferences), settingsFooter}) {
            if (widget) {
                widget->hide();
                widget->deleteLater();
            }
        }
        preferences = nullptr;
        settingsUpdate = {};
        updatePreferences = nullptr;
        settingsFooter = nullptr;
        settingsStatus = nullptr;
        settingsReceipt = nullptr;
        displayDescriptions.clear();
    }

    void discardPanel()
    {
        if (!panel)
            return;
        panel->hide();
        panel->deleteLater();
        panel = nullptr;
        timeline = nullptr;
        elapsed = total = nullptr;
        moduleArea = nullptr;
        moduleGrid = nullptr;
        moduleRows = {};
        sections = {};
        quickLayout = nullptr;
        connections = {};
        displayLevels = nullptr;
        displayLayout = nullptr;
        playingMeter = nullptr;
        albumArt = nullptr;
        sourceLabel = musicLyrics = nullptr;
        trackTitle = trackArtist = nullptr;
        previous = play = next = queue = nullptr;
        battery = nullptr;
        batteryGroup = nullptr;
        networkDetails = nullptr;
        packedPanelColumns = packingCapacity = 0;
        transferCard = nullptr;
        panelUpdate = {};
        agentTimes.clear();
        agentCard.clear();
        agentRows.clear();
        volume = {};
        focusButton = outputButton = weatherCity = nullptr;
        focusSlider = nullptr;
        focusReadout = nullptr;
        weatherSummary = panelStatus = nullptr;
        panelReceipt = nullptr;
        weatherHours = nullptr;
        weatherHourTiles = {};
        const auto ids = tiles.keys();
        for (const auto &id : ids)
            removeTile(id);
        brightnessRows.clear();
    }

    void prepareView()
    {
        if (!panel && ((view == View::Panel || view == View::Settings)
            || option(pinKey(QStringLiteral("volume")) + QStringLiteral("/Enabled"), false).toBool()
            || option(pinKey(QStringLiteral("focus")) + QStringLiteral("/Enabled"), false).toBool()
            || window->wantsBrightnessPins()))
            buildPanel();
        if (view == View::Share && !sharePanel)
            buildShare();
        if (view == View::Settings) {
            if (!preferences)
                buildSettings();
        } else if (view != View::Compact && preferences) {
            discardSettings();
        }
        updateTrack();
        updateSystem();
        updateFocus();
    }

    int heightFor(View target) const
    {
        if (target == View::Compact)
            return compactSize.height();
        if (target == View::Share || target == View::Convert) {
            const auto *page = target == View::Share ? sharePanel : convertPanel;
            return page ? layoutHeight(page->layout(), viewWidth(target)) : 0;
        }
        const auto *page = target == View::Panel ? panel : preferences;
        if (!page)
            return 0;
        const int footerHeight = target == View::Settings ? settingsFooter->height() : 0;
        const auto *layout = page->widget()->layout();
        const int contentHeight = layoutHeight(layout, viewWidth(target));
        const int height = contentHeight + footerHeight;
        const int bannerHeight = incomingOffer.isEmpty() ? 0 : incomingPill.height();
        return qMin(height, qMax(0, window->height() - padding * 2 - bannerHeight));
    }

    void positionCompact()
    {
        primaryPill.compact->setGeometry((window->width() - compactSize.width()) / 2, padding,
                             compactSize.width(), compactSize.height());
    }

    int viewWidth(View target) const
    {
        switch (target) {
        case View::Compact: return compactSize.width();
        case View::Share: return shareWidth;
        case View::Convert: return converterWidth;
        case View::Settings: return settingsWidth(settingsVisualColumns);
        case View::Panel: return panelWidthForColumns(qMax(1, packedPanelColumns));
        }
        return panelWidth;
    }

    void positionChildren(bool animate = true)
    {
        if (!primaryPill.compact)
            return;
        const auto priorShell = shell;
        const auto visual = paintedShell();
        const bool samePage = std::exchange(positionedView, view) == view;
        positionCompact();
        const int bannerHeight = incomingOffer.isEmpty() ? 0 : incomingPill.height();
        const int pageTop = padding + bannerHeight;
        const int moduleWidth = viewWidth(View::Panel);
        const QRect panelArea((window->width() - moduleWidth) / 2, pageTop, moduleWidth, heightFor(View::Panel));
        if (panel)
            panel->setGeometry(panelArea);
        int settingsScroll = -1;
        if (view == View::Settings && preferences && settingsVisualColumns != settingsPageColumns()) {
            settingsScroll = preferences->verticalScrollBar()->value();
            buildSettings();
        }
        const int settingsTotal = heightFor(View::Settings);
        if (preferences && settingsFooter) {
            const int width = viewWidth(View::Settings);
            const int left = (window->width() - width) / 2;
            const int settingsHeight = qMax(0, settingsTotal - settingsFooter->height());
            preferences->setGeometry(left, pageTop, width, settingsHeight);
            settingsFooter->setGeometry(left, settingsHeight + pageTop, width, settingsFooter->height());
            if (settingsScroll >= 0)
                preferences->verticalScrollBar()->setValue(settingsScroll);
        }
        const int shareHeight = heightFor(View::Share);
        if (sharePanel)
            sharePanel->setGeometry((window->width() - shareWidth) / 2, pageTop, shareWidth, shareHeight);
        if (convertPanel)
            convertPanel->setGeometry((window->width() - converterWidth) / 2, pageTop, converterWidth, heightFor(View::Convert));
        const int width = viewWidth(view);
        const int height = view == View::Compact ? compactSize.height()
            : bannerHeight + heightFor(view);
        shell = QRect((window->width() - width) / 2, padding, width, height);
        primaryPill.incomingCard->setGeometry(shell.x(), padding, width, incomingPill.height());

        if (!animate || !samePage || view == View::Compact || reveal.state() == QAbstractAnimation::Running) {
            if (layoutResize.state() == QAbstractAnimation::Running) {
                layoutResize.stop();
                clearRevealMasks();
            }
            return;
        }
        if (priorShell.size() != shell.size() && !priorShell.isEmpty() && window->isVisible() && windowsAnimationsEnabled()) {
            // A new search keystroke can arrive in mid-flight. Continue from the
            // visible size, keeping the top and horizontal center anchored.
            layoutResize.stop();
            resizeStart = visual;
            layoutResize.start();
        }
        if (layoutResize.state() == QAbstractAnimation::Running)
            resizeFrame();
    }

    void resizeFrame()
    {
        const auto box = paintedShell();
        int bottom = qRound(box.y() + box.height());
        if (view == View::Settings && settingsFooter) {
            bottom -= settingsFooter->height();
            settingsFooter->move(shell.left(), bottom);
        }
        // Keep the content at its destination width to avoid rewrapping it
        // every frame. Only reveal the area above the moving footer.
        clipPage(view, box, bottom);
        window->update(resizeStart.toAlignedRect().united(shell).adjusted(-padding, -padding, padding, padding));
    }

    QWidget *activePageContent() const
    {
        switch (view) {
        case View::Panel: return panel ? panel->widget() : nullptr;
        case View::Settings: return preferences ? preferences->widget() : nullptr;
        case View::Share: return sharePanel;
        case View::Convert: return convertPanel;
        case View::Compact: return nullptr;
        }
        return nullptr;
    }

    void queuePageLayout()
    {
        if (std::exchange(pageLayoutPending, true))
            return;
        QTimer::singleShot(0, window, [this] {
            pageLayoutPending = false;
            if (!activePageContent())
                return;
            const auto previous = shell;
            positionChildren();
            if (shell == previous)
                return;
            if (reveal.state() == QAbstractAnimation::Running) {
                revealDamage = revealDamage.united(shell.adjusted(-padding, -padding, padding, padding));
                clipRevealedContent();
            }
            window->update(previous.united(shell).adjusted(-padding, -padding, padding, padding));
        });
    }

    void activatePillDisplay(QScreen *screen)
    {
        place(screen);
        window->raise();
    }

    void syncMonitorPills(const QList<QScreen *> &selected)
    {
        for (auto it = monitorPills.begin(); it != monitorPills.end();) {
            auto *mirror = it.value();
            if (it.key() == display || !selected.contains(it.key())) {
                mirror->hide();
                mirror->deleteLater();
                it = monitorPills.erase(it);
            } else {
                mirror->setVisible(window->isVisible());
                ++it;
            }
        }
        if (!window->isVisible())
            return;

        bool created = false;
        for (auto *screen : selected) {
            if (screen == display || monitorPills.contains(screen))
                continue;
            auto *mirror = new MonitorPill(window, screen, theme);
            buildCompact(mirror->controls, mirror, screen);
            mirror->setOledMode(oledMode);
            mirror->hoverOpened = [this, mirror, target = QPointer<QScreen>(screen)] {
                if (target && shouldOpenOnHover() && view == View::Compact && incomingOffer.isEmpty()) {
                    if (mirror->controls.protectingCompactAction()) {
                        mirror->deferHoverOpen();
                        return;
                    }
                    activatePillDisplay(target);
                    changeView(View::Panel, true);
                }
            };
            mirror->canDrop = [this] { return view != View::Share || !shareSending; };
            mirror->dropMode = [this] { return fileDropMode(); };
            mirror->filesDropped = [this, target = QPointer<QScreen>(screen)](QStringList paths, FileDropAction action) {
                if (target) {
                    activatePillDisplay(target);
                    openDroppedFiles(std::move(paths), action);
                }
            };
            QObject::connect(mirror, &QWidget::customContextMenuRequested, window,
                [this, mirror](const QPoint &point) { emit window->showTrayMenu(mirror->mapToGlobal(point)); });
            mirror->place(compactSize);
            monitorPills.insert(screen, mirror);
            created = true;
        }
        if (created) {
            updateTrack();
            syncMirrorShortcutAnimation();
        }
        for (auto *mirror : std::as_const(monitorPills)) {
            if (!mirror->isVisible()) {
                mirror->show();
                setWindowAlwaysOnTop(mirror->winId(), notificationOnTop || shortcutSession || alwaysOnTop());
                if (pillCaptureExcluded())
                    setPillCaptureExcluded(mirror->winId(), true);
            }
        }
    }

    void sizeWindow(bool expanded)
    {
        if (!display)
            return;
        const auto available = display->availableGeometry();
        // Keep the native left edge fixed throughout a reveal. Only the tall part of
        // the backing surface is allocated on demand.
        const int settingsCapacity = qMax(settingsColumns(), qMin(2, availableSettingsColumns()));
        const int contentWidth = std::max({480, settingsWidth(settingsCapacity),
                                          panelWidthForColumns(availablePanelColumns())});
        // A compact layered window still pays for every transparent pixel.
        // Keep the horizontal anchor stable and reserve taller space only while needed.
        const int compactHeight = std::max({lyricsStatusPill.height(), compactSize.height(),
            compactResize.state() == QAbstractAnimation::Running ? notificationResizeFrom.height() : 0});
        const int height = expanded ? qMin(1100, qMax(160, available.height() - 12)) : compactHeight + 2 * padding;
        const auto size = QSize(contentWidth + 2 * padding, height).boundedTo(available.size());
        const QRect bounds(available.left() + (available.width() - size.width()) / 2,
                           available.top() + 12 - padding, size.width(), size.height());
        if (window->geometry() == bounds)
            return;
        resizingBackingWindow = window->width() != size.width();
        window->setGeometry(bounds);
        resizingBackingWindow = false;
    }

    void place(QScreen *requested = nullptr)
    {
        const auto selected = pillDisplays();
        auto *screen = selected.contains(requested) ? requested : selected.contains(display) ? display.data()
                     : selected.contains(QGuiApplication::primaryScreen()) ? QGuiApplication::primaryScreen()
                                                                          : selected.value(0);
        if (screen != display) {
            QObject::disconnect(displayGeometryChanged);
            display = screen;
            if (screen) {
                displayGeometryChanged = QObject::connect(screen, &QScreen::availableGeometryChanged, window,
                                                         [this] { place(); });
            }
        }
        if (display) {
            const int columnCapacity = availablePanelColumns();
            if (panel && packingCapacity != columnCapacity) {
                packPanelModules(columnCapacity);
                updateTrack();
            }
            sizeWindow(view != View::Compact || reveal.state() == QAbstractAnimation::Running);
        }
        positionChildren();
        window->update();
        syncMonitorPills(selected);
        applyPillVisibility();
    }

    void refreshPillDisplays()
    {
        monitorIdentities = connectedMonitorIdentities();
        place();
        if (view == View::Settings && preferences) {
            const auto scroll = preferences->verticalScrollBar()->value();
            buildSettings();
            positionChildren();
            preferences->verticalScrollBar()->setValue(scroll);
        }
    }

    void setPageVisibility(View target)
    {
        primaryPill.compact->setVisible(target == View::Compact && incomingOffer.isEmpty()
                                       && shortcutDrop.state() != QAbstractAnimation::Running
                                       && onboarding != Onboarding::Falling);
        if (panel)
            panel->setVisible(target == View::Panel);
        if (preferences)
            preferences->setVisible(target == View::Settings);
        if (settingsFooter)
            settingsFooter->setVisible(target == View::Settings);
        if (sharePanel)
            sharePanel->setVisible(target == View::Share);
        if (convertPanel)
            convertPanel->setVisible(target == View::Convert);
    }

    QRectF paintedShell() const
    {
        if (reveal.state() != QAbstractAnimation::Running) {
            if (layoutResize.state() == QAbstractAnimation::Running && positionedView == view) {
                const auto t = layoutResize.currentValue().toReal();
                const auto interpolate = [t](qreal from, qreal to) {
                    return from + (to - from) * (to > from ? springOpenEase(t) : springCloseEase(t));
                };
                const auto width = interpolate(resizeStart.width(), shell.width());
                const auto height = interpolate(resizeStart.height(), shell.height());
                return {QRectF(shell).center().x() - width / 2, qreal(shell.top()), width, height};
            }
            if (view == View::Compact && compactResize.state() == QAbstractAnimation::Running) {
                QSizeF size = compactResize.currentValue().toSize();
                if (!notificationResize && primaryPill.motion.active()) {
                    const auto t = compactResize.currentValue().toReal();
                    size = QSizeF(notificationResizeFrom) * (1 - t) + QSizeF(notificationResizeTo) * t;
                }
                if (notificationResize) {
                    const qreal time = notificationResizeProgress();
                    const qreal height = notificationClosing ? springCloseEase(time) : springOpenEase(time);
                    const qreal width = notificationClosing ? springCloseEase((time - .06) / .94) : springOpenEase(time / .85);
                    size = {notificationResizeFrom.width() + (notificationResizeTo.width() - notificationResizeFrom.width()) * width,
                            notificationResizeFrom.height() + (notificationResizeTo.height() - notificationResizeFrom.height()) * height};
                }
                return QRectF(QRectF(shell).center().x() - size.width() / 2.0, shell.top(),
                              size.width(), size.height());
            }
            return shell;
        }
        const auto height = revealStart.height() + (shell.height() - revealStart.height()) * shellProgress();
        const auto width = revealStart.width() + (shell.width() - revealStart.width()) * widthProgress();
        return QRectF(QRectF(shell).center().x() - width / 2, shell.top(), width, height);
    }

    qreal shellProgress() const
    {
        return revealClosing ? springCloseEase(revealTime()) : springOpenEase(revealTime());
    }

    // Opening leads with width; closing lets the height settle first.
    qreal widthProgress() const
    {
        const qreal time = revealTime();
        return revealClosing ? springCloseEase((time - 0.06) / 0.94) : springOpenEase(time / 0.85);
    }

    void clipCompact()
    {
        if (!primaryPill.compact)
            return;
        if (!incomingOffer.isEmpty() && (compactResize.state() == QAbstractAnimation::Running ||
                                         reveal.state() == QAbstractAnimation::Running)) {
            auto visible = paintedShell().toAlignedRect().translated(-primaryPill.incomingCard->pos()).intersected(primaryPill.incomingCard->rect());
            primaryPill.incomingCard->setMask(visible.isEmpty() ? QRegion(-2, -2, 1, 1) : QRegion(visible));
        } else {
            primaryPill.incomingCard->clearMask();
        }
        if (view == View::Compact && primaryPill.motion.active() &&
            compactResize.state() == QAbstractAnimation::Running) {
            const auto time = notificationResize ? notificationResizeProgress() :
                qreal(compactResize.currentTime()) / qMax(1, compactResize.duration());
            const auto box = paintedShell();
            primaryPill.advanceSplit(box, time);
            for (auto *mirror : std::as_const(monitorPills)) {
                const auto centered = QRectF((mirror->width() - box.width()) / 2, padding, box.width(), box.height());
                mirror->controls.advanceSplit(centered, time);
            }
        } else if (view == View::Compact && compactResize.state() == QAbstractAnimation::Running) {
            const auto clip = paintedShell().toAlignedRect().translated(-primaryPill.compact->pos()).intersected(primaryPill.compact->rect());
            primaryPill.compact->setMask(clip);
        } else {
            primaryPill.compact->clearMask();
        }
    }

    void clearRevealMasks()
    {
        for (auto *widget : {static_cast<QWidget *>(panel), static_cast<QWidget *>(preferences), settingsFooter, sharePanel, convertPanel}) {
            if (widget && !widget->mask().isEmpty())
                widget->clearMask();
        }
    }

    qreal revealTime() const
    {
        return qreal(reveal.currentTime()) / reveal.duration();
    }

    static qreal easeReveal(qreal progress)
    {
        return QEasingCurve(QEasingCurve::InOutCubic).valueForProgress(qBound(0.0, progress, 1.0));
    }

    qreal revealedOpacity() const
    {
        const qreal target = revealClosing ? 0 : 1;
        const qreal time = revealTime();
        const auto progress = revealClosing ? time / .72 : (time - .15) / .85;
        return revealStartOpacity + (target - revealStartOpacity) * easeReveal(progress);
    }

    std::array<QWidget *, 2> revealWidgets() const
    {
        switch (revealContent) {
        case View::Panel: return {panel, nullptr};
        case View::Share: return {sharePanel, nullptr};
        case View::Convert: return {convertPanel, nullptr};
        case View::Settings: return {preferences, settingsFooter};
        case View::Compact: return {};
        }
        return {};
    }

    void beginPageFade()
    {
        // Paint the frozen page in the shell pass. Updating a scroll area's mask and
        // graphics effect on every frame invalidates its entire backing store.
        if (revealContent == View::Panel && panel && !panel->size().isEmpty()) {
            panelFrame = panel->grab();
            if (!panelFrame.isNull()) {
                panel->setMask(QRegion(-2, -2, 1, 1));
                return;
            }
        }
        for (auto *widget : revealWidgets()) {
            if (!widget || widget->size().isEmpty())
                continue;
            // Render the controls once so the fade can blend a single image per frame.
            auto *effect = new PageFadeEffect(widget);
            effect->setOpacity(revealStartOpacity);
            widget->setGraphicsEffect(effect);
        }
    }

    void setPageOpacity(qreal opacity)
    {
        for (auto *widget : revealWidgets()) {
            if (widget) {
                if (auto *effect = qobject_cast<QGraphicsOpacityEffect *>(widget->graphicsEffect()))
                    effect->setOpacity(opacity);
            }
        }
    }

    void finishPageFade()
    {
        if (!panelFrame.isNull()) {
            panelFrame = {};
            revealEdges = {};
            if (panel)
                panel->clearMask();
        }
        for (auto *widget : revealWidgets()) {
            if (widget && widget->graphicsEffect())
                widget->setGraphicsEffect(nullptr);
        }
    }

    void clipPage(View page, const QRectF &box, int revealBottom)
    {
        const auto radius = qMin(shellRadius, box.height() / 2.0);
        QPainterPath outline;
        outline.addRoundedRect(box, radius, radius);
        const QRegion visibleShell(outline.toFillPolygon().toPolygon());
        const auto clip = [&visibleShell](QWidget *widget, int limit) {
            if (!widget)
                return;
            auto bounds = widget->geometry();
            bounds.setHeight(qBound(0, limit - bounds.top(), bounds.height()));
            auto region = visibleShell.intersected(bounds)
                .translated(-widget->pos());
            if (region.isEmpty())
                region = QRegion(-2, -2, 1, 1);
            if (widget->mask() != region)
                widget->setMask(region);
        };
        if (page == View::Panel)
            clip(panel, revealBottom);
        else if (page == View::Share)
            clip(sharePanel, revealBottom);
        else if (page == View::Convert)
            clip(convertPanel, revealBottom);
        else if (page == View::Settings) {
            clip(preferences, revealBottom);
            clip(settingsFooter, layoutResize.state() == QAbstractAnimation::Running
                                    ? settingsFooter->geometry().bottom() + 1 : revealBottom);
        }
    }

    void clipRevealedContent()
    {
        if (panelFrame.isNull()) {
            const int fullHeight = revealClosing ? heightFor(revealContent) : heightFor(view);
            const int pageTop = padding + (incomingOffer.isEmpty() ? 0 : incomingPill.height());
            clipPage(revealContent, paintedShell(), pageTop + qRound(fullHeight * revealedOpacity()));
        }
        if (revealClosing)
            primaryPill.compact->setVisible(reveal.currentValue().toReal() >= 0.98 && incomingOffer.isEmpty());
    }

    void showLiveView(View prior, QRectF previousShell, qreal previousOpacity)
    {
        const auto previousOrigin = window->pos();
        const bool updatesWereEnabled = window->updatesEnabled();
        window->setUpdatesEnabled(false);
        sizeWindow(true);
        previousShell.translate(previousOrigin - window->pos());
        layoutResize.stop();
        reveal.stop();
        finishPageFade();
        forEachPill([](PillWidgets &pill) { pill.resetSplit(); });
        compactResize.stop();
        finishNotificationResize();
        clipCompact();
        clearRevealMasks();
        const bool animated = window->isVisible() && windowsAnimationsEnabled();
        revealClosing = animated && view == View::Compact;
        revealContent = revealClosing ? prior : view;
        revealStartOpacity = previousOpacity;
        setPageVisibility(revealClosing ? prior : view);
        positionChildren(false);
        // Capture the live page with updates enabled. No event loop runs until the
        // masked transition is ready, so the live page cannot flash here.
        window->setUpdatesEnabled(updatesWereEnabled);
        const int duration = revealClosing ? 320 : 360;
        if (animated)
            beginPageFade();
        animateTo(shellElevation, view == View::Compact ? 0.0 : 1.0, duration);
        revealDamage = previousShell.toAlignedRect().united(shell);
        const int overshoot = qCeil(.02 * qMax(revealDamage.width(), revealDamage.height()));
        revealDamage.adjust(-padding - overshoot, -padding - overshoot, padding + overshoot, padding + overshoot);
        if (animated) {
            revealStart = previousShell;
            previousRevealBounds = previousShell.toAlignedRect();
            reveal.setDuration(duration);
            reveal.setCurrentTime(0);
            reveal.start();
            clipRevealedContent();
            clipCompact();
        } else if (view != View::Settings && preferences) {
            discardSettings();
        }
        if (!animated && view == View::Compact)
            sizeWindow(false);
        if (!animated && view != View::Convert)
            discardConverter();
        applyPillVisibility();
        window->update(revealDamage);
        if (dismissOnLeave()) {
            if (openedViaShortcut && !pointerInShell())
                closeDelay.start(5000);
            else if (hoverOpened)
                closeDelay.start(430);
        }
        if (dismissOnOutsideClick()) {
            activateWindowForOutsideClick();
            if (openedViaShortcut && !activatedInCurrentView) {
                QTimer::singleShot(45, window, [this] {
                    if (view != View::Compact && openedViaShortcut && dismissOnOutsideClick() && !activatedInCurrentView)
                        activateWindowForOutsideClick();
                });
            }
        }
        syncAudioMeter();
        syncReceiveRefresh();
        if (view != View::Compact) {
            emit window->panelOpened();
        } else {
            emit window->panelClosed();
        }
    }

    void syncReceiveRefresh()
    {
        if (view == View::Panel && window->isVisible()) {
            refreshReceiving();
            receiveRefresh.start();
        } else {
            receiveRefresh.stop();
        }
    }



    void changeView(View target, bool onHover = false, bool fromShortcut = false)
    {
        if (view == target)
            return;
        shortcutDrop.stop();
        finishWelcomeDrop();
        const bool openingWelcome = view == View::Compact && target == View::Panel &&
            onboarding == Onboarding::Welcome && welcomeUnobstructed();
        if (openingWelcome) {
            target = View::Settings;
            onHover = false;
            fromShortcut = false;
        }
        const auto prior = view;
        const auto previousShell = paintedShell();
        const auto nextContent = target == View::Compact ? prior : target;
        const qreal previousOpacity = reveal.state() == QAbstractAnimation::Running && revealContent == nextContent
            ? revealedOpacity() : target == View::Compact ? 1 : 0;
        closeDelay.stop();
        closeDelay.setInterval(430);
        openDelay.stop();
        if (prior == View::Share) {
            ++shareSession;
            shareDiscovery.stop();
            shareCode->clear();
        }
        if (openingWelcome)
            onboarding = Onboarding::Preview;
        else if (onboarding == Onboarding::Preview)
            completeOnboarding();
        if (target == View::Settings && prior != View::Settings)
            settingsPage = SettingsPage::Overview;
        view = target;
        openedViaShortcut = fromShortcut && target != View::Compact;
        activatedInCurrentView = false;
        viewOpenedAt.start();
        shortcutIdle.stop();
        hideAfterShortcutCollapse = fromShortcut && target == View::Compact &&
            pillVisibility() == PillVisibility::ShortcutToggle;
        hoverOpened = onHover;
        if (target == View::Compact || target == View::Share || onHover)
            clickOpened = false;
        haveSourceRequest = false;
        if (selector)
            selector->close();
        prepareView();
        showLiveView(prior, previousShell, previousOpacity);
        if (reveal.state() != QAbstractAnimation::Running)
            finishShortcutCollapse();
    }
};

ControlCenter::ControlCenter(QSettings &settings)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint),
      state(std::make_unique<State>(this, settings))
{
    setWindowTitle(QStringLiteral("WinLook · Control center"));
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setFocusPolicy(Qt::StrongFocus);
    setAcceptDrops(true);
    setContextMenuPolicy(Qt::CustomContextMenu);
    connect(this, &QWidget::customContextMenuRequested, this, [this](const QPoint &point) {
        emit showTrayMenu(mapToGlobal(point));
    });
    const auto restorePins = [this](QScreen *) {
        QTimer::singleShot(0, this, [this] {
            state->refreshPillDisplays();
            for (auto tile = state->tiles.begin(); tile != state->tiles.end(); ++tile) {
                if (tile->shell)
                    state->restoreTile(tile.key(), *tile);
            }
            state->desktopWidgets.restoreScreens();
        });
    };
    connect(qApp, &QGuiApplication::screenAdded, this, restorePins);
    connect(qApp, &QGuiApplication::screenRemoved, this, restorePins);
    connect(qApp, &QGuiApplication::primaryScreenChanged, this, restorePins);
    state->monitorIdentities = connectedMonitorIdentities();
    state->build();
    state->agentClock.setInterval(1000);
    state->agentClock.setTimerType(Qt::CoarseTimer);
    connect(&state->agentClock, &QTimer::timeout, this, [this] {
        if (!isVisible())
            return;
        if (state->view == View::Compact)
            state->updateCompactStatus();
        else if (state->view == View::Panel) {
            for (const auto &[label, session] : std::as_const(state->agentTimes))
                if (label)
                    label->setText(state->agentCardStatus(session));
        }
    });
    state->agentStatus.changed = [this] {
        const auto &sessions = state->agentStatus.sessions();
        const bool hasClock = std::any_of(sessions.cbegin(), sessions.cend(), [](const AgentSession &session) {
            return session.started > 0 && session.finished == 0;
        });
        if (hasClock && !state->agentClock.isActive())
            state->agentClock.start();
        else if (!hasClock)
            state->agentClock.stop();
        state->refreshAgentCard();
        state->notifyAgentEndStates();
        state->updateCompactStatus();
    };
    state->agentStatus.setEnabled(state->pluginEnabled(agentStatusPluginId));
    state->agentEndNotificationsReady = true;
    state->agentStatus.enableHookReplies(state->option(QStringLiteral("AgentHookReplies"), false).toBool());
    state->networkTimer.setInterval(1000);
    state->networkTimer.setTimerType(Qt::CoarseTimer);
    connect(&state->networkTimer, &QTimer::timeout, this, [this] {
        state->networkMeter.sample();
        state->refreshNetworkMeter();
    });
    state->networkMeter.setAdapter(state->option(QStringLiteral("NetworkMeterAdapter"), QString()).toString());
    if (state->pluginEnabled(networkMeterPluginId) && state->option(QStringLiteral("NetworkMeterEnabled"), false).toBool())
        state->enableNetworkMeter(true);
    state->recentColors = settings.value(state->pluginKey(screenToolsPluginId, QStringLiteral("RecentColors"))).toStringList();
    while (state->recentColors.size() > 8)
        state->recentColors.removeLast();
    connect(&state->screenTools, &ScreenTools::colorPicked, this, [this](const QColor &color, const QString &hex) {
        state->handleColorPicked(color, hex);
    });
    connect(&state->screenTools, &ScreenTools::ocrStarted, this, [this] {
        state->screenCapturePending = false;
        state->ocrRunning = true;
        state->applyPillVisibility();
        state->updateScreenToolsTiles();
        showStatus(QStringLiteral("Reading text…"));
    });
    connect(&state->screenTools, &ScreenTools::ocrFinished, this, [this](const OcrResult &result) {
        state->handleOcrFinished(result);
    });
    connect(&state->screenTools, &ScreenTools::canceled, this, [this] {
        state->screenCapturePending = false;
        state->applyPillVisibility();
    });
    state->peripheralRefreshDebounce.setSingleShot(true);
    state->peripheralRefreshDebounce.setInterval(1200);
    connect(&state->peripheralRefreshDebounce, &QTimer::timeout, this, [this] {
        if (state->peripheralBattery.isEnabled())
            state->peripheralBattery.refresh(false);
    });
    connect(&state->peripheralBattery, &PeripheralBatteryMonitor::devicesChanged, this, [this] {
        state->refreshPeripheralBatteryCard();
    });
    connect(&state->peripheralBattery, &PeripheralBatteryMonitor::alertTriggered, this,
            [this](const PeripheralBatteryAlert &alert) {
        state->showPeripheralBatteryAlert(alert);
    });
    state->desktopWidgets.setTheme(state->desktopWidgetTheme());
    state->desktopWidgets.customizeRequested = [this](const QString &id) {
        if (!isVisible())
            show();
        raise();
        state->openWidgetDetails(id);
    };
    state->desktopWidgets.stateChanged = [this] {
        if (state->view == View::Settings &&
            (state->settingsPage == SettingsPage::Widgets || state->settingsPage == SettingsPage::WidgetDetails))
            state->refreshSettingsPage();
    };
    state->desktopWidgets.peripheralRefreshRequested = [this] {
        state->syncPeripheralBatterySettings();
        if (state->peripheralBattery.isEnabled())
            state->peripheralBattery.refresh(false);
    };
    state->syncPeripheralBatterySettings();
    place();
    QTimer::singleShot(0, this, [this] {
        if (state->windowsNotificationsEnabled() && !state->sessionLocked)
            state->windowsNotifications.setEnabled(true);
    });
}

ControlCenter::~ControlCenter()
{
    if (auto *watcher = std::exchange(state->waveformLoader, nullptr))
        watcher->cancel();
    state->stopShortcutSession();
    if (state->shortcutReceiver) {
        if (!state->registeredShortcut.isEmpty())
            UnregisterHotKey(state->shortcutReceiver, pillShortcutId);
        DestroyWindow(state->shortcutReceiver);
    }
    if (state->sessionWindow)
        WTSUnRegisterSessionNotification(state->sessionWindow);
    unwatchUsbDevices(state->usbSubscription);
    if (state->selector)
        state->selector->close();
}

bool ControlCenter::nativeEvent(const QByteArray &eventType, void *message, qintptr *result)
{
    if (eventType == QByteArrayLiteral("windows_generic_MSG")) {
        const auto &event = *static_cast<const MSG *>(message);
        if (state && event.message == WM_DEVICECHANGE) {
            state->handleUsbChange(usbDeviceChange(event.wParam, event.lParam));
            if (state->peripheralBattery.isEnabled() &&
                (event.wParam == DBT_DEVICEARRIVAL || event.wParam == DBT_DEVICEREMOVECOMPLETE ||
                 event.wParam == DBT_DEVNODES_CHANGED))
                state->peripheralRefreshDebounce.start();
        }
        if (state && event.message == WM_POWERBROADCAST) {
            if (event.wParam == PBT_APMPOWERSTATUSCHANGE || event.wParam == PBT_APMRESUMEAUTOMATIC)
                emit powerStatusChanged();
            if (event.wParam == PBT_APMSUSPEND) {
                state->pauseNetworkMeter(true);
                state->peripheralBattery.setSuspended(true);
                state->desktopWidgets.setSuspended(true);
            } else if (event.wParam == PBT_APMRESUMEAUTOMATIC || event.wParam == PBT_APMRESUMESUSPEND) {
                state->pauseNetworkMeter(false);
                state->peripheralBattery.setSuspended(false);
                state->desktopWidgets.setSuspended(false);
            }
        }
        if (event.message == WM_WINDOWPOSCHANGING && state && state->resizingBackingWindow) {
            // The previous pixels are centered in a different client rectangle.
            auto *position = reinterpret_cast<WINDOWPOS *>(event.lParam);
            position->flags |= SWP_NOCOPYBITS;
        }
        if (event.message == WM_WTSSESSION_CHANGE && event.wParam == WTS_SESSION_UNLOCK) {
            state->sessionLocked = false;
            state->clipboardHistory.setEnabled(state->clipboardCaptureEnabled());
            if (state->usbSubscription)
                state->scanUsbDevices();
            state->syncAudioMeter();
            if (state->windowsNotificationsEnabled())
                state->windowsNotifications.setEnabled(true);
            state->wakeDelay.start();
        } else if (event.message == WM_POWERBROADCAST && event.wParam == PBT_APMRESUMESUSPEND) {
            if (!state->sessionLocked) {
                state->clipboardHistory.setEnabled(state->clipboardCaptureEnabled());
                if (state->windowsNotificationsEnabled())
                    state->windowsNotifications.setEnabled(true);
                state->wakeDelay.start();
            }
        } else if ((event.message == WM_WTSSESSION_CHANGE && event.wParam == WTS_SESSION_LOCK) ||
                   (event.message == WM_POWERBROADCAST && event.wParam == PBT_APMSUSPEND)) {
            if (event.message == WM_WTSSESSION_CHANGE)
                state->sessionLocked = true;
            state->clipboardHistory.setEnabled(false);
            state->hideClipboardNotices();
            state->syncAudioMeter();
            if (state->windowsNotificationsEnabled())
                state->windowsNotifications.setEnabled(false);
            state->wakeDelay.stop();
            state->lastWakeGreeting.invalidate();
            if (state->wakeDuration.isActive()) {
                state->wakeDuration.stop();
                state->wakeName.clear();
                state->updateCompactStatus();
            }
        }
    }
    return QWidget::nativeEvent(eventType, message, result);
}

void ControlCenter::changeEvent(QEvent *event)
{
    QWidget::changeEvent(event);
    if (event->type() != QEvent::ActivationChange)
        return;
    if (isActiveWindow()) {
        state->activatedInCurrentView = true;
        return;
    }
    if (!state->dismissOnOutsideClick())
        return;
    if (state->openedViaShortcut && (!state->activatedInCurrentView ||
        (state->viewOpenedAt.isValid() && state->viewOpenedAt.elapsed() < 450)))
        return;
    // Menus and dialogs can temporarily own focus while the panel is in use.
    QTimer::singleShot(0, this, [this] {
        if (isVisible() && !isActiveWindow() && state->dismissOnOutsideClick() && !state->selector &&
            !QApplication::activePopupWidget() && !QApplication::activeModalWidget()) {
            if (state->openedViaShortcut && (!state->activatedInCurrentView ||
                (state->viewOpenedAt.isValid() && state->viewOpenedAt.elapsed() < 450)))
                return;
            state->changeView(View::Compact);
        }
    });
}

bool ControlCenter::eventFilter(QObject *target, QEvent *event)
{
    if (event->type() == QEvent::LayoutRequest && target == state->activePageContent())
        state->queuePageLayout();
    if (target == state->selector && event->type() == QEvent::Show) {
        if (state->captureExcluded())
            setPillCaptureExcluded(state->selector->winId(), true);
    }
    return QWidget::eventFilter(target, event);
}

void ControlCenter::place() { state->place(); }

void ControlCenter::toggle()
{
    if (!isVisible()) {
        show();
        raise();
    } else {
        state->changeView(state->view == View::Compact ? View::Panel : View::Compact);
    }
}

void ControlCenter::setTheme(const QString &theme)
{
    state->themeMode = theme;
    state->store(QStringLiteral("Theme"), theme);
    state->applyTheme();
    emit themeChanged(theme);
}

void ControlCenter::attachBrowserBridge(BrowserBridge *bridge)
{
    state->browser = bridge;
    bridge->setPluginEnabled(state->pluginEnabled(QStringLiteral("chrome-companion")));
    bridge->setBookmarksEnabled(state->pluginEnabled(videoBookmarksPluginId));
    connect(bridge, &BrowserBridge::trackUpdated, this, [this] {
        state->updateTrack();
        state->syncAudioMeter();
    });
}

void ControlCenter::attachDesktopLyrics(DesktopLyrics *lyrics)
{
    state->desktopLyrics = lyrics;
    lyrics->setPluginEnabled(state->pluginEnabled(QStringLiteral("desktop-lyrics")));
    lyrics->setPanelOcclusionProvider([panel = QPointer<ControlCenter>(this)] {
        if (!panel || !panel->isVisible() || !panel->internalWinId())
            return LyricsOcclusion{};
        RECT native{};
        const auto handle = reinterpret_cast<HWND>(panel->internalWinId());
        if (!GetWindowRect(handle, &native))
            return LyricsOcclusion{};
        const auto ratio = panel->devicePixelRatioF();
        const auto shell = panel->state->paintedShell();
        const QRectF bounds(QPointF(native.left, native.top) + shell.topLeft() * ratio, shell.size() * ratio);
        return LyricsOcclusion{quintptr(handle), bounds.toAlignedRect()};
    });
    using Feedback = DesktopLyrics::LookupFeedback;
    connect(lyrics, &DesktopLyrics::lookupFeedbackChanged, this, [this](Feedback feedback) {
        state->showLyricsFeedback(feedback);
    });
}

void ControlCenter::setPlayback(const Playback &playback)
{
    if (playback.title != state->playback.title || playback.artist != state->playback.artist
        || playback.album != state->playback.album) {
        state->lyricsResultTimer.stop();
        state->lyricsFade.stop();
        state->lyricsFeedback = DesktopLyrics::LookupFeedback::Idle;
    }
    state->playback = playback;
    state->updateTrack();
    state->syncAudioMeter();
}

void ControlCenter::acknowledgeSeek(const QString &identity, qint64 position, bool accepted)
{
    if (state->playback.identity != identity || !state->panel || !state->timeline)
        return;
    if (state->timeline->acknowledgeSeek(position, accepted))
        showStatus(QStringLiteral("The music player couldn’t seek there"));
}

void ControlCenter::setAudioPeak(float peak)
{
    if (state->meterSource.isEmpty())
        return;
    state->rememberWaveformPeak(peak);
    const bool animate = windowsAnimationsEnabled();
    if (animate)
        state->forEachPill([peak](PillWidgets &pill) {
            if (State::meterVisible(pill.miniMeter))
                pill.miniMeter->setPeak(peak);
            if (State::meterVisible(pill.musicBars))
                pill.musicBars->setPeak(peak);
        });
    if (state->panel && State::meterVisible(state->panel)) {
        if (animate)
            state->playingMeter->setPeak(peak);
        state->timeline->setPeak(peak, animate);
    }
}

void ControlCenter::setSystemStatus(const SystemStatus &status)
{
    state->system.volume = status.volume;
    state->system.muted = status.muted;
    state->system.outputName = status.outputName;
    state->system.microphoneMuted = status.microphoneMuted;
    state->system.battery = status.battery;
    state->updateSystem();
}

void ControlCenter::showAudioOutputs(const QVector<AudioEndpoint> &outputs)
{
    state->showAudioDeviceMenu(outputs, false);
}

void ControlCenter::showAudioInputs(const QVector<AudioEndpoint> &inputs)
{
    state->showAudioDeviceMenu(inputs, true);
}

void ControlCenter::showStartupGreeting()
{
    if (state->onboarding == Onboarding::Complete)
        state->wakeDelay.start();
}

void ControlCenter::showStatus(const QString &message)
{
    if (!isVisible() || message.isEmpty() || message == state->transientStatus ||
        (!state->queuedStatuses.isEmpty() && state->queuedStatuses.back() == message))
        return;
    if (state->statusTimer.isActive()) {
        if (state->queuedStatuses.size() == 6)
            state->queuedStatuses.dequeue();
        state->queuedStatuses.enqueue(message);
        return;
    }
    state->transientStatus = message;
    state->updateCompactStatus();
    state->statusTimer.start();
}

#ifdef WINLOOK_TEST_FIXTURE
void ControlCenter::simulateVideoDownloadForTest(const QString &path)
{
    if (path.isEmpty()) {
        auto mock = std::make_unique<YouTubeDownloader>(state->settings);
        state->engine = std::move(mock);
        state->watchMediaDownloads();
        state->showMediaProgress({true, false, 42, {}, {}, QStringLiteral("Test video"), QStringLiteral("Downloading")});
    } else {
        static_cast<YouTubeDownloader *>(state->engine.get())->recordCompletedForTest(
            {QStringLiteral("Test video"), path, QStringLiteral("https://www.youtube.com/watch?v=bGbA7drzv1U"),
             MediaDownloadFormat::VideoMp4, QDateTime::currentMSecsSinceEpoch()});
    }
}

void ControlCenter::setDownloaderSetupForTest(int percent)
{
    state->downloaderSetupActive = true;
    state->downloaderSetupTotal = 3;
    state->downloaderSetupQueue = {YouTubeDownloader::Tool::Ffmpeg, YouTubeDownloader::Tool::Deno};
    state->updateDownloaderStep(QStringLiteral("Checking FFmpeg"), percent);
}

void ControlCenter::showWindowsNotificationForTest(WindowsNotification item)
{
    state->windowsNotifications.received(std::move(item));
}

void ControlCenter::triggerColorPickedForTest(const QColor &color)
{
    state->handleColorPicked(color, ScreenTools::formatHex(color, state->lowercaseHexEnabled()));
}

void ControlCenter::triggerOcrResultForTest(const QString &text, int lineCount, const QString &error)
{
    OcrResult result;
    result.ok = error.isEmpty();
    result.text = text;
    result.lineCount = lineCount;
    result.error = error;
    state->handleOcrFinished(result);
}

void ControlCenter::setPeripheralBatteriesForTest(const QList<PeripheralBatteryInfo> &devices)
{
    state->peripheralBattery.applySnapshot(devices);
}

void ControlCenter::setSystemMonitorSampleForTest(const SystemMonitorSample &sample)
{
    state->desktopWidgets.injectSystemSampleForTest(sample);
}

QWidget *ControlCenter::desktopWidgetForTest(const QString &id) const
{
    return state->desktopWidgets.overlayWidget(id);
}

QRectF ControlCenter::paintedShellForTest() const
{
    return state->paintedShell().translated(pos());
}

void ControlCenter::setPrimaryFullscreenForTest(bool fullscreen)
{
    state->primaryFullscreen = fullscreen;
    state->updateCompactStatus();
    state->applyPillVisibility();
}

bool ControlCenter::sendGlobalShortcutForTest()
{
    if (state->shortcutReceiver)
        return PostMessageW(state->shortcutReceiver, WM_HOTKEY, pillShortcutId, 0);
    state->triggerPillShortcut();
    return true;
}

bool ControlCenter::notificationCaptureExcludedForTest() const
{
    return state->pillCaptureExcluded();
}

int ControlCenter::shortcutDropDirectionForTest() const
{
    if (!state->shortcutSession && state->notificationRetractProgress() >= 0)
        return -1;
    if (state->shortcutDrop.state() != QAbstractAnimation::Running)
        return 0;
    return state->shortcutDrop.direction() == QAbstractAnimation::Forward ? 1 : -1;
}
#endif

void ControlCenter::attachUpdateActions(QAction *automatic, QAction *startup, QAction *unsignedInstallers,
                                        QAction *check, QAction *install, QAction *cancelDownload)
{
    state->automaticUpdates = automatic;
    state->startupUpdateCheck = startup;
    state->unsignedUpdates = unsignedInstallers;
    state->checkUpdates = check;
    state->installUpdate = install;
    state->cancelUpdateDownload = cancelDownload;
    for (auto *action : {install, cancelDownload})
        if (action)
            connect(action, &QAction::changed, this, [this] {
                state->refreshUpdateCards();
                state->updateCompactStatus();
            });
}

void ControlCenter::prepareForUpdate(std::function<void(QString)> done)
{
    if (state->lanDropPlugin.busy()) {
        done(QStringLiteral("Finish managing the LanDrop plugin before updating WinLook."));
        return;
    }
    state->lanDropPlugin.stopRunning([this, done = std::move(done)](bool wasReceiving, QString error) {
        if (wasReceiving && error.isEmpty()) {
            state->settings.setValue(QStringLiteral("Updates/ResumeLanDropReceiving"), true);
            state->settings.sync();
        }
        done(std::move(error));
    });
}

namespace {
QString releaseNotesText(const QString &markdown)
{
    QTextDocument notes;
    notes.setMarkdown(markdown);
    const auto text = notes.toPlainText().trimmed();
    return text.size() > 2400 ? text.left(2400) + QStringLiteral("…") : text;
}
}

void ControlCenter::setAvailableUpdate(const ReleaseUpdate &release)
{
    const bool newOffer = !release.version.isEmpty() && state->offeredRelease.version != release.version;
    state->offeredRelease = release;
    state->offeredNotes = releaseNotesText(release.notes);
    state->refreshUpdateCards();
    if (isExpanded()) {
        state->place();
        if (newOffer && state->view == View::Panel)
            state->panel->verticalScrollBar()->setValue(0);
        if (newOffer && state->view == View::Settings && state->settingsUpdate.root)
            state->preferences->verticalScrollBar()->setValue(0);
    }
}

void ControlCenter::showUpdatedWelcome(const ReleaseUpdate &release)
{
    state->installedRelease = release;
    state->installedNotes = releaseNotesText(release.notes);
    state->refreshUpdateCards();
    state->updateCompactStatus();
    if (isExpanded())
        state->place();
}

void ControlCenter::setInstalledReleaseNotes(const QString &version, const QString &notes)
{
    if (state->installedRelease.version != version)
        return;
    state->installedNotes = releaseNotesText(notes);
    state->refreshUpdateCards();
    if (isExpanded())
        state->place();
}

void ControlCenter::setUpdateDownloadProgress(int percent)
{
    state->updateDownloadPercent = qBound(0, percent, 100);
    state->refreshUpdateCards();
    state->updateCompactStatus();
}

void ControlCenter::showUpdateStatus(const QString &message, bool inProgress, bool offerInstall)
{
    state->updateStatusTimer.stop();
    state->updateStatus = message;
    state->updateDownloadPercent = -1;
    state->updateOffered = offerInstall;
    state->updateInProgress = inProgress;
    state->refreshUpdateCards();
    state->updateCompactStatus();
    if (isExpanded())
        state->place();
    if (!message.isEmpty() && !inProgress)
        state->updateStatusTimer.start(offerInstall ? 10000 : 4100);
}

void ControlCenter::updateAlerts(const SystemStatus &sample)
{
    const bool newHeadphones = std::any_of(sample.headphones.cbegin(), sample.headphones.cend(),
        [&](const QString &id) { return !state->lastAlerts.headphones.contains(id); });
    const bool switchedHeadphones = sample.outputId != state->lastAlerts.outputId
        && sample.headphones.contains(sample.outputId);
    const auto &previous = state->lastAlerts;
    if (!state->updateBatteryNotice(sample.battery) && state->haveAlertSample) {
        if (sample.microphoneMuted == 1 && previous.microphoneMuted == 0)
            showStatus(QStringLiteral("Mic muted"));
        else if (newHeadphones || switchedHeadphones)
            showStatus(newHeadphones ? QStringLiteral("Headphones connected") : QStringLiteral("Headphones selected"));
    }
    state->lastAlerts = sample;
    state->haveAlertSample = true;
}

bool ControlCenter::hasPinnedVolume() const
{
    return state->tiles.value(QStringLiteral("volume")).shell != nullptr;
}

bool ControlCenter::hasPinnedBrightness() const
{
    for (const auto &level : std::as_const(state->brightnessRows)) {
        if (state->tiles.value(level.pinId).shell)
            return true;
    }
    return false;
}

bool ControlCenter::wantsBrightnessPins() const
{
    auto &settings = state->settings;
    settings.beginGroup(QStringLiteral("Island/Pins"));
    bool pinned = false;
    for (const auto &group : settings.childGroups()) {
        if (group.startsWith(QStringLiteral("brightness%2F"))
            && settings.value(group + QStringLiteral("/Enabled"), false).toBool()) {
            pinned = true;
            break;
        }
    }
    settings.endGroup();
    return pinned;
}

void ControlCenter::setRadioStatus(const SystemStatus &status)
{
    state->system.wifi = status.wifi;
    state->system.wifiName = status.wifiName;
    state->system.bluetooth = status.bluetooth;
    state->system.bluetoothConnected = status.bluetoothConnected;
    state->updateQuick();
}

void ControlCenter::acknowledgeVolume(int requested)
{
    auto &volume = state->volume;
    if (volume.awaiting != requested)
        return;
    volume.awaiting = -1;
    if (volume.slider->value() != requested) {
        state->requestVolume(volume.slider->value());
        return;
    }
    state->updateSystem();
}

void ControlCenter::setDisplays(const QVector<DisplayLevel> &displays)
{
    state->displays = state->dimming.prepare(displays);
    state->arrangeDisplays();
    state->updatePinnedWindows();
    if (state->preferences)
        state->buildSettings();
    place();
}

void ControlCenter::updateDisplayLevels(const QVector<DisplayLevel> &levels)
{
    for (const auto &reading : levels) {
        const auto display = std::find_if(state->displays.cbegin(), state->displays.cend(),
                                          [&](const DisplayLevel &level) { return level.id == reading.id; });
        if (display == state->displays.cend() || display->software)
            continue;
        state->storeDisplayLevel(reading.id, reading.percent);
        auto row = state->brightnessRows.find(reading.id);
        if (row != state->brightnessRows.end() && row->awaiting < 0 && !row->slider->isSliderDown())
            state->setLevel(*row, reading.percent);
    }
}

void ControlCenter::acknowledgeBrightness(const QString &id, int percent, bool success)
{
    if (percent >= 0)
        state->storeDisplayLevel(id, percent);
    auto row = state->brightnessRows.find(id);
    if (row == state->brightnessRows.end())
        return;
    const int sent = std::exchange(row->awaiting, -1);
    if (sent >= 0 && row->slider->value() != sent && percent >= 0) {
        state->requestBrightness(id, row->slider->value());
        return;
    }
    if (row->slider->isSliderDown())
        return;
    state->setLevel(*row, percent);
    if (!success) {
        row->readout->setText(QStringLiteral("Failed"));
        row->readout->setToolTip(QStringLiteral("The display rejected the hardware brightness change."));
    }
}

void ControlCenter::showSources(const QVector<MediaSource> &sources)
{
    if (!state->haveSourceRequest || state->view != View::Panel || !isVisible())
        return;
    state->haveSourceRequest = false;
    const auto track = state->browser ? state->browser->matching(state->playback) : BrowserTrack{};
    const auto addPlayers = [&](SelectorPopup *popup, QWidget *parent) {
        auto *players = popup->addList(int(sources.size()) + int(sources.size() <= 1), 6, parent);
        for (const auto &source : sources)
            popup->addChoice(players, source.label, [this, id = source.id] { emit sourceSelected(id); }, source.selected);
        if (sources.size() <= 1)
            popup->addChoice(players, QStringLiteral("No media sessions available"));
    };
    if (state->sourceListOnly) {
        if (auto *popup = state->makeSelector(state->sourceLabel, QStringLiteral("Playback source"), {})) {
            addPlayers(popup, nullptr);
            popup->open(360, Qt::AlignLeft);
        }
        return;
    }
    const bool apple = state->playback.sourceId.startsWith(QStringLiteral("AppleInc.AppleMusicWin"), Qt::CaseInsensitive)
        || state->playback.source.compare(QStringLiteral("Apple Music"), Qt::CaseInsensitive) == 0;
    auto *popup = state->makeSelector(state->queue, QStringLiteral("Up next"));
    if (!popup)
        return;
    const int queueCount = qMax(1, int(track.queue.size())) + int(apple);
    auto *upNext = popup->addList(queueCount, 6);
    if (!track.queue.isEmpty()) {
        int position = 1;
        for (const auto &item : track.queue) {
            popup->addChoice(upNext, item.title, [this, tab = track.tab, trackId = track.id, id = item.id] {
                if (!state->browser)
                    return;
                const auto current = state->browser->matching(state->playback);
                if (current.tab == tab && current.id == trackId)
                    state->browser->play(current, id);
            }, false, QString::number(position++));
        }
    } else {
        const auto message = apple ? QStringLiteral("Playing Next is available in Apple Music")
            : !track.provider.isEmpty() ? QStringLiteral("No upcoming tracks exposed by this tab")
            : state->playback.sourceId.contains(QStringLiteral("Chrome"), Qt::CaseInsensitive)
                ? QStringLiteral("Connect Chrome to see a YouTube queue")
                : QStringLiteral("The active player hasn’t shared its queue");
        popup->addChoice(upNext, message);
    }
    if (apple)
        popup->addChoice(upNext, QStringLiteral("Open Apple Music"), [] { openAppleMusic(); });
    popup->open(360, Qt::AlignRight);
}

void ControlCenter::tick() { state->updateTime(); }

bool ControlCenter::isExpanded() const { return isVisible() && state->view != View::Compact; }

void ControlCenter::releaseIdlePanel()
{
    if (!state->panel || state->view != View::Compact || state->reveal.state() == QAbstractAnimation::Running ||
        state->volume.awaiting >= 0 || isEditingBrightness())
        return;
    // Pinned controls live outside the panel but share its widgets and callbacks.
    for (const auto &tile : std::as_const(state->tiles))
        if (tile.shell)
            return;
    state->discardPanel();
}

bool ControlCenter::releaseIdleResources()
{
    if (state->view != View::Compact || state->selector || QApplication::activeModalWidget() ||
        state->reveal.state() == QAbstractAnimation::Running || state->pluginActionBusy() ||
        (state->engine && (state->engine->downloading() || state->engine->toolBusy())) ||
        (state->downloaderInstaller && state->downloaderInstaller->toolBusy()))
        return false;

    // Pinned panels can retain controls that capture the API. Only drop the
    // objects after the last panel and its deferred widget deletes are gone.
    if (state->engine)
        state->engine->releaseIdleResources();
    if (!state->panel && !state->preferences && !state->panelDownloadLink) {
        state->engine.reset();
        state->downloaderInstaller.reset();
    }
    return state->activeTransfer.isEmpty() && state->incomingOffer.isEmpty();
}

bool ControlCenter::isEditingBrightness() const
{
    return std::any_of(state->brightnessRows.cbegin(), state->brightnessRows.cend(),
                       [](const LevelRow &row) { return row.awaiting >= 0 || row.slider->isSliderDown(); });
}

void ControlCenter::paintEvent(QPaintEvent *event)
{
    QPainter p(this);
    if (state->onboarding == Onboarding::Falling) {
        paintWelcomeDrop(p, event->rect(), state->shell, state->theme, state->welcomeDrop.currentValue().toReal());
        return;
    }
    if (state->shortcutDrop.state() == QAbstractAnimation::Running) {
        const auto progress = state->shortcutDrop.currentValue().toReal();
        paintShortcutDrop(p, event->rect(), state->shell, state->theme, progress);
        return;
    }
    const auto notificationRetract = state->notificationRetractProgress();
    if (notificationRetract >= 0 && !state->shortcutSession) {
        paintShortcutDrop(p, event->rect(), state->shell, state->theme, notificationRetract);
        return;
    }
    if (state->oledIdle() && !hoveringPill(*this, state->shell) && !state->fileDragEntered &&
        state->reveal.state() != QAbstractAnimation::Running &&
        state->compactResize.state() != QAbstractAnimation::Running) {
        paintIdleHotspot(p, event->rect(), state->shell);
        return;
    }
    const bool settingsShell = state->view == View::Settings ||
        (state->reveal.state() == QAbstractAnimation::Running && state->revealContent == View::Settings);
    const auto highlight = state->view == View::Compact || state->dragOver ? state->dropHighlight.currentValue().toReal() : 0;
    const auto box = state->paintedShell();
    const bool compact = state->view == View::Compact && state->reveal.state() != QAbstractAnimation::Running;
    const bool island = compact || state->view == View::Share || state->view == View::Convert;
    if (!state->panelFrame.isNull() && box.width() >= 68 && box.height() >= 68 && highlight == 0)
        state->drawPanelShell(p, box, event->rect());
    else
        paintIsland(p, event->rect(), box, island ? islandTheme(state->theme) : state->theme, highlight,
                state->shellElevation.currentValue().toReal(), !settingsShell, nullptr, 1,
                compact && !state->dragOver && !state->notificationClosing && state->primaryPill.satellites
                    ? state->primaryPill.compact->layout() : nullptr,
                compact && !state->dragOver ? &state->primaryPill.motion : nullptr);
    if (!state->panelFrame.isNull() && state->panel) {
        const auto alpha = state->revealedOpacity();
        const auto area = state->panel->geometry();
        QPainterPath clip;
        const auto radius = qMin(shellRadius, box.height() / 2);
        clip.addRoundedRect(box, radius, radius);
        p.save();
        p.setClipRegion(QRegion(clip.toFillPolygon().toPolygon()), Qt::IntersectClip);
        p.setClipRect(QRect(area.topLeft(), QSize(area.width(), qRound(area.height() * alpha))), Qt::IntersectClip);
        p.setOpacity(alpha);
        const auto origin = pixelAligned(p, QPointF(area.topLeft()) - QPointF(0, 6 * (1 - alpha)));
        p.drawPixmap(origin, state->panelFrame);
        p.restore();
    }
    if (state->notificationClosing && !state->closingNotification.isNull()) {
        QPainterPath clip;
        const auto radius = qMin(shellRadius, box.height() / 2);
        clip.addRoundedRect(box, radius, radius);
        p.setClipPath(clip, Qt::IntersectClip);
        p.setOpacity(1 - state->easeReveal(state->notificationResizeProgress() / .72));
        const auto width = state->closingNotification.deviceIndependentSize().width();
        const auto body = state->primaryPill.motion.active() ? state->primaryPill.motion.body : box;
        p.setClipRect(body, Qt::IntersectClip);
        p.drawPixmap(pixelAligned(p, QPointF(body.center().x() - width / 2, box.top())), state->closingNotification);
    }
}

void ControlCenter::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    state->positionChildren();
}

void ControlCenter::mousePressEvent(QMouseEvent *event)
{
    if (state->paintedShell().contains(event->position())) {
        state->openedViaShortcut = false;
    } else if (state->dismissOnOutsideClick()) {
        if (!state->openedViaShortcut || !state->viewOpenedAt.isValid() || state->viewOpenedAt.elapsed() >= 450)
            state->changeView(View::Compact);
    }
    QWidget::mousePressEvent(event);
}

void ControlCenter::enterEvent(QEnterEvent *event)
{
    QWidget::enterEvent(event);
    state->updateIdlePill();
    if (state->view != View::Compact && state->pointerInShell()) {
        const bool wasShortcut = std::exchange(state->openedViaShortcut, false);
        state->closeDelay.setInterval(430);
        if (wasShortcut && state->dismissOnLeave())
            state->closeDelay.start(430);
    }
    if (state->view == View::Compact) {
        if (!state->panel) {
            QTimer::singleShot(0, this, [this] {
                if (isVisible() && underMouse() && state->view == View::Compact && !state->panel) {
                    state->buildPanel();
                    state->positionChildren();
                }
            });
        }
        if (state->shouldOpenOnHover())
            state->openDelay.start();
    }
}

void ControlCenter::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    state->updateIdlePill();
    state->openDelay.stop();
    if (state->dismissOnLeave()) {
        if (state->openedViaShortcut && state->viewOpenedAt.isValid() && state->viewOpenedAt.elapsed() < 5000)
            state->closeDelay.start(qMax<int>(430, 5000 - int(state->viewOpenedAt.elapsed())));
        else
            state->closeDelay.start(430);
    }
}

void ControlCenter::dragEnterEvent(QDragEnterEvent *event)
{
    state->fileDragEntered = event->possibleActions().testFlag(Qt::CopyAction) &&
        !(state->view == View::Share && state->shareSending) && state->view != View::Convert &&
        !localDropPaths(event->mimeData()).isEmpty();
    dragMoveEvent(event);
    if (state->fileDragEntered) {
        state->updateIdlePill();
        // Qt needs an accepted enter to track a drag from the window's shadow onto the pill.
        event->setDropAction(Qt::CopyAction);
        event->accept();
    }
}

void ControlCenter::dragMoveEvent(QDragMoveEvent *event)
{
    const auto shell = state->paintedShell();
    const bool acceptable = state->fileDragEntered && shell.contains(event->position()) &&
        event->possibleActions().testFlag(Qt::CopyAction) &&
        !(state->view == View::Share && state->shareSending) && state->view != View::Convert;
    state->dragOver = acceptable;
    FileDropOverlay::updateOverlay(state->dropOverlay, this, shell, state->theme,
                                   state->fileDropMode(), acceptable, event->position().x() >= shell.center().x());
    state->openDelay.stop();
    state->closeDelay.stop();
    animateTo(state->dropHighlight, acceptable ? 1.0 : 0.0, 130);
    if (acceptable) {
        event->setDropAction(Qt::CopyAction);
        event->accept();
    } else {
        event->ignore();
    }
}

void ControlCenter::dragLeaveEvent(QDragLeaveEvent *event)
{
    state->fileDragEntered = false;
    state->dragOver = false;
    if (state->dropOverlay)
        state->dropOverlay->hide();
    state->updateIdlePill();
    animateTo(state->dropHighlight, 0, 150);
    if (state->dismissOnLeave())
        state->closeDelay.start();
    event->accept();
}

void ControlCenter::dropEvent(QDropEvent *event)
{
    state->fileDragEntered = false;
    state->dragOver = false;
    if (state->dropOverlay)
        state->dropOverlay->hide();
    animateTo(state->dropHighlight, 0, 150);
    const auto shell = state->paintedShell();
    if (!shell.contains(event->position()) ||
        !event->possibleActions().testFlag(Qt::CopyAction) ||
        (state->view == View::Share && state->shareSending) || state->view == View::Convert) {
        event->ignore();
        return;
    }
    auto paths = localDropPaths(event->mimeData());
    if (paths.isEmpty()) {
        event->ignore();
        return;
    }
    event->setDropAction(Qt::CopyAction);
    event->accept();
    const auto action = fileDropAction(state->fileDropMode(), event->position().x() >= shell.center().x());
    state->openDroppedFiles(std::move(paths), action);
}

void ControlCenter::keyPressEvent(QKeyEvent *event)
{
    if (event->key() != Qt::Key_Escape) {
        QWidget::keyPressEvent(event);
        return;
    }
    if (state->view == View::Settings && state->settingsPage == SettingsPage::Plugins &&
        (state->pluginSearchOpen || !state->pluginSearchQuery.isEmpty())) {
        state->pluginSearchQuery.clear();
        state->pluginSearchOpen = false;
        state->refreshSettingsPage();
        return;
    }
    if (state->view == View::Settings && state->settingsPage == SettingsPage::Widgets &&
        (state->widgetSearchOpen || !state->widgetSearchQuery.isEmpty())) {
        state->widgetSearchQuery.clear();
        state->widgetSearchOpen = false;
        state->refreshSettingsPage();
        return;
    }
    const bool fullSettings = state->view == View::Settings && state->onboarding != Onboarding::Preview;
    state->changeView(fullSettings && !state->shortcutSession ? View::Panel : View::Compact);
}

void ControlCenter::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    state->applyPillStacking();
    if (QGuiApplication::platformName() == QStringLiteral("windows") &&
        !state->setPillShortcut(state->pillShortcut()))
        showStatus(QStringLiteral("Pill shortcut unavailable. Choose another in Settings."));
    if (!state->sessionWindow) {
        const auto handle = reinterpret_cast<HWND>(internalWinId());
        if (WTSRegisterSessionNotification(handle, NOTIFY_FOR_THIS_SESSION))
            state->sessionWindow = handle;
    }
    state->startOnboarding();
    state->prepareView();
    state->setPageVisibility(state->view);
    place();
    state->syncFullscreenCheck();
    state->syncUsbAlerts();
    state->applyCapturePreference();
    state->syncAudioMeter();
    state->syncReceiveRefresh();
    state->pollActiveTransfers();
    state->transferProgressUpdates.start();
    state->updatePinnedWindows();
    state->desktopWidgets.setHostVisible(state->pluginEnabled(desktopWidgetsPluginId));
    state->weather.start();
    emit pinnedControlsChanged();
    if (state->view != View::Compact)
        emit panelOpened();
}

void ControlCenter::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    state->syncUsbAlerts();
    state->shortcutDrop.stop();
    state->finishWelcomeDrop();
    state->stopShortcutSession();
    state->fullscreenCheck.stop();
    for (auto *mirror : std::as_const(state->monitorPills))
        mirror->hide();
    if (state->selector)
        state->selector->close();
    if (state->view == View::Share || state->view == View::Convert)
        state->changeView(View::Compact);
    state->closeDelay.stop();
    state->receiveRefresh.stop();
    state->openDelay.stop();
    state->syncAudioMeter();
    state->updatePinnedWindows();
    state->desktopWidgets.setHostVisible(false);
    emit pinnedControlsChanged();
    emit panelClosed();
}
