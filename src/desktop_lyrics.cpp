#include "desktop_lyrics.h"
#include "crisp_text.h"

#include <QActionGroup>
#include <QApplication>
#include <QBitArray>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDialog>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QImageReader>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QNetworkReply>
#include <QPaintEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPromise>
#include <QRegularExpression>
#include <QScreen>
#include <QSettings>
#include <QTextLayout>
#include <QThreadPool>
#include <QToolButton>
#include <QUrlQuery>
#include <QVBoxLayout>
#include <QWindow>
#include <QXmlStreamReader>

#include <windows.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <yaml.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <initializer_list>
#include <limits>
#include <memory>
#include <numbers>
#include <optional>
#include <utility>

namespace {
constexpr qsizetype maxLyricsBytes = 512 * 1024;
constexpr qsizetype maxSearchBytes = 2 * 1024 * 1024;
constexpr qsizetype maxLineLength = 2048;
constexpr qsizetype maxLyricLines = 4096;
constexpr qint64 timingStep = 100;
constexpr auto minimumOffset = std::numeric_limits<qint64>::min();
constexpr auto maximumOffset = std::numeric_limits<qint64>::max();
constexpr int lineInterval = 33;
constexpr int lyricFrameInterval = 16;
constexpr int lineTransitionDuration = 450;
constexpr int minimumLineTransitionDuration = 120;
constexpr int seekThreshold = 1350;
constexpr int seekGracePeriod = 1300;
constexpr int repeatedSampleLead = 1250;
constexpr int lookupBudget = 18000;
constexpr qint64 minimumInstrumentalGap = 3000;
constexpr qint64 minimumIntroCountdown = 750;
constexpr qint64 latestOpeningCue = 5000;
constexpr qint64 maximumOpeningCue = 450;
constexpr qint64 minimumOpeningRest = 1500;

qint64 addTime(qint64 time, qint64 adjustment)
{
    if (adjustment > 0 && time > maximumOffset - adjustment)
        return maximumOffset;
    if (adjustment < 0 && time < minimumOffset - adjustment)
        return minimumOffset;
    return time + adjustment;
}

QRect placementArea(const QScreen &screen)
{
    return screen.availableGeometry().adjusted(16, 16, -16, -16);
}

constexpr int minimumLyricsSize = 65;
constexpr int maximumLyricsSize = 160;

QSize sizedLyricsBox(const QSize &original, const QSize &available, int percent)
{
    auto size = original * (percent / 100.0);
    if (size.width() > available.width() || size.height() > available.height())
        size.scale(available, Qt::KeepAspectRatio);
    return size;
}

int activeLyricsPixelSize(int width, bool compact)
{
    return compact ? qBound(20, width / 13, 34) : qBound(32, width / 14, 60);
}

class PlacementPreview final : public QDialog
{
public:
    PlacementPreview(const QRect &area, const QSize &baseSize, int sizePercent, bool compact)
        : QDialog(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint),
          area(area), baseSize(baseSize), sizePercent(sizePercent)
    {
        setWindowTitle(QStringLiteral("Arrange desktop lyrics"));
        setAttribute(Qt::WA_DeleteOnClose);
        setObjectName(QStringLiteral("LyricsPlacementPreview"));
        setStyleSheet(QStringLiteral(
            "#LyricsPlacementPreview { background: #262628; border: 1px solid #646468; border-radius: 13px; }"
            "QLabel { color: #f5f5f2; background: transparent; }"
            "QPushButton, QToolButton { color: #f5f5f2; background: #39393c; border: 1px solid transparent;"
                "border-radius: 7px; padding: 4px 7px; }"
            "QToolButton::menu-indicator { width: 0; }"
            "QPushButton:hover, QToolButton:hover { background: #4b4b50; }"
            "QPushButton:focus, QToolButton:focus { border-color: #b3dadb; }"));
        auto *layout = new QVBoxLayout(this);
        layout->setContentsMargins(10, 8, 10, 8);
        layout->setSpacing(4);
        const QColor toolbarInk("#f5f5f2");
        auto *label = textLabel(QStringLiteral("Drag to place lyrics"), 13, toolbarInk, QFont::Bold);
        label->setAlignment(Qt::AlignCenter);
        label->setAttribute(Qt::WA_TransparentForMouseEvents);
        label->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
        const auto resizePreview = [this, label, compact](int percent) {
            const auto size = sizedLyricsBox(this->baseSize, this->area.size(), percent);
            auto font = uiFont(13, QFont::Bold);
            font.setPixelSize(qMax(1, qRound(activeLyricsPixelSize(this->baseSize.width(), compact)
                                             * qreal(size.width()) / this->baseSize.width())));
            label->setFont(font);
            resize(size);
        };
        layout->addWidget(label, 1);
        auto *toolbar = new QHBoxLayout;
        toolbar->setSpacing(4);
        const auto addMenu = [&](const QString &title) {
            auto *button = new CrispToolButton(toolbarInk);
            button->setFont(uiFont(11));
            button->setText(title);
            button->setCursor(Qt::ArrowCursor);
            button->setPopupMode(QToolButton::InstantPopup);
            auto *menu = new QMenu(button);
            button->setMenu(menu);
            toolbar->addWidget(button);
            return button;
        };
        auto *snap = addMenu(QStringLiteral("Snap to"))->menu();
        const auto position = [this, snap](const QString &title, qreal x, qreal y) {
            snap->addAction(title, this, [this, x, y] { placeAtOrigin(QPointF(x, y)); });
        };
        position(QStringLiteral("Top left"), 0, 0);
        position(QStringLiteral("Top center"), .5, 0);
        position(QStringLiteral("Top right"), 1, 0);
        snap->addSeparator();
        position(QStringLiteral("Left edge"), 0, .5);
        position(QStringLiteral("Center"), .5, .5);
        position(QStringLiteral("Right edge"), 1, .5);
        snap->addSeparator();
        position(QStringLiteral("Bottom left"), 0, 1);
        position(QStringLiteral("Bottom center"), .5, 1);
        position(QStringLiteral("Bottom right"), 1, 1);

        auto *sizeButton = addMenu(QStringLiteral("Size"));
        sizeButton->setAccessibleName(QStringLiteral("Lyrics size"));
        sizeButton->setText(QStringLiteral("%1%").arg(sizePercent));
        auto *sizes = new QActionGroup(sizeButton);
        sizes->setExclusive(true);
        for (const int percent : {minimumLyricsSize, 80, 100, 120, 140, maximumLyricsSize}) {
            auto *option = sizeButton->menu()->addAction(QStringLiteral("%1%").arg(percent));
            sizes->addAction(option);
            option->setCheckable(true);
            option->setChecked(sizePercent == percent);
            connect(option, &QAction::triggered, this, [this, sizeButton, percent, resizePreview] {
                const auto previousOrigin = origin();
                this->sizePercent = percent;
                sizeButton->setText(QStringLiteral("%1%").arg(percent));
                resizePreview(percent);
                placeAtOrigin(previousOrigin);
            });
        }
        toolbar->addStretch();
        auto *save = new CrispToolButton(toolbarInk);
        auto *cancel = new CrispToolButton(toolbarInk);
        for (auto *button : {save, cancel}) {
            button->setFont(uiFont(11));
            button->setCursor(Qt::ArrowCursor);
            toolbar->addWidget(button);
        }
        save->setText(QStringLiteral("Save"));
        cancel->setText(QStringLiteral("Cancel"));
        connect(save, &QAbstractButton::clicked, this, &QDialog::accept);
        connect(cancel, &QAbstractButton::clicked, this, &QDialog::reject);
        layout->addLayout(toolbar);
        setCursor(Qt::OpenHandCursor);
        resizePreview(sizePercent);
    }

    QPointF origin() const
    {
        const auto travel = area.size() - size();
        return QPointF(qreal(x() - area.x()) / qMax(1, travel.width()),
                       qreal(y() - area.y()) / qMax(1, travel.height()));
    }

    void placeAt(const QPoint &point) { moveWithinArea(point); }
    int lyricsSize() const { return sizePercent; }

    void placeAtOrigin(const QPointF &relative)
    {
        const auto travel = (area.size() - size()).expandedTo(QSize(0, 0));
        moveWithinArea(area.topLeft() + QPoint(qRound(relative.x() * travel.width()),
                                             qRound(relative.y() * travel.height())));
    }

protected:
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton)
            return QDialog::mousePressEvent(event);
        dragOffset = event->globalPosition().toPoint() - pos();
        setCursor(Qt::ClosedHandCursor);
        event->accept();
    }

    void mouseMoveEvent(QMouseEvent *event) override
    {
        if (!event->buttons().testFlag(Qt::LeftButton) || cursor().shape() != Qt::ClosedHandCursor)
            return QDialog::mouseMoveEvent(event);
        moveWithinArea(event->globalPosition().toPoint() - dragOffset);
        event->accept();
    }

    void mouseReleaseEvent(QMouseEvent *event) override
    {
        setCursor(Qt::OpenHandCursor);
        QDialog::mouseReleaseEvent(event);
    }

    void keyPressEvent(QKeyEvent *event) override
    {
        const int step = event->modifiers().testFlag(Qt::ShiftModifier) ? 1 : 12;
        switch (event->key()) {
        case Qt::Key_Left: moveWithinArea(pos() + QPoint(-step, 0)); break;
        case Qt::Key_Right: moveWithinArea(pos() + QPoint(step, 0)); break;
        case Qt::Key_Up: moveWithinArea(pos() + QPoint(0, -step)); break;
        case Qt::Key_Down: moveWithinArea(pos() + QPoint(0, step)); break;
        default: return QDialog::keyPressEvent(event);
        }
        event->accept();
    }

private:
    void moveWithinArea(const QPoint &point)
    {
        move(qBound(area.left(), point.x(), qMax(area.left(), area.right() - width() + 1)),
             qBound(area.top(), point.y(), qMax(area.top(), area.bottom() - height() + 1)));
    }

    QRect area;
    QSize baseSize;
    int sizePercent;
    QPoint dragOffset;
};

QString withoutFeaturedCredit(QString text)
{
    static const QRegularExpression credit(QStringLiteral(
        R"(\s*(?:\(\s*(?:feat\.?|ft\.?|featuring)\s+[^)]*\)|\[\s*(?:feat\.?|ft\.?|featuring)\s+[^\]]*\])|\s+(?:feat\.?|ft\.?|featuring)\s+.*$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    return text.remove(credit).simplified();
}

QString cleanTitle(QString title)
{
    // Preserve recording labels such as Live, Acoustic, Cover and Remix.
    static const auto presentation = QStringLiteral(
        R"((?:official\s+)?(?:music\s+video|video|audio|visuali[sz]er|lyrics?|lyrics?\s+video|m\.?v\.?)(?:\s+(?:4k|hd|hq|1080p))?|official|(?:4k|hd|hq|1080p)|youtube(?:\s+music)?)");
    static const QRegularExpression label(
        QStringLiteral(R"(\s*(?:[\[(]\s*(?:%1)\s*[\])]|\s[|\-–—]\s*(?:%1))\s*$)").arg(presentation),
        QRegularExpression::CaseInsensitiveOption);
    title = withoutFeaturedCredit(std::move(title));
    while (label.match(title).hasMatch())
        title.remove(label);
    return title.trimmed();
}

QString matchKey(QString text)
{
    text = text.normalized(QString::NormalizationForm_KC).toCaseFolded();
    static const QRegularExpression punctuation(QStringLiteral(R"([^\p{L}\p{N}\p{M}]+)"));
    return text.replace(punctuation, QStringLiteral(" ")).simplified();
}

QString artistKey(QString artist)
{
    return matchKey(withoutFeaturedCredit(std::move(artist)));
}

bool sameArtistName(QString first, QString second)
{
    if (first.isEmpty() || second.isEmpty())
        return false;
    if (first == second)
        return true;
    if (first.contains(u' ') == second.contains(u' '))
        return false;
    return first.remove(u' ').size() >= 5 && first == second.remove(u' ');
}

struct LookupMetadata {
    QString title;
    QString artist;
    bool browser = false;
    bool explicitArtist = false;
};

LookupMetadata searchableMetadata(const Playback &playback, bool inferArtist = true)
{
    LookupMetadata result{cleanTitle(playback.title), playback.artist.trimmed()};
    static const QRegularExpression channel(QStringLiteral(R"((?:\s+[-–—]\s*Topic|\s*VEVO|\s+Official Artist Channel)\s*$)"),
                                            QRegularExpression::CaseInsensitiveOption);
    const auto source = (playback.source + u' ' + playback.sourceId).toCaseFolded();
    result.browser = source.contains(QStringLiteral("youtube")) || source.contains(QStringLiteral("chrome"))
        || source.contains(QStringLiteral("msedge")) || source.contains(QStringLiteral("firefox"))
        || source.contains(QStringLiteral("brave")) || source.contains(QStringLiteral("opera"));
    if (result.browser && (artistKey(result.artist) == QStringLiteral("youtube")
                           || artistKey(result.artist) == QStringLiteral("youtube music")))
        result.artist.clear();
    const auto originalArtist = result.artist;
    result.artist.remove(channel);
    result.explicitArtist = !result.artist.isEmpty() && result.artist != originalArtist;
    static const QRegularExpression separator(QStringLiteral(R"(\s+[-–—]\s+|\s*[–—]\s*|:\s+)"));
    const auto split = separator.match(result.title);
    if (split.hasMatch() && split.capturedStart() > 0) {
        const auto prefix = result.title.left(split.capturedStart()).trimmed();
        const auto suffix = result.title.mid(split.capturedEnd()).trimmed();
        const auto artist = artistKey(result.artist);
        if (!suffix.isEmpty() && sameArtistName(artist, artistKey(prefix))) {
            result.artist = prefix;
            result.title = suffix;
            result.explicitArtist = true;
        } else if (result.browser && !suffix.isEmpty() && sameArtistName(artist, artistKey(suffix))) {
            result.artist = suffix;
            result.title = prefix;
            result.explicitArtist = true;
        } else if (inferArtist && result.browser && !result.explicitArtist && !suffix.isEmpty()
                   && !split.captured().startsWith(u':')) {
            result.artist = prefix;
            result.title = suffix;
            result.explicitArtist = true;
        }
    }
    return result;
}

QString albumKey(QString album)
{
    static const QRegularExpression suffix(QStringLiteral(R"(\s*(?:[-–—]\s*(?:single|ep)|\((?:single|ep)\))\s*$)"),
                                          QRegularExpression::CaseInsensitiveOption);
    return matchKey(album.remove(suffix));
}

std::optional<double> recordingScore(const Playback &playback, const LookupMetadata &expected,
                                     const QString &title, const QString &artist, const QString &album,
                                     double durationSeconds, bool titleOnly = false)
{
    if (matchKey(cleanTitle(title)) != matchKey(expected.title))
        return {};
    const auto key = artistKey(artist);
    const bool sameArtist = sameArtistName(key, artistKey(expected.artist));
    if (!sameArtist && (!titleOnly || expected.explicitArtist || key.isEmpty()))
        return {};
    const auto expectedAlbum = albumKey(playback.album);
    const bool sameAlbum = !expectedAlbum.isEmpty() && albumKey(album) == expectedAlbum;
    if (playback.duration <= 0)
        return sameArtist && (sameAlbum || expected.browser)
            ? std::optional<double>(sameAlbum ? 0 : 1.75) : std::nullopt;
    const auto difference = qAbs(durationSeconds - playback.duration / 1000.0);
    const double tolerance = !sameArtist ? 2 : expected.browser ? 12 : 4;
    if (durationSeconds <= 0 || difference > tolerance)
        return {};
    return difference - (sameAlbum ? 1.75 : 0) + (sameArtist ? 0 : 15);
}

QString decodePlainLyrics(const QJsonObject &record)
{
    if (record.value(QStringLiteral("instrumental")).toBool())
        return {};
    auto text = record.value(QStringLiteral("plainLyrics")).toString();
    if (text.size() > maxLyricsBytes)
        return {};
    return text.replace(QStringLiteral("\r\n"), QStringLiteral("\n")).replace(u'\r', u'\n').trimmed();
}

qint64 lrcTime(const QRegularExpressionMatch &match)
{
    const auto fraction = match.captured(3).leftJustified(3, u'0').toInt();
    return match.capturedView(1).toInt() * 60000 + match.capturedView(2).toInt() * 1000 + fraction;
}

qint64 ttmlTime(QStringView value)
{
    static const QRegularExpression clockTime(QStringLiteral(
        R"(^(?:(\d{1,4}):)?(\d{1,2}):([0-5]\d)(?:\.(\d{1,3}))?$)"));
    const auto match = clockTime.matchView(value);
    if (match.hasMatch())
        return (match.capturedView(1).toLongLong() * 3600 + match.capturedView(2).toLongLong() * 60
                + match.capturedView(3).toLongLong()) * 1000 + match.captured(4).leftJustified(3, u'0').toInt();
    if (!value.endsWith(u's'))
        return -1;
    const bool milliseconds = value.endsWith(u"ms");
    bool ok = false;
    const auto units = value.chopped(milliseconds ? 2 : 1).toDouble(&ok);
    return ok && std::isfinite(units) && units >= 0 && units < 1e9 ? qRound64(units * (milliseconds ? 1 : 1000)) : -1;
}

double luminance(const QColor &color)
{
    const auto linear = [](double channel) {
        return channel <= 0.04045 ? channel / 12.92 : std::pow((channel + 0.055) / 1.055, 2.4);
    };
    return 0.2126 * linear(color.redF()) + 0.7152 * linear(color.greenF()) + 0.0722 * linear(color.blueF());
}

qreal easeLighting(qreal value)
{
    const auto t = qBound<qreal>(0, value, 1);
    return t * t * (3 - 2 * t);
}

QImage tintBlurredMask(const QImage &mask, const QColor &tint)
{
    constexpr int weights[] = {1, 4, 6, 4, 1};
    const int width = mask.width();
    const int height = mask.height();
    QVector<uchar> horizontal(width * height);
    for (int y = 0; y < height; ++y) {
        const auto *pixels = reinterpret_cast<const QRgb *>(mask.constScanLine(y));
        for (int x = 0; x < width; ++x) {
            int sum = 0;
            for (int k = -2; k <= 2; ++k)
                sum += weights[k + 2] * qAlpha(pixels[qBound(0, x + k, width - 1)]);
            horizontal[y * width + x] = uchar(sum / 16);
        }
    }
    QImage glow(mask.size(), QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < height; ++y) {
        auto *pixels = reinterpret_cast<QRgb *>(glow.scanLine(y));
        for (int x = 0; x < width; ++x) {
            int sum = 0;
            for (int k = -2; k <= 2; ++k)
                sum += weights[k + 2] * horizontal[qBound(0, y + k, height - 1) * width + x];
            pixels[x] = qPremultiply(qRgba(tint.red(), tint.green(), tint.blue(), sum / 16));
        }
    }
    return glow;
}

template<typename Option>
void addChoices(QMenu &menu, std::initializer_list<std::pair<const char *, Option>> choices,
                Option &selected, QSettings &settings, const QString &key, DesktopLyrics *widget,
                const std::function<void()> &apply)
{
    auto *group = new QActionGroup(&menu);
    for (const auto &[label, choice] : choices) {
        auto *action = group->addAction(menu.addAction(QString::fromLatin1(label)));
        action->setCheckable(true);
        action->setChecked(choice == selected);
        QObject::connect(action, &QAction::triggered, widget, [&, choice, key, apply] {
            selected = choice;
            settings.setValue(key, static_cast<int>(choice));
            apply();
        });
    }
}
}

DesktopLyrics::DesktopLyrics(QSettings &settings)
    : QWidget(nullptr, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnBottomHint
                           | Qt::WindowDoesNotAcceptFocus | Qt::WindowTransparentForInput),
      settings(settings),
      style(static_cast<Style>(qBound(0, settings.value(QStringLiteral("DesktopLyrics/Style")).toInt(), 3))),
      textAlignment(settings.value(QStringLiteral("DesktopLyrics/TextAlignment")).toInt() == 1
                        ? TextAlignment::Leading : TextAlignment::Center),
      motion(static_cast<Motion>(qBound(0, settings.value(QStringLiteral("DesktopLyrics/MotionPreset"),
          settings.value(QStringLiteral("DesktopLyrics/Motion")).toInt() == 4 ? 6 : 0).toInt(), 6))),
      enabled(settings.value(QStringLiteral("DesktopLyrics/Enabled"), false).toBool()),
      online(settings.value(QStringLiteral("DesktopLyrics/Online"), false).toBool()),
      backupSources(settings.value(QStringLiteral("DesktopLyrics/BackupSources"), false).toBool()),
      anchor(static_cast<Anchor>(qBound(0, settings.value(QStringLiteral("DesktopLyrics/Placement"),
          settings.value(QStringLiteral("DesktopLyrics/SmartPlacement"), true).toBool() ? 0 : 1).toInt(),
          static_cast<int>(Anchor::Custom)))),
      wordLighting(settings.value(QStringLiteral("DesktopLyrics/WordLighting"), true).toBool())
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setWindowTitle(QStringLiteral("WinLook Desktop Lyrics"));
    preferredDisplay = settings.value(QStringLiteral("DesktopLyrics/Display")).toString();
    animationsEnabled = windowsAnimationsEnabled();
    clock.setTimerType(Qt::PreciseTimer);
    clock.setInterval(lineInterval);
    placementClock.setInterval(450);
    wallpaperClock.setInterval(5000);
    revealLyrics.setSingleShot(true);
    connect(&revealLyrics, &QTimer::timeout, this, &DesktopLyrics::refresh);
    lookupDeadline.setSingleShot(true);
    lookupDeadline.setInterval(lookupBudget);
    connect(&lookupDeadline, &QTimer::timeout, this, [this] {
        abortLookup();
        finishLookup(LookupFeedback::Error);
    });
    connect(&clock, &QTimer::timeout, this, &DesktopLyrics::refresh);
    connect(&placementClock, &QTimer::timeout, this, [this] {
        scanIcons();
        placeOnDesktop();
        updateLookupStatus();
    });
    connect(&wallpaperClock, &QTimer::timeout, this, [this] {
        animationsEnabled = windowsAnimationsEnabled();
        if (isVisible())
            sampleWallpaper();
    });
    connect(&iconScan, &QFutureWatcher<QVector<QRect>>::finished, this, [this] {
        iconBounds = iconScan.result();
        iconsReady = true;
        if (placementClock.isActive())
            placeOnDesktop();
    });
    playheadClock.start();
}

void DesktopLyrics::addMenu(QMenu &trayMenu)
{
    auto *menu = trayMenu.addMenu(QStringLiteral("Desktop lyrics"));
    menuAction = menu->menuAction();
    menuAction->setVisible(pluginEnabled);
    lookupStatus = menu->addAction(QString());
    controls.status = lookupStatus;
    lookupStatus->setEnabled(false);
    menu->addSeparator();
    auto *visibility = menu->addAction(QStringLiteral("Show desktop lyrics"));
    controls.enabled = visibility;
    visibility->setCheckable(true);
    visibility->setChecked(enabled);
    connect(visibility, &QAction::toggled, this, [this](bool showLyrics) {
        setEnabledForAllSongs(showLyrics);
    });
    auto *lookup = menu->addAction(QStringLiteral("Look up lyrics online (LRCLIB)"));
    controls.online = lookup;
    lookup->setCheckable(true);
    lookup->setChecked(online);
    lookup->setToolTip(QStringLiteral("Sends the current track's title, artist, album and duration to LRCLIB."));
    menu->setToolTipsVisible(true);
    connect(lookup, &QAction::toggled, this, [this](bool useLookup) {
        online = useLookup;
        settings.setValue(QStringLiteral("DesktopLyrics/Online"), online);
        updateTrackControls();
        loadTrack();
    });
    controls.backup = menu->addAction(QStringLiteral("Try more lyrics sources"));
    controls.backup->setCheckable(true);
    controls.backup->setChecked(backupSources);
    controls.backup->setToolTip(QStringLiteral("When timed lyrics are unavailable, sends song details to LyricsPlus and Apple’s public catalog. Zarz may receive the matched song ID."));
    connect(controls.backup, &QAction::toggled, this, [this](bool enabled) {
        backupSources = enabled;
        settings.setValue(QStringLiteral("DesktopLyrics/BackupSources"), enabled);
        recentMisses.clear();
        loadTrack();
    });
    controls.retry = menu->addAction(QStringLiteral("Retry lyrics lookup"), this, [this] {
        recentMisses.remove(trackKey);
        onlineLibrary.remove(trackKey);
        loadTrack();
    });
    auto *import = menu->addAction(QStringLiteral("Load timed lyrics for this song…"), this, &DesktopLyrics::importLyrics);
    controls.import = import;
    plainLyricsAction = menu->addAction(QStringLiteral("Read unsynced lyrics…"), this, &DesktopLyrics::readPlainLyrics);
    plainLyricsAction->setVisible(false);
    menu->addSeparator();
    controls.lighting = menu->addAction(QStringLiteral("Word lighting"));
    controls.lighting->setCheckable(true);
    controls.lighting->setChecked(wordLighting);
    connect(controls.lighting, &QAction::toggled, this, [this](bool enabled) {
        wordLighting = enabled;
        settings.setValue(QStringLiteral("DesktopLyrics/WordLighting"), wordLighting);
        update();
    });
    auto *timing = menu->addMenu(QStringLiteral("Timing for this song"));
    controls.timing = timing;
    timingStatus = timing->addAction(QString());
    timingStatus->setEnabled(false);
    timing->addSeparator();
    earlierTiming = timing->addAction(QStringLiteral("Show lyrics 100 ms earlier"), this,
                                      [this] { setTimingOffset(addTime(timingOffset, timingStep)); });
    laterTiming = timing->addAction(QStringLiteral("Show lyrics 100 ms later"), this,
                                    [this] { setTimingOffset(addTime(timingOffset, -timingStep)); });
    customTiming = timing->addAction(QStringLiteral("Enter custom offset…"), this, &DesktopLyrics::editTimingOffset);
    resetTiming = timing->addAction(QStringLiteral("Reset timing"), this, [this] { setTimingOffset(defaultTimingOffset()); });
    const auto applyDisplay = [this] {
        transition.invalidate();
        placement = {};
        refresh();
        placeOnDesktop();
        update();
    };
    controls.placement = menu->addMenu(QStringLiteral("Placement"));
    addChoices(*controls.placement,
               {{"Smart placement", Anchor::Smart}, {"Bottom center", Anchor::BottomCenter},
                {"Bottom left", Anchor::BottomLeft}, {"Bottom right", Anchor::BottomRight},
                {"Top center", Anchor::TopCenter}, {"Screen center", Anchor::MiddleCenter},
                {"Custom position", Anchor::Custom}},
               anchor, settings, QStringLiteral("DesktopLyrics/Placement"), this, applyDisplay);
    customPlacement = controls.placement->actions().last();
    controls.placement->addSeparator();
    controls.placement->addAction(QStringLiteral("Arrange on screen…"), this, &DesktopLyrics::arrangePlacement);
    controls.display = menu->addMenu(QStringLiteral("Monitor"));
    updateDisplays();
    const auto displaysChanged = [this] { QTimer::singleShot(0, this, [this] { updateDisplays(); }); };
    connect(qApp, &QGuiApplication::screenAdded, this, displaysChanged);
    connect(qApp, &QGuiApplication::screenRemoved, this, displaysChanged);
    connect(qApp, &QGuiApplication::primaryScreenChanged, this, displaysChanged);
    controls.style = menu->addMenu(QStringLiteral("Style"));
    addChoices(*controls.style,
               {{"Adaptive", Style::Adaptive}, {"Clean", Style::Clean}, {"Editorial", Style::Editorial},
                {"Compact", Style::Compact}},
               style, settings, QStringLiteral("DesktopLyrics/Style"), this, applyDisplay);
    controls.alignment = menu->addMenu(QStringLiteral("Text alignment"));
    addChoices(*controls.alignment, {{"Centered", TextAlignment::Center}, {"Start of line", TextAlignment::Leading}},
               textAlignment, settings, QStringLiteral("DesktopLyrics/TextAlignment"), this, [this] { update(); });
    controls.animation = menu->addMenu(QStringLiteral("Animation"));
    addChoices(*controls.animation,
               {{"Spring Karaoke", Motion::Spring}, {"Held Note Glow", Motion::HeldNote},
                {"Staggered Scroll", Motion::Staggered}, {"Soft Focus", Motion::SoftFocus},
                {"Editorial Tilt", Motion::EditorialTilt}, {"Compact Caption", Motion::Caption},
                {"Off", Motion::None}},
               motion, settings, QStringLiteral("DesktopLyrics/MotionPreset"), this, applyDisplay);
    updateTrackControls();
    updateLookupStatus();
}

void DesktopLyrics::setEnabledForAllSongs(bool showLyrics)
{
    if (enabled == showLyrics)
        return;
    enabled = showLyrics;
    settings.setValue(QStringLiteral("DesktopLyrics/Enabled"), enabled);
    if (controls.enabled)
        controls.enabled->setChecked(enabled);
    updateTrackControls();
    loadTrack();
}

static QString mutedSongKey(const QString &track)
{
    return QStringLiteral("DesktopLyrics/MutedSongs/") +
        QString::fromLatin1(QCryptographicHash::hash(track.toUtf8(), QCryptographicHash::Sha256).toHex());
}

bool DesktopLyrics::isCurrentSongDisabled() const
{
    return currentSongDisabled;
}

void DesktopLyrics::setCurrentSongDisabled(bool disabled)
{
    if (trackKey.isEmpty() || currentSongDisabled == disabled)
        return;
    currentSongDisabled = disabled;
    if (disabled)
        settings.setValue(mutedSongKey(trackKey), true);
    else
        settings.remove(mutedSongKey(trackKey));
    updateTrackControls();
    loadTrack();
}

void DesktopLyrics::setPluginEnabled(bool available)
{
    if (pluginEnabled == available)
        return;
    pluginEnabled = available;
    if (menuAction)
        menuAction->setVisible(available);
    if (!available && placementPreview)
        placementPreview->reject();
    updateTrackControls();
    loadTrack();
}

void DesktopLyrics::setPanelOcclusionProvider(std::function<LyricsOcclusion()> provider)
{
    panelOcclusion = std::move(provider);
}

QString DesktopLyrics::displayId(const QScreen &screen) const
{
    const auto name = screen.name().toCaseFolded();
    const auto monitor = monitorIdentities.value(name);
    return monitor.id.isEmpty() ? name : monitor.id;
}

QScreen *DesktopLyrics::selectedScreen() const
{
    if (!preferredDisplay.isEmpty() && preferredDisplay != QStringLiteral("@primary")) {
        for (auto *screen : QApplication::screens()) {
            if (displayId(*screen) == preferredDisplay)
                return screen;
        }
    }
    return QApplication::primaryScreen();
}

QPointF DesktopLyrics::customOrigin(const QScreen &screen) const
{
    return settings.value(QStringLiteral("DesktopLyrics/CustomPosition/") + displayId(screen),
                          QPointF(0.5, 1.0)).toPointF();
}

int DesktopLyrics::customSize(const QScreen &screen) const
{
    return qBound(minimumLyricsSize,
                  settings.value(QStringLiteral("DesktopLyrics/CustomSize/") + displayId(screen), 100).toInt(),
                  maximumLyricsSize);
}

LyricsPlacement DesktopLyrics::fixedPlacement(const QScreen &screen) const
{
    const auto workArea = screen.availableGeometry();
    auto candidate = fitLyrics(workArea, {}, {}, motion == Motion::Caption || style == Style::Compact);
    if (candidate.bounds.isEmpty())
        return candidate;
    if (anchor == Anchor::BottomLeft)
        candidate.bounds.moveLeft(workArea.left() + 16);
    else if (anchor == Anchor::BottomRight)
        candidate.bounds.moveRight(workArea.right() - 16);
    else if (anchor == Anchor::TopCenter)
        candidate.bounds.moveTop(workArea.top() + 20);
    else if (anchor == Anchor::MiddleCenter)
        candidate.bounds.moveCenter(workArea.center());
    else if (anchor == Anchor::Custom) {
        const auto area = placementArea(screen);
        const auto base = candidate.bounds.size();
        const auto size = sizedLyricsBox(base, area.size(), customSize(screen));
        candidate.bounds.setSize(size);
        candidate.scale = qreal(size.width()) / base.width();
        const auto travel = area.size() - candidate.bounds.size();
        const auto origin = customOrigin(screen);
        candidate.bounds.moveTopLeft(area.topLeft() + QPoint(
            qRound(qBound(0.0, origin.x(), 1.0) * travel.width()),
            qRound(qBound(0.0, origin.y(), 1.0) * travel.height())));
    }
    return candidate;
}

void DesktopLyrics::arrangePlacement()
{
    if (placementPreview) {
        placementPreview->raise();
        placementPreview->activateWindow();
        return;
    }
    auto *screen = selectedScreen();
    if (!screen)
        return;
    const auto base = fitLyrics(screen->availableGeometry(), {}, {}, motion == Motion::Caption || style == Style::Compact);
    if (base.bounds.isEmpty())
        return;
    const auto id = displayId(*screen);
    auto *preview = new PlacementPreview(placementArea(*screen), base.bounds.size(), customSize(*screen), base.compact);
    placementPreview = preview;
    preview->winId();
    preview->windowHandle()->setScreen(screen);
    if (anchor == Anchor::Custom)
        preview->placeAtOrigin(customOrigin(*screen));
    else if (usesSmartPlacement() && placementScreen == screen->name() && !placement.bounds.isEmpty())
        preview->placeAt(placement.bounds.topLeft());
    else
        preview->placeAt(fixedPlacement(*screen).bounds.topLeft());
    connect(screen, &QScreen::availableGeometryChanged, preview, &QDialog::reject);
    connect(screen, &QObject::destroyed, preview, &QDialog::reject);
    connect(preview, &QDialog::finished, this, [this, preview, id](int result) {
        placementPreview.clear();
        if (result == QDialog::Accepted) {
            settings.setValue(QStringLiteral("DesktopLyrics/CustomPosition/") + id, preview->origin());
            settings.setValue(QStringLiteral("DesktopLyrics/CustomSize/") + id, preview->lyricsSize());
            customPlacement->trigger();
        } else {
            placeOnDesktop();
        }
    });
    hide();
    preview->show();
    preview->activateWindow();
}

void DesktopLyrics::updateDisplays()
{
    auto *menu = controls.display;
    menu->clear();
    delete menu->findChild<QActionGroup *>(QString(), Qt::FindDirectChildrenOnly);
    monitorIdentities = connectedMonitorIdentities();
    auto *group = new QActionGroup(menu);
    const auto add = [&](const QString &name, const QString &id) {
        auto *action = group->addAction(menu->addAction(name));
        action->setCheckable(true);
        action->setChecked(id == preferredDisplay);
        connect(action, &QAction::triggered, this, [this, id] {
            if (placementPreview)
                placementPreview->reject();
            preferredDisplay = id;
            settings.setValue(QStringLiteral("DesktopLyrics/Display"), id);
            placement = {};
            placeOnDesktop();
            updateLookupStatus();
        });
    };
    add(QStringLiteral("Automatic"), {});
    add(QStringLiteral("Primary monitor"), QStringLiteral("@primary"));
    const auto screens = QApplication::screens();
    for (qsizetype index = 0; index < screens.size(); ++index) {
        const auto *screen = screens[index];
        auto name = monitorIdentities.value(screen->name().toCaseFolded()).name.trimmed();
        if (name.isEmpty())
            name = screen->model().trimmed();
        const auto number = QStringLiteral("Monitor %1").arg(index + 1);
        add(name.isEmpty() ? number : QStringLiteral("%1 · %2").arg(number, name), displayId(*screen));
    }
    if (!group->checkedAction())
        add(QStringLiteral("Selected monitor is disconnected"), preferredDisplay);
    placeOnDesktop();
}

void DesktopLyrics::updateTrackControls()
{
    if (!controls.timing)
        return;
    const bool hasTrack = !trackKey.isEmpty();
    timingStatus->setText(!hasTrack ? QStringLiteral("No active song")
        : timingOffset == 0 ? QStringLiteral("Original timing")
        : timingOffset > 0 ? QStringLiteral("%1 ms earlier").arg(timingOffset)
                           : QStringLiteral("%1 ms later").arg(quint64(0) - quint64(timingOffset)));
    controls.import->setEnabled(hasTrack);
    controls.retry->setEnabled(pluginEnabled && enabled && !currentSongDisabled && online && hasTrack);
    controls.timing->setEnabled(hasTrack);
    earlierTiming->setEnabled(hasTrack && timingOffset < maximumOffset);
    laterTiming->setEnabled(hasTrack && timingOffset > minimumOffset);
    customTiming->setEnabled(hasTrack);
    resetTiming->setEnabled(hasTrack && timingOffset != defaultTimingOffset());
}

void DesktopLyrics::setPlayback(const Playback &value)
{
    const bool durationAvailable = playback.duration <= 0 && value.duration > 0;
    const bool sourceChanged = playback.sourceId != value.sourceId;
    const bool clockReset = sourceChanged || playback.identity != value.identity;
    playback = value;
    // Apple Music for Windows can put “artist — album” in Artist and leave AlbumTitle empty.
    if (playback.album.trimmed().isEmpty() && playback.sourceId.contains(QStringLiteral("AppleMusic"), Qt::CaseInsensitive)) {
        constexpr QStringView separator = u" — ";
        const auto split = playback.artist.lastIndexOf(separator);
        if (split > 0) {
            const auto artist = playback.artist.left(split).trimmed();
            const auto album = playback.artist.mid(split + separator.size()).trimmed();
            if (!artist.isEmpty() && !album.isEmpty()) {
                playback.artist = artist;
                playback.album = album;
            }
        }
    }
    const QString key = playback.title.trimmed().isEmpty()
        ? QString()
        : QStringList{playback.title.trimmed(), playback.artist.trimmed(), playback.album.trimmed()}
              .join(QChar(0x1f)).toCaseFolded();
    const bool trackChanged = std::exchange(trackKey, key) != key;
    if (trackChanged)
        currentSongDisabled = !key.isEmpty() && settings.value(mutedSongKey(key), false).toBool();
    const auto deliveryDelay = value.observedAt > 0
        ? qBound(qint64(0), QDateTime::currentMSecsSinceEpoch() - value.observedAt, qint64(1500)) : 0;
    playhead.observe(value, playheadClock.elapsed(), deliveryDelay, clockReset || trackChanged);
    if (trackChanged || clockReset) {
        timingOffset = key.isEmpty() ? 0 :
            settings.value(timingKey(), defaultTimingOffset()).toLongLong();
        updateTrackControls();
    }
    if (trackChanged || clockReset) {
        loadTrack();
    } else if (durationAvailable && lookupFeedback == LookupFeedback::Missing) {
        recentMisses.remove(trackKey);
        loadTrack();
    } else {
        refresh();
    }
}

double DesktopLyrics::Playhead::estimate(qint64 now) const
{
    const auto until = holdAt < 0 ? now : qMin(now, holdAt);
    return qMax(0.0, anchorPosition + qMax<qint64>(0, until - anchorTime) * speed);
}

void DesktopLyrics::Playhead::observe(const Playback &sample, qint64 now, qint64 deliveryDelay, bool reset)
{
    const double rate = sample.playing && sample.observedAt > 0 && std::isfinite(sample.rate) ? sample.rate : 0.0;
    const auto raw = qMax<qint64>(0, sample.position);
    const double measured = qMax(0.0, raw + deliveryDelay * rate);
    const double predicted = estimate(now);
    const bool paused = rate <= 0;
    const bool wasPaused = reportedRate <= 0;
    // A pause and its following resume can repeat the same rounded second. Keep
    // the fractional position until the player reports an actual change.
    const bool keepPosition = !reset && sampleStamp > 0 && sample.observedAt > 0 && (paused || wasPaused)
        && raw == reportedPosition && raw % 1000 == 0 && predicted > measured
        && predicted - raw <= repeatedSampleLead;
    reset |= sampleStamp <= 0 || sample.observedAt <= 0 || paused || wasPaused;
    if (!reset && sample.observedAt == sampleStamp && raw == reportedPosition && rate == reportedRate)
        return;

    if (!reset && now < seekGraceUntil && qAbs(measured - predicted) > 750)
        return;
    seekGraceUntil = 0;
    sampleStamp = sample.observedAt;
    if (!reset && raw == reportedPosition && rate == reportedRate) {
        // A rounded scrubber value can repeat for a full second. Keep interpolating from the last advance.
        // Bound prediction if the player stalls without reporting a pause.
        if (holdAt < 0)
            holdAt = qMax(now, lastAdvance + qRound64(repeatedSampleLead / qMax(0.25, rate)));
        return;
    }

    const double drift = measured - predicted;
    const bool discontinuity = reset || qAbs(drift) > seekThreshold;
    const bool firstSecondBoundary = awaitingFirstAdvance && raw > reportedPosition &&
        raw % 1000 == 0 && reportedPosition % 1000 == 0 && drift > 0;
    anchorPosition = (discontinuity || firstSecondBoundary) && !keepPosition ? measured : predicted;
    anchorTime = lastAdvance = now;
    holdAt = -1;
    reportedPosition = raw;
    reportedRate = rate;
    awaitingFirstAdvance = discontinuity && !keepPosition;

    // Correct small errors with speed so a word never moves backwards during normal playback.
    const double error = keepPosition ? 0 : measured - anchorPosition;
    const double correctionLimit = qAbs(rate) * .2;
    speed = rate + (qAbs(error) < 30 ? 0.0 : qBound(-correctionLimit, error / 1600.0, correctionLimit));
}

void DesktopLyrics::Playhead::seekTo(qint64 position, qint64 now)
{
    anchorPosition = position;
    anchorTime = lastAdvance = now;
    speed = reportedRate;
    holdAt = -1;
    awaitingFirstAdvance = false;
    seekGraceUntil = now + seekGracePeriod;
}

void DesktopLyrics::acknowledgeSeek(const QString &identity, qint64 target, bool accepted)
{
    if (!accepted || trackKey.isEmpty() || playback.identity != identity)
        return;
    const auto clampedTarget = playback.duration > 0 ? qBound<qint64>(0, target, playback.duration) : qMax<qint64>(0, target);
    playhead.seekTo(clampedTarget, playheadClock.elapsed());
    refresh();
}

QString DesktopLyrics::timingKey() const
{
    const auto hash = QCryptographicHash::hash(trackKey.toUtf8(), QCryptographicHash::Sha256).toHex();
    return QStringLiteral("DesktopLyrics/Timing/") + QString::fromLatin1(hash);
}

int DesktopLyrics::defaultTimingOffset() const
{
    // Apple Music's reported playhead can lag the audible track.
    return playback.sourceId.contains(QStringLiteral("AppleMusicWin"), Qt::CaseInsensitive) ? 1200 : 0;
}

void DesktopLyrics::setTimingOffset(qint64 milliseconds)
{
    if (trackKey.isEmpty())
        return;
    timingOffset = milliseconds;
    if (timingOffset == defaultTimingOffset())
        settings.remove(timingKey());
    else
        settings.setValue(timingKey(), timingOffset);
    updateTrackControls();
    refresh();
}

void DesktopLyrics::editTimingOffset()
{
    if (trackKey.isEmpty())
        return;
    const auto editingTrack = trackKey;
    auto *dialog = new QInputDialog;
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowTitle(QStringLiteral("Lyrics timing"));
    dialog->setLabelText(QStringLiteral("Offset in milliseconds. Positive shows lyrics earlier, negative shows them later."));
    dialog->setTextValue(QString::number(timingOffset));
    connect(dialog, &QInputDialog::textValueSelected, this, [this, editingTrack](const QString &text) {
        if (trackKey != editingTrack)
            return;
        bool valid = false;
        const auto value = text.trimmed().toLongLong(&valid);
        if (valid)
            setTimingOffset(value);
        else
            QMessageBox::information(nullptr, QStringLiteral("Lyrics timing"), QStringLiteral("Enter a whole number of milliseconds."));
    });
    dialog->show();
}

QVector<DesktopLyrics::Line> DesktopLyrics::parseLrc(const QString &contents)
{
    static const QRegularExpression timestamp(QStringLiteral(R"(\[(\d{1,3}):([0-5]\d)(?:[.:](\d{1,3}))?\])"));
    static const QRegularExpression wordTime(QStringLiteral(R"(<(\d{1,3}):([0-5]\d)(?:[.:](\d{1,3}))?>)"));
    static const QRegularExpression offsetTag(QStringLiteral(R"(\[offset:([+-]?\d+)\])"),
                                               QRegularExpression::CaseInsensitiveOption);
    QVector<Line> result;
    const auto offset = offsetTag.match(contents).captured(1).toInt();
    for (auto line : QStringView(contents).split(u'\n')) {
        line = line.trimmed();
        QVector<qint64> times;
        qsizetype end = 0;
        auto matches = timestamp.globalMatchView(line);
        while (matches.hasNext() && times.size() < 32) {
            auto match = matches.next();
            if (match.capturedStart() != end)
                break;
            end = match.capturedEnd();
            times << lrcTime(match);
        }
        if (times.isEmpty())
            continue;
        const auto body = line.sliced(end).trimmed();
        if (body.size() > maxLineLength || result.size() + times.size() > maxLyricLines)
            return {};
        auto wordMatches = wordTime.globalMatchView(body);
        auto tag = wordMatches.hasNext() ? wordMatches.next() : QRegularExpressionMatch();
        QString text = tag.hasMatch() ? body.first(tag.capturedStart()).toString() : body.toString();
        QVector<Word> words;
        qint64 vocalEnd = -1;
        while (tag.hasMatch()) {
            const auto next = wordMatches.hasNext() ? wordMatches.next() : QRegularExpressionMatch();
            const auto last = next.hasMatch() ? next.capturedStart() : body.size();
            const auto part = body.sliced(tag.capturedEnd(), last - tag.capturedEnd());
            const auto token = part.trimmed();
            const auto begin = lrcTime(tag);
            const auto finish = next.hasMatch() ? lrcTime(next) : begin + 650;
            if (!token.isEmpty() && finish > begin)
                words.push_back({int(text.size() + part.indexOf(token)), int(token.size()), begin, finish});
            if (token.isEmpty() && !next.hasMatch() && !words.isEmpty())
                vocalEnd = begin;
            text += part;
            tag = next;
        }
        for (const auto time : times) {
            auto shiftedWords = words;
            const auto shift = time - times.first() - offset;
            for (auto &word : shiftedWords) {
                word.begin = qMax<qint64>(0, word.begin + shift);
                word.end = qMax(word.begin, word.end + shift);
            }
            result.push_back({qMax<qint64>(0, time - offset), text, std::move(shiftedWords),
                              vocalEnd < 0 ? -1 : qMax<qint64>(0, vocalEnd + shift)});
        }
    }
    return prepareTimeline(std::move(result));
}

QVector<DesktopLyrics::Line> DesktopLyrics::parseTtml(const QByteArray &contents)
{
    QXmlStreamReader reader(contents);
    QVector<Line> result;
    QVector<std::pair<int, Word>> spans;
    Line line{-1, {}, {}};
    int depth = 0;
    int paragraph = 0;
    int skipped = 0;
    while (!reader.atEnd()) {
        reader.readNext();
        if (reader.isDTD())
            return {};
        if (reader.isStartElement()) {
            ++depth;
            const auto attrs = reader.attributes();
            if (reader.name() == u"p" && !paragraph) {
                paragraph = depth;
                line = {ttmlTime(attrs.value(u"begin")), {}, {}, ttmlTime(attrs.value(u"end"))};
            } else if (paragraph && !skipped) {
                const auto role = attrs.value(u"http://www.w3.org/ns/ttml#metadata", u"role");
                if (role == u"x-bg" || role == u"x-translation" || role == u"x-roman")
                    skipped = depth;
                else if (reader.name() == u"span") {
                    const auto start = ttmlTime(attrs.value(u"begin"));
                    const auto end = ttmlTime(attrs.value(u"end"));
                    if (start >= 0 && end > start)
                        spans.push_back({depth, {int(line.text.size()), 0, start, end}});
                } else if (reader.name() == u"br" && !line.text.endsWith(u' '))
                    line.text += u' ';
            }
        } else if (reader.isCharacters() && paragraph && !skipped) {
            if (line.text.size() + reader.text().size() > maxLineLength)
                return {};
            for (const auto character : reader.text()) {
                if (!character.isSpace())
                    line.text += character;
                else if (!line.text.isEmpty() && !line.text.endsWith(u' '))
                    line.text += u' ';
            }
        } else if (reader.isEndElement()) {
            if (depth == skipped)
                skipped = 0;
            if (!spans.isEmpty() && spans.last().first == depth) {
                auto word = spans.takeLast().second;
                auto last = line.text.size();
                while (word.start < last && line.text[word.start].isSpace())
                    ++word.start;
                while (last > word.start && line.text[last - 1].isSpace())
                    --last;
                word.length = int(last - word.start);
                // Inner spans close first. A phrase enclosing timed syllables must
                // not paint a second, slower highlight over those same glyphs.
                const bool hasTimedChild = !line.words.isEmpty() && line.words.last().start >= word.start;
                if (word.length > 0 && !hasTimedChild)
                    line.words.push_back(word);
            }
            if (depth == paragraph) {
                paragraph = 0;
                line.text = line.text.trimmed();
                std::stable_sort(line.words.begin(), line.words.end(), [](const Word &a, const Word &b) {
                    return a.begin < b.begin;
                });
                if (line.time < 0 && !line.words.isEmpty())
                    line.time = line.words.first().begin;
                if (!line.words.isEmpty()) {
                    // A paragraph can stay open through silence after its last timed word.
                    QBitArray timedCharacters(line.text.size());
                    qint64 vocalEnd = -1;
                    for (const auto &word : line.words) {
                        const auto end = qMin<qsizetype>(line.text.size(), word.start + word.length);
                        if (word.start < end)
                            timedCharacters.fill(true, word.start, end);
                        vocalEnd = qMax(vocalEnd, word.end);
                        if (word.start + word.length == line.text.size())
                            line.end = qMax(line.end, word.end);
                    }
                    bool fullyTimed = true;
                    for (qsizetype i = 0; i < line.text.size(); ++i) {
                        if (line.text[i].isLetterOrNumber() && !timedCharacters.testBit(i)) {
                            fullyTimed = false;
                            break;
                        }
                    }
                    if (fullyTimed)
                        line.end = vocalEnd;
                }
                if (line.time >= 0) {
                    if (result.size() >= maxLyricLines)
                        return {};
                    result.push_back(std::move(line));
                }
            }
            --depth;
        }
    }
    return reader.hasError() ? QVector<Line>{} : prepareTimeline(std::move(result));
}

QVector<DesktopLyrics::Line> DesktopLyrics::parseLyricsfile(const QByteArray &contents)
{
    if (contents.isEmpty() || contents.size() > maxLyricsBytes)
        return {};

    yaml_parser_t parser{};
    if (!yaml_parser_initialize(&parser))
        return {};
    yaml_parser_set_input_string(&parser, reinterpret_cast<const unsigned char *>(contents.constData()), contents.size());
    yaml_document_t document{};
    const bool loaded = yaml_parser_load(&parser, &document);
    yaml_parser_delete(&parser);
    if (!loaded)
        return {};

    const std::unique_ptr<yaml_document_t, decltype(&yaml_document_delete)> cleanup(&document, yaml_document_delete);
    const auto scalar = [](const yaml_node_t *node) -> QByteArrayView {
        if (!node || node->type != YAML_SCALAR_NODE)
            return {};
        return {reinterpret_cast<const char *>(node->data.scalar.value), qsizetype(node->data.scalar.length)};
    };
    const auto field = [&](const yaml_node_t *node, QByteArrayView name) -> yaml_node_t * {
        if (!node || node->type != YAML_MAPPING_NODE)
            return nullptr;
        for (auto pair = node->data.mapping.pairs.start; pair != node->data.mapping.pairs.top; ++pair) {
            if (scalar(yaml_document_get_node(&document, pair->key)) == name)
                return yaml_document_get_node(&document, pair->value);
        }
        return nullptr;
    };
    const auto time = [&](const yaml_node_t *node, QByteArrayView name) {
        bool ok = false;
        const auto value = scalar(field(node, name)).toLongLong(&ok);
        return ok && value >= 0 && value < 86400000 ? value : qint64(-1);
    };

    const auto *entries = field(yaml_document_get_root_node(&document), "lines");
    if (!entries || entries->type != YAML_SEQUENCE_NODE
        || entries->data.sequence.items.top - entries->data.sequence.items.start > maxLyricLines)
        return {};

    QVector<Line> result;
    bool wordTimed = false;
    for (auto entry = entries->data.sequence.items.start; entry != entries->data.sequence.items.top; ++entry) {
        const auto *record = yaml_document_get_node(&document, *entry);
        const auto rawText = scalar(field(record, "text"));
        const auto start = time(record, "start_ms");
        if (rawText.isNull() || start < 0 || rawText.size() > maxLineLength * 4)
            continue;
        Line line{start, QString::fromUtf8(rawText), {}, time(record, "end_ms")};
        if (line.text.size() > maxLineLength)
            continue;

        const auto *words = field(record, "words");
        if (words && words->type == YAML_SEQUENCE_NODE
            && words->data.sequence.items.top - words->data.sequence.items.start <= maxLineLength) {
            qsizetype cursor = 0;
            for (auto entryWord = words->data.sequence.items.start; entryWord != words->data.sequence.items.top; ++entryWord) {
                const auto *word = yaml_document_get_node(&document, *entryWord);
                const auto tokenText = scalar(field(word, "text"));
                if (tokenText.size() > maxLineLength * 4)
                    continue;
                const auto token = QString::fromUtf8(tokenText).trimmed();
                if (token.isEmpty())
                    continue;
                const auto begin = time(word, "start_ms");
                auto end = time(word, "end_ms");
                if (end < 0 && entryWord + 1 != words->data.sequence.items.top)
                    end = time(yaml_document_get_node(&document, *(entryWord + 1)), "start_ms");
                if (end < 0)
                    end = line.end;
                const auto match = line.text.indexOf(token, cursor);
                if (match < 0)
                    continue;
                cursor = match + token.size();
                if (begin >= 0 && end > begin) {
                    line.words.push_back({int(match), int(token.size()), begin, end});
                    if (cursor == line.text.size())
                        line.end = qMax(line.end, end);
                }
            }
        }
        wordTimed |= !line.words.isEmpty();
        result.push_back(std::move(line));
    }
    if (!wordTimed)
        return {};
    return prepareTimeline(std::move(result));
}

QVector<DesktopLyrics::Line> DesktopLyrics::prepareTimeline(QVector<Line> lines)
{
    static const QRegularExpression instrumental(QStringLiteral(
        R"(^(?:[♪♫♬♩.…\s]+|[\[(]\s*(?:instrumental(?: (?:break|intro|interlude))?|music|intro|interlude|outro|no vocals)\s*[\])])$)"),
        QRegularExpression::CaseInsensitiveOption);
    bool hasVocals = false;
    for (auto &line : lines) {
        const auto text = line.text.trimmed();
        if (text.isEmpty() || instrumental.match(text).hasMatch()) {
            line.text.clear();
            line.words.clear();
            continue;
        }
        hasVocals = true;
        if (line.words.isEmpty())
            continue;
        const auto isHyphen = [](QChar c) {
            return c == u'-' || c == u'\u2010' || c == u'\u2011';
        };
        const auto isWordCharacter = [](QChar c) { return c.isLetterOrNumber() || c.isMark(); };
        QList<int> wordStarts;
        wordStarts.reserve(line.words.size());
        for (const auto &word : std::as_const(line.words))
            wordStarts.append(word.start);
        std::sort(wordStarts.begin(), wordStarts.end());
        // Some sources time only the first part of a compound. Keep the joined
        // suffix lit with that part unless it already has its own cue.
        for (auto &word : line.words) {
            int end = word.start + word.length;
            const auto next = std::upper_bound(wordStarts.cbegin(), wordStarts.cend(), word.start);
            const int limit = next == wordStarts.cend() ? line.text.size() : *next;
            if (word.length <= 0 || end >= limit)
                continue;
            if (isHyphen(line.text[end - 1])) {
                while (end < limit && isWordCharacter(line.text[end]))
                    ++end;
            }
            while (end < limit && isHyphen(line.text[end]) &&
                   end + 1 < line.text.size() && isWordCharacter(line.text[end + 1])) {
                ++end;
                while (end < limit && isWordCharacter(line.text[end]))
                    ++end;
            }
            word.length = end - word.start;
        }
        const auto first = std::min_element(line.words.cbegin(), line.words.cend(), [](const Word &a, const Word &b) {
            return a.start == b.start ? a.begin < b.begin : a.start < b.start;
        });
        const auto prefix = QStringView(line.text).left(first->start);
        // A timed paragraph can start before its first word. Keep an untimed, sung prefix if present.
        if (std::none_of(prefix.begin(), prefix.end(), [](QChar character) { return character.isLetterOrNumber(); }))
            line.time = qMax(line.time, first->begin);

        // A source can time only selected words in a paragraph. Fill the missing
        // text between its known cues so it can light up and stay lit as well.
        std::stable_sort(line.words.begin(), line.words.end(), [](const Word &a, const Word &b) {
            return a.start < b.start;
        });
        QVector<Word> inferred;
        const auto addUntimed = [&](int start, int end, qint64 begin, qint64 finish) {
            const auto text = QStringView(line.text).mid(start, end - start);
            if (std::any_of(text.begin(), text.end(), isWordCharacter))
                inferred.append({start, end - start, begin, qMax(begin, finish)});
        };
        int covered = 0;
        qint64 lastEnd = line.time;
        for (const auto &word : std::as_const(line.words)) {
            if (word.start > covered)
                addUntimed(covered, word.start, qMin(lastEnd, word.begin), word.begin);
            covered = qMax(covered, word.start + word.length);
            lastEnd = qMax(lastEnd, word.end);
        }
        if (covered < line.text.size())
            addUntimed(covered, int(line.text.size()), lastEnd, line.end > lastEnd ? line.end : lastEnd);
        line.words.append(inferred);
        std::stable_sort(line.words.begin(), line.words.end(), [](const Word &a, const Word &b) {
            return a.start < b.start;
        });
    }
    if (!hasVocals)
        return {};
    std::stable_sort(lines.begin(), lines.end(), [](const Line &a, const Line &b) {
        return a.time == b.time ? a.text.isEmpty() && !b.text.isEmpty() : a.time < b.time;
    });
    // Backing vocals can have earlier timestamps than the words before them.
    // Keep the sweep in reading order and reserve a short finish for late tails
    // that would otherwise still be grey when the next cue replaces this row.
    for (qsizetype i = 0; i < lines.size(); ++i) {
        auto &line = lines[i];
        if (line.words.isEmpty())
            continue;
        const auto next = i + 1 < lines.size() ? lines[i + 1].time : qint64(-1);
        auto deadline = next > line.time ? next : line.end;
        if (deadline > line.time) {
            const auto slot = qMin<qint64>(80, (deadline - line.time) / (line.words.size() * 2 + 1));
            for (auto it = line.words.rbegin(); it != line.words.rend(); ++it) {
                it->end = qMin(it->end, deadline);
                if (it->begin >= deadline)
                    it->begin = deadline - slot;
                deadline -= slot;
            }
        }
        auto earliest = line.time;
        for (auto &word : line.words) {
            word.begin = qMax(word.begin, earliest);
            word.end = qMax(word.begin, word.end);
            earliest = word.begin;
        }
    }
    return lines;
}

QVector<DesktopLyrics::InstrumentalGap> DesktopLyrics::instrumentalGaps(const QVector<Line> &lines)
{
    QVector<InstrumentalGap> result;
    qint64 possibleStart = 0;
    qint64 latestVocalEnd = 0;
    qint64 openingCueAt = -1;
    bool foundVocal = false;
    for (const auto &line : lines) {
        if (line.text.isEmpty()) {
            if (possibleStart < 0)
                possibleStart = line.time;
            continue;
        }
        const auto start = qMax(possibleStart, latestVocalEnd);
        if (!foundVocal) {
            foundVocal = true;
            openingCueAt = line.time;
            if (line.time >= minimumIntroCountdown)
                result.push_back({0, line.time});
        } else {
            const auto rest = line.time - start;
            const auto openingDuration = start - openingCueAt;
            // Keep the countdown through short opening cues separated from the verse by a timed rest.
            if (possibleStart >= 0 && openingCueAt >= 0 && openingCueAt <= latestOpeningCue && openingDuration > 0 &&
                openingDuration <= maximumOpeningCue && rest >= minimumOpeningRest) {
                if (result.isEmpty())
                    result.push_back({0, line.time});
                else
                    result.first().end = line.time;
                openingCueAt = line.time;
            } else {
                openingCueAt = -1;
                if (possibleStart >= 0 && rest >= minimumInstrumentalGap)
                    result.push_back({start, line.time});
            }
        }

        // A line's start alone tells us nothing about when its singer stopped.
        possibleStart = line.end > line.time ? line.end : -1;
        if (possibleStart >= 0)
            latestVocalEnd = qMax(latestVocalEnd, possibleStart);
    }
    return result;
}

int DesktopLyrics::gapAt(qint64 time) const
{
    const auto next = std::upper_bound(gaps.cbegin(), gaps.cend(), time,
                                      [](qint64 at, const InstrumentalGap &gap) { return at < gap.start; });
    if (next == gaps.cbegin() || time >= (next - 1)->end)
        return -1;
    return int(next - gaps.cbegin()) - 1;
}

void DesktopLyrics::importLyrics()
{
    const auto key = trackKey;
    const auto title = playback.title;
    const auto path = QFileDialog::getOpenFileName(nullptr, QStringLiteral("Timed lyrics for %1").arg(title),
        QString(), QStringLiteral("Timed lyrics (*.lrc *.ttml)"));
    if (path.isEmpty())
        return;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly) || file.size() > maxLyricsBytes) {
        QMessageBox::warning(nullptr, QStringLiteral("Desktop lyrics"), QStringLiteral("Could not read this lyrics file."));
        return;
    }
    const auto bytes = file.read(maxLyricsBytes + 1);
    QVector<Line> parsed;
    if (bytes.size() <= maxLyricsBytes)
        parsed = path.endsWith(QStringLiteral(".ttml"), Qt::CaseInsensitive)
            ? parseTtml(bytes) : parseLrc(QString::fromUtf8(bytes));
    if (parsed.isEmpty()) {
        QMessageBox::information(nullptr, QStringLiteral("Desktop lyrics"),
                                 QStringLiteral("Choose a timed LRC or TTML file."));
        return;
    }
    if (library.size() >= 24)
        library.erase(library.begin());
    library.insert(key, parsed);
    if (key == trackKey)
        loadTrack();
}

void DesktopLyrics::readPlainLyrics()
{
    if (plainLyrics.isEmpty())
        return;

    auto *reader = new QDialog(nullptr, Qt::Window);
    reader->setAttribute(Qt::WA_DeleteOnClose);
    reader->setWindowTitle(QStringLiteral("%1 · Unsynced lyrics").arg(playback.title));
    reader->resize(460, 560);
    auto *layout = new QVBoxLayout(reader);
    auto *text = new QPlainTextEdit(reader);
    text->setFont(uiFont(14));
    text->setReadOnly(true);
    text->setPlainText(plainLyrics);
    layout->addWidget(text);
    reader->show();
}

void DesktopLyrics::abortLookup()
{
    auto *previous = request.data();
    request.clear();
    response.clear();
    if (previous)
        previous->abort();
}

void DesktopLyrics::loadTrack()
{
    ++lookupRevision;
    abortLookup();
    lookupDeadline.stop();
    revealLyrics.stop();
    lookupHadError = false;
    lyricSource = LyricSource::Local;
    pendingPlainLyrics.clear();
    plainLyrics.clear();
    showingPlainLyrics = false;
    setLookupFeedback(LookupFeedback::Idle);
    transition.invalidate();
    lines = library.value(trackKey);
    if (online && lines.isEmpty()) {
        const auto cached = onlineLibrary.constFind(trackKey);
        if (cached != onlineLibrary.cend() && (backupSources || cached->source == LyricSource::Lrclib)) {
            lines = cached->lines;
            lyricSource = cached->source;
            if (!backupSources || cached->checkedBackupSources)
                plainLyrics = cached->plainText;
            else
                pendingPlainLyrics = cached->plainText;
        }
    }
    currentLine = -1;
    currentGap = -1;
    gaps = instrumentalGaps(lines);
    outgoingLine = -1;
    const bool ready = !lines.isEmpty() || !plainLyrics.isEmpty();
    if (pluginEnabled && enabled && !currentSongDisabled && ready)
        setLookupFeedback(LookupFeedback::Found);
    refresh();
    if (!pluginEnabled || !enabled || currentSongDisabled || !online || ready || trackKey.isEmpty())
        return;
    const auto metadata = searchableMetadata(playback);
    if (metadata.title.isEmpty() || (metadata.artist.isEmpty() && !metadata.browser)) {
        setLookupFeedback(LookupFeedback::Missing);
        return;
    }
    if (recentMisses.value(trackKey) > QDateTime::currentMSecsSinceEpoch()) {
        setLookupFeedback(LookupFeedback::Missing);
        return;
    }
    startLookup(!metadata.browser ? LookupStage::Exact : metadata.artist.isEmpty()
                ? LookupStage::SearchTitle : LookupStage::Search);
}

QVector<DesktopLyrics::Line> DesktopLyrics::decodeRecord(const QJsonObject &record) const
{
    if (record.value(QStringLiteral("hasWordSync")).toBool()) {
        auto timed = parseLyricsfile(record.value(QStringLiteral("lyricsfile")).toString().toUtf8());
        if (usableTimeline(timed))
            return timed;
    }
    return parseLrc(record.value(QStringLiteral("syncedLyrics")).toString());
}

bool DesktopLyrics::usableTimeline(const QVector<Line> &candidate) const
{
    return !candidate.isEmpty() && (playback.duration <= 0 ||
        (candidate.first().time < playback.duration && candidate.last().time <= playback.duration + 4000));
}

void DesktopLyrics::setLookupFeedback(LookupFeedback feedback)
{
    if (lookupFeedback == feedback)
        return;
    lookupFeedback = feedback;
    emit lookupFeedbackChanged(feedback);
}

void DesktopLyrics::finishLookup(LookupFeedback feedback)
{
    if (lookupFeedback == LookupFeedback::Searching && lookupElapsed.elapsed() < 380) {
        QTimer::singleShot(int(qMax<qint64>(1, 380 - lookupElapsed.elapsed())), this,
                           [this, feedback, revision = lookupRevision] {
            if (revision == lookupRevision)
                finishLookup(feedback);
        });
        return;
    }
    lookupDeadline.stop();
    lookupHadError |= feedback == LookupFeedback::Error;
    if (feedback != LookupFeedback::Found && !pendingPlainLyrics.isEmpty()) {
        plainLyrics = std::move(pendingPlainLyrics);
        lyricSource = LyricSource::Lrclib;
        feedback = LookupFeedback::Found;
    }
    pendingPlainLyrics.clear();
    if (feedback == LookupFeedback::Found) {
        gaps = instrumentalGaps(lines);
        if (!lines.isEmpty() || !lookupHadError) {
            if (onlineLibrary.size() >= 24)
                onlineLibrary.erase(onlineLibrary.begin());
            onlineLibrary.insert(trackKey, {lines, lyricSource, plainLyrics, backupSources});
        }
        if (playback.playing)
            revealLyrics.start(resultDurationMs);
    } else if (feedback == LookupFeedback::Missing && !lookupHadError) {
        if (recentMisses.size() >= 32)
            recentMisses.erase(recentMisses.begin());
        recentMisses.insert(trackKey, QDateTime::currentMSecsSinceEpoch() + 120000);
    }
    setLookupFeedback(feedback);
    refresh();
}

void DesktopLyrics::startLookup(LookupStage stage, qint64 appleId)
{
    if (lookupFeedback != LookupFeedback::Searching) {
        lookupElapsed.start();
        lookupDeadline.start();
    }
    const auto remaining = lookupBudget - lookupElapsed.elapsed();
    if (remaining <= 0) {
        finishLookup(LookupFeedback::Error);
        return;
    }

    const auto match = searchableMetadata(playback, stage != LookupStage::SearchTitle);
    QUrl url;
    QUrlQuery query;
    const auto add = [&](const QString &key, const QString &value) {
        query.addQueryItem(key, QString::fromLatin1(QUrl::toPercentEncoding(value.trimmed())));
    };
    int timeout = 4500;
    switch (stage) {
    case LookupStage::Exact:
    case LookupStage::Search:
    case LookupStage::SearchTitle: {
        const bool exact = stage == LookupStage::Exact;
        url.setUrl(exact ? QStringLiteral("https://lrclib.net/api/get") : QStringLiteral("https://lrclib.net/api/search"));
        add(QStringLiteral("track_name"), exact ? playback.title : match.title);
        if (stage != LookupStage::SearchTitle)
            add(QStringLiteral("artist_name"), exact ? playback.artist : match.artist);
        if (exact && !playback.album.trimmed().isEmpty())
            add(QStringLiteral("album_name"), playback.album);
        if (exact && playback.duration > 0 && playback.duration <= 3600000)
            add(QStringLiteral("duration"), QString::number(qRound64(playback.duration / 1000.0)));
        break;
    }
    case LookupStage::LyricsPlus:
        url.setUrl(QStringLiteral("https://lyricsplus.prjktla.my.id/v1/ttml/get"));
        add(QStringLiteral("title"), match.title);
        add(QStringLiteral("artist"), match.artist);
        if (playback.duration > 0)
            add(QStringLiteral("duration"), QString::number(playback.duration / 1000.0, 'f', 3));
        break;
    case LookupStage::AppleCatalog:
        url.setUrl(QStringLiteral("https://itunes.apple.com/search"));
        add(QStringLiteral("term"), match.title + u' ' + match.artist);
        add(QStringLiteral("entity"), QStringLiteral("song"));
        add(QStringLiteral("country"), QStringLiteral("US"));
        add(QStringLiteral("limit"), QStringLiteral("20"));
        timeout = 3500;
        break;
    case LookupStage::Zarz:
        url.setUrl(QStringLiteral("https://api.zarz.moe/apple-music/lyrics"));
        add(QStringLiteral("id"), QString::number(appleId));
        add(QStringLiteral("v"), QStringLiteral("1"));
        break;
    }
    url.setQuery(query);
    QNetworkRequest lookup(url);
    lookup.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("WinLook/%1").arg(qApp->applicationVersion()));
    lookup.setAttribute(QNetworkRequest::RedirectPolicyAttribute, QNetworkRequest::SameOriginRedirectPolicy);
    lookup.setTransferTimeout(int(qMin<qint64>(remaining, timeout)));
    const auto limit = stage == LookupStage::Search || stage == LookupStage::SearchTitle
        ? maxSearchBytes : maxLyricsBytes;
    auto *reply = network.get(lookup);
    request = reply;
    setLookupFeedback(LookupFeedback::Searching);
    updateLookupStatus();
    connect(reply, &QIODevice::readyRead, this, [this, reply, stage, limit] {
        if (request != reply)
            return;
        response += reply->read(limit + 1 - response.size());
        if (response.size() > limit) {
            abortLookup();
            continueLookup(stage, true);
        }
    });
    connect(reply, &QNetworkReply::finished, this, [this, reply, stage, limit] {
        reply->deleteLater();
        if (request != reply)
            return;
        request.clear();
        const auto error = reply->error();
        if (error != QNetworkReply::NoError) {
            response.clear();
            continueLookup(stage, error != QNetworkReply::ContentNotFoundError);
            return;
        }
        response += reply->read(limit + 1 - response.size());
        const auto payload = std::exchange(response, QByteArray());
        if (payload.size() > limit)
            continueLookup(stage, true);
        else
            completeLookup(stage, payload);
    });
}

void DesktopLyrics::continueLookup(LookupStage stage, bool unavailable)
{
    lookupHadError |= unavailable;
    const auto match = searchableMetadata(playback);
    if (stage == LookupStage::Exact && !unavailable)
        startLookup(LookupStage::Search);
    else if (stage == LookupStage::Search && match.browser && !unavailable)
        startLookup(LookupStage::SearchTitle);
    else if (backupSources && !match.artist.isEmpty()
             && (stage == LookupStage::Exact || stage == LookupStage::Search || stage == LookupStage::SearchTitle))
        startLookup(LookupStage::LyricsPlus);
    else if (backupSources && stage == LookupStage::LyricsPlus)
        startLookup(LookupStage::AppleCatalog);
    else
        finishLookup(lookupHadError ? LookupFeedback::Error : LookupFeedback::Missing);
}

void DesktopLyrics::completeLookup(LookupStage stage, const QByteArray &payload)
{
    const auto json = QJsonDocument::fromJson(payload);
    const auto record = json.object();
    const bool titleOnly = stage == LookupStage::SearchTitle;
    const auto match = searchableMetadata(playback, !titleOnly);
    if (stage == LookupStage::AppleCatalog) {
        if (!record.value(QStringLiteral("results")).isArray()) {
            continueLookup(stage, true);
            return;
        }
        qint64 bestId = 0;
        double bestRank = 0;
        const auto results = record.value(QStringLiteral("results")).toArray();
        for (const auto item : results) {
            const auto song = item.toObject();
            const auto id = song.value(QStringLiteral("trackId")).toInteger();
            if (id <= 0 || song.value(QStringLiteral("kind")).toString() != QStringLiteral("song"))
                continue;
            const auto rank = recordingScore(playback, match, song.value(QStringLiteral("trackName")).toString(),
                song.value(QStringLiteral("artistName")).toString(), song.value(QStringLiteral("collectionName")).toString(),
                song.value(QStringLiteral("trackTimeMillis")).toDouble() / 1000.0);
            if (rank && (!bestId || *rank < bestRank)) {
                bestId = id;
                bestRank = *rank;
            }
        }
        if (bestId > 0)
            startLookup(LookupStage::Zarz, bestId);
        else
            continueLookup(stage, false);
        return;
    }

    switch (stage) {
    case LookupStage::Exact:
        if (!json.isObject()) {
            continueLookup(stage, true);
            return;
        }
        if (!record.value(QStringLiteral("instrumental")).toBool()
            && (playback.duration <= 0 || record.value(QStringLiteral("duration")).toDouble() <= 0
                || qAbs(record.value(QStringLiteral("duration")).toDouble() - playback.duration / 1000.0) <= 4)) {
            lines = decodeRecord(record);
            if (!usableTimeline(lines) && pendingPlainLyrics.isEmpty())
                pendingPlainLyrics = decodePlainLyrics(record);
        }
        lyricSource = LyricSource::Lrclib;
        break;
    case LookupStage::Search:
    case LookupStage::SearchTitle: {
        if (!json.isArray()) {
            continueLookup(stage, true);
            return;
        }
        struct Candidate {
            double score;
            QJsonObject record;
            QString artist;
            QString plainText;
            bool hasTimings;
        };
        QVector<Candidate> ranked;
        QSet<QString> timedArtists;
        QSet<QString> plainArtists;
        for (const auto entry : json.array()) {
            auto candidate = entry.toObject();
            if (candidate.value(QStringLiteral("instrumental")).toBool())
                continue;
            const auto rank = recordingScore(playback, match, candidate.value(QStringLiteral("trackName")).toString(),
                candidate.value(QStringLiteral("artistName")).toString(), candidate.value(QStringLiteral("albumName")).toString(),
                candidate.value(QStringLiteral("duration")).toDouble(), titleOnly);
            if (!rank)
                continue;
            const bool wordSync = candidate.value(QStringLiteral("hasWordSync")).toBool();
            const bool hasTimings = wordSync || !candidate.value(QStringLiteral("syncedLyrics")).toString().isEmpty();
            auto plain = decodePlainLyrics(candidate);
            if (!hasTimings && plain.isEmpty())
                continue;
            auto artist = artistKey(candidate.value(QStringLiteral("artistName")).toString());
            if (hasTimings)
                timedArtists.insert(artist);
            if (!plain.isEmpty())
                plainArtists.insert(artist);
            ranked.push_back({*rank - (wordSync ? .35 : 0), std::move(candidate), std::move(artist),
                              std::move(plain), hasTimings});
        }
        std::stable_sort(ranked.begin(), ranked.end(), [](const Candidate &a, const Candidate &b) {
            return a.score < b.score;
        });
        const auto expectedArtist = artistKey(match.artist);
        for (const auto &candidate : ranked) {
            const bool artistMatches = !titleOnly || sameArtistName(candidate.artist, expectedArtist);
            if (candidate.hasTimings && (artistMatches || timedArtists.size() <= 1)) {
                auto timed = decodeRecord(candidate.record);
                if (usableTimeline(timed)) {
                    lines = std::move(timed);
                    break;
                }
            }
            if (pendingPlainLyrics.isEmpty() && (artistMatches || plainArtists.size() <= 1))
                pendingPlainLyrics = candidate.plainText;
        }
        lyricSource = LyricSource::Lrclib;
        break;
    }
    case LookupStage::LyricsPlus: {
        const auto xml = record.value(QStringLiteral("ttml")).toString().toUtf8();
        const bool rawXml = payload.trimmed().startsWith('<');
        if (xml.isEmpty() && !rawXml && !json.isObject()) {
            continueLookup(stage, true);
            return;
        }
        lines = parseTtml(rawXml ? payload : xml);
        lyricSource = LyricSource::LyricsPlus;
        break;
    }
    case LookupStage::Zarz:
        if (!json.isObject()) {
            continueLookup(stage, true);
            return;
        }
        lines = parseLrc(record.value(QStringLiteral("elrc")).toString());
        if (!usableTimeline(lines))
            lines = parseTtml(record.value(QStringLiteral("ttmlContent")).toString().toUtf8());
        if (!usableTimeline(lines))
            lines = parseLrc(record.value(QStringLiteral("lrc")).toString());
        lyricSource = LyricSource::Zarz;
        break;
    case LookupStage::AppleCatalog:
        return;
    }

    if (!usableTimeline(lines)) {
        lines.clear();
        continueLookup(stage, false);
    } else {
        finishLookup(LookupFeedback::Found);
    }
}

void DesktopLyrics::updateLookupStatus()
{
    if (plainLyricsAction)
        plainLyricsAction->setVisible(pluginEnabled && enabled && !currentSongDisabled && !plainLyrics.isEmpty());
    if (!lookupStatus)
        return;
    QString text;
    if (!pluginEnabled || !enabled)
        text = QStringLiteral("Desktop lyrics are off");
    else if (currentSongDisabled)
        text = QStringLiteral("Desktop lyrics are off for this song");
    else if (trackKey.isEmpty())
        text = QStringLiteral("Waiting for a song");
    else if (lookupFeedback == LookupFeedback::Searching)
        text = QStringLiteral("Looking up timed lyrics…");
    else if (lookupFeedback == LookupFeedback::Error)
        text = QStringLiteral("Lyrics lookup failed");
    else if (!plainLyrics.isEmpty())
        text = showingPlainLyrics && !placement.bounds.isEmpty() ? QStringLiteral("Showing unsynced lyrics")
                                                                 : QStringLiteral("Unsynced lyrics ready");
    else if (!lines.isEmpty()) {
        if (!playback.playing)
            text = QStringLiteral("Lyrics ready. Resume playback to show them.");
        else if (currentGap >= 0 && !placement.bounds.isEmpty())
            text = QStringLiteral("Instrumental · Vocals coming up");
        else if (currentLine < 0 && currentGap < 0)
            text = QStringLiteral("Waiting for the next lyric");
        else if (placement.bounds.isEmpty())
            text = QStringLiteral("Waiting for open desktop space");
        else
            text = lines[currentLine].words.isEmpty() ? QStringLiteral("Showing line-timed lyrics")
                                                      : QStringLiteral("Showing word-timed lyrics");
    } else if (!online)
        text = QStringLiteral("Load an LRC file or enable online lookup");
    else if (playback.artist.trimmed().isEmpty())
        text = QStringLiteral("The player did not provide the artist");
    else
        text = QStringLiteral("No lyrics found for this song");
    if (lookupFeedback == LookupFeedback::Found) {
        switch (lyricSource) {
        case LyricSource::Local: break;
        case LyricSource::Lrclib: text += QStringLiteral(" · LRCLIB"); break;
        case LyricSource::LyricsPlus: text += QStringLiteral(" · LyricsPlus"); break;
        case LyricSource::Zarz: text += QStringLiteral(" · Zarz LRC"); break;
        }
    }
    if (lookupStatus->text() != text)
        lookupStatus->setText(text);
}

void DesktopLyrics::refresh()
{
    const auto mediaPosition = qRound64(playhead.estimate(playheadClock.elapsed()));
    const auto nextPosition = addTime(mediaPosition, timingOffset);
    const bool positionChanged = std::exchange(position, nextPosition) != nextPosition;
    const auto next = std::upper_bound(lines.cbegin(), lines.cend(), position,
                                       [](qint64 time, const Line &line) { return time < line.time; });
    int index = static_cast<int>(next - lines.cbegin()) - 1;
    const bool active = pluginEnabled && enabled && !currentSongDisabled && playback.playing && (!lines.isEmpty() || !plainLyrics.isEmpty())
        && lookupFeedback != LookupFeedback::Searching && !revealLyrics.isActive()
        && (playback.duration <= 0 || mediaPosition < playback.duration);
    const bool showPlain = active && !plainLyrics.isEmpty();
    const bool plainChanged = std::exchange(showingPlainLyrics, showPlain) != showPlain;
    int interval = showPlain ? 250 : lineInterval;
    const int gap = active ? gapAt(position) : -1;
    // A short, explicit rest between vocals should not blink the overlay off.
    if (active && gap < 0 && index >= 0 && lines[index].text.isEmpty() &&
        std::any_of(next, lines.cend(), [](const Line &line) { return !line.text.isEmpty(); })) {
        while (index >= 0 && lines[index].text.isEmpty())
            --index;
    }
    const int vocal = active && gap < 0 && index >= 0 && !lines[index].text.isEmpty() ? index : -1;
    if (vocal < 0 && gap < 0 && !showPlain) {
        hide();
        placementClock.stop();
        wallpaperClock.stop();
        currentLine = -1;
        currentGap = -1;
        outgoingLine = -1;
        transition.invalidate();
    } else {
        if (vocal != currentLine || gap != currentGap || plainChanged) {
            outgoingLine = vocal == currentLine + 1 && currentLine >= 0 ? currentLine : -1;
            currentLine = vocal;
            currentGap = gap;
            setAccessibleName(showPlain ? QStringLiteral("Unsynced lyrics")
                : gap >= 0 ? QStringLiteral("Instrumental · Vocals coming up") : lines[vocal].text);
            transition.invalidate();
            if (vocal >= 0 && motion != Motion::None && animationsEnabled) {
                const auto &line = lines[vocal];
                auto end = playback.duration > 0 ? addTime(playback.duration, timingOffset) : maximumOffset;
                if (line.end > line.time)
                    end = qMin(end, line.end);
                if (vocal + 1 < lines.size())
                    end = qMin(end, lines[vocal + 1].time);
                const auto rate = std::isfinite(playback.rate) ? qMax(1.0, playback.rate) : 1.0;
                // Reserve most of the remaining cue for legible text, even when joining mid-line.
                const auto available = qMax(0.0, double(end) - double(position));
                transitionDuration = int(qMin(double(lineTransitionDuration), available / (3 * rate)));
                if (transitionDuration >= minimumLineTransitionDuration)
                    transition.start();
            }
            update();
        }
        if (!placementClock.isActive()) {
            placementClock.start();
            wallpaperClock.start();
            scanIcons();
            placeOnDesktop();
        } else if (placement.bounds.isEmpty() && !usesSmartPlacement()) {
            placeOnDesktop();
        }
        const bool timed = vocal >= 0 && motion != Motion::None && !lines[vocal].words.isEmpty() && isVisible();
        const bool wasTransitioning = transition.isValid();
        if (wasTransitioning && transition.elapsed() >= transitionDuration)
            transition.invalidate();
        if (isVisible() && (wasTransitioning || (positionChanged && (timed || gap >= 0))))
            update();
        if (animationsEnabled && (timed || transition.isValid()))
            interval = lyricFrameInterval;
    }
    if (clock.interval() != interval)
        clock.setInterval(interval);
    if (active && !clock.isActive())
        clock.start();
    else if (!active)
        clock.stop();
    updateLookupStatus();
}

void DesktopLyrics::scanIcons()
{
    const auto now = QDateTime::currentMSecsSinceEpoch();
    if (!usesSmartPlacement() || iconScan.isRunning() || now < nextIconScan)
        return;
    nextIconScan = now + 2600;
    auto promise = std::make_shared<QPromise<QVector<QRect>>>();
    promise->start();
    iconScan.setFuture(promise->future());
    QThreadPool::globalInstance()->start([promise] {
        promise->addResult(desktopIconBounds());
        promise->finish();
    });
}

void DesktopLyrics::placeOnDesktop()
{
    if (placementPreview || (currentLine < 0 && currentGap < 0 && !showingPlainLyrics))
        return;
    auto *primary = QApplication::primaryScreen();
    if (!primary)
        return;

    QVector<QRect> native;
    auto screens = QApplication::screens();
    screens.removeAll(primary);
    screens.prepend(primary);
    const bool smartPlacement = usesSmartPlacement();
    if (!preferredDisplay.isEmpty() || !smartPlacement)
        screens = {selectedScreen()};
    if (smartPlacement) {
        const auto pill = panelOcclusion ? panelOcclusion() : LyricsOcclusion();
        native = desktopWindowBounds(quintptr(internalWinId()), pill.window);
        if (!pill.bounds.isEmpty())
            native.push_back(pill.bounds);
        native += iconBounds;
    }
    LyricsPlacement best;
    QString bestScreen;
    const bool compact = motion == Motion::Caption || style == Style::Compact;
    if (!smartPlacement || iconsReady) {
        for (auto *screen : screens) {
            const auto previous = screen->name() == placementScreen ? placement : LyricsPlacement();
            const auto candidate = smartPlacement
                ? fitLyrics(screen->availableGeometry(), screenObstacles(*screen, native), previous, compact)
                : fixedPlacement(*screen);
            if (candidate.bounds.isEmpty())
                continue;
            best = candidate;
            bestScreen = screen->name();
            break;
        }
    }
    const bool moved = best.bounds != placement.bounds || bestScreen != placementScreen;
    placement = best;
    placementScreen = bestScreen;
    if (best.bounds.isEmpty()) {
        hide();
    } else if (moved || !isVisible()) {
        setGeometry(best.bounds);
        show();
        if (moved)
            sampleWallpaper();
        update();
    }
}

void DesktopLyrics::sampleWallpaper()
{
    using Microsoft::WRL::ComPtr;
    const HRESULT apartment = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    if (FAILED(apartment) && apartment != RPC_E_CHANGED_MODE)
        return;

    QString path;
    DESKTOP_WALLPAPER_POSITION wallpaperPlacement = DWPOS_FILL;
    COLORREF background = RGB(29, 29, 31);
    {
        ComPtr<IDesktopWallpaper> desktop;
        if (SUCCEEDED(CoCreateInstance(CLSID_DesktopWallpaper, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&desktop)))) {
            desktop->GetBackgroundColor(&background);
            desktop->GetPosition(&wallpaperPlacement);
            UINT count = 0;
            desktop->GetMonitorDevicePathCount(&count);
            MONITORINFO monitor{sizeof(MONITORINFO)};
            GetMonitorInfoW(MonitorFromWindow(reinterpret_cast<HWND>(winId()), MONITOR_DEFAULTTOPRIMARY), &monitor);
            for (UINT i = 0; i < count; ++i) {
                PWSTR id = nullptr;
                if (FAILED(desktop->GetMonitorDevicePathAt(i, &id)))
                    continue;
                RECT rect{};
                PWSTR image = nullptr;
                if (SUCCEEDED(desktop->GetMonitorRECT(id, &rect)) && EqualRect(&rect, &monitor.rcMonitor)
                    && SUCCEEDED(desktop->GetWallpaper(id, &image)) && image)
                    path = QString::fromWCharArray(image);
                CoTaskMemFree(image);
                CoTaskMemFree(id);
                if (!path.isEmpty())
                    break;
            }
        }
    }
    if (SUCCEEDED(apartment))
        CoUninitialize();

    auto *screen = QWidget::screen();
    const auto pictureArea = screen ? screen->geometry() : QRect();
    const auto key = QStringLiteral("%1\n%2\n%3\n%4\n%5,%6,%7,%8").arg(path).arg(background)
        .arg(QFileInfo(path).lastModified().toMSecsSinceEpoch()).arg(wallpaperPlacement)
        .arg(pictureArea.width()).arg(pictureArea.height()).arg(x()).arg(y());
    if (key == wallpaperKey)
        return;
    wallpaperKey = key;
    wallpaperColor = QColor(GetRValue(background), GetGValue(background), GetBValue(background));
    detailedWallpaper = false;
    if (!path.isEmpty()) {
        QImageReader reader(path);
        reader.setAutoTransform(true);
        const auto size = reader.size();
        if (!size.isEmpty() && !pictureArea.isEmpty()) {
            reader.setScaledSize(size.scaled(QSize(240, 240), Qt::KeepAspectRatio));
            const auto image = reader.read();
            QSize renderedSize = pictureArea.size();
            if (wallpaperPlacement == DWPOS_FILL || wallpaperPlacement == DWPOS_FIT) {
                renderedSize = size.scaled(pictureArea.size(), wallpaperPlacement == DWPOS_FILL
                    ? Qt::KeepAspectRatioByExpanding : Qt::KeepAspectRatio);
            } else if (wallpaperPlacement == DWPOS_CENTER || wallpaperPlacement == DWPOS_TILE) {
                renderedSize = size / screen->devicePixelRatio();
            }
            const QPoint imageOrigin = wallpaperPlacement == DWPOS_TILE ? pictureArea.topLeft() : QPoint(
                pictureArea.x() + (pictureArea.width() - renderedSize.width()) / 2,
                pictureArea.y() + (pictureArea.height() - renderedSize.height()) / 2);
            const QRect imageArea(imageOrigin, renderedSize.expandedTo(QSize(1, 1)));
            int red = 0, green = 0, blue = 0, count = 0;
            double minLight = 1, maxLight = 0;
            for (int row = 0; row < 12; ++row) {
                for (int column = 0; column < 32; ++column) {
                    const QPoint point(x() + (2 * column + 1) * width() / 64,
                                       y() + (2 * row + 1) * height() / 24);
                    QColor pixel = wallpaperColor;
                    if (!image.isNull() && (imageArea.contains(point) || wallpaperPlacement == DWPOS_TILE)) {
                        const int px = (point.x() - imageArea.x()) % imageArea.width();
                        const int py = (point.y() - imageArea.y()) % imageArea.height();
                        pixel = image.pixelColor(px * image.width() / imageArea.width(),
                                                 py * image.height() / imageArea.height());
                    }
                    red += pixel.red();
                    green += pixel.green();
                    blue += pixel.blue();
                    ++count;
                    const auto light = luminance(pixel);
                    minLight = qMin(minLight, light);
                    maxLight = qMax(maxLight, light);
                }
            }
            if (count > 0) {
                wallpaperColor = QColor(red / count, green / count, blue / count);
                detailedWallpaper = maxLight - minLight > 0.40;
            }
        }
    }
    lightWallpaper = luminance(wallpaperColor) >= 0.18;
    const auto hue = wallpaperColor.hslHueF();
    const auto saturation = wallpaperColor.hslSaturationF();
    ink = hue < 0 ? QColor(lightWallpaper ? "#161719" : "#fafaf8")
                  : QColor::fromHslF(hue, qMin(saturation, 0.45), lightWallpaper ? 0.07 : 0.97);
    update();
}

void DesktopLyrics::paintEvent(QPaintEvent *event)
{
    QPainter painter(this);
    painter.setCompositionMode(QPainter::CompositionMode_Source);
    painter.fillRect(event->rect(), Qt::transparent);
    painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
    const auto scaled = [this](int pixels) { return qMax(1, qRound(pixels * placement.scale)); };
    const int baseWidth = qRound(width() / placement.scale);
    if (showingPlainLyrics) {
        painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(lightWallpaper ? QColor(255, 255, 255, 230) : QColor(15, 15, 20, 230));
        painter.drawRoundedRect(rect(), 18, 18);
        const int margin = scaled(14);
        const int availableWidth = width() - 2 * margin;
        const auto aligned = [this](const QString &text) {
            if (textAlignment == TextAlignment::Center)
                return Qt::AlignHCenter;
            return text.isRightToLeft() ? Qt::AlignRight : Qt::AlignLeft;
        };
        QFont face(style == Style::Editorial ? QStringLiteral("Georgia") : QStringLiteral("Nunito"));
        face.setPixelSize(scaled(12));
        face.setWeight(QFont::DemiBold);
        setCrispFontRendering(face);
        painter.setFont(face);
        painter.setOpacity(.72);
        const auto caption = QStringLiteral("Unsynced lyrics");
        drawCrispText(painter, QRect(margin, scaled(7), availableWidth, scaled(17)), aligned(caption), caption, ink);
        face.setPixelSize(scaled(qBound(14, baseWidth / 31, 22)));
        painter.setFont(face);
        painter.setOpacity(1);
        const QFontMetrics metrics(face);
        const int lineHeight = metrics.lineSpacing();
        QStringView remaining(plainLyrics);
        for (int y = scaled(27); y + lineHeight <= height() - scaled(7) && !remaining.isEmpty(); y += lineHeight) {
            const auto newline = remaining.indexOf(u'\n');
            const auto line = newline < 0 ? remaining : remaining.left(newline);
            const auto text = metrics.elidedText(line.toString(), Qt::ElideRight, availableWidth);
            drawCrispText(painter, QRect(margin, y, availableWidth, lineHeight), aligned(text), text, ink);
            remaining = newline < 0 ? QStringView() : remaining.mid(newline + 1);
        }
        return;
    }

    if (currentGap >= 0 && currentGap < gaps.size()) {
        const auto &gap = gaps[currentGap];
        const auto elapsed = qMax<qint64>(0, position - gap.start);
        const qreal progress = qBound<qreal>(0, qreal(elapsed) / (gap.end - gap.start), 1);
        const qreal phase = qreal(elapsed % 3400) / 3400;
        const bool pulse = animationsEnabled && motion != Motion::None;
        const qreal radius = placement.scale * (placement.compact ? 4.1 : 5.0)
            * (pulse ? 1 + .09 * (1 - std::cos(2 * std::numbers::pi * phase)) : 1);
        const qreal spacing = placement.scale * (placement.compact ? 16 : 19);
        const QPointF center = QRectF(rect()).center();
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        if (detailedWallpaper) {
            painter.setBrush(lightWallpaper ? QColor(255, 255, 255, 210) : QColor(15, 15, 20, 210));
            painter.drawRoundedRect(QRectF(center.x() - 2 * spacing, center.y() - 14, 4 * spacing, 28), 14, 14);
        }
        for (int i = 0; i < 3; ++i) {
            const qreal filled = qBound<qreal>(0, 3 * progress - i, 1);
            auto dot = ink;
            dot.setAlphaF(float(.26 + .74 * filled));
            painter.setBrush(dot);
            painter.drawEllipse(center + QPointF((i - 1) * spacing, 0), radius, radius);
        }
        return;
    }

    if (currentLine < 0 || currentLine >= lines.size())
        return;

    const bool compact = placement.compact || style == Style::Compact || motion == Motion::Caption;
    const bool tilted = motion == Motion::EditorialTilt && !compact;
    const bool editorial = tilted || style == Style::Editorial
        || (style == Style::Adaptive && !detailedWallpaper && wallpaperColor.hslSaturationF() < 0.35);
    const QString family = editorial ? QStringLiteral("Georgia") : QStringLiteral("Nunito");
    const int activeSize = scaled(activeLyricsPixelSize(baseWidth, compact));
    const int sideSize = scaled(qBound(16, baseWidth / 32, 23));
    const int margin = scaled(compact ? 14 : 28);
    const int rowWidth = width() - margin * 2;
    const int context = compact ? 0 : scaled(37);
    const QRectF activeRow(margin, context, rowWidth, height() - 2 * context);
    const QRectF previousRow(margin, scaled(4), rowWidth, scaled(40));
    const QRectF nextRow(margin, height() - scaled(44), rowWidth, scaled(40));
    const QColor shadow = lightWallpaper ? QColor(255, 255, 255, 155) : QColor(0, 0, 0, 185);

    painter.setRenderHints(QPainter::Antialiasing | QPainter::TextAntialiasing | QPainter::SmoothPixmapTransform);
    if (compact || detailedWallpaper) {
        painter.setPen(Qt::NoPen);
        painter.setBrush(lightWallpaper ? QColor(255, 255, 255, 215) : QColor(15, 15, 20, 215));
        const int radius = compact ? 18 : 26;
        painter.drawRoundedRect(rect(), radius, radius);
    }

    const auto drawContext = [&](int index, const QRectF &row, qreal opacity, bool blur) {
        if (index < 0 || index >= lines.size() || lines[index].text.isEmpty() || gapAt(lines[index].time) >= 0)
            return;
        QFont face(family);
        face.setWeight(QFont::DemiBold);
        face.setPixelSize(sideSize);
        setCrispFontRendering(face);
        const auto text = QFontMetrics(face).elidedText(lines[index].text, Qt::ElideRight, int(row.width()));
        const auto alignment = textAlignment == TextAlignment::Center ? Qt::AlignHCenter
            : text.isRightToLeft() ? Qt::AlignRight : Qt::AlignLeft;
        if (blur) {
            QImage surface(row.size().toSize() * .5, QImage::Format_ARGB32_Premultiplied);
            surface.fill(Qt::transparent);
            QPainter scaledPainter(&surface);
            scaledPainter.setRenderHint(QPainter::Antialiasing);
            scaledPainter.scale(.5, .5);
            scaledPainter.setFont(face);
            drawCrispText(scaledPainter, QRectF(QPointF(), row.size()), alignment, text, ink);
            scaledPainter.end();
            painter.setOpacity(opacity);
            painter.drawImage(row, surface);
        } else {
            painter.setOpacity(opacity);
            painter.setFont(face);
            drawCrispText(painter, row.translated(0, 1.5), alignment, text, shadow);
            drawCrispText(painter, row, alignment, text, ink);
        }
        painter.setOpacity(1);
    };

    const auto drawMain = [&](const Line &line, QRectF row, int size, qreal opacity, qreal scale,
                              qreal angle, bool karaoke, bool hold, qreal lineGlow) {
        if (line.text.isEmpty() || opacity <= 0)
            return;
        QFont face(family);
        face.setBold(!editorial);
        face.setItalic(tilted);
        setCrispFontRendering(face);
        QTextLayout layout(line.text, face);
        QTextOption textOptions;
        textOptions.setWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
        textOptions.setAlignment(textAlignment == TextAlignment::Center ? Qt::AlignHCenter : Qt::AlignLeading);
        layout.setTextOption(textOptions);
        qreal textHeight = 0;
        do {
            face.setPixelSize(size--);
            layout.setFont(face);
            layout.clearLayout();
            layout.beginLayout();
            textHeight = 0;
            for (auto textLine = layout.createLine(); textLine.isValid(); textLine = layout.createLine()) {
                textLine.setLineWidth(row.width());
                textLine.setPosition(QPointF(0, textHeight));
                textHeight += textLine.height();
            }
            layout.endLayout();
        } while (textHeight > row.height() - 4 && size >= 15);

        painter.save();
        painter.setOpacity(opacity);
        painter.setClipRect(rect());
        const QPointF pivot = row.center();
        painter.translate(pivot);
        painter.rotate(angle);
        painter.scale(scale, scale);
        painter.translate(-pivot);
        const auto origin = pixelAligned(painter, QPointF(row.left(), row.y() + (row.height() - textHeight) / 2));
        const auto hue = wallpaperColor.hsvHueF();
        const QColor glowInk = QColor::fromHsvF(hue < 0 ? .71f : hue, lightWallpaper ? .48f : .34f,
                                                 lightWallpaper ? .48f : 1.0f);
        // QTextLayout selection clips can leak the base ink into a later row
        // at fractional Windows scaling. Paint the already-shaped character
        // ranges directly, keeping the layout's positions and bidi ordering.
        const auto drawRanges = [&](QPainter &target, QPointF at, const QList<QTextLayout::FormatRange> &ranges) {
            if (ranges.isEmpty() || layout.lineCount() == 1) {
                layout.draw(&target, at, ranges);
                return;
            }
            const auto base = target.pen().brush();
            const auto drawSpan = [&](int start, int end, const QBrush &brush) {
                if (start >= end || (brush.style() == Qt::SolidPattern && !brush.color().alpha()))
                    return;
                target.setPen(QPen(brush, 1));
                const auto runs = layout.glyphRuns(start, end - start);
                for (const auto &run : runs)
                    target.drawGlyphRun(at, run);
            };
            target.save();
            int cursor = 0;
            for (const auto &range : ranges) {
                drawSpan(cursor, range.start, base);
                const int end = range.start + range.length;
                drawSpan(qMax(cursor, range.start), end, range.format.foreground());
                cursor = qMax(cursor, end);
            }
            drawSpan(cursor, int(line.text.size()), base);
            target.restore();
        };
        const auto drawGlow = [&](const QRectF &lit, qreal intensity, const QList<QTextLayout::FormatRange> &selection) {
            if (intensity <= .02 || lit.isEmpty())
                return;
            const auto area = lit.adjusted(-12, -8, 12, 8);
            QImage mask((area.size() * .4).toSize().expandedTo(QSize(1, 1)), QImage::Format_ARGB32_Premultiplied);
            mask.fill(Qt::transparent);
            QPainter maskPainter(&mask);
            maskPainter.setRenderHint(QPainter::TextAntialiasing);
            maskPainter.scale(mask.width() / area.width(), mask.height() / area.height());
            maskPainter.translate(-area.topLeft());
            maskPainter.setClipRect(lit);
            maskPainter.setPen(selection.isEmpty() ? Qt::white : Qt::transparent);
            drawRanges(maskPainter, origin, selection);
            maskPainter.end();
            painter.setOpacity(opacity * intensity);
            painter.drawImage(area, tintBlurredMask(mask, glowInk));
            painter.setOpacity(opacity);
        };
        QList<QTextLayout::FormatRange> styles;
        QList<QTextLayout::FormatRange> liftedStyles;
        QColor dim = ink;
        dim.setAlphaF(.52f);
        const bool timed = karaoke && !line.words.isEmpty();
        if (!timed)
            drawGlow(QRectF(origin, QSizeF(row.width(), textHeight)).intersected(rect()), lineGlow, {});

        struct Emphasis {
            QTextLayout::FormatRange selection;
            QRectF lit;
            qreal lift;
            qreal glow;
        };
        QVector<Emphasis> emphasis;
        if (timed) {
            // Completed text uses the normal ink on every visual row. Only future
            // words and the moving edge need an override, even after a line wraps.
            QTextCharFormat upcoming;
            upcoming.setForeground(dim);
            const auto nextCue = currentLine + 1 < lines.size() ? lines[currentLine + 1].time : qint64(-1);
            for (const auto &word : line.words) {
                auto endTime = word.end;
                if (nextCue > word.begin)
                    endTime = qMin(endTime, nextCue);
                const auto duration = qMax<qint64>(0, endTime - word.begin);
                if (position < word.begin || (position == word.begin && duration > 0)) {
                    styles.append({word.start, word.length, upcoming});
                    continue;
                }
                // A held note can run up to the very next line. Finish the sweep
                // slightly early while keeping the lift and glow on the vocal clock.
                const auto sweep = duration - qMin<qint64>(120, duration / 5);
                const qreal fill = sweep > 0 ? qBound<qreal>(0, qreal(position - word.begin) / sweep, 1) : 1;
                const auto elapsed = position - word.begin;
                const bool lighting = wordLighting && animationsEnabled;
                const qreal strength = lighting ? easeLighting(elapsed / 125.0)
                    * (1 - easeLighting((elapsed - duration) / 380.0)) : 0;
                const qreal sustained = easeLighting((duration - 215) / 420.0);
                const qreal lift = strength * ((hold ? 4.2 : 2.8) + (hold ? 3.0 : 1.6) * sustained);
                const qreal glow = strength * (hold ? .93 : .70) * (.4 + .6 * sustained) * easeLighting(fill * 3);
                if (fill >= 1 && lift <= .15)
                    continue;
                qreal totalWidth = 0;
                for (int i = 0; i < layout.lineCount(); ++i) {
                    const auto part = layout.lineAt(i);
                    const int start = qMax(word.start, part.textStart());
                    const int end = qMin(word.start + word.length, part.textStart() + part.textLength());
                    if (start < end)
                        totalWidth += qAbs(part.cursorToX(end - 1, QTextLine::Trailing)
                                          - part.cursorToX(start, QTextLine::Leading));
                }
                qreal remaining = totalWidth * fill;
                for (int i = 0; i < layout.lineCount(); ++i) {
                    const auto part = layout.lineAt(i);
                    const int start = qMax(word.start, part.textStart());
                    const int end = qMin(word.start + word.length, part.textStart() + part.textLength());
                    if (start >= end)
                        continue;
                    const qreal from = origin.x() + part.cursorToX(start, QTextLine::Leading);
                    const qreal to = origin.x() + part.cursorToX(end - 1, QTextLine::Trailing);
                    const qreal width = qAbs(to - from);
                    const qreal reveal = fill >= 1 ? width : qBound<qreal>(0, remaining, width);
                    remaining -= width;
                    const qreal direction = to >= from ? 1 : -1;
                    const qreal edge = from + direction * reveal;
                    QTextCharFormat highlighting;
                    highlighting.setForeground(ink);
                    if (reveal < width) {
                        const qreal feather = qBound<qreal>(2, width * .22, 12);
                        QLinearGradient gradient(edge - direction * feather, 0, edge, 0);
                        gradient.setColorAt(0, ink);
                        gradient.setColorAt(1, dim);
                        highlighting.setForeground(reveal > 0 ? QBrush(gradient) : QBrush(dim));
                    }
                    if (lift > .15 && width > 1) {
                        const QRectF lit(qMin(from, edge), origin.y() + part.y(), reveal, part.height());
                        emphasis.push_back({{start, end - start, highlighting}, lit, lift, glow});
                        QTextCharFormat clear;
                        clear.setForeground(Qt::transparent);
                        styles.append({start, end - start, clear});
                        liftedStyles.append({start, end - start, clear});
                    } else {
                        // Qt clips each selection independently. Keep adjoining settled
                        // syllables in one range so the glyphs at the join stay fully lit.
                        if (!styles.isEmpty() && styles.constLast().start + styles.constLast().length == start &&
                            styles.constLast().format == highlighting)
                            styles.last().length += end - start;
                        else
                            styles.append({start, end - start, highlighting});
                    }
                }
            }
        }
        painter.setPen(shadow);
        drawRanges(painter, origin + QPointF(0, 2), liftedStyles);
        painter.setPen(ink);
        drawRanges(painter, origin, styles);

        for (const auto &word : emphasis) {
            painter.save();
            painter.translate(0, -word.lift);
            painter.setPen(Qt::transparent);
            auto glowing = word.selection;
            glowing.format.setForeground(Qt::white);
            drawGlow(word.lit, word.glow, {glowing});
            painter.setOpacity(opacity);
            auto liftedShadow = word.selection;
            liftedShadow.format.setForeground(shadow);
            drawRanges(painter, origin + QPointF(0, 2), {liftedShadow});
            drawRanges(painter, origin, {word.selection});
            painter.restore();
        }
        painter.restore();
    };

    const bool inMotion = animationsEnabled && transition.isValid();
    const qreal progress = inMotion ? qMin(1.0, qreal(transition.elapsed()) / transitionDuration) : 1;
    const qreal ease = 1 - std::pow(1 - progress, 3);
    const qreal spring = inMotion
        ? 1 - std::exp(-6 * progress) * (std::cos(9 * progress) + .35 * std::sin(9 * progress))
        : 1;
    const bool springScroll = motion == Motion::Spring || motion == Motion::HeldNote || motion == Motion::Staggered;
    const bool softFocus = motion == Motion::SoftFocus;
    const bool karaoke = motion != Motion::None;

    if (!compact) {
        const qreal lag = qBound<qreal>(0, (progress - .15) / .85, 1);
        const qreal delay = motion == Motion::Staggered ? std::pow(1 - lag, 3) : 1 - ease;
        drawContext(currentLine - 1, previousRow.translated(0, springScroll ? 20 * delay : 0),
                    .48 + .18 * ease, softFocus);
        qreal preview = 0;
        if (currentLine + 1 < lines.size()) {
            const auto &next = lines[currentLine + 1];
            const auto lead = qMin<qint64>(320, (next.time - lines[currentLine].time) / 3);
            if (!next.text.isEmpty() && lead > 0 && position > next.time - lead)
                preview = easeLighting(1 - qreal(next.time - position) / lead);
        }
        drawContext(currentLine + 1, nextRow.translated(0, springScroll ? 21 * delay : 0),
                    .44 + .27 * ease + .29 * preview, softFocus);
    }
    if (compact && inMotion && outgoingLine >= 0)
        drawMain(lines[outgoingLine], activeRow, activeSize, 1 - ease, 1, 0, false, false, 0);

    const qreal scale = springScroll && !compact ? .90 + .10 * spring
        : softFocus && !compact ? .90 + .10 * ease : 1;
    const qreal rise = springScroll && !compact ? 24 * (1 - spring) : 0;
    const qreal angle = tilted ? -5.5 * (1 - ease) : 0;
    const qreal lineGlow = wordLighting && karaoke && inMotion
        ? .68 * easeLighting(progress * 4) * (1 - easeLighting(progress)) : 0;
    drawMain(lines[currentLine], activeRow.translated(0, rise), activeSize, compact ? ease : .48 + .52 * ease,
             scale, angle, karaoke, motion == Motion::HeldNote && !compact, lineGlow);
}
