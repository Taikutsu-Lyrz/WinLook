#include "browser_bridge.h"
#include "agent_status.h"
#include "control_center.h"
#include "crisp_text.h"
#include "desktop_lyrics.h"
#include "desktop_widgets.h"
#include "file_converter.h"
#include "landrop_plugin.h"
#include "motion.h"
#include "local_plugin.h"
#include "network_meter.h"
#include "peripheral_battery.h"
#include "plugin_catalog.h"
#include "screen_tools.h"
#include "slider_drag_sound.h"
#include "track_waveform.h"
#include "release_updates.h"
#include "update_installer.h"
#include "windows_notifications.h"
#include "video_bookmarks.h"
#include "youtube_downloader.h"

#include <QAbstractButton>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QCryptographicHash>
#include <QDataStream>
#include <QDateTime>
#include <QDesktopServices>
#include <QDialog>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QPushButton>
#include <QPointer>
#include <QProcess>
#include <QProgressBar>
#include <QScreen>
#include <QToolButton>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QDragLeaveEvent>
#include <QElapsedTimer>
#include <QEnterEvent>
#include <QMimeData>
#include <QPixmap>
#include <QEventLoop>
#include <QFileInfo>
#include <QFontDatabase>
#include <QGraphicsOpacityEffect>
#include <QGridLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMouseEvent>
#include <QScrollArea>
#include <QScrollBar>
#include <QSaveFile>
#include <QSlider>
#include <QLayout>
#include <QMenu>
#include <QNetworkReply>
#include <QNetworkAccessManager>
#include <QNetworkRequest>
#include <QSettings>
#include <QTemporaryDir>
#include <QTcpSocket>
#include <QTime>
#include <QTimer>
#include <QUrl>
#include <QWheelEvent>
#include <algorithm>
#include <windows.h>
#include <dbt.h>
#include <usbiodef.h>
#include <wtsapi32.h>
#include <lm.h>
#include <cstdlib>
#include <cstdio>

static void check(bool passed, const char *reason)
{
    if (!passed) {
        std::fprintf(stderr, "Check failed: %s\n", reason);
        std::exit(1);
    }
}

static void sendPillMouse(QAbstractButton *button, QEvent::Type type)
{
    const QPointF local = button->rect().center();
    const QPointF global = button->mapToGlobal(local.toPoint());
    QMouseEvent event(type, local, global, Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(button, &event);
}

class ReceiptLocationCapture final : public QObject
{
    Q_OBJECT
public:
    QUrl requested;

public slots:
    void open(const QUrl &url) { requested = url; }
};

class WindowShowCheck final : public QObject
{
public:
    const QWidget *allowed = nullptr;
    QStringList unexpected;

protected:
    bool eventFilter(QObject *watched, QEvent *event) override
    {
        if (event->type() == QEvent::Show) {
            const auto *widget = qobject_cast<QWidget *>(watched);
            if (widget && widget != allowed && widget->isWindow()) {
                const auto *button = qobject_cast<const QAbstractButton *>(widget);
                unexpected.append(QString::fromLatin1(widget->metaObject()->className()) +
                    QStringLiteral(" ") + (button ? button->text() : widget->windowTitle()));
            }
        }
        return false;
    }
};

int main(int argc, char **argv)
{
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    installDisplayLinkedAnimations();
    app.setQuitOnLastWindowClosed(false);
    if (app.arguments().value(1) == QStringLiteral("--youtube-downloader")) {
        // 1. URL normalization, validation, and YouTube ID resolution.
        check(YouTubeDownloader::normalizeUrl(QStringLiteral("youtu.be/dQw4w9WgXcQ")) ==
              QStringLiteral("https://youtu.be/dQw4w9WgXcQ"), "normalize bare youtu.be link");
        check(YouTubeDownloader::isYouTubeUrl(QStringLiteral("https://www.youtube.com/watch?v=dQw4w9WgXcQ")) &&
              YouTubeDownloader::isYouTubeUrl(QStringLiteral("https://music.youtube.com/watch?v=dQw4w9WgXcQ")) &&
              YouTubeDownloader::isValidMediaUrl(QStringLiteral("https://example.com/clip.mp4")),
              "accept valid YouTube and media URLs");
        check(!YouTubeDownloader::isValidMediaUrl(QStringLiteral("--exec=calc.exe")) &&
              !YouTubeDownloader::isValidMediaUrl(QStringLiteral("file:///C:/Windows/win.ini")) &&
              !YouTubeDownloader::isValidMediaUrl(QStringLiteral("https://youtu.be/abc def")),
              "reject option injection, local file URLs, and whitespace URLs");
        check(YouTubeDownloader::urlForYouTubeVideoId(QStringLiteral("dQw4w9WgXcQ")) ==
              QStringLiteral("https://www.youtube.com/watch?v=dQw4w9WgXcQ") &&
              YouTubeDownloader::urlForYouTubeVideoId(QStringLiteral("../bad")).isEmpty(),
              "build canonical YouTube watch URLs only for valid 11-character IDs");

        // 2. Official GitHub checksum parser.
        const QByteArray sampleSums =
            "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef  yt-dlp.exe\n"
            "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210 *ffmpeg-master-latest-win64-gpl.zip\n";
        check(YouTubeDownloader::parseChecksumFile(sampleSums, QStringLiteral("yt-dlp.exe")) ==
              QByteArray("0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef"),
              "parse SHA2-256SUMS entry for yt-dlp.exe");
        check(YouTubeDownloader::parseChecksumFile(sampleSums, QStringLiteral("ffmpeg-master-latest-win64-gpl.zip")) ==
              QByteArray("fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210"),
              "parse checksums.sha256 entry with asterisk prefix");

        // 3. CLI arguments for MP4 video and MP3 audio extraction.
        {
            MediaDownloadRequest mp4Req;
            mp4Req.url = QStringLiteral("https://www.youtube.com/watch?v=dQw4w9WgXcQ");
            mp4Req.format = MediaDownloadFormat::VideoMp4;
            mp4Req.videoQuality = QStringLiteral("1080p");
            mp4Req.outputFolder = QStringLiteral("C:/Temp/Media");
            mp4Req.embedMetadata = true;
            mp4Req.allowPlaylist = false;
            const auto args = YouTubeDownloader::buildArguments(mp4Req, QStringLiteral("C:/Tools/ffmpeg.exe"),
                                                                QStringLiteral("node:C:/Tools/node.exe"));
            check(args.contains(QStringLiteral("--no-exec")) &&
                  args.contains(QStringLiteral("--no-playlist")) &&
                  args.contains(QStringLiteral("--js-runtimes")) &&
                  args.contains(QStringLiteral("node:C:/Tools/node.exe")) &&
                  args.contains(QStringLiteral("--merge-output-format")) &&
                  args.contains(QStringLiteral("mp4")) &&
                  args.contains(QStringLiteral("--ffmpeg-location")) &&
                  args.size() >= 2 && args.at(args.size() - 2) == QStringLiteral("--") &&
                  args.last() == mp4Req.url,
                  "build safe MP4 1080p yt-dlp arguments with JS runtime, ffmpeg location, and -- separator");
            check(YouTubeDownloader::jsRuntimeDisplayName(QStringLiteral("node:C:/Tools/node.exe")) == QStringLiteral("Node.js") &&
                  YouTubeDownloader::jsRuntimeDisplayName(QStringLiteral("deno:C:/Tools/deno.exe")) == QStringLiteral("Deno"),
                  "format JS runtime display names cleanly");
        }
        {
            MediaDownloadRequest mp3Req;
            mp3Req.url = QStringLiteral("https://music.youtube.com/watch?v=dQw4w9WgXcQ");
            mp3Req.format = MediaDownloadFormat::AudioMp3;
            mp3Req.audioBitrateKbps = 320;
            mp3Req.outputFolder = QStringLiteral("C:/Temp/Media");
            mp3Req.cookiesBrowser = QStringLiteral("firefox");
            mp3Req.embedMetadata = true;
            const auto args = YouTubeDownloader::buildArguments(mp3Req, QStringLiteral("C:/Tools/ffmpeg.exe"));
            check(args.contains(QStringLiteral("-f")) &&
                  args.contains(QStringLiteral("bestaudio/best")) &&
                  args.contains(QStringLiteral("-x")) &&
                  args.contains(QStringLiteral("--audio-format")) &&
                  args.contains(QStringLiteral("mp3")) &&
                  args.contains(QStringLiteral("320K")) &&
                  args.contains(QStringLiteral("--cookies-from-browser")) &&
                  args.contains(QStringLiteral("firefox")) &&
                  args.contains(QStringLiteral("--encoding")) &&
                  args.contains(QStringLiteral("--embed-metadata")) &&
                  args.contains(QStringLiteral("--embed-thumbnail")),
                  "build MP3 320kbps extraction arguments with explicit bestaudio selector, cookie auth, UTF-8 encoding, and metadata");
            mp3Req.cookiesBrowser = QStringLiteral("bad;rm");
            const auto badArgs = YouTubeDownloader::buildArguments(mp3Req, QStringLiteral("C:/Tools/ffmpeg.exe"));
            check(!badArgs.contains(QStringLiteral("--cookies-from-browser")),
                  "reject unrecognized browser names for cookie extraction");
        }

        // 4. Progress parser for startup phases, download percentage, and post-processing stages.
        {
            MediaDownloadProgress state;
            const auto p0 = YouTubeDownloader::parseProgressLine(
                QStringLiteral("[youtube] dQw4w9WgXcQ: Downloading webpage"), state);
            check(p0 && p0->active && p0->phase.contains(QStringLiteral("Connecting")),
                  "detect YouTube webpage connecting startup phase");
            const auto pJs = YouTubeDownloader::parseProgressLine(
                QStringLiteral("[youtube] [jsc:node] Solving JS challenges using node"), *p0);
            check(pJs && pJs->active && pJs->phase.contains(QStringLiteral("Resolving")),
                  "detect YouTube JS stream resolution startup phase");
            const auto pDest = YouTubeDownloader::parseProgressLine(
                QStringLiteral("[download] Destination: C:\\Media\\WinLook Demo Track [dQw4w9WgXcQ].mp4"), *pJs);
            check(pDest && pDest->active && !pDest->title.isEmpty(),
                  "extract title from download destination line before first percent tick");
            const auto p1 = YouTubeDownloader::parseProgressLine(
                QStringLiteral("WLPROG| 47.6%|  5.2MiB/s|00:11|WinLook Demo Track"), *pDest);
            check(p1 && p1->active && !p1->postProcessing && p1->percent == 48 &&
                  p1->speed == QStringLiteral("5.2MiB/s") && p1->eta == QStringLiteral("00:11") &&
                  p1->title == QStringLiteral("WinLook Demo Track"),
                  "parse structured WLPROG download progress lines");
            const auto p2 = YouTubeDownloader::parseProgressLine(
                QStringLiteral("[ExtractAudio] Destination: demo.mp3"), *p1);
            check(p2 && p2->postProcessing && p2->phase.contains(QStringLiteral("MP3")),
                  "detect MP3 audio extraction post-processing stage");
        }

        // 5. UI integration: Control Center card, Chrome companion active tab fill, MP4/MP3 switch,
        //    quality selector, pill completion banner, Settings -> Plugins search & details.
        QTemporaryDir directory;
        check(directory.isValid(), "create isolated YouTube Downloader profile");
        check(QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf")) >= 0, "load Nunito font");
        QSettings settings(directory.filePath(QStringLiteral("ytdl.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));

        BrowserBridge browser(settings, 0);
        browser.setPluginEnabled(true);
        browser.snapshot({{QStringLiteral("tab"), QStringLiteral("1")},
                          {QStringLiteral("id"), QStringLiteral("bGbA7drzv1U")},
                          {QStringLiteral("title"), QStringLiteral("Lo-Fi Study Mix")},
                          {QStringLiteral("provider"), QStringLiteral("YouTube")},
                          {QStringLiteral("playing"), true}});

        ControlCenter panel(settings);
        panel.attachBrowserBridge(&browser);
        panel.show();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : panel.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && (item->accessibleName() == name || item->text() == name))
                    return item;
            }
            return nullptr;
        };

        panel.toggle();
        wait(460);
        auto *card = panel.findChild<QWidget *>(QStringLiteral("YouTubeDownloaderCard"));
        auto *urlField = panel.findChild<QLineEdit *>(QStringLiteral("YouTubeUrlField"));
        auto *playingBtn = button(QStringLiteral("Use playing YouTube tab"));
        check(card && card->isVisible() && urlField && playingBtn,
              "show YouTube Downloader card and Playing quick-fill button when a YouTube tab is active");
        check(!button(QStringLiteral("Open YouTube downloads folder")) &&
              !button(QStringLiteral("YouTube Downloader settings")),
              "keep Control Center YouTube Downloader card minimal without Folder or Settings buttons");
        playingBtn->click();
        app.processEvents();
        check(urlField->text() == QStringLiteral("https://www.youtube.com/watch?v=bGbA7drzv1U"),
              "Use playing YouTube tab fills the active video URL");

        auto *mp4Btn = button(QStringLiteral("Download Video MP4"));
        auto *mp3Btn = button(QStringLiteral("Download Audio MP3"));
        check(mp4Btn && mp3Btn, "show MP4 and MP3 mode toggles");
        auto *mp4Crisp = dynamic_cast<CrispToolButton *>(mp4Btn);
        auto *mp3Crisp = dynamic_cast<CrispToolButton *>(mp3Btn);
        check(mp4Crisp && mp3Crisp && mp4Crisp->inkColor() != mp3Crisp->inkColor(),
              "active MP4 button uses contrasting ink color from inactive MP3 button");
        const QColor activeInk = mp4Crisp->inkColor();
        const QColor inactiveInk = mp3Crisp->inkColor();
        const auto hasContrastingTextPixels = [](QWidget *btn) {
            const QImage img = btn->grab().toImage();
            if (img.isNull() || img.width() < 8 || img.height() < 8)
                return false;
            const QColor bg = img.pixelColor(img.width() / 6, img.height() / 6);
            int distinct = 0;
            for (int y = img.height() / 4; y < img.height() * 3 / 4; ++y) {
                for (int x = img.width() / 5; x < img.width() * 4 / 5; ++x) {
                    const QColor px = img.pixelColor(x, y);
                    const int diff = std::abs(px.red() - bg.red()) + std::abs(px.green() - bg.green()) + std::abs(px.blue() - bg.blue());
                    if (diff > 180)
                        ++distinct;
                }
            }
            return distinct >= 12;
        };
        check(hasContrastingTextPixels(mp4Btn), "active MP4 button renders legible high-contrast text");
        mp3Btn->click();
        wait(100);
        check(mp3Crisp->inkColor() == activeInk && mp4Crisp->inkColor() == inactiveInk &&
              hasContrastingTextPixels(mp3Btn),
              "switching to MP3 swaps button ink contrast cleanly");
        check(settings.value(QStringLiteral("Plugins/youtube-downloader/DefaultFormat")).toInt() == int(MediaDownloadFormat::AudioMp3),
              "persist MP3 format selection");
        auto *qualBtn = button(QStringLiteral("YouTube download quality"));
        check(qualBtn, "show quality/bitrate selector");
        qualBtn->click();
        auto *q320 = button(QStringLiteral("320 kbps (Best)"));
        check(q320, "MP3 mode offers 320 kbps bitrate");
        q320->click();
        check(settings.value(QStringLiteral("Plugins/youtube-downloader/AudioBitrate")).toInt() == 320,
              "persist 320 kbps MP3 bitrate");

        // Collapse to compact view and verify completion pill notification + history persistence.
        panel.toggle();
        wait(460);
        const QString savedFile = directory.filePath(QStringLiteral("Lo-Fi Study Mix.mp3"));
        {
            QFile f(savedFile);
            check(f.open(QIODevice::WriteOnly) && f.write("mp3") == 3, "create sample downloaded file");
        }
        panel.recordYouTubeDownloadForTest(QStringLiteral("Lo-Fi Study Mix"), savedFile,
                                           QStringLiteral("https://www.youtube.com/watch?v=bGbA7drzv1U"), true);
        wait(450);
        auto *banner = panel.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        check(banner && banner->isVisible(), "completed download flashes a compact pill banner");

        // Open Settings -> Plugins -> search YouTube -> open Details -> verify recent history & disable toggle.
        panel.toggle();
        wait(460);
        button(QStringLiteral("All settings"))->click();
        wait(440);
        button(QStringLiteral("Open plugins"))->click();
        wait(440);
        check(button(QStringLiteral("View YouTube Downloader")), "YouTube Downloader appears in Installed plugins");
        button(QStringLiteral("View YouTube Downloader"))->click();
        wait(440);
        check(button(QStringLiteral("YouTube default format")) &&
              button(QStringLiteral("Embed metadata and cover art")) &&
              button(QStringLiteral("YouTube cookies browser")) &&
              button(QStringLiteral("Select cookies file")) &&
              button(QStringLiteral("Clear history")),
              "YouTube Downloader details expose format, metadata toggle, cookie auth controls, and history");
        button(QStringLiteral("YouTube cookies browser"))->click();
        auto *ffChoice = button(QStringLiteral("Firefox"));
        check(ffChoice, "cookies browser selector offers Firefox");
        ffChoice->click();
        check(settings.value(QStringLiteral("Plugins/youtube-downloader/CookiesBrowser")).toString() == QStringLiteral("firefox"),
              "persist selected cookies browser");

        auto *disableBtn = button(QStringLiteral("Disable"));
        check(disableBtn, "YouTube Downloader starts enabled with Disable button");
        disableBtn->click();
        wait(440);
        panel.toggle();
        wait(460);
        panel.toggle();
        wait(460);
        auto *cardAfterDisable = panel.findChild<QWidget *>(QStringLiteral("YouTubeDownloaderCard"));
        check(!cardAfterDisable || !cardAfterDisable->isVisible(),
              "disabling YouTube Downloader hides its Control center card");

        std::puts("YouTube Downloader (URL validation, MP4/MP3 args, progress parser, active tab fill, pill notice, settings) passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--widgets-and-controls")) {
        const auto liveSys = DesktopWidgets::readSystemSampleOnce();
        check(liveSys.ramPercent >= 0 && liveSys.ramPercent <= 100 && liveSys.ramTotalGb > 0.0,
              "live Windows System Monitor reads physical memory stats");
        std::printf("Live System Monitor probe: RAM %d%% (%.1f / %.1f GB), GPU avail=%d (%s) temp=%dC, CPU temp=%dC, VRAM avail=%d (%.1f/%.1f GB), Net avail=%d, FPS=%d (needsAdmin=%d)\n",
                    liveSys.ramPercent, liveSys.ramUsedGb, liveSys.ramTotalGb, int(liveSys.gpuAvailable),
                    qPrintable(liveSys.gpuName), liveSys.gpuTempC, liveSys.cpuTempC,
                    int(liveSys.vramAvailable), liveSys.vramUsedGb, liveSys.vramTotalGb,
                    int(liveSys.netAvailable), liveSys.activeFps, int(liveSys.fpsNeedsAdmin));

        QTemporaryDir directory;
        check(directory.isValid(), "create isolated Widgets & Controls profile");
        check(QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf")) >= 0, "load Nunito font");
        QSettings settings(directory.filePath(QStringLiteral("widgets.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));

        ControlCenter panel(settings);
        panel.show();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : panel.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && (item->accessibleName() == name || item->text() == name))
                    return item;
            }
            return nullptr;
        };

        // 1. Default close mode is Minimize button (outside clicks and pointer leaves keep panel open).
        panel.toggle();
        wait(460);
        check(panel.isExpanded(), "Control center expands");
        {
            QMouseEvent outsideClick(QEvent::MouseButtonPress, QPointF(2, 2), panel.mapToGlobal(QPoint(2, 2)),
                                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&panel, &outsideClick);
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(&panel, &leave);
            wait(550);
            check(panel.isExpanded(), "default Minimize button mode ignores outside click and pointer leave");
        }

        // Open All settings -> verify Close control center selector and switch to Click outside.
        auto *allSettings = button(QStringLiteral("All settings"));
        check(allSettings, "open All settings");
        allSettings->click();
        wait(440);
        auto *closeModeBtn = button(QStringLiteral("Close control center"));
        check(closeModeBtn && closeModeBtn->text() == QStringLiteral("Minimize button"),
              "Close control center defaults to Minimize button");
        closeModeBtn->click();
        auto *clickOutside = button(QStringLiteral("Click outside"));
        check(clickOutside && button(QStringLiteral("Leave window")),
              "offer Minimize button, Click outside, and Leave window modes");
        clickOutside->click();
        check(settings.value(QStringLiteral("Island/PanelCloseMode")).toInt() == 1,
              "persist Click outside mode");
        {
            QMouseEvent outsideClick(QEvent::MouseButtonPress, QPointF(2, 2), panel.mapToGlobal(QPoint(2, 2)),
                                     Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&panel, &outsideClick);
            wait(460);
            check(!panel.isExpanded(), "Click outside mode collapses WinLook when clicking outside");
        }

        // Switch to Leave window mode and verify leaving closes WinLook after closeDelay.
        panel.toggle();
        wait(460);
        button(QStringLiteral("All settings"))->click();
        wait(440);
        button(QStringLiteral("Close control center"))->click();
        button(QStringLiteral("Leave window"))->click();
        check(settings.value(QStringLiteral("Island/PanelCloseMode")).toInt() == 2,
              "persist Leave window mode");
        {
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(&panel, &leave);
            wait(900);
            check(!panel.isExpanded(), "Leave window mode collapses WinLook when pointer leaves");
        }

        // Reset back to Minimize button mode for navigating Plugins search and Widgets pages.
        settings.setValue(QStringLiteral("Island/PanelCloseMode"), 0);
        panel.toggle();
        wait(460);
        button(QStringLiteral("All settings"))->click();
        wait(440);

        // 2. Test Settings sidebar + uniform size across tabs + Full screen / Windowed mode + Plugins search.
        auto *sidebar = panel.findChild<QWidget *>(QStringLiteral("SettingsSidebar"));
        check(sidebar && sidebar->isVisible(), "Settings renders a clean left navigation sidebar");
        const QSize uniformSettingsSize = panel.paintedShellForTest().toAlignedRect().size();
        auto *windowModeBtn = button(QStringLiteral("Settings window mode"));
        check(windowModeBtn && windowModeBtn->text() == QStringLiteral("Windowed"),
              "Settings window defaults to Windowed mode");
        auto *toggleFs = button(QStringLiteral("Toggle settings full screen"));
        check(toggleFs, "sidebar offers one-click Full screen / Windowed toggle");
        toggleFs->click();
        wait(200);
        check(settings.value(QStringLiteral("Island/SettingsFullScreen")).toBool() &&
              panel.geometry() == panel.screen()->availableGeometry() &&
              panel.paintedShellForTest().toAlignedRect().size() == panel.screen()->availableGeometry().size(),
              "Full screen Settings mode expands cleanly to fill the display work area");
        button(QStringLiteral("Open plugins"))->click();
        wait(200);
        check(panel.paintedShellForTest().toAlignedRect().size() == panel.screen()->availableGeometry().size(),
              "Full screen Settings stays full screen across sidebar tab switches");
        button(QStringLiteral("Toggle settings full screen"))->click();
        wait(200);
        check(!settings.value(QStringLiteral("Island/SettingsFullScreen")).toBool() &&
              panel.paintedShellForTest().toAlignedRect().size() == uniformSettingsSize,
              "switching back to Windowed restores the exact uniform Settings window size");
        button(QStringLiteral("Open general"))->click();
        wait(440);
        for (const QString &nav : {QStringLiteral("Open displays"), QStringLiteral("Open alerts"),
                                   QStringLiteral("Open devices")}) {
            auto *navBtn = button(nav);
            check(navBtn, qPrintable(nav));
            QElapsedTimer tabTimer;
            tabTimer.start();
            navBtn->click();
            app.processEvents();
            const qint64 elapsedMs = tabTimer.elapsed();
            check(elapsedMs < 300, "Settings tab switch completes near-instantly without multi-second lag");
            check(panel.paintedShellForTest().toAlignedRect().size() == uniformSettingsSize,
                  "Settings tabs keep an identical window size across sidebar navigation");
        }
        auto *openPlugins = button(QStringLiteral("Open plugins"));
        check(openPlugins, "find Open plugins in sidebar");
        openPlugins->click();
        wait(440);
        check(panel.paintedShellForTest().toAlignedRect().size() == uniformSettingsSize,
              "Plugins page keeps the same Settings window size");
        check(panel.findChild<QWidget *>(QStringLiteral("SettingsSidebar")) &&
              panel.findChild<QWidget *>(QStringLiteral("SettingsSidebar"))->isVisible(),
              "sidebar remains visible on Plugins page");
        check(button(QStringLiteral("View Peripheral Battery")),
              "Peripheral Battery remains in Plugins");
        auto *searchPlugins = button(QStringLiteral("Search plugins"));
        check(searchPlugins, "Plugins page has a Search button");
        searchPlugins->click();
        wait(150);
        auto *searchField = panel.findChild<QLineEdit *>(QStringLiteral("PluginSearchField"));
        check(searchField && searchField->isVisible(), "clicking Search reveals the Plugins search bar");
        searchField->setText(QStringLiteral("Peripheral"));
        app.processEvents();
        check(button(QStringLiteral("View Peripheral Battery")) && !button(QStringLiteral("View Desktop Lyrics")),
              "typing in Plugins search filters cards live");
        searchField->setText(QStringLiteral("zzzz-no-match"));
        app.processEvents();
        wait(80);
        check(!button(QStringLiteral("View Peripheral Battery")), "unmatched search hides all plugin cards");
        check(panel.paintedShellForTest().toAlignedRect().size() == uniformSettingsSize,
              "unmatched Plugins search keeps the Settings window size unchanged");
        {
            const int shellTop = panel.paintedShellForTest().toAlignedRect().top();
            const int searchTop = searchField->mapTo(&panel, QPoint(0, 0)).y();
            auto *installedPane = panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins"));
            check(installedPane && (searchTop - shellTop) <= 110 &&
                  (installedPane->mapTo(&panel, QPoint(0, 0)).y() - (searchTop + searchField->height())) <= 30,
                  "unmatched Plugins search keeps search field and empty state anchored near the top");
        }
        auto *clearPluginSearch = button(QStringLiteral("Clear plugin search"));
        check(clearPluginSearch, "show Clear button when search query is non-empty");
        clearPluginSearch->click();
        app.processEvents();
        check(button(QStringLiteral("View Peripheral Battery")) && button(QStringLiteral("View Desktop Lyrics")),
              "clearing search restores all plugins");
        check(button(QStringLiteral("Disable YouTube Downloader")) && button(QStringLiteral("Disable unused plugins")),
              "Plugins page provides direct per-plugin Disable button and Disable unused action to save RAM");
        button(QStringLiteral("Disable unused plugins"))->click();
        wait(150);
        check(button(QStringLiteral("Enable YouTube Downloader")),
              "Disable unused plugins turns off idle plugins to save RAM");
        button(QStringLiteral("Enable YouTube Downloader"))->click();
        wait(150);
        check(button(QStringLiteral("Disable YouTube Downloader")),
              "quick Enable button on plugin card re-enables the plugin directly");

        // 3. Switch directly from Plugins to Widgets via the sidebar!
        auto *openWidgets = button(QStringLiteral("Open widgets"));
        check(openWidgets, "sidebar allows direct 1-click navigation to Widgets");
        openWidgets->click();
        wait(440);
        check(panel.paintedShellForTest().toAlignedRect().size() == uniformSettingsSize,
              "Widgets page keeps the same Settings window size");
        check(button(QStringLiteral("Add System Monitor")) &&
              button(QStringLiteral("Add Peripheral Battery")) &&
              button(QStringLiteral("Add Clock")),
              "Widgets section lists System Monitor, Peripheral Battery, and Clock");

        // Test Widgets search button too.
        button(QStringLiteral("Search widgets"))->click();
        wait(150);
        auto *widgetSearch = panel.findChild<QLineEdit *>(QStringLiteral("WidgetSearchField"));
        check(widgetSearch && widgetSearch->isVisible(), "Widgets page has a Search bar");
        widgetSearch->setText(QStringLiteral("Clock"));
        app.processEvents();
        check(button(QStringLiteral("Add Clock")) && !button(QStringLiteral("Add System Monitor")),
              "Widgets search filters live");
        widgetSearch->setText(QStringLiteral("zzzz-no-match"));
        app.processEvents();
        wait(80);
        {
            const int shellTop = panel.paintedShellForTest().toAlignedRect().top();
            const int searchTop = widgetSearch->mapTo(&panel, QPoint(0, 0)).y();
            auto *activePane = panel.findChild<QWidget *>(QStringLiteral("ActiveWidgets"));
            check(activePane && (searchTop - shellTop) <= 110 &&
                  (activePane->mapTo(&panel, QPoint(0, 0)).y() - (searchTop + widgetSearch->height())) <= 30,
                  "unmatched Widgets search keeps search field and empty state anchored near the top");
        }
        button(QStringLiteral("Clear widget search"))->click();
        app.processEvents();

        // Add all three widgets to the desktop and verify they render cleanly.
        button(QStringLiteral("Add System Monitor"))->click();
        wait(200);
        button(QStringLiteral("Add Peripheral Battery"))->click();
        wait(200);
        button(QStringLiteral("Add Clock"))->click();
        wait(200);

        auto *sysOverlay = panel.desktopWidgetForTest(DesktopWidgets::systemMonitorId);
        auto *batOverlay = panel.desktopWidgetForTest(DesktopWidgets::peripheralBatteryId);
        auto *clkOverlay = panel.desktopWidgetForTest(DesktopWidgets::clockId);
        check(sysOverlay && sysOverlay->isVisible() &&
              batOverlay && batOverlay->isVisible() &&
              clkOverlay && clkOverlay->isVisible(),
              "all three desktop overlay widgets appear on desktop");

        // Feed rich System Monitor sample (temps, VRAM, network, FPS) and verify rendering.
        SystemMonitorSample sample;
        sample.cpuPercent = 42;
        sample.cpuTempC = 64;
        sample.ramPercent = 68;
        sample.ramUsedGb = 21.8;
        sample.ramTotalGb = 32.0;
        sample.gpuPercent = 76;
        sample.gpuTempC = 61;
        sample.gpuAvailable = true;
        sample.gpuName = QStringLiteral("Radeon RX 9060 XT");
        sample.vramPercent = 40;
        sample.vramUsedGb = 6.4;
        sample.vramTotalGb = 16.0;
        sample.vramAvailable = true;
        sample.netDownBps = 14500000.0;
        sample.netUpBps = 1200000.0;
        sample.netAvailable = true;
        sample.activeFps = 144;
        sample.activeFpsApp = QStringLiteral("Benchmark");
        panel.setSystemMonitorSampleForTest(sample);
        panel.setPeripheralBatteriesForTest({
            {QStringLiteral("w-1"), QStringLiteral("WH-1000XM5"), QStringLiteral("Bluetooth"),
             PeripheralKind::Headphones, PeripheralPowerState::Charging, 78, true, false}
        });
        check(!sysOverlay->grab().isNull() && !batOverlay->grab().isNull() && !clkOverlay->grab().isNull(),
              "all three desktop widgets render crisp frames");

        // 4. Customize System Monitor: verify transparent backdrop, all 4 display styles, new metrics, & overlay level.
        button(QStringLiteral("Customize System Monitor"))->click();
        wait(440);
        auto *backdropBtn = button(QStringLiteral("Widget background style"));
        check(backdropBtn, "Widget details expose Background style selector");
        backdropBtn->click();
        auto *transparentChoice = button(QStringLiteral("Transparent"));
        check(transparentChoice, "Background style offers Transparent option");
        transparentChoice->click();
        check(settings.value(QStringLiteral("Widgets/system-monitor/Backdrop")).toInt() == int(WidgetBackdrop::Transparent),
              "persist Transparent widget backdrop");
        auto *chartStyleBtn = button(QStringLiteral("System monitor display style"));
        check(chartStyleBtn, "System Monitor exposes Display style selector");
        for (const auto &[label, expectedStyle] : QList<QPair<QString, int>>{
                 {QStringLiteral("Pie & rings"), int(SystemMonitorStyle::Rings)},
                 {QStringLiteral("Line graph"), int(SystemMonitorStyle::Line)},
                 {QStringLiteral("Minimal text"), int(SystemMonitorStyle::MinimalText)},
                 {QStringLiteral("Bars"), int(SystemMonitorStyle::Bars)}}) {
            chartStyleBtn->click();
            auto *choice = button(label);
            check(choice, qPrintable(label));
            choice->click();
            check(settings.value(QStringLiteral("Widgets/system-monitor/Style")).toInt() == expectedStyle,
                  "persist selected System Monitor display style");
            panel.setSystemMonitorSampleForTest(sample);
            check(!sysOverlay->grab().isNull(), "render System Monitor cleanly in each display style");
        }
        check(button(QStringLiteral("Show CPU temperature")) &&
              button(QStringLiteral("Show GPU temperature")) &&
              button(QStringLiteral("Show VRAM usage")) &&
              button(QStringLiteral("Show network speed")) &&
              button(QStringLiteral("Show active game FPS")),
              "System Monitor details expose CPU temp, GPU temp, VRAM, network speed, and FPS toggles");
        auto *layerBtn = button(QStringLiteral("Widget overlay level"));
        check(layerBtn, "System Monitor details expose Overlay level selector");
        layerBtn->click();
        auto *gameOverlayChoice = button(QStringLiteral("On top of everything"));
        check(button(QStringLiteral("On desktop")) && button(QStringLiteral("Above windows")) && gameOverlayChoice,
              "Overlay level offers On desktop, Above windows, and On top of everything");
        gameOverlayChoice->click();
        check(settings.value(QStringLiteral("Widgets/system-monitor/Layer")).toInt() == int(WidgetLayer::GameOverlay),
              "persist Game overlay layer choice");
        button(QStringLiteral("Compact layout"))->click();
        wait(100);
        check(!sysOverlay->grab().isNull(), "compact System Monitor performance HUD renders cleanly");
        button(QStringLiteral("Compact layout"))->click();
        button(QStringLiteral("Back"))->click();
        wait(440);

        // 5. Customize Clock: test edge-drag resizing, font picker, and format toggles.
        button(QStringLiteral("Customize Clock"))->click();
        wait(440);
        auto *h24 = button(QStringLiteral("24-hour clock"));
        auto *secs = button(QStringLiteral("Show seconds"));
        auto *compactClock = button(QStringLiteral("Compact layout"));
        auto *fontBtn = button(QStringLiteral("Clock font"));
        check(h24 && secs && compactClock && fontBtn, "Clock widget details expose format, font, and compact controls");
        h24->click();
        secs->click();
        fontBtn->click();
        auto *segoeChoice = button(QStringLiteral("Segoe UI"));
        if (!segoeChoice)
            segoeChoice = button(QStringLiteral("Arial"));
        check(segoeChoice, "Clock font selector lists installed system fonts");
        const auto chosenFont = segoeChoice->text();
        segoeChoice->click();
        check(settings.value(QStringLiteral("Widgets/desktop-clock/FontFamily")).toString() == chosenFont,
              "persist selected Clock font family");

        // Drag bottom-right edge of Clock widget to resize interactively.
        const QSize beforeResize = clkOverlay->size();
        const QPoint localEdge(clkOverlay->width() - 14, clkOverlay->height() - 14);
        const QPoint globalEdge = clkOverlay->mapToGlobal(localEdge);
        const QPoint globalEnd = globalEdge + QPoint(92, 48);
        {
            QMouseEvent press(QEvent::MouseButtonPress, localEdge, globalEdge,
                              Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(clkOverlay, &press);
            QMouseEvent move(QEvent::MouseMove, clkOverlay->mapFromGlobal(globalEnd), globalEnd,
                             Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(clkOverlay, &move);
            QMouseEvent release(QEvent::MouseButtonRelease, clkOverlay->mapFromGlobal(globalEnd), globalEnd,
                                Qt::LeftButton, Qt::NoButton, Qt::NoModifier);
            QCoreApplication::sendEvent(clkOverlay, &release);
        }
        wait(120);
        check(clkOverlay->width() > beforeResize.width() + 50 &&
              clkOverlay->height() > beforeResize.height() + 25 &&
              settings.value(QStringLiteral("Widgets/desktop-clock/CustomSize")).toSize().isValid(),
              "dragging Clock edges resizes the widget and persists custom size");
        check(!clkOverlay->grab().isNull(), "resized Clock with custom font renders cleanly");

        auto *resetSizeBtn = button(QStringLiteral("Reset size"));
        check(resetSizeBtn, "Clock details show Reset size after resizing");
        resetSizeBtn->click();
        wait(120);
        check(!settings.value(QStringLiteral("Widgets/desktop-clock/CustomSize")).isValid(),
              "Reset size restores automatic Clock sizing");

        auto *compactClockAfter = button(QStringLiteral("Compact layout"));
        check(compactClockAfter, "Compact layout toggle stays present after resetting Clock size");
        compactClockAfter->click();
        check(settings.value(QStringLiteral("Widgets/desktop-clock/Use24Hour")).toBool() &&
              settings.value(QStringLiteral("Widgets/desktop-clock/ShowSeconds")).toBool() &&
              settings.value(QStringLiteral("Widgets/desktop-clock/Compact")).toBool(),
              "persist Clock desktop widget preferences");

        button(QStringLiteral("Back"))->click();
        wait(440);
        auto *hideAll = button(QStringLiteral("Hide all desktop widgets"));
        check(hideAll, "show Hide all button when widgets are active");
        hideAll->click();
        wait(200);
        check(!panel.desktopWidgetForTest(DesktopWidgets::systemMonitorId) &&
              !panel.desktopWidgetForTest(DesktopWidgets::peripheralBatteryId) &&
              !panel.desktopWidgetForTest(DesktopWidgets::clockId),
              "Hide all removes all desktop widgets cleanly");

        // 6. Verify Shortcut · Toggle + Open Control center directly does NOT minimize immediately
        //    in Click outside or Leave window close modes, and collapses cleanly on second press.
        panel.toggle();
        wait(460);
        settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        settings.setValue(QStringLiteral("Island/ShortcutOpensControlCenter"), true);
        for (const int closeMode : {1, 2}) {
            settings.setValue(QStringLiteral("Island/PanelCloseMode"), closeMode);
            check(panel.sendGlobalShortcutForTest(), "trigger shortcut toggle direct open");
            wait(220);
            if (closeMode == 1) {
                QEvent deactivate(QEvent::ActivationChange);
                QCoreApplication::sendEvent(&panel, &deactivate);
            } else {
                QEvent leave(QEvent::Leave);
                QCoreApplication::sendEvent(&panel, &leave);
            }
            wait(650);
            check(panel.isExpanded(), "shortcut toggle direct open stays open instead of minimizing instantly");
            check(panel.sendGlobalShortcutForTest(), "second shortcut press collapses cleanly");
            wait(460);
            check(!panel.isExpanded(), "second shortcut press closes Control center");
        }

        std::puts("Desktop Widgets, expanded System Monitor, Game Overlay, Resizable Clock + Fonts, Settings Sidebar, and Shortcut Toggle passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--screen-tools")) {
        const QColor sampleColor(QStringLiteral("#38BDF8"));
        check(ScreenTools::formatHex(sampleColor, false) == QStringLiteral("#38BDF8") &&
              ScreenTools::formatHex(sampleColor, true) == QStringLiteral("#38bdf8") &&
              ScreenTools::formatRgb(sampleColor) == QStringLiteral("RGB(56, 189, 248)"),
              "format picked colors in uppercase/lowercase HEX and RGB");

        check(QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf")) >= 0,
              "load Nunito font");
        // Exercise offline Windows.Media.Ocr directly on a rendered high-contrast image.
        QImage sample(480, 120, QImage::Format_ARGB32);
        sample.fill(Qt::white);
        {
            QPainter p(&sample);
            p.setRenderHint(QPainter::TextAntialiasing);
            QFont font(QStringLiteral("Nunito"), 32, QFont::Bold);
            p.setFont(font);
            p.setPen(Qt::black);
            p.drawText(sample.rect(), Qt::AlignCenter, QStringLiteral("WinLook OCR 2026"));
        }
        const auto languages = ScreenTools::availableOcrLanguages();
        const auto ocr = ScreenTools::recognizeImage(sample);
        if (!languages.isEmpty()) {
            check(ocr.ok && (ocr.text.contains(QStringLiteral("WinLook"), Qt::CaseInsensitive) ||
                             ocr.text.contains(QStringLiteral("2026"))),
                  "Windows.Media.Ocr recognizes rendered text offline");
            std::printf("Offline Windows OCR recognized: %s\n", qPrintable(ocr.text.simplified()));
        } else {
            check(ocr.engineUnavailable && !ocr.error.isEmpty(),
                  "report cleanly when no Windows OCR language pack is installed");
        }

        QTemporaryDir directory;
        check(directory.isValid(), "create isolated Screen Tools settings");
        QSettings settings(directory.filePath(QStringLiteral("screen-tools.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));
        ControlCenter panel(settings);
        panel.show();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : panel.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && (item->accessibleName() == name || item->text() == name))
                    return item;
            }
            return nullptr;
        };
        auto *banner = panel.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        check(banner, "find shared pill banner");

        panel.triggerColorPickedForTest(sampleColor);
        wait(800);
        check(QApplication::clipboard()->text() == QStringLiteral("#38BDF8"),
              "Eyedropper copies uppercase #HEX to clipboard");
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("Color copied · #38BDF8"),
              "Eyedropper flashes the color swatch banner in the pill");
        const auto grabbed = banner->grab().toImage();
        const int swatchCenterX = qRound(33 * banner->devicePixelRatioF());
        check(grabbed.pixelColor(swatchCenterX, grabbed.height() / 2) == sampleColor,
              "the pill banner paints the exact picked color swatch");

        panel.triggerOcrResultForTest(QStringLiteral("Hello WinLook\nSecond line"), 2);
        wait(200);
        check(QApplication::clipboard()->text() == QStringLiteral("Hello WinLook\nSecond line"),
              "Instant OCR copies recognized multi-line text to clipboard");
        const auto bannerLabels = banner->findChildren<QLabel *>();
        const auto hasLabel = [&](const QString &text) {
            return std::any_of(bannerLabels.cbegin(), bannerLabels.cend(), [&](const QLabel *label) {
                return label->isVisible() && label->text() == text;
            });
        };
        check(banner->isVisible() && hasLabel(QStringLiteral("Instant OCR")) &&
              hasLabel(QStringLiteral("Copied 2 lines")),
              "Instant OCR displays a confirmation banner in the pill");

        panel.toggle();
        wait(460);
        check(button(QStringLiteral("Eyedropper")) && button(QStringLiteral("OCR")),
              "Control center shows both Eyedropper and OCR Quick Actions");
        auto *allSettings = button(QStringLiteral("All settings"));
        check(allSettings, "open settings");
        allSettings->click();
        wait(440);
        auto *plugins = button(QStringLiteral("Open plugins"));
        check(plugins, "open Plugins");
        plugins->click();
        wait(440);
        auto *details = button(QStringLiteral("View Screen Tools"));
        check(details, "find Screen Tools in Plugins");
        details->click();
        wait(440);
        auto *lowercaseToggle = button(QStringLiteral("Lowercase #hex codes"));
        check(lowercaseToggle && !lowercaseToggle->isChecked(), "lowercase HEX starts off");
        lowercaseToggle->click();
        check(settings.value(QStringLiteral("Island/ScreenToolsLowercaseHex")).toBool(), "persist lowercase HEX toggle");
        auto *chip = button(QStringLiteral("Copy color #38BDF8"));
        check(chip, "show recent picked color swatch chip");
        chip->click();
        check(QApplication::clipboard()->text() == QStringLiteral("#38bdf8"),
              "clicking a recent swatch respects the lowercase preference");

        auto *disable = button(QStringLiteral("Disable"));
        check(disable, "disable Screen Tools plugin");
        disable->click();
        wait(440);
        auto *back = button(QStringLiteral("Back"));
        check(back, "return to Plugins");
        back->click();
        wait(440);
        auto *done = button(QStringLiteral("Done"));
        check(done, "return to All settings");
        done->click();
        wait(440);
        done = button(QStringLiteral("Done"));
        check(done, "return to Control center");
        done->click();
        wait(440);
        check(!button(QStringLiteral("Eyedropper")) && !button(QStringLiteral("OCR")),
              "disabling Screen Tools hides Eyedropper and OCR tiles");
        std::puts("Screen Tools (Eyedropper swatch flash, offline Windows OCR, recent swatches, plugin toggle) passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--peripheral-battery")) {
        check(PeripheralBatteryMonitor::cleanDeviceName(QStringLiteral("WH-1000XM5 Hands-Free AG Audio")) ==
                  QStringLiteral("WH-1000XM5") &&
              PeripheralBatteryMonitor::cleanDeviceName(QStringLiteral("MX Master 3S (Bluetooth)")) ==
                  QStringLiteral("MX Master 3S"),
              "clean Bluetooth profile suffixes from peripheral names");
        check(PeripheralBatteryMonitor::inferKind(QStringLiteral("Sony WH-1000XM5")) == PeripheralKind::Headphones &&
              PeripheralBatteryMonitor::inferKind(QStringLiteral("MX Master 3S")) == PeripheralKind::Mouse &&
              PeripheralBatteryMonitor::inferKind(QStringLiteral("Keychron K2")) == PeripheralKind::Keyboard &&
              PeripheralBatteryMonitor::inferKind(QStringLiteral("Xbox Wireless Controller")) == PeripheralKind::Gamepad &&
              PeripheralBatteryMonitor::inferKind(QStringLiteral("Surface Slim Pen")) == PeripheralKind::Stylus,
              "classify peripheral icons by name and category");

        // Verify live Windows scan completes cleanly without crashing.
        const auto liveDevices = PeripheralBatteryMonitor::scanWindowsDevices(false);
        std::printf("Live Windows peripheral battery scan found %d device(s).\n", int(liveDevices.size()));
        for (const auto &d : liveDevices) {
            std::printf("  - %s [%s]: %s (%s)\n",
                        qPrintable(d.name), qPrintable(d.source), qPrintable(d.percentLabel()),
                        qPrintable(d.statusLabel(20)));
        }

        QTemporaryDir directory;
        check(directory.isValid(), "create isolated Peripheral Battery settings");
        check(QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf")) >= 0,
              "load Nunito font");
        QSettings settings(directory.filePath(QStringLiteral("peripheral-battery.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));
        ControlCenter panel(settings);
        panel.show();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : panel.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && (item->accessibleName() == name || item->text() == name))
                    return item;
            }
            return nullptr;
        };
        auto *banner = panel.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        check(banner, "find shared pill banner");

        PeripheralBatteryInfo headset{
            QStringLiteral("dev-headset"), QStringLiteral("WH-1000XM5"), QStringLiteral("Bluetooth"),
            PeripheralKind::Headphones, PeripheralPowerState::Discharging, 85, true, false};
        PeripheralBatteryInfo mouse{
            QStringLiteral("dev-mouse"), QStringLiteral("MX Master 3S"), QStringLiteral("Bluetooth LE"),
            PeripheralKind::Mouse, PeripheralPowerState::Discharging, 64, true, false};
        PeripheralBatteryInfo offlineKeyboard{
            QStringLiteral("dev-kb"), QStringLiteral("Keychron K2"), QStringLiteral("Bluetooth"),
            PeripheralKind::Keyboard, PeripheralPowerState::Discharging, 42, false, false};

        // First snapshot sets the quiet startup baseline.
        panel.setPeripheralBatteriesForTest({headset, offlineKeyboard});
        wait(150);
        check(!banner->isVisible(), "initial peripheral battery baseline stays quiet");

        // Newly connected peripheral triggers a pill wave alert.
        panel.setPeripheralBatteriesForTest({headset, mouse, offlineKeyboard});
        wait(200);
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("MX Master 3S · 64%"),
              "connecting a peripheral shows its battery wave alert in the pill");

        // Low and critical thresholds trigger distinct alerts.
        mouse.percent = 18;
        panel.setPeripheralBatteriesForTest({headset, mouse, offlineKeyboard});
        wait(200);
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("MX Master 3S · Battery low · 18%"),
              "dropping below threshold shows a low peripheral battery alert");

        mouse.percent = 8;
        panel.setPeripheralBatteriesForTest({headset, mouse, offlineKeyboard});
        wait(200);
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("MX Master 3S · Battery critical · 8%"),
              "dropping to critical shows a critical peripheral battery alert");

        // Charging start and full charge transitions.
        headset.power = PeripheralPowerState::Charging;
        panel.setPeripheralBatteriesForTest({headset, mouse, offlineKeyboard});
        wait(200);
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("WH-1000XM5 · Charging · 85%"),
              "charging transition displays a charging wave alert");

        headset.percent = 100;
        headset.power = PeripheralPowerState::Full;
        panel.setPeripheralBatteriesForTest({headset, mouse, offlineKeyboard});
        wait(200);
        check(banner->isVisible() && banner->accessibleName() == QStringLiteral("WH-1000XM5 · Fully charged · 100%"),
              "reaching 100% displays a fully charged wave alert");

        // Verify Control Center card lists only connected devices by default.
        panel.toggle();
        wait(460);
        auto *card = panel.findChild<QWidget *>(QStringLiteral("PeripheralBatteryCard"));
        check(card && card->isVisible(), "Control center displays the Peripheral Battery card");
        check(card->findChildren<QWidget *>(QStringLiteral("PeripheralBatteryRow")).size() == 2,
              "only connected peripherals appear by default");

        // Open Peripheral Battery plugin settings and enable compact idle pill + disconnected devices.
        auto *allSettings = button(QStringLiteral("All settings"));
        check(allSettings, "open settings");
        allSettings->click();
        wait(440);
        auto *plugins = button(QStringLiteral("Open plugins"));
        check(plugins, "open Plugins");
        plugins->click();
        wait(440);
        auto *details = button(QStringLiteral("View Peripheral Battery"));
        check(details, "find Peripheral Battery in Plugins");
        details->click();
        wait(440);
        auto *compactToggle = button(QStringLiteral("Show in compact pill when idle"));
        check(compactToggle && !compactToggle->isChecked(), "compact peripheral pill starts off");
        compactToggle->click();
        auto *disconnectedToggle = button(QStringLiteral("Show disconnected devices"));
        check(disconnectedToggle && !disconnectedToggle->isChecked(), "disconnected devices toggle starts off");
        disconnectedToggle->click();
        wait(200);

        auto *back = button(QStringLiteral("Back"));
        back->click();
        wait(440);
        button(QStringLiteral("Done"))->click();
        wait(440);
        button(QStringLiteral("Done"))->click();
        wait(440);
        card = panel.findChild<QWidget *>(QStringLiteral("PeripheralBatteryCard"));
        check(card && card->findChildren<QWidget *>(QStringLiteral("PeripheralBatteryRow")).size() == 3,
              "enabling disconnected devices shows paired offline peripherals in the card");

        panel.toggle();
        wait(460);
        auto *compact = panel.findChild<QWidget *>(QStringLiteral("CompactPeripheralBattery"));
        check(compact && compact->isVisible(),
              "compact idle pill shows connected peripheral battery when enabled");
        std::puts("Peripheral Battery (Windows scanner, transitions, card, compact pill, settings) passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--codex-window")) {
        const auto expected = app.arguments().value(2).toUInt();
        check(expected && codexTargetMatchesForTest(expected), "find the running Codex window or package with a stale PID");
        std::puts("Codex activation target matched by its Windows package identity.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--optional-plugins")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create isolated plugin directory");
        qputenv("WINLOOK_FIXTURE_PLUGIN_DIR", directory.path().toUtf8());
        auto &network = LocalPlugin::networkMeter();
        auto &bookmarks = LocalPlugin::videoBookmarks();
        const QDir modules(app.arguments().value(2));
        check(!network.installed() && !bookmarks.installed(), "fresh installation has neither optional plugin");
        check(!network.install(modules.filePath(bookmarks.fileName())) &&
              !bookmarks.install(modules.filePath(network.fileName())), "reject a mismatched plugin file");
        check(network.install(modules.filePath(network.fileName())) &&
              bookmarks.install(modules.filePath(bookmarks.fileName())), "install both separate matching plugin files");
        NetworkMeter meter;
        meter.setEnabled(true);
        check(meter.isEnabled(), "load the installed network module");
        QSettings settings(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        VideoBookmarks store(settings);
        VideoBookmark item;
        item.id = QStringLiteral("1");
        item.page = QStringLiteral("https://example.com/video");
        item.title = QStringLiteral("Example video");
        item.site = QStringLiteral("example.com");
        item.saved = QDateTime::currentDateTimeUtc();
        check(store.save(item) && store.entries().size() == 1, "the installed bookmark module persists entries");
        meter.setEnabled(false);
        check(network.remove() && bookmarks.remove(), "remove both optional files after use");
        meter.setEnabled(true);
        check(!meter.isEnabled() && store.entries().isEmpty(), "removed plugins cannot run");
        check(bookmarks.install(modules.filePath(bookmarks.fileName())) && store.entries().size() == 1,
              "restoring the bookmark plugin preserves saved bookmarks");
        check(bookmarks.remove(), "release the restored bookmark module");
        std::puts("Optional plugin install, verification, loading, removal, and bookmark restore passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--network-meter")) {
        NetworkInterface wifi;
        wifi.id = QStringLiteral("wifi");
        wifi.name = QStringLiteral("Wi-Fi");
        wifi.network = QStringLiteral("home");
        wifi.luid = 1;
        wifi.received = 2000;
        wifi.sent = 1000;
        wifi.connected = wifi.physical = true;
        wifi.routeMetric = 30;
        auto vpn = wifi;
        vpn.id = QStringLiteral("vpn");
        vpn.luid = 2;
        vpn.physical = false;
        vpn.routeMetric = 1;
        vpn.received = 1000000000;
        auto ethernet = wifi;
        ethernet.id = QStringLiteral("ethernet");
        ethernet.luid = 3;
        ethernet.routeMetric = 10;
        const QList<NetworkInterface> adapters{wifi, vpn, ethernet};
        check(NetworkMeter::choose(adapters, {})->id == ethernet.id, "automatic selection prefers the lowest-metric physical adapter");
        check(NetworkMeter::choose(adapters, vpn.id)->id == vpn.id, "manual selection can measure the VPN alone");
        check(!NetworkMeter::choose(adapters, QStringLiteral("missing")), "unavailable manual adapter stays disconnected");

        NetworkSession session;
        session.reset(1000);
        session.sample(&wifi, 1000);
        session.sample(&wifi, 2000);
        check(session.downloadRate == 0 && session.uploadRate == 0, "idle counters give zero rates");
        wifi.received += 1500;
        wifi.sent += 300;
        session.sample(&wifi, 3250);
        check(session.downloaded == 1500 && session.uploaded == 300 &&
              session.downloadRate == 1200 && session.uploadRate == 240, "both counter deltas use actual elapsed time");
        const auto checkBaseline = [&] {
            check(session.downloaded == 1500 && session.uploaded == 300 &&
                  session.downloadRate == 0 && session.uploadRate == 0, "a fresh baseline preserves totals and clears rates");
        };
        session.sample(&vpn, 4250);
        checkBaseline();
        session.sample(nullptr, 5250);
        vpn.received += 30000;
        session.sample(&vpn, 6250);
        checkBaseline();
        vpn.received = 1;
        session.sample(&vpn, 7250);
        checkBaseline();
        vpn.network = QStringLiteral("new-network");
        vpn.received += 30000;
        session.sample(&vpn, 8250);
        checkBaseline();
        vpn.luid = 10;
        vpn.received += 30000;
        session.sample(&vpn, 9250);
        checkBaseline();
        vpn.received += 30000;
        session.sample(&vpn, 19250);
        checkBaseline();
        session.rebaseline();
        vpn.received += 30000;
        session.sample(&vpn, 20250);
        checkBaseline();
        session.reset(20250);
        check(!session.downloaded && !session.uploaded && session.elapsed(21484) == 1234,
              "reset clears both totals and starts a fresh clock");
        check(NetworkMeter::rate(1550000) == QStringLiteral("12.4 Mbps") &&
              NetworkMeter::rate(102500) == QStringLiteral("820 Kbps") &&
              NetworkMeter::rate(0) == QStringLiteral("0 bps") &&
              NetworkMeter::bytes(1234000) == QStringLiteral("1.2 MB") &&
              NetworkMeter::bytes(999999) == QStringLiteral("1 MB") &&
              NetworkMeter::duration(5232000) == QStringLiteral("01:27:12"), "network units and clock format");

        QTemporaryDir directory;
        check(directory.isValid(), "create isolated network meter settings");
        check(QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf")) >= 0,
              "load the same Nunito font as WinLook");
        qputenv("LOCALAPPDATA", directory.filePath(QStringLiteral("profile")).toUtf8());
        QSettings settings(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        const auto theme = app.arguments().value(2);
        if (!theme.isEmpty())
            settings.setValue(QStringLiteral("Island/Theme"), theme);
        const auto key = QStringLiteral("Island/NetworkMeterEnabled");
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto button = [](const ControlCenter &panel, const QString &name) -> QAbstractButton * {
            for (auto *candidate : panel.findChildren<QAbstractButton *>()) {
                if (candidate->isVisible() && (candidate->accessibleName() == name || candidate->text() == name))
                    return candidate;
            }
            return nullptr;
        };
        {
            ControlCenter panel(settings);
            panel.show();
            auto *rates = panel.findChild<QWidget *>(QStringLiteral("CompactNetworkRates"));
            check(rates && !rates->isVisible(), "Network Meter starts hidden");
            panel.toggle();
            wait(440);
            auto *allSettings = button(panel, QStringLiteral("All settings"));
            check(allSettings, "open settings from the expanded pill");
            allSettings->click();
            wait(440);
            auto *plugins = button(panel, QStringLiteral("Open plugins"));
            check(plugins, "find the Plugins page");
            plugins->click();
            wait(440);
            auto *meter = button(panel, QStringLiteral("View Network Meter"));
            check(meter, "open the Network Meter plugin details");
            meter->click();
            wait(440);
            auto *toggle = button(panel, QStringLiteral("Show network meter"));
            check(toggle && !toggle->isChecked(), "the Network Meter toggle is off by default");
            toggle->click();
            check(settings.value(key).toBool(), "enabling persists the setting");
            toggle->click();
            check(!settings.value(key).toBool(), "disabling persists the setting");
            toggle->click();
        }
        {
            ControlCenter panel(settings);
            panel.show();
            wait(400);
            auto *rates = panel.findChild<QWidget *>(QStringLiteral("CompactNetworkRates"));
            check(rates && rates->isVisible(), "launch with the saved setting shows the compact rates");
            const QRect area = panel.screen()->availableGeometry();
            const int pillLeft = rates->mapToGlobal(QPoint()).x();
            check(qAbs(2 * (pillLeft - area.left()) + rates->width() - area.width()) <= 2,
                  "the compact pill stays horizontally centered on its display");
            auto *downloadRate = rates->findChild<QLabel *>(QStringLiteral("CompactDownloadRate"));
            auto *uploadRate = rates->findChild<QLabel *>(QStringLiteral("CompactUploadRate"));
            check(downloadRate && uploadRate, "use separate slots for upload and download");
            if (downloadRate->isVisible()) {
                check(downloadRate->alignment() == Qt::AlignCenter && uploadRate->alignment() == Qt::AlignCenter,
                      "center the download and upload text in their slots");
                check(downloadRate->height() == uploadRate->height() && downloadRate->width() == uploadRate->width(),
                      "give compact rates equal-sized slots");
                const auto downloadSlot = downloadRate->geometry();
                const auto uploadSlot = uploadRate->geometry();
                check(downloadSlot.y() == uploadSlot.y() && downloadSlot.right() < uploadSlot.left(),
                      "normal compact width shows both rates on one line");
                check(downloadSlot.left() == rates->width() - uploadSlot.right() - 1,
                      "leave the same outer margin on both sides");
                downloadRate->setText(QStringLiteral("↓ 1000 Mbps"));
                uploadRate->setText(QStringLiteral("↑ 1 bps"));
                app.processEvents();
                check(downloadRate->geometry() == downloadSlot && uploadRate->geometry() == uploadSlot &&
                      downloadRate->fontMetrics().horizontalAdvance(downloadRate->text()) <= downloadSlot.width(),
                      "a four-digit rate fits without moving either slot");
                downloadRate->setText(QStringLiteral("↓ 1 bps"));
                uploadRate->setText(QStringLiteral("↑ 1000 Mbps"));
                app.processEvents();
                check(downloadRate->geometry() == downloadSlot && uploadRate->geometry() == uploadSlot &&
                      uploadRate->fontMetrics().horizontalAdvance(uploadRate->text()) <= uploadSlot.width(),
                      "a wide upload rate keeps the exact spacing");
            }
            std::printf("Compact rates fit in %d px on a %d px logical display.\n", rates->width(), panel.screen()->size().width());
            panel.toggle();
            wait(440);
            auto *reset = button(panel, QStringLiteral("Reset session"));
            check(reset, "the expanded pill shows the reset control");
            auto *card = panel.findChild<QWidget *>(QStringLiteral("NetworkMeterCard"));
            check(card && card->isVisible(), "find the Network Meter card in Control center");
            auto *grid = qobject_cast<QGridLayout *>(card->parentWidget()->layout());
            check(grid, "the Network Meter shares the panel grid");
            int row, column, rows, columns;
            grid->getItemPosition(grid->indexOf(card), &row, &column, &rows, &columns);
            const int width = area.width();
            check(rows == 1 && column == 0 && columns == (width >= 756 ? 2 : 1),
                  "the meter uses a single row spanning the two available columns");
            const auto labels = card->findChildren<QLabel *>();
            const auto description = std::find_if(labels.cbegin(), labels.cend(), [](const auto *label) {
                return label->text() == QStringLiteral("Includes local network traffic.");
            });
            const auto downloaded = std::find_if(labels.cbegin(), labels.cend(), [](const auto *label) {
                return label->text() == QStringLiteral("Downloaded");
            });
            check(description != labels.cend() && downloaded != labels.cend(), "find the live and session details");
            check(((*downloaded)->mapTo(card, QPoint()).x() > (*description)->mapTo(card, QPoint()).x()) == (columns == 2),
                  "details sit side by side at wide widths and stack at narrow widths");
            reset->click();
            check(settings.value(key).toBool(), "reset leaves the meter enabled");
            auto *allSettings = button(panel, QStringLiteral("All settings"));
            check(allSettings, "open Panel layout settings");
            allSettings->click();
            wait(440);
            auto *layoutToggle = button(panel, QStringLiteral("Network Meter"));
            check(layoutToggle && layoutToggle->isChecked(), "Network Meter is listed in Panel layout");
            layoutToggle->click();
            auto *done = button(panel, QStringLiteral("Done"));
            check(done, "return to Control center");
            done->click();
            wait(440);
            check(!button(panel, QStringLiteral("Reset session")), "Panel layout hides the entire Network Meter card");
            panel.toggle();
            wait(440);
            check(rates->isVisible() && settings.value(key).toBool(), "hiding the card keeps the compact meter enabled");
        }
        {
            QSettings reopened(settings.fileName(), QSettings::IniFormat);
            reopened.setValue(QStringLiteral("Plugins/agent-status/Removed"), false);
            ControlCenter panel(reopened);
            panel.show();
            wait(440);
            auto *rates = panel.findChild<QWidget *>(QStringLiteral("CompactNetworkRates"));
            check(rates && rates->isVisible(), "the compact meter is still visible after restart");
            Playback music;
            music.identity = QStringLiteral("fixture-music");
            music.title = QStringLiteral("Test track");
            music.playing = true;
            panel.setPlayback(music);
            check(!rates->isVisible(), "music takes the compact pill");
            panel.setPlayback({});
            check(rates->isVisible(), "rates return when music stops");
            panel.showUpdateStatus(QStringLiteral("Fixture alert"), true, false);
            check(!rates->isVisible(), "an alert takes the compact pill");
            panel.showUpdateStatus({}, false, false);
            check(rates->isVisible(), "rates return when the alert clears");
            QSaveFile event(AgentStatus::folder() + u'/' + QString(64, u'a') + QStringLiteral(".json"));
            const QByteArray status = R"({"client":"Codex","title":"Review changes","state":"working"})";
            check(event.open(QIODevice::WriteOnly) && event.write(status) == status.size() && event.commit(),
                  "publish a Codex activity in the isolated profile");
            for (int attempt = 0; attempt < 20 && !button(panel, QStringLiteral("Open Codex")); ++attempt)
                wait(100);
            check(button(panel, QStringLiteral("Open Codex")) && !rates->isVisible(),
                  "agent activity takes the compact pill");
            check(QFile::remove(event.fileName()), "clear the test agent activity");
            for (int attempt = 0; attempt < 20 && !rates->isVisible(); ++attempt)
                wait(100);
            check(rates->isVisible(), "rates return when the pill is idle again");
            panel.toggle();
            wait(440);
            check(!button(panel, QStringLiteral("Reset session")), "the hidden panel card stays hidden after restart");
        }
        std::puts("Network meter delta, reset, formatting, and Windows pill checks passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--network-meter-live")) {
        NetworkMeter meter;
        check(meter.adapters().isEmpty(), "the disabled meter has no adapter snapshot");
        meter.setEnabled(true);
        for (const auto &adapter : meter.adapters())
            std::printf("Adapter: %s (%s)\n", qPrintable(adapter.name), adapter.connected ? "up" : "down");
        const auto requested = app.arguments().value(2);
        if (requested == QStringLiteral("--transitions")) {
            const auto snapshot = meter.adapters();
            const auto primary = NetworkMeter::choose(snapshot, {});
            check(primary, "a connected adapter is available for transition testing");
            const auto secondary = std::find_if(snapshot.cbegin(), snapshot.cend(), [primary](const auto &adapter) {
                return adapter.connected && !adapter.physical && adapter.id != primary->id;
            });
            check(secondary != snapshot.cend(), "a second connected interface is available");
            QEventLoop wait;
            QTimer::singleShot(1000, &wait, &QEventLoop::quit);
            wait.exec();
            meter.sample();
            const auto before = meter.session();
            const auto checkBaseline = [&] {
                check(meter.session().downloaded == before.downloaded && meter.session().uploaded == before.uploaded &&
                      !meter.session().downloadRate && !meter.session().uploadRate, "live transition keeps totals with zero baseline rates");
            };
            meter.setAdapter(secondary->id);
            check(meter.measuredAdapter() == secondary->name, "select an alternate connected adapter");
            checkBaseline();
            meter.setAdapter(QStringLiteral("unavailable-id"));
            check(meter.measuredAdapter().isEmpty(), "an unavailable adapter shows disconnected");
            checkBaseline();
            meter.setAdapter({});
            check(meter.measuredAdapter() == primary->name, "automatic selection restores the primary interface");
            checkBaseline();
            meter.setSuspended(true);
            meter.sample();
            checkBaseline();
            meter.setSuspended(false);
            checkBaseline();
            meter.reset();
            check(!meter.session().downloaded && !meter.session().uploaded && meter.elapsed() < 1000, "reset the live session");
            meter.setEnabled(false);
            meter.sample();
            check(meter.adapters().isEmpty(), "no adapter data is collected while disabled");
            meter.setEnabled(true);
            check(!meter.session().downloaded && !meter.session().uploaded && meter.elapsed() < 1000, "re-enable starts a new session");
            std::printf("Verified switching %s to %s, disconnected selection, and return to automatic.\n",
                        qPrintable(primary->name), qPrintable(secondary->name));
            return 0;
        }
        if (!requested.isEmpty()) {
            const auto &adapters = meter.adapters();
            const auto target = std::find_if(adapters.cbegin(), adapters.cend(), [&requested](const auto &adapter) {
                return adapter.name == requested;
            });
            check(target != adapters.cend(), "requested adapter exists");
            const auto downloaded = meter.session().downloaded;
            meter.setAdapter(target->id);
            check(meter.session().downloadRate == 0 && meter.session().uploaded == 0 &&
                  meter.session().downloaded == downloaded, "changing adapter starts a fresh baseline");
        }
        QTimer timer;
        int samples = 0;
        QObject::connect(&timer, &QTimer::timeout, &app, [&] {
            meter.sample();
            const auto &stats = meter.session();
            std::printf("%s,%s,%.0f,%.0f,%llu,%llu\n",
                qPrintable(QTime::currentTime().toString(Qt::ISODateWithMs)), qPrintable(meter.measuredAdapter()),
                stats.downloadRate, stats.uploadRate, stats.downloaded, stats.uploaded);
            if (++samples == 16)
                app.quit();
        });
        timer.start(1000);
        const auto result = app.exec();
        meter.setEnabled(false);
        meter.sample();
        check(meter.adapters().isEmpty() && meter.measuredAdapter().isEmpty(), "disabled sampler stays inactive");
        return result;
    }
    if (app.arguments().value(1) == QStringLiteral("--video-bookmark-history")) {
        QSettings settings(app.arguments().value(2), QSettings::IniFormat);
        const auto items = VideoBookmarks(settings).entries();
        if (app.arguments().value(3) == QStringLiteral("deleted"))
            check(items.isEmpty(), "a fresh process sees the deletion");
        else
            check(items.size() == 1 && items.front().title == QStringLiteral("Edited title") &&
                  items.front().seconds == 126.25 && items.front().note == QStringLiteral("A note"),
                  "a fresh process sees the saved edits");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--video-bookmark-companion")) {
        const QDir exchange(app.arguments().value(2));
        check(exchange.exists(), "provide an isolated directory for the Chrome test");
        QSettings settings(exchange.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        BrowserBridge bridge(settings, 0);
        bridge.setBookmarksEnabled(true);
        const auto key = bridge.pairingKey();
        const auto write = [&](const QString &name, const QJsonObject &object) {
            QSaveFile file(exchange.filePath(name));
            const auto body = QJsonDocument(object).toJson(QJsonDocument::Compact);
            check(file.open(QIODevice::WriteOnly) && file.write(body) == body.size() && file.commit(), "publish fixture response");
        };
        write(QStringLiteral("ready.json"), {{QStringLiteral("key"), key},
            {QStringLiteral("port"), bridge.server.serverPort()}});
        QTimer poll;
        QObject::connect(&poll, &QTimer::timeout, &app, [&] {
            QFile file(exchange.filePath(QStringLiteral("command.json")));
            if (!file.open(QIODevice::ReadOnly))
                return;
            const auto command = QJsonDocument::fromJson(file.readAll()).object();
            file.close();
            if (!file.remove())
                return;
            if (command.value(QStringLiteral("action")).toString() == QStringLiteral("quit")) {
                app.quit();
                return;
            }
            bridge.requestBookmark(command, [&](QJsonObject result, QString error) {
                if (!error.isEmpty())
                    result.insert(QStringLiteral("error"), error);
                write(QStringLiteral("reply.json"), result);
            });
        });
        poll.start(75);
        QTimer::singleShot(180000, &app, &QApplication::quit);
        return app.exec();
    }
    if (app.arguments().value(1) == QStringLiteral("--video-bookmarks")) {
        QTemporaryDir directory;
        const auto settingsFile = directory.filePath(QStringLiteral("bookmarks.ini"));
        QSettings settings(settingsFile, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        BrowserBridge bridge(settings, 0);
        ControlCenter panel(settings);
        panel.attachBrowserBridge(&bridge);
        const auto key = bridge.pairingKey();
        check(key.size() == 64, "pair the bookmark fixture");
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        QNetworkAccessManager network;
        const auto post = [&](const QString &route, const QJsonObject &body) {
            QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/%2").arg(bridge.server.serverPort()).arg(route)));
            request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
            request.setRawHeader("Authorization", "Bearer " + key.toLatin1());
            request.setTransferTimeout(3000);
            auto *reply = network.post(request, QJsonDocument(body).toJson(QJsonDocument::Compact));
            QEventLoop loop;
            QObject::connect(reply, &QNetworkReply::finished, &loop, &QEventLoop::quit);
            loop.exec();
            check(reply->error() == QNetworkReply::NoError, "exchange a paired browser message");
            const auto response = QJsonDocument::fromJson(reply->readAll()).object();
            reply->deleteLater();
            return response;
        };
        panel.show();
        panel.toggle();
        wait(600);
        QAbstractButton *bookmark = nullptr;
        for (auto *button : panel.findChildren<QAbstractButton *>())
            if (button->isVisible() && button->accessibleName() == QStringLiteral("Bookmark"))
                bookmark = button;
        check(bookmark, "show the bookmark Quick Action");
        const QJsonObject player{{QStringLiteral("tab"), QStringLiteral("1")}, {QStringLiteral("id"), QStringLiteral("aqz-KE-bpKQ")},
            {QStringLiteral("title"), QStringLiteral("Test video")}, {QStringLiteral("provider"), QStringLiteral("YouTube")},
            {QStringLiteral("durationMs"), 1000000}, {QStringLiteral("positionMs"), 2000}};
        post(QStringLiteral("player"), player);
        bridge.favorite(bridge.tracks.value(QStringLiteral("1")), true);
        check(post(QStringLiteral("player"), player).value(QStringLiteral("action")).toString() == QStringLiteral("favorite"),
              "keep the existing playback command route working");
        const auto probe = post(QStringLiteral("bookmarks"), {{QStringLiteral("type"), QStringLiteral("probe")}});
        check(probe.value(QStringLiteral("connected")).toBool() && probe.value(QStringLiteral("enabled")).toBool(),
              "verify pairing and bookmark availability");
        bookmark->setFocus(Qt::MouseFocusReason);
        bookmark->click();
        check(bookmark->isEnabled() && panel.focusWidget() == bookmark &&
              bookmark->accessibleDescription() == QStringLiteral("Saving…"),
              "show immediate feedback while keeping focus on the quick tile");
        bookmark->click();
        const auto command = post(QStringLiteral("bookmarks"), {{QStringLiteral("type"), QStringLiteral("poll")}});
        check(command.value(QStringLiteral("action")).toString() == QStringLiteral("discover"), "request a fresh browser measurement");
        const auto longTitle = QStringLiteral("A title long enough to wrap in the bookmarks panel when displayed at fractional scaling ") +
            QString(95, u'W');
        const auto longUrl = QStringLiteral("https://www.youtube.com/watch?v=aqz-KE-bpKQ&list=") + QString(200, u'W');
        const QJsonObject video{{QStringLiteral("url"), longUrl},
            {QStringLiteral("youtubeId"), QStringLiteral("aqz-KE-bpKQ")}, {QStringLiteral("title"), longTitle},
            {QStringLiteral("seekable"), true}, {QStringLiteral("seconds"), 872.625}};
        post(QStringLiteral("bookmarks"), {{QStringLiteral("type"), QStringLiteral("result")},
            {QStringLiteral("request"), command.value(QStringLiteral("request"))},
            {QStringLiteral("result"), QJsonObject{{QStringLiteral("video"), video}}}});
        VideoBookmarks store(settings);
        const auto saved = store.entries();
        check(saved.size() == 1 && saved.front().seconds == 872.625 &&
              VideoBookmark::timestamp(saved.front().seconds) == QStringLiteral("00:14:32") &&
              saved.front().timestampedLink().toString().contains(QStringLiteral("&t=872s")),
              "save the fresh fractional time and produce the YouTube timestamped link");
        check(bookmark->isEnabled() && bookmark->accessibleDescription() == QStringLiteral("Saved"), "show saved feedback in the tile");
        auto edit = saved.front();
        edit.title = QStringLiteral("Edited title");
        edit.note = QStringLiteral("A note");
        edit.seconds = VideoBookmark::parseTimestamp(QStringLiteral("00:02:06.25")).value_or(-1);
        const auto action = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->text() == name || button->accessibleName() == name))
                    return button;
            return nullptr;
        };
        const auto click = [&](const QString &name) {
            auto *button = action(name);
            check(button, "find the bookmark page action");
            button->click();
            wait(550);
        };
        click(QStringLiteral("All settings"));
        click(QStringLiteral("Bookmark"));
        check(!settings.value(QStringLiteral("Island/QuickVisible/4")).toBool(), "hide the Bookmark tile from Quick Actions settings");
        click(QStringLiteral("Done"));
        for (auto *button : panel.findChildren<QAbstractButton *>())
            check(!button->isVisible() || button->accessibleName() != QStringLiteral("Bookmark"), "hide the tile in the normal grid");
        click(QStringLiteral("All settings"));
        click(QStringLiteral("Bookmark"));
        for (auto *button : panel.findChildren<QAbstractButton *>()) {
            if (!button->isVisible() || button->accessibleName() != QStringLiteral("Bookmark"))
                continue;
            QKeyEvent move(QEvent::KeyPress, Qt::Key_Left, Qt::AltModifier);
            QCoreApplication::sendEvent(button, &move);
            break;
        }
        check(settings.value(QStringLiteral("Island/QuickActionOrder")).toStringList().indexOf(QStringLiteral("4")) == 3,
              "reorder Bookmark alongside the other quick tiles");
        click(QStringLiteral("Open plugins"));
        click(QStringLiteral("View Video Bookmarks"));
        click(QStringLiteral("View bookmarks"));
        const auto *card = panel.findChild<QWidget *>(QStringLiteral("BookmarkCard"));
        const auto *heading = panel.findChild<QWidget *>(QStringLiteral("BookmarkHeading"));
        const auto *feedback = panel.findChild<QLabel *>(QStringLiteral("BookmarkFeedback"));
        check(heading && feedback && feedback->isHidden(), "hide bookmark feedback when there is no status");
        check(card && card->mapTo(&panel, card->rect().bottomRight()).x() < panel.width(),
              "keep the full long-title bookmark card inside the pill");
        const auto topOf = [&](const QWidget *widget) { return widget->mapTo(&panel, QPoint()).y(); };
        check(topOf(card) - (topOf(heading) + heading->height()) <= 18,
              "start the first bookmark just below the heading");
        for (const auto *label : card->findChildren<QLabel *>()) {
            if (label->text() == longTitle || label->text() == longUrl)
                check(label->wordWrap() && label->height() >= label->heightForWidth(label->width()),
                      "lay out the full long title and URL without horizontal clipping");
        }
        click(QStringLiteral("Copy link"));
        check(QApplication::clipboard()->text() == saved.front().timestampedLink().toString(),
              "copy the timestamped link from bookmark history");
        check(feedback->isVisible() && topOf(card) - (topOf(feedback) + feedback->height()) <= 18,
              "reserve only the needed feedback height after copying a link");
        QTimer::singleShot(0, &panel, [&] {
            auto *dialog = QApplication::activeModalWidget();
            check(dialog, "open the bookmark editor");
            for (auto *field : dialog->findChildren<QLineEdit *>()) {
                if (field->accessibleName() == QStringLiteral("Title"))
                    field->setText(edit.title);
                else if (field->accessibleName() == QStringLiteral("Note"))
                    field->setText(edit.note);
                else
                    field->setText(QStringLiteral("00:02:06.25"));
            }
            for (auto *button : dialog->findChildren<QAbstractButton *>()) {
                if (button->text() == QStringLiteral("Save")) {
                    button->click();
                    return;
                }
            }
            check(false, "save the bookmark from the editor");
        });
        click(QStringLiteral("Edit"));
        QSettings restarted(settingsFile, QSettings::IniFormat);
        VideoBookmarks reopened(restarted);
        check(reopened.entries().size() == 1 && reopened.entries().front().title == edit.title &&
              reopened.entries().front().note == edit.note && reopened.entries().front().seconds == edit.seconds,
              "recover saved edits from disk");
        const auto checkRestart = [&](const QString &outcome) {
            QProcess fresh;
            fresh.start(QCoreApplication::applicationFilePath(),
                        {QStringLiteral("--video-bookmark-history"), settingsFile, outcome});
            check(fresh.waitForFinished(4000) && fresh.exitStatus() == QProcess::NormalExit && fresh.exitCode() == 0,
                  "recover the correct history in a separate WinLook process");
        };
        checkRestart(QStringLiteral("edited"));
        click(QStringLiteral("Delete"));
        check(store.entries().isEmpty(), "persist deletion");
        checkRestart(QStringLiteral("deleted"));
        click(QStringLiteral("Undo deletion"));
        check(store.entries().size() == 1, "restore a deleted bookmark");
        click(QStringLiteral("Done"));
        check(action(QStringLiteral("View bookmarks")), "Done returns from history to the bookmark plugin");
        click(QStringLiteral("Done"));
        check(action(QStringLiteral("View Video Bookmarks")), "Done returns from plugin details to the catalog");
        click(QStringLiteral("Done"));
        check(action(QStringLiteral("Open plugins")), "Done returns from the catalog to All settings");
        click(QStringLiteral("Done"));
        const auto finishCapture = [&](const QJsonObject &result) {
            click(QStringLiteral("Bookmark"));
            const auto request = post(QStringLiteral("bookmarks"), {{QStringLiteral("type"), QStringLiteral("poll")}});
            check(request.value(QStringLiteral("pages")).toBool(), "request reading positions from the companion");
            post(QStringLiteral("bookmarks"), {{QStringLiteral("type"), QStringLiteral("result")},
                {QStringLiteral("request"), request.value(QStringLiteral("request"))}, {QStringLiteral("result"), result}});
        };
        finishCapture({{QStringLiteral("reading"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("article")},
            {QStringLiteral("url"), QStringLiteral("https://example.com/article")}, {QStringLiteral("title"), QStringLiteral("Reading")},
            {QStringLiteral("progress"), 0.625}, {QStringLiteral("section"), QStringLiteral("Chapter 3")}}}});
        check(store.entries().front().kind == VideoBookmark::Kind::Article &&
              store.entries().front().readingProgress == 0.625 &&
              store.entries().front().section == QStringLiteral("Chapter 3"), "persist the article position and section");
        finishCapture({{QStringLiteral("manual"), QJsonObject{{QStringLiteral("kind"), QStringLiteral("pdf")},
            {QStringLiteral("url"), QStringLiteral("https://example.com/manual.pdf")}, {QStringLiteral("title"), QStringLiteral("Manual")},
            {QStringLiteral("pdf"), true}, {QStringLiteral("reason"), QStringLiteral("Enter the current PDF page")}}}});
        QWidget *manual = nullptr;
        for (auto *widget : QApplication::topLevelWidgets()) {
            if (widget->isVisible() && widget->accessibleName() == QStringLiteral("Save bookmark manually"))
                manual = widget;
        }
        check(manual && manual->accessibleName() == QStringLiteral("Save bookmark manually"), "prompt when Chrome cannot read a position");
        for (auto *field : manual->findChildren<QLineEdit *>()) {
            if (field->accessibleName() == QStringLiteral("PDF page"))
                field->setText(QStringLiteral("23"));
        }
        for (auto *button : manual->findChildren<QAbstractButton *>()) {
            if (button->text() == QStringLiteral("Save bookmark")) {
                button->click();
                break;
            }
        }
        const auto pdf = store.entries().front();
        check(pdf.kind == VideoBookmark::Kind::Pdf && pdf.pdfPage == 23 &&
              pdf.shareableLink().fragment() == QStringLiteral("page=23"), "save the manually entered PDF page and build a page link");
        std::puts("Bookmark quick tile, video capture, article position, PDF fallback, and persistence passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--agent-status")) {
        QTemporaryDir directory;
        qputenv("LOCALAPPDATA", directory.path().toUtf8());
        const auto save = [](const QString &key, const QJsonObject &event) {
            QSaveFile file(AgentStatus::folder() + u'/' + key + QStringLiteral(".json"));
            const auto body = QJsonDocument(event).toJson();
            check(file.open(QIODevice::WriteOnly) && file.write(body) == body.size() && file.commit(),
                  "publish a local agent status");
        };
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        QSettings settings(directory.filePath(QStringLiteral("agent.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Plugins/agent-status/Removed"), false);
        settings.setValue(QStringLiteral("Island/AgentStatusReplies"), true);
        ControlCenter panel(settings);
        panel.show();
        const auto key = QString(64, u'a');
        const auto token = QString(32, u'b');
        save(key, {{QStringLiteral("client"), QStringLiteral("OpenCode")},
                   {QStringLiteral("project"), QStringLiteral("Test project")},
                   {QStringLiteral("state"), QStringLiteral("approval")},
                   {QStringLiteral("token"), token}, {QStringLiteral("detail"), QStringLiteral("Read report.txt")}});
        wait(300);
        const auto visible = [&](const QString &caption) {
            const auto labels = panel.findChildren<QLabel *>();
            return std::any_of(labels.begin(), labels.end(), [&](const QLabel *label) {
                return label->isVisible() && label->text() == caption;
            });
        };
        check(visible(QStringLiteral("Permission needed")), "surface the pending request in the compact pill");
        panel.toggle();
        wait(430);
        check(visible(QStringLiteral("Agent sessions")) &&
              visible(QStringLiteral("Permission needed · Test project")), "show the session card in Control center");
        AgentStatus reader(nullptr);
        reader.setEnabled(true);
        check(reader.sessions().size() == 1 && reader.sessions().front().token == token,
              "read a live request token");
        const auto session = reader.sessions().front();
        check(reader.sendReply(session, QStringLiteral("once")) && !reader.sendReply(session, QStringLiteral("once")),
              "enqueue one explicit reply per request");
        save(key, {{QStringLiteral("client"), QStringLiteral("OpenCode")},
                   {QStringLiteral("state"), QStringLiteral("working")}});
        wait(300);
        check(visible(QStringLiteral("Working")) && !reader.sendReply(session, QStringLiteral("once")),
              "observe the replacement status and reject stale requests");
        const auto questionToken = QString(32, u'c');
        const QJsonObject question{{QStringLiteral("question"), QStringLiteral("What should be included?")},
            {QStringLiteral("options"), QJsonArray{QStringLiteral("Logs"), QStringLiteral("Readme")}},
            {QStringLiteral("multiple"), true}, {QStringLiteral("custom"), true}};
        save(key, {{QStringLiteral("client"), QStringLiteral("OpenCode")},
                   {QStringLiteral("state"), QStringLiteral("question")}, {QStringLiteral("token"), questionToken},
                   {QStringLiteral("questions"), QJsonArray{question}}});
        wait(300);
        const auto buttons = panel.findChildren<QAbstractButton *>();
        const auto answerButton = std::find_if(buttons.cbegin(), buttons.cend(), [](const QAbstractButton *button) {
            return button->isVisible() && button->text() == QStringLiteral("Answer");
        });
        check(answerButton != buttons.cend(), "show the OpenCode answer action");
        QTimer::singleShot(0, &panel, [&] {
            auto *dialog = panel.findChild<QDialog *>(QStringLiteral("AgentQuestion"));
            check(dialog, "find the OpenCode answer form");
            const auto options = dialog->findChildren<QCheckBox *>();
            check(options.size() == 3, "display both choices and the custom answer option");
            for (auto *option : options)
                option->setChecked(true);
            auto *typed = dialog->findChild<QLineEdit *>(QStringLiteral("AgentCustomAnswer"));
            check(typed && typed->isEnabled(), "enable the custom answer field");
            typed->setText(QStringLiteral("Add screenshots"));
            for (auto *button : dialog->findChildren<QAbstractButton *>())
                if (button->text() == QStringLiteral("Send answer") && button->isEnabled()) {
                    button->click();
                    return;
                }
            check(false, "send the combined answer from the form");
        });
        (*answerButton)->click();
        QFile reply(AgentStatus::folder() + QStringLiteral("/replies/") + questionToken + QStringLiteral(".json"));
        const QJsonArray expected{QJsonValue(QJsonArray{
            QStringLiteral("Logs"), QStringLiteral("Readme"), QStringLiteral("Add screenshots")})};
        check(reply.open(QIODevice::ReadOnly) &&
              QJsonDocument::fromJson(reply.readAll()).object().value(QStringLiteral("answers")).toArray() == expected,
              "deliver the selected and typed answers together");
        check(QFile::remove(AgentStatus::folder() + u'/' + key + QStringLiteral(".json")),
              "clear the answered request");
        QJsonObject codex{{QStringLiteral("client"), QStringLiteral("Codex")},
                          {QStringLiteral("title"), QStringLiteral("Test chat")},
                          {QStringLiteral("activity"), QStringLiteral("Editing files")},
                          {QStringLiteral("state"), QStringLiteral("working")}};
        const auto started = QDateTime::currentMSecsSinceEpoch() - 20000;
        codex.insert(QStringLiteral("started"), started);
        save(key, codex);
        wait(350);
        check(visible(QStringLiteral("Codex · Test chat")) && visible(QStringLiteral("Working · 0:20 · Editing files")),
              "show the Codex chat name, elapsed time, and current activity");
        wait(1250);
        check(!visible(QStringLiteral("Working · 0:20 · Editing files")), "advance the Codex timer between hooks");
        codex.insert(QStringLiteral("state"), QStringLiteral("done"));
        codex.insert(QStringLiteral("preview"), QStringLiteral("The report is ready."));
        codex.insert(QStringLiteral("finished"), started + 23000);
        save(key, codex);
        wait(300);
        check(visible(QStringLiteral("Task finished · 0:23")) && visible(QStringLiteral("The report is ready.")),
              "show the completed turn and its reply preview in the expanded pill");
        codex.insert(QStringLiteral("client"), QStringLiteral("OpenCode"));
        codex.insert(QStringLiteral("title"), QStringLiteral("OpenCode test chat"));
        save(key, codex);
        wait(300);
        check(visible(QStringLiteral("OpenCode test chat")) &&
              visible(QStringLiteral("OpenCode · Task finished · 0:23")) && visible(QStringLiteral("The report is ready.")),
              "lead with the OpenCode chat name above the client and elapsed time");
        panel.toggle();
        wait(2500); // Let the earlier "Reply sent" status clear before checking the compact pill.
        check(!panel.isExpanded(), "collapse to the compact pill");
        const auto finished = QDateTime::currentMSecsSinceEpoch() - 8500;
        codex.insert(QStringLiteral("title"), QStringLiteral("New session - 2026-12-03T17:04:53.740Z"));
        codex.insert(QStringLiteral("finished"), finished);
        codex.insert(QStringLiteral("started"), finished - 2000);
        save(key, codex);
        wait(350);
        check(visible(QStringLiteral("New session")), "hide the autogenerated timestamp in the compact pill");
        const auto summary = QStringLiteral("OpenCode · Task finished · 0:02 · The report is ready.");
        const auto compact = panel.findChildren<QLabel *>();
        check(std::any_of(compact.cbegin(), compact.cend(), [&](const QLabel *label) {
            return label->isVisible() && (label->text() == summary || label->toolTip() == summary);
        }), "keep the client, elapsed time, and preview on the second line");
        const auto compactAction = [&](const QString &client = QStringLiteral("OpenCode")) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>())
                if (button->isVisible() && button->accessibleName() == QStringLiteral("Open %1").arg(client))
                    return button;
            return nullptr;
        };
        check(compactAction() && compactAction()->width() >= 430 && compactAction()->height() >= 80,
              "give the OpenCode preview a larger compact pill and a focus action");
        wait(1450);
        check(!visible(QStringLiteral("New session")), "expire the notice ten seconds after the OpenCode turn finished");
        const auto longReply = QStringLiteral("The work is finished and all the checks passed. ").repeated(13);
        QSize longPill;
        for (const auto &client : {QStringLiteral("Codex"), QStringLiteral("OpenCode")}) {
            codex.insert(QStringLiteral("client"), client);
            codex.insert(QStringLiteral("finished"), QDateTime::currentMSecsSinceEpoch());
            codex.insert(QStringLiteral("preview"), longReply);
            save(key, codex);
            wait(450);
            const auto *action = compactAction(client);
            check(action && action->width() > 432 && action->height() > 82,
                  "expand the compact pill slightly for a long agent reply");
            check(!longPill.isValid() || longPill == action->size(),
                  "use the same long reply size in Codex and OpenCode");
            longPill = action->size();
        }
        panel.toggle();
        wait(900);
        const auto previews = panel.findChildren<QLabel *>();
        const auto shown = std::find_if(previews.cbegin(), previews.cend(), [](const QLabel *label) {
            return label->isVisible() && label->text().startsWith(QStringLiteral("The work is finished"));
        });
        check(shown != previews.cend(), "show the reply inside the expanded card");
        check(!(*shown)->text().isEmpty() && (*shown)->text().count(u'\n') <= 1 &&
              (*shown)->toolTip() == longReply.trimmed(), "keep long replies to two lines in the expanded card");
        panel.toggle();
        wait(650);
        codex.insert(QStringLiteral("state"), QStringLiteral("working"));
        codex.insert(QStringLiteral("processId"), qint64(4294967294));
        codex.remove(QStringLiteral("finished"));
        save(key, codex);
        wait(330);
        auto *openCode = compactAction();
        check(openCode, "keep the compact action while OpenCode is working");
        sendPillMouse(openCode, QEvent::MouseButtonPress);
        sendPillMouse(openCode, QEvent::MouseButtonRelease);
        wait(650);
        check(panel.isExpanded(), "a quick tap on OpenCode opens Control center");
        panel.toggle();
        wait(650);
        openCode = compactAction();
        check(openCode, "restore the compact action after collapsing");
        sendPillMouse(openCode, QEvent::MouseButtonPress);
        wait(230);
        const auto *feedback = openCode->findChild<QWidget *>(QStringLiteral("PillHoldProgress"));
        check(feedback && feedback->isVisible() &&
              feedback->accessibleName() == QStringLiteral("Hold to open OpenCode"),
              "show the harness in the hold prompt");
        wait(440);
        sendPillMouse(openCode, QEvent::MouseButtonRelease);
        check(!panel.isExpanded(), "holding opens the agent action without expanding the pill");
        const auto message = QStringLiteral("Couldn’t find the OpenCode window");
        const auto afterClick = panel.findChildren<QLabel *>();
        check(std::any_of(afterClick.cbegin(), afterClick.cend(), [&](const QLabel *label) {
            return label->text() == message || label->toolTip() == message;
        }), "report a closed OpenCode host window");
        panel.toggle();
        wait(650);
        for (const auto &client : {QStringLiteral("Claude Code"), QStringLiteral("DeepSeek Harness")}) {
            save(key, {{QStringLiteral("client"), client}, {QStringLiteral("state"), QStringLiteral("working")}});
            wait(300);
            const auto actions = panel.findChildren<QAbstractButton *>();
            check(std::any_of(actions.cbegin(), actions.cend(), [&](const QAbstractButton *button) {
                return button->isVisible() && button->text() == QStringLiteral("Open %1").arg(client);
            }), "show a window action for each supported harness");
        }
        save(key, {{QStringLiteral("client"), QStringLiteral("DeepSeek Harness")},
                   {QStringLiteral("state"), QStringLiteral("working")},
                   {QStringLiteral("title"), QStringLiteral("Review project files")},
                   {QStringLiteral("started"), QDateTime::currentMSecsSinceEpoch() - 8000},
                   {QStringLiteral("activity"), QStringLiteral("Reading files · Step 2")}});
        wait(350);
        const auto details = panel.findChildren<QLabel *>();
        check(visible(QStringLiteral("DeepSeek Harness · Review project files")) &&
              std::any_of(details.cbegin(), details.cend(), [](const QLabel *label) {
                  return label->isVisible() && label->text().startsWith(QStringLiteral("Working · 0:")) &&
                      label->text().endsWith(QStringLiteral(" · Reading files · Step 2"));
              }), "show the DeepSeek title, elapsed time, and current activity together");
        const auto deepSeekFinished = QDateTime::currentMSecsSinceEpoch();
        save(key, {{QStringLiteral("client"), QStringLiteral("DeepSeek Harness")},
                   {QStringLiteral("state"), QStringLiteral("done")},
                   {QStringLiteral("title"), QStringLiteral("Review project files")},
                   {QStringLiteral("started"), deepSeekFinished - 8000},
                   {QStringLiteral("finished"), deepSeekFinished},
                   {QStringLiteral("preview"), QStringLiteral("The project files are ready.")}});
        wait(350);
        check(visible(QStringLiteral("Task finished · 0:08")) &&
              visible(QStringLiteral("The project files are ready.")),
              "show the finished DeepSeek timer and final answer preview");
        check(QFile::remove(AgentStatus::folder() + u'/' + key + QStringLiteral(".json")), "clear the working fixture");
        const auto expiryStart = QDateTime::currentMSecsSinceEpoch() - 8750;
        const QStringList harnesses{QStringLiteral("Codex"), QStringLiteral("OpenCode"),
            QStringLiteral("Claude Code"), QStringLiteral("DeepSeek Harness")};
        const QStringList outcomes{QStringLiteral("done"), QStringLiteral("interrupted"),
            QStringLiteral("error"), QStringLiteral("done")};
        for (qsizetype i = 0; i < harnesses.size(); ++i)
            save(QString(64, QChar(char16_t(u'c' + i))), {{QStringLiteral("client"), harnesses.at(i)},
                {QStringLiteral("state"), outcomes.at(i)}, {QStringLiteral("finished"), expiryStart}});
        save(key, {{QStringLiteral("client"), QStringLiteral("OpenCode")}, {QStringLiteral("state"), QStringLiteral("question")},
                   {QStringLiteral("finished"), expiryStart}});
        wait(330);
        check(reader.sessions().size() == 5, "keep fresh agent outcomes and the pending request");
        wait(1150);
        check(reader.sessions().size() == 1 && reader.sessions().front().state == QStringLiteral("question"),
              "expire each harness outcome after ten seconds and keep pending requests");
        std::puts("Agent Status requests, ten-second notices, chat timers, and reply previews passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--settings-scroll")) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/SettingsColumns"), 1);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter panel(settings);
        if (app.platformName() == QStringLiteral("windows"))
            panel.setAttribute(Qt::WA_DontShowOnScreen);
        QAction daily(QStringLiteral("Check automatically")), startup(QStringLiteral("Check at startup"));
        QAction approval(QStringLiteral("Allow unsigned installers")), checkNow(QStringLiteral("Check for updates"));
        QAction install(QStringLiteral("Install update"));
        panel.attachUpdateActions(&daily, &startup, &approval, &checkNow, &install);
        WindowShowCheck windowCheck;
        windowCheck.allowed = &panel;
        app.installEventFilter(&windowCheck);
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        panel.show();
        panel.toggle();
        wait(430);
        auto buttons = panel.findChildren<QAbstractButton *>();
        const auto settingsButton = std::find_if(buttons.cbegin(), buttons.cend(), [](auto *button) {
            return button->isVisible() && button->accessibleName() == QStringLiteral("All settings");
        });
        check(settingsButton != buttons.cend(), "open the normal settings page");
        (*settingsButton)->click();
        wait(440);
        for (const auto &window : std::as_const(windowCheck.unexpected))
            std::fprintf(stderr, "Unexpected top-level show: %s\n", qPrintable(window));
        check(windowCheck.unexpected.isEmpty(), "opening the pill and settings never shows an orphan window");
        buttons = panel.findChildren<QAbstractButton *>();
        const auto directShortcut = std::find_if(buttons.cbegin(), buttons.cend(), [](auto *button) {
            return button->isVisible() && button->accessibleName() == QStringLiteral("Open Control center directly");
        });
        check(directShortcut != buttons.cend() && !(*directShortcut)->isChecked(), "find the opt-in shortcut setting");
        (*directShortcut)->click();
        check(settings.value(QStringLiteral("Island/ShortcutOpensControlCenter")).toBool(),
              "save the shortcut opens Control center preference");
        auto areas = panel.findChildren<QScrollArea *>();
        const auto found = std::find_if(areas.cbegin(), areas.cend(), [](auto *area) {
            return area->isVisible() && area->verticalScrollBar()->maximum() > 0;
        });
        check(found != areas.cend(), "one-column settings can scroll");
        auto *area = *found;
        auto *bar = area->verticalScrollBar();
        QList<int> positions;
        QObject::connect(bar, &QScrollBar::valueChanged, &panel, [&](int position) { positions.append(position); });
        QWheelEvent wheel(QPointF(50, 50), area->viewport()->mapToGlobal(QPoint(50, 50)), {}, QPoint(0, -480),
                          Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
        QCoreApplication::sendEvent(area->viewport(), &wheel);
        wait(240);
        check(bar->value() > 0 && std::is_sorted(positions.cbegin(), positions.cend()),
              "the settings scroll reaches its target without reversing");
        if (windowsAnimationsEnabled())
            check(positions.size() >= 3, "mouse-wheel movement uses intermediate frames");
        std::printf("Settings opened without a window flash. Scrolling used %lld position updates at a %.0f Hz target.\n",
                    static_cast<long long>(positions.size()), panel.screen()->refreshRate());
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--compact-resources")) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("pill.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/OpenOnHover"), false);
        const auto screens = app.screens();
        check(screens.size() == 2, "supply two offscreen displays");
        QStringList selected;
        for (auto *screen : screens)
            selected.append(screen->name().toCaseFolded());
        settings.setValue(QStringLiteral("Island/PillDisplays"), selected);
        ControlCenter pill(settings);
        QString meterSource;
        QObject::connect(&pill, &ControlCenter::audioMeterRequested, &app,
                         [&](const QString &source) { meterSource = source; });
        pill.show();
        app.processEvents();
        const auto compact = pill.geometry();
        check(compact.height() <= 230, "keep the backing window short while collapsed");
        auto *mirror = static_cast<QWidget *>(nullptr);
        for (auto *widget : app.topLevelWidgets()) {
            if (widget->windowTitle().endsWith(QStringLiteral(" Pill")))
                mirror = widget;
        }
        check(mirror && mirror->isVisible(), "show the selected secondary pill");
        Playback sample;
        sample.identity = sample.sourceId = QStringLiteral("resource-test");
        sample.playing = true;
        pill.setPlayback(sample);
        pill.setPrimaryFullscreenForTest(true);
        check(pill.windowOpacity() == 0 && mirror->windowOpacity() == 1 && meterSource == sample.sourceId,
              "keep the secondary audio source active during primary fullscreen");
        auto *meter = mirror->findChild<QWidget *>(QStringLiteral("CompactAudioMeter"));
        check(meter && meter->isVisible(), "show the secondary meter");
        const auto before = meter->grab().toImage();
        pill.setAudioPeak(1.0f);
        check(!windowsAnimationsEnabled() || before != meter->grab().toImage(), "draw live peaks on the visible mirror");

        settings.setValue(QStringLiteral("Island/PillDisplays"), QStringList{app.primaryScreen()->name().toCaseFolded()});
        pill.place();
        check(meterSource.isEmpty(), "stop capture when the only meter is hidden");
        sample.duration = 60000;
        pill.setPlayback(sample);
        check(meterSource == sample.sourceId, "retain sampling needed for an unfinished track waveform");
        pill.setPrimaryFullscreenForTest(false);
        const auto settle = [&] {
            QEventLoop loop;
            QTimer::singleShot(500, &loop, &QEventLoop::quit);
            loop.exec();
        };
        pill.toggle();
        settle();
        check(pill.isExpanded() && pill.height() > compact.height() && pill.x() == compact.x() &&
              pill.width() == compact.width(), "expand without moving or widening the native window");
        pill.toggle();
        settle();
        check(!pill.isExpanded() && pill.geometry() == compact, "release the expanded surface after collapse");
        settings.setValue(QStringLiteral("Island/PillDisplays"), selected);
        pill.place();
        for (auto *widget : app.topLevelWidgets()) {
            if (widget->isVisible() && widget->windowTitle().endsWith(QStringLiteral(" Pill")))
                mirror = widget;
        }
        for (const int mode : {2, 1}) {
            settings.setValue(QStringLiteral("Island/PillVisibility"), mode);
            pill.setPrimaryFullscreenForTest(true);
            pill.place();
            check(pill.windowOpacity() == 0 && mirror->windowOpacity() == 0,
                  "shortcut modes hide both selected pills before the hotkey");
            check(pill.sendGlobalShortcutForTest(), "handle the global Windows hotkey");
            settle();
            check(!pill.isExpanded() && pill.windowOpacity() == 1 && mirror->windowOpacity() == 1,
                  "shortcut shows the compact pill on both selected screens even in primary fullscreen");
            if (mode == 2) {
                pill.sendGlobalShortcutForTest();
                settle();
            } else {
                for (int attempt = 0; attempt < 18 && pill.windowOpacity() > 0; ++attempt)
                    settle();
            }
            check(pill.windowOpacity() == 0 && mirror->windowOpacity() == 0,
                  "toggle and auto-hide return both selected pills to hidden");
        }
        std::puts("Compact surface, two-monitor audio routing, and global shortcuts passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--drop-overlay-text")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create a temporary overlay profile");
        qputenv("LOCALAPPDATA", directory.filePath(QStringLiteral("profile")).toUtf8());
        const QDir helper(LanDropBridge::pluginFolder());
        const auto engine = app.arguments().value(2);
        check(!FileConverter::nativeExecutable(engine).isEmpty(), "find the converter for the split overlay");
        check(QDir().mkpath(helper.path()) && QFile::copy(engine, helper.filePath(QStringLiteral("landrop-desktop.exe"))),
            "mark the helper as installed in the temporary profile");
        QSettings settings(directory.filePath(QStringLiteral("overlay.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/FileDropMode"), 1);
        settings.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        settings.setValue(QStringLiteral("Plugins/file-converter/WinLookConverterExecutable"), engine);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter panel(settings);
        panel.show();
        app.processEvents();

        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(engine)});
        const QPoint position(panel.width() / 2 - 10, 27);
        QDragEnterEvent enter(position, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&panel, &enter);
        auto *overlay = panel.findChild<QWidget *>(QStringLiteral("FileDropOverlay"));
        check(enter.isAccepted() && overlay && overlay->isVisible(), "show the split overlay during a drag");

        const auto image = overlay->grab().toImage();
        check(qAbs(image.devicePixelRatio() - qEnvironmentVariable("QT_SCALE_FACTOR").toDouble()) < 0.01,
            "render the overlay at the requested display scale");
        for (const int center : {image.width() / 4, 3 * image.width() / 4}) {
            int light = 0;
            int dark = 0;
            for (int y = image.height() * 3 / 10; y < image.height() * 7 / 10; ++y) {
                for (int x = center - image.width() / 6; x < center + image.width() / 6; ++x) {
                    const auto pixel = image.pixelColor(x, y);
                    const int brightest = std::max({pixel.red(), pixel.green(), pixel.blue()});
                    const int darkest = std::min({pixel.red(), pixel.green(), pixel.blue()});
                    check(brightest - darkest <= 5, "draw drag labels without colored subpixel fringes");
                    light += darkest > 180;
                    dark += brightest < 100;
                }
            }
            check(light > 20 && dark > 20, "draw a legible label on each side of the overlay");
        }
        std::puts("Split file-drop text passed.");
        return 0;
    }
    const bool cancelReleaseDownload = app.arguments().value(1) == QStringLiteral("--verify-release-cancel");
    if (cancelReleaseDownload || app.arguments().value(1) == QStringLiteral("--verify-release-upgrade")) {
        const auto version = app.arguments().value(2);
        const auto target = app.arguments().value(3);
        check(!version.isEmpty() && !target.isEmpty(), "supply the installed and expected GitHub release versions");
        QCoreApplication::setApplicationVersion(version);
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("release-update.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Updates/Automatic"), false);
        settings.setValue(QStringLiteral("Updates/CheckAtStartup"), false);
        ReleaseUpdates updates(settings);
        check(updates.configured(), "use the configured public release feed");
        QEventLoop loop;
        bool reachedInstallerHandoff = false;
        QString finalStatus;
        int lastPercent = -1;
        UpdateInstaller *activeInstaller = nullptr;
        UpdateInstaller installer(&app, [&](const QString &message, bool inProgress) {
            if (!inProgress) {
                finalStatus = message;
                loop.quit();
            }
        }, [&](auto done) {
            reachedInstallerHandoff = true;
            done(QStringLiteral("Stopped before launching setup"));
        }, [&](int percent) {
            check(percent >= lastPercent && percent <= 100, "report monotonic update download progress");
            lastPercent = percent;
            if (cancelReleaseDownload && percent > 0)
                activeInstaller->cancelDownload();
        });
        activeInstaller = &installer;
        QObject::connect(&updates, &ReleaseUpdates::resultReady, &app,
            [&](UpdateCheckResult result, const ReleaseUpdate &release, bool) {
                check(result == UpdateCheckResult::Available && release.version == target, "find the published upgrade on GitHub");
                check(!installer.canInstall(release, false) && installer.canInstall(release, true),
                    "require explicit opt-in for the unsigned installer");
                installer.install(release, true);
            });
        QTimer::singleShot(285000, &loop, &QEventLoop::quit);
        updates.check(true);
        loop.exec();
        if (cancelReleaseDownload) {
            check(lastPercent > 0 && !reachedInstallerHandoff && !installer.downloading() &&
                  finalStatus == QStringLiteral("Update download canceled"), "cancel a real GitHub download before launching setup");
            std::puts("Update download progress and cancellation passed.");
            return 0;
        }
        check(reachedInstallerHandoff, qPrintable(finalStatus.isEmpty() ? QStringLiteral("The upgrade verification timed out") : finalStatus));
        std::puts("Verified GitHub update discovery, download and unsigned installer integrity without running setup.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--media-source-selection")) {
        QTemporaryDir directory;
        qputenv("LOCALAPPDATA", directory.filePath(QStringLiteral("profile")).toUtf8());
        QSettings settings(directory.filePath(QStringLiteral("sources.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        BrowserBridge browser(settings);
        browser.setPluginEnabled(true);
        ControlCenter pill(settings);
        pill.attachBrowserBridge(&browser);
        settings.setValue(QStringLiteral("DesktopLyrics/Online"), false);
        DesktopLyrics lyrics(settings);
        QMenu lyricsMenu;
        lyrics.addMenu(lyricsMenu);
        pill.attachDesktopLyrics(&lyrics);
        Playback apple;
        apple.identity = QStringLiteral("apple|1");
        apple.source = QStringLiteral("Apple Music");
        apple.sourceId = QStringLiteral("AppleInc.AppleMusicWin!App");
        apple.title = QStringLiteral("Apple track");
        apple.position = 1000;
        auto chrome = apple;
        chrome.identity = QStringLiteral("chrome|2");
        chrome.source = QStringLiteral("Google Chrome");
        chrome.sourceId = QStringLiteral("chrome.exe");
        chrome.title = QStringLiteral("YouTube title");
        chrome.position = 9000;
        QJsonArray browserPeaks;
        for (int i = 0; i < 240; ++i)
            browserPeaks.append(i < 120 ? 30 : 230);
        browser.snapshot({{QStringLiteral("tab"), QStringLiteral("8")},
                          {QStringLiteral("id"), QStringLiteral("bGbA7drzv1U")},
                          {QStringLiteral("title"), chrome.title},
                          {QStringLiteral("songTitle"), QStringLiteral("YouTube track")},
                          {QStringLiteral("artist"), QStringLiteral("YouTube artist")},
                          {QStringLiteral("playing"), true},
                          {QStringLiteral("positionMs"), 9000},
                          {QStringLiteral("durationMs"), 213000},
                          {QStringLiteral("waveform"), QJsonObject{{QStringLiteral("duration"), 213000},
                                                                  {QStringLiteral("peaks"), browserPeaks}}},
                          {QStringLiteral("provider"), QStringLiteral("YouTube")}});
        pill.setPlayback(apple);
        lyrics.setPlayback(apple);
        lyrics.setEnabledForAllSongs(true);
        pill.show();
        pill.toggle();
        QEventLoop loop;
        QTimer::singleShot(450, &loop, &QEventLoop::quit);
        loop.exec();
        QObject::connect(&pill, &ControlCenter::sourcesRequested, &pill, [&] {
            pill.showSources({{{}, QStringLiteral("Follow active player"), false},
                              {apple.identity, apple.source, true}, {chrome.identity, QStringLiteral("YouTube"), false}});
        });
        Playback chosen;
        QObject::connect(&pill, &ControlCenter::sourceSelected, &pill, [&](const QString &id) {
            if (id == chrome.identity) {
                pill.setPlayback(chrome);
                chosen = browser.playbackForLyrics(chrome);
            }
        });
        QAbstractButton *source = nullptr;
        for (auto *item : pill.findChildren<QAbstractButton *>())
            if (item->accessibleName() == QStringLiteral("Choose playback source") && item->isVisible())
                source = item;
        check(source, "show the playback source button in the pill");
        check(source->text() == QStringLiteral("Apple Music"), "show just the player name on the source control");
        const auto findVisible = [&pill](const QString &name) -> QAbstractButton * {
            for (auto *button : pill.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->text() == name || button->accessibleName() == name))
                    return button;
            return nullptr;
        };
        auto *lyricsButton = findVisible(QStringLiteral("Lyrics controls"));
        const auto *previous = findVisible(QStringLiteral("Previous track"));
        const auto *next = findVisible(QStringLiteral("Next track"));
        check(lyricsButton && previous && next && !findVisible(QStringLiteral("Shuffle")),
              "show the lyrics and transport controls without shuffle");
        const auto nextCenter = next->mapTo(&pill, next->rect().center());
        const auto lyricsCenter = lyricsButton->mapTo(&pill, lyricsButton->rect().center());
        check(lyricsCenter.x() > nextCenter.x() && qAbs(lyricsCenter.y() - nextCenter.y()) <= 1,
              "place Lyrics immediately to the right of Next");
        lyricsButton->click();
        auto *muteSong = findVisible(QStringLiteral("Disable lyrics for this song"));
        check(muteSong, "offer a per-song lyrics toggle");
        muteSong->click();
        check(lyrics.isCurrentSongDisabled() && lyrics.isEnabledForAllSongs(), "mute only the current song");
        lyrics.setPlayback(chrome);
        check(!lyrics.isCurrentSongDisabled(), "other songs keep lyrics enabled");
        lyrics.setPlayback(apple);
        check(lyrics.isCurrentSongDisabled(), "remember the per-song setting");
        lyricsButton->click();
        auto *muteAll = findVisible(QStringLiteral("Disable lyrics"));
        check(muteAll, "offer a global lyrics toggle");
        muteAll->click();
        check(!lyrics.isEnabledForAllSongs(), "apply the global lyrics setting from the pill");
        source->click();
        QAbstractButton *youtube = nullptr;
        for (auto *item : pill.findChildren<QAbstractButton *>())
            if (item->text() == QStringLiteral("YouTube") && item->isVisible())
                youtube = item;
        check(youtube, "list the alternate browser player");
        youtube->click();
        check(chosen.identity == chrome.identity && chosen.position == 9000 &&
              chosen.title == QStringLiteral("YouTube track") && chosen.artist == QStringLiteral("YouTube artist"),
              "switch playback and lyrics to the selected player and timestamp");
        check(browser.playbackForLyrics(apple).title == apple.title, "keep the browser metadata out of Apple Music lyrics");
        const auto *timeline = pill.findChild<QWidget *>(QStringLiteral("PlaybackTimeline"));
        check(timeline && timeline->toolTip() == QStringLiteral("Full-track audio waveform") &&
              !findVisible(QStringLiteral("Load waveform")),
              "use the matching YouTube waveform automatically when Windows has no duration");
        std::puts("Pill source selection and selected-player lyrics routing passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--browser-waveform")) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("browser-waveform.ini")), QSettings::IniFormat);
        BrowserBridge bridge(settings);
        bridge.setPluginEnabled(true);
        check(bridge.server.listen(QHostAddress::LocalHost, 0), "reserve an isolated test bridge port");
        check(!bridge.pairingKey().isEmpty(), "pair the Chrome bridge");
        QTcpSocket socket;
        socket.connectToHost(QStringLiteral("127.0.0.1"), bridge.server.serverPort());
        check(socket.waitForConnected(1000), "listen on the test bridge port");
        QJsonArray samples;
        for (int i = 0; i < 240; ++i)
            samples.append(i < 120 ? 30 : 230);
        QJsonObject snapshot{{QStringLiteral("tab"), QStringLiteral("7")},
                             {QStringLiteral("id"), QStringLiteral("bGbA7drzv1U")},
                             {QStringLiteral("title"), QStringLiteral("Source test")},
                             {QStringLiteral("provider"), QStringLiteral("YouTube")},
                             {QStringLiteral("playing"), true}};
        snapshot.insert(QStringLiteral("waveform"), QJsonObject{
            {QStringLiteral("duration"), 4000}, {QStringLiteral("peaks"), samples}});
        bridge.snapshot(snapshot);
        Playback playback;
        playback.sourceId = QStringLiteral("chrome.exe");
        playback.title = QStringLiteral("Source test");
        auto track = bridge.matching(playback);
        check(track.waveform.size() == 240 && track.waveform.front() < .2f && track.waveform.back() > .8f &&
            track.waveformDuration == 4000, "accept real future peaks from the matched browser track");
        snapshot.remove(QStringLiteral("waveform"));
        bridge.snapshot(snapshot);
        check(bridge.matching(playback).waveform == track.waveform, "retain previously reported peaks");
        snapshot.insert(QStringLiteral("id"), QStringLiteral("bGbA7drzv2U"));
        bridge.snapshot(snapshot);
        check(bridge.matching(playback).waveform.isEmpty(), "do not reuse peaks after the source changes");
        std::puts("Chrome bridge port and automatic source waveform passed.");
        return 0;
    }
    const bool useFilee = app.arguments().value(1) == QStringLiteral("--filee-converter");
    const bool useNativeDocument = app.arguments().value(1) == QStringLiteral("--native-converter");
    const bool useNativeImage = app.arguments().value(1) == QStringLiteral("--native-image-converter");
    const bool useNative = useNativeDocument || useNativeImage;
    if (useFilee || useNative || app.arguments().value(1) == QStringLiteral("--image-converter")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create an isolated converter installation");
        qputenv("LOCALAPPDATA", directory.path().toUtf8());
        QWidget parent;
        QEventLoop installing;
        bool completed = false;
        QString error;
        QTimer::singleShot(150000, &installing, &QEventLoop::quit);
        if (!useFilee && !useNative) {
            FileConverter::download(&parent, [&](QString failure) {
                error = std::move(failure);
                completed = true;
                installing.quit();
            }, [](int) {});
            if (!completed)
                installing.exec();
            check(completed, "finish installing the portable converter");
            check(error.isEmpty(), qPrintable(error));
        }
        const auto engine = useFilee ? FileConverter::resolveFileeSelection(app.arguments().value(2)) : FileConverter::lightweightExecutable();
        check(useNative || !engine.isEmpty(), "find the verified converter executable and policy");
        const auto base = directory.filePath(QStringLiteral("Pill & file [1] – ü"));
        const auto input = base + (useNativeDocument ? QStringLiteral(".docx") : useFilee ? QStringLiteral(".json") : QStringLiteral(".png"));
        const auto output = base + (useNativeDocument ? QStringLiteral(".pdf") : useNativeImage ? QStringLiteral(".jpg") : useFilee ? QStringLiteral(".yaml") : QStringLiteral(".qoi"));
        QImage fixture(64, 48, QImage::Format_ARGB32);
        fixture.fill(QColor(20, 60, 120));
        QFile original(input);
        if (useNativeDocument) {
            check(QDir(directory.path()).mkdir(QStringLiteral("word")), "make Word document test folder");
            QFile xml(directory.filePath(QStringLiteral("word/document.xml")));
            check(xml.open(QIODevice::WriteOnly) && xml.write(
                "<w:document xmlns:w=\"http://schemas.openxmlformats.org/wordprocessingml/2006/main\">"
                "<w:body><w:p><w:r><w:t>Sample text</w:t></w:r></w:p></w:body></w:document>") > 0, "write document XML");
            xml.close();
            const auto tar = QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/tar.exe"));
            check(QProcess::execute(tar, {QStringLiteral("--format"), QStringLiteral("zip"), QStringLiteral("-cf"), input, QStringLiteral("-C"), directory.path(),
                QStringLiteral("word/document.xml")}) == 0, "create a test DOCX archive");
        } else if (useFilee) {
            check(original.open(QIODevice::WriteOnly) && original.write("{\"sample\":42}") > 0,
                "create a JSON source with a Unicode filename");
            original.close();
        } else {
            check(fixture.save(input), "create a source image with a Unicode filename");
        }
        check(original.open(QIODevice::ReadOnly), "read the original");
        const auto bytes = original.readAll();
        original.close();
        QSettings settings(directory.filePath(QStringLiteral("image-prefs.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/FileDropMode"), 3);
        settings.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        if (useNative) {
            auto engine = app.arguments().value(2);
            if (engine.isEmpty())
                engine = QDir(QCoreApplication::applicationDirPath()).filePath(QStringLiteral("WinLookConverter.exe"));
            check(!FileConverter::nativeExecutable(engine).isEmpty(), "find the separate WinLook converter executable");
            settings.setValue(QStringLiteral("Plugins/file-converter/WinLookConverterExecutable"), engine);
        }
        if (useFilee) {
            settings.setValue(QStringLiteral("Plugins/file-converter/Executable"), engine);
            settings.setValue(QStringLiteral("Island/PreferFileeFormats"), true);
        }
        ControlCenter pill(settings);
        pill.show();
        app.processEvents();
        QMimeData mime;
        mime.setUrls({QUrl::fromLocalFile(input)});
        const QPoint center(pill.width() / 2, 27);
        QDragEnterEvent enter(center, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&pill, &enter);
        QDropEvent drop(center, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(&pill, &drop);
        check(drop.isAccepted(), "accept a file drop on the pill");
        auto *page = pill.findChild<QWidget *>(QStringLiteral("FileConversionPill"));
        check(page && !page->isWindow() && !pill.findChild<QDialog *>(), "open conversion inside the pill");
        QAbstractButton *formats = nullptr;
        for (auto *button : page->findChildren<QAbstractButton *>())
            if (button->accessibleName() == QStringLiteral("Output format"))
                formats = button;
        check(formats, "offer image output formats");
        const auto target = useNativeDocument ? QStringLiteral("PDF") : useNativeImage ? QStringLiteral("JPG") : useFilee ? QStringLiteral("YAML") : QStringLiteral("QOI");
        if (useNative)
            check(!formats->text().isEmpty(), "list native output formats before launching an engine");
        for (int i = 0; i < 200 && (!formats->isVisible() || i < 9); ++i) {
            QEventLoop wait;
            QTimer::singleShot(50, &wait, &QEventLoop::quit);
            wait.exec();
        }
        if (useNative) {
            QLabel *formatLabel = nullptr;
            for (auto *label : page->findChildren<QLabel *>())
                if (label->text() == QStringLiteral("Convert to"))
                    formatLabel = label;
            check(formatLabel, "show the output format label");
            const auto grayscaleText = [](const QImage &raster) {
                int textPixels = 0;
                for (int y = 0; y < raster.height(); ++y) {
                    for (int x = 0; x < raster.width(); ++x) {
                        const auto pixel = raster.pixelColor(x, y);
                        if (!pixel.alpha())
                            continue;
                        if (qAbs(pixel.red() - pixel.green()) > 3 || qAbs(pixel.green() - pixel.blue()) > 3)
                            return false;
                        if (pixel.red() > 120)
                            ++textPixels;
                    }
                }
                return textPixels > 12;
            };
            const auto raster = formatLabel->grab().toImage();
            check(qAbs(raster.devicePixelRatio() - qEnvironmentVariable("QT_SCALE_FACTOR").toDouble()) < .01,
                "use the requested display scaling");
            check(grayscaleText(raster), "paint the converter label without colored antialiasing fringe");
            check(grayscaleText(formats->grab().toImage()), "paint the selector without colored antialiasing fringe");
        }
        formats->click();
        QAbstractButton *choice = nullptr;
        for (auto *button : pill.findChildren<QAbstractButton *>())
            if (button->text() == target && button->isVisible())
                choice = button;
        check(choice, "list the expected output in the WinLook selector");
        choice->click();
        check(formats->accessibleDescription() == target, "show the chosen format on the trigger");
        for (auto *button : page->findChildren<QAbstractButton *>())
            if (button->text() == QStringLiteral("Convert"))
                button->click();
        for (int i = 0; i < 100 && !QFileInfo::exists(output); ++i) {
            QEventLoop wait;
            QTimer::singleShot(50, &wait, &QEventLoop::quit);
            wait.exec();
        }
        QStringList conversionStatus;
        for (auto *label : page->findChildren<QLabel *>())
            conversionStatus.append(label->text());
        QFile written(output);
        check(useNativeDocument ? (written.open(QIODevice::ReadOnly) && written.read(4) == "%PDF")
              : useNativeImage ? (QImage(output).size() == fixture.size())
              : useFilee ? (written.open(QIODevice::ReadOnly) && written.readAll().contains("sample: 42"))
                       : (written.open(QIODevice::ReadOnly) && written.read(12).toHex() == "716f69660000004000000030"),
            qPrintable(conversionStatus.join(u'\n')));
        check(original.open(QIODevice::ReadOnly) && original.readAll() == bytes, "preserve the original image bytes");
        original.close();
        for (auto *button : page->findChildren<QAbstractButton *>())
            if (button->accessibleName() == QStringLiteral("Close") || button->text() == QStringLiteral("Close"))
                button->click();
        check(!pill.isExpanded(), "close conversion from inside the pill");
        if (!useFilee && !useNative)
            check(FileConverter::removeLightweight() && FileConverter::lightweightExecutable().isEmpty(),
                "remove the optional converter");
        std::puts(useNativeDocument ? "Verified local DOCX text to PDF inside the pill."
            : useNativeImage ? "Verified local PNG-to-JPEG conversion inside the pill."
            : useFilee ? "Verified Filee JSON-to-YAML conversion inside the pill."
                          : "Verified image conversion inside the pill, original preservation and removal.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--notification-visibility")) {
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        for (const bool fullscreen : {false, true}) {
            QTemporaryDir directory;
            QSettings settings(directory.filePath(QStringLiteral("notification.ini")), QSettings::IniFormat);
            settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
            settings.setValue(QStringLiteral("Island/ExcludePillFromCapture"), true);
            if (!fullscreen)
                settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
            const auto visibilityKey = fullscreen ? QStringLiteral("Island/NotifyInFullscreen")
                                                  : QStringLiteral("Island/NotifyWhenPillHidden");
            settings.setValue(visibilityKey, false);
            ControlCenter island(settings);
            island.show();
            island.setPrimaryFullscreenForTest(fullscreen);
            app.processEvents();
            check(island.windowOpacity() == 0 && island.notificationCaptureExcludedForTest(),
                  "the idle pill honors hidden and capture settings");
            auto *banner = island.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
            check(banner && !banner->isVisible(), "start with no notification banner");
            island.showWindowsNotificationForTest({QStringLiteral("Test app"), QStringLiteral("Hidden notification"), {}, {}});
            check(!banner->isVisible() && island.windowOpacity() == 0,
                  "notifications do not override visibility without permission");
            settings.setValue(visibilityKey, true);
            settings.setValue(QStringLiteral("Island/CaptureNotificationBanners"), fullscreen);
            const auto idleGeometry = island.geometry();
            island.showWindowsNotificationForTest({QStringLiteral("Test app"), QStringLiteral("Another notification"), {}, {}});
            check(banner->isVisible() && island.windowOpacity() > 0, "the allowed notification reveals the pill");
            check(island.notificationCaptureExcludedForTest() == !fullscreen,
                  "only the capture opt-in permits recording the notification");
            QDeadlineTimer timeout(11500);
            do {
                check(island.geometry() == idleGeometry, "notification frames keep the backing window in place");
                wait(30);
            } while (island.windowOpacity() > 0 && !timeout.hasExpired());
            check(!banner->isVisible() && island.windowOpacity() == 0 &&
                  island.notificationCaptureExcludedForTest(), "restore hidden and capture settings after the banners");
        }
        std::puts("Notification visibility overrides and capture privacy passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--power-and-microphone")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create isolated power and microphone settings");
        QSettings settings(directory.filePath(QStringLiteral("controls.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));
        settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        settings.setValue(QStringLiteral("Island/BatteryChargeAlert"), 80);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter island(settings);
        island.show();
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        auto *banner = island.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        check(banner, "find the shared transient banner");
        SystemStatus status;
        const auto power = [&](int percent, PowerSource source, bool charging = false) {
            status.battery = {percent, source, charging};
            island.setSystemStatus(status);
            island.updateAlerts(status);
        };
        const auto shows = [banner](const QString &label) {
            return banner->isVisible() && banner->accessibleName() == label;
        };
        power(79, PowerSource::AC, true);
        check(!banner->isVisible() && island.windowOpacity() == 0, "startup while charging keeps the compact pill hidden");
        power(79, PowerSource::Battery);
        check(shows(QStringLiteral("Charger disconnected · 79%")) && island.windowOpacity() == 1,
              "unplugging briefly reveals the hidden pill");
        power(79, PowerSource::AC, true);
        check(shows(QStringLiteral("Charging · 79%")), "show the charging banner immediately after connecting");
        power(80, PowerSource::AC, true);
        check(shows(QStringLiteral("Charge target reached · 80%")), "show the user’s configured charge target");
        power(100, PowerSource::AC);
        check(shows(QStringLiteral("Battery fully charged · 100%")), "show the full transition once");
        wait(1400);
        const auto fill = banner->grab().toImage();
        check(fill.pixelColor(fill.width() * 3 / 4, fill.height() / 4) == QColor(QStringLiteral("#60D294")),
              "green fill reaches the right side at full charge");
        wait(3500);
        check(!banner->isVisible() && island.windowOpacity() == 0, "the battery notice collapses and hides the shortcut pill");
        power(99, PowerSource::AC, true);
        power(100, PowerSource::AC);
        check(!banner->isVisible(), "top-off cycling on AC does not repeat a full-charge alert");
        power(21, PowerSource::Battery);
        power(20, PowerSource::Battery);
        check(shows(QStringLiteral("Battery low · 20%")), "show the low battery threshold when discharging");
        power(10, PowerSource::Battery);
        check(shows(QStringLiteral("Battery critical · 10%")), "show a separate critical battery alert");
        power(9, PowerSource::Battery);
        check(shows(QStringLiteral("Battery critical · 10%")), "repeated low readings leave the notice alone");
        power(-1, PowerSource::Unknown);
        check(shows(QStringLiteral("Battery critical · 10%")), "an unknown reading does not synthesize a new alert");

        island.toggle();
        wait(500);
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : island.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && (item->accessibleName() == name || item->text() == name))
                    return item;
            }
            return nullptr;
        };
        status.microphoneMuted = 0;
        island.setSystemStatus(status);
        int muteRequests = 0;
        QObject::connect(&island, &ControlCenter::microphoneMuteRequested, &island, [&] { ++muteRequests; });
        auto *mic = button(QStringLiteral("Mute microphone"));
        check(mic, "show the live microphone tile");
        mic->click();
        status.microphoneMuted = 1;
        island.setSystemStatus(status);
        mic = button(QStringLiteral("Unmute microphone"));
        check(mic && muteRequests == 1, "mute requests and the muted state reach the quick tile");
        QObject::connect(&island, &ControlCenter::audioInputsRequested, &island, [&] {
            island.showAudioInputs({{QStringLiteral("default"), QStringLiteral("Built-in microphone"), true},
                                    {QStringLiteral("usb"), QStringLiteral("USB microphone"), false}});
        });
        auto *picker = button(QStringLiteral("Choose microphone input"));
        check(picker, "find the separate microphone picker");
        picker->click();
        wait(240);
        auto *usb = button(QStringLiteral("USB microphone"));
        auto *current = button(QStringLiteral("Built-in microphone"));
        check(usb && usb->isEnabled() && current && !current->isEnabled(),
              "show the microphone choices and distinguish the current input");
        QString selection;
        QObject::connect(&island, &ControlCenter::audioInputSelected, &island, [&](const QString &id) { selection = id; });
        usb->click();
        check(selection == QStringLiteral("usb") && muteRequests == 1,
              "choosing an input does not toggle mute");
        auto *allSettings = button(QStringLiteral("All settings"));
        check(allSettings, "open the settings from Control center");
        allSettings->click();
        wait(500);
        check(button(QStringLiteral("Settings columns")) && button(QStringLiteral("Pill shortcut")) &&
              !button(QStringLiteral("Low battery alert")), "keep common controls on Settings and group battery alerts");
        auto *alerts = button(QStringLiteral("Open alerts"));
        check(alerts, "open the Alerts category");
        alerts->click();
        wait(440);
        auto *low = button(QStringLiteral("Low battery alert"));
        check(low, "show the configurable low battery threshold");
        low->click();
        auto *off = button(QStringLiteral("Off"));
        check(off, "offer an off option for battery thresholds");
        off->click();
        check(settings.value(QStringLiteral("Island/BatteryLowAlert"), -1).toInt() == 0,
              "save the edited threshold");
        auto *style = button(QStringLiteral("Charger wave"));
        auto *preview = island.findChild<QWidget *>(QStringLiteral("BatteryWavePreview"));
        check(style && preview && style->accessibleDescription() == QStringLiteral("Soft swell"),
              "start with Soft swell and show a sample battery pill");
        const QStringList waves{QStringLiteral("Double ripple"), QStringLiteral("Rolling ribbon"), QStringLiteral("Soft swell")};
        QList<QImage> frames;
        for (const auto &name : waves) {
            style->click();
            auto *choice = button(name);
            check(choice && choice->accessibleDescription() != QStringLiteral("Current selection"),
                  "offer each distinct charger wave");
            choice->click();
            check(style->accessibleDescription() == name, "show the chosen wave on its trigger");
            wait(200);
            frames.append(preview->grab().toImage());
        }
        if (windowsAnimationsEnabled()) {
            check(frames[0] != frames[1] && frames[1] != frames[2] && frames[0] != frames[2],
                  "the three choices render distinct frames during the sweep");
        }
        style->click();
        auto *ribbon = button(QStringLiteral("Rolling ribbon"));
        check(ribbon, "reselect Rolling ribbon");
        ribbon->click();
        settings.sync();
        QSettings reopened(settings.fileName(), QSettings::IniFormat);
        check(reopened.value(QStringLiteral("Island/BatteryWave")).toInt() == 2, "persist the charger wave in the profile");
        auto *back = button(QStringLiteral("Back"));
        auto *replay = button(QStringLiteral("Preview wave"));
        check(back && replay, "the category provides Back and replay actions");
        wait(1300);
        if (windowsAnimationsEnabled()) {
            const auto settled = preview->grab().toImage();
            replay->click();
            wait(200);
            check(preview->grab().toImage() != settled, "the replay button restarts the saved wave");
        }
        back->click();
        wait(440);
        check(button(QStringLiteral("Open alerts")) && button(QStringLiteral("Open plugins")) &&
              !button(QStringLiteral("Charger wave")), "Back restores the grouped settings overview");
        for (const auto &page : {QStringLiteral("Open displays"), QStringLiteral("Open alerts"), QStringLiteral("Open devices")}) {
            auto *entry = button(page);
            check(entry, "find the settings category");
            entry->click();
            wait(440);
            auto *done = button(QStringLiteral("Done"));
            check(done && button(QStringLiteral("Back")) && !button(page), "the category has its own Done button");
            done->click();
            wait(440);
            check(button(page) && button(QStringLiteral("Settings columns")), "Done returns to All settings");
        }
        button(QStringLiteral("Done"))->click();
        wait(440);
        check(button(QStringLiteral("All settings")), "Done in All settings returns to Control center");
        std::puts("Charger transitions, all three wave previews, grouped settings, and microphone controls passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--usb-device-inventory")) {
        const auto devices = presentUsbDevices();
        const std::array types{"USB", "Mouse", "Headphones", "Keyboard"};
        for (const auto &device : devices)
            std::printf("%s | %s\n", qPrintable(device.name), types.at(int(device.icon)));
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--usb-alerts")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create an isolated USB alert profile");
        QSettings settings(directory.filePath(QStringLiteral("usb.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/ShowWindowsNotifications"), false);
        settings.setValue(QStringLiteral("Island/Theme"), app.arguments().value(2, QStringLiteral("Dark")));
        struct UsbFixture : ControlCenter {
            using ControlCenter::ControlCenter;
            using ControlCenter::nativeEvent;
        } island(settings);
        island.show();
        struct DeviceMessage {
            DEV_BROADCAST_HDR header;
            GUID interfaceClass;
            wchar_t name[128];
        } message{};
        message.header.dbch_size = sizeof(message);
        message.header.dbch_devicetype = DBT_DEVTYP_DEVICEINTERFACE;
        message.interfaceClass = GUID_DEVINTERFACE_USB_DEVICE;
        constexpr wchar_t path[] = L"FixtureUSB#SampleDevice";
        std::copy(std::begin(path), std::end(path), message.name);
        const auto send = [&](WPARAM reason) {
            MSG event{};
            event.message = WM_DEVICECHANGE;
            event.wParam = reason;
            event.lParam = reinterpret_cast<LPARAM>(&message);
            qintptr result = 0;
            island.nativeEvent(QByteArrayLiteral("windows_generic_MSG"), &event, &result);
        };
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        auto *banner = island.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        const auto shows = [&](const QString &text = QStringLiteral("USB device"),
                               const QString &event = QStringLiteral("Device connected")) {
            const auto labels = banner->findChildren<QLabel *>();
            const auto has = [&](const QString &value) {
                return std::any_of(labels.cbegin(), labels.cend(), [&](const QLabel *label) {
                    return label->isVisible() && label->text() == value;
                });
            };
            return banner->isVisible() && has(text) && has(event);
        };
        check(banner && !banner->isVisible() && island.windowOpacity() == 0, "USB watching starts quietly");
        message.interfaceClass = {};
        send(DBT_DEVICEARRIVAL);
        wait(500);
        check(!banner->isVisible(), "ignore other device interface classes");
        message.interfaceClass = GUID_DEVINTERFACE_USB_DEVICE;
        send(DBT_DEVICEARRIVAL);
        send(DBT_DEVICEARRIVAL);
        wait(650);
        check(shows() && island.windowOpacity() == 1, "a USB arrival briefly reveals the hidden pill");
        const auto *logo = banner->findChild<QLabel *>(QStringLiteral("NotificationAppIcon"));
        check(logo && logo->pixmap().width() == qRound(42 * logo->devicePixelRatioF()),
              "render USB artwork directly at the banner’s device pixel size");
        const auto originalIcon = logo->pixmap().toImage();
        wait(4500);
        check(!banner->isVisible() && island.windowOpacity() == 0, "duplicate arrivals show just one banner and retract");
        send(DBT_DEVICEREMOVECOMPLETE);
        send(DBT_DEVICEREMOVECOMPLETE);
        wait(450);
        check(shows(QStringLiteral("USB device"), QStringLiteral("Device disconnected")),
              "one removal alert reveals the pill for the tracked device");
        send(DBT_DEVICEARRIVAL);
        send(DBT_DEVICEREMOVECOMPLETE);
        wait(500);
        check(shows(QStringLiteral("USB device"), QStringLiteral("Device disconnected")),
              "a transient arrival cannot replace the device’s unplugged state");
        send(DBT_DEVICEARRIVAL);
        wait(650);
        check(shows(), "reconnecting the same USB device shows a fresh alert");

        island.toggle();
        wait(450);
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *item : island.findChildren<QAbstractButton *>()) {
                if (item->isVisible() && item->accessibleName() == name)
                    return item;
            }
            return nullptr;
        };
        auto *all = button(QStringLiteral("All settings"));
        check(all, "open Settings");
        all->click();
        wait(450);
        auto *alerts = button(QStringLiteral("Open alerts"));
        check(alerts, "open Alerts from More settings");
        alerts->click();
        wait(450);
        auto *usb = button(QStringLiteral("USB device alerts"));
        check(usb && usb->isChecked(), "USB alerts are on by default");
        auto *windowsSwitch = button(QStringLiteral("Show Windows notifications in the pill"));
        check(windowsSwitch &&
              usb->parentWidget()->findChild<QLabel *>()->mapTo(&island, QPoint()).x() ==
              windowsSwitch->parentWidget()->findChild<QLabel *>()->mapTo(&island, QPoint()).x(),
              "USB and Windows alert labels align as peer settings");
        usb->click();
        check(!settings.value(QStringLiteral("Island/UsbConnectionAlerts")).toBool(), "save the USB alert preference");
        island.toggle();
        wait(450);
        send(DBT_DEVICEREMOVECOMPLETE);
        send(DBT_DEVICEARRIVAL);
        wait(650);
        check(!banner->isVisible(), "a disabled USB alert does not reveal the pill");

        const auto profileKey = QStringLiteral("Island/UsbDevices");
        const auto deviceId = QString::fromWCharArray(path).toCaseFolded();
        auto profiles = settings.value(profileKey).toMap();
        check(profiles.contains(deviceId), "the USB device was saved using a stable ID");
        auto device = profiles.value(deviceId).toMap();
        device.insert(QStringLiteral("name"), QStringLiteral("Fixture USB device"));
        profiles.insert(deviceId, device);
        settings.setValue(profileKey, profiles);
        settings.setValue(QStringLiteral("Island/UsbConnectionAlerts"), true);
        island.toggle();
        wait(440);
        check(button(QStringLiteral("All settings")), "return to Settings");
        button(QStringLiteral("All settings"))->click();
        wait(440);
        auto *devices = button(QStringLiteral("Open devices"));
        check(devices, "open Devices from More settings");
        devices->click();
        wait(650);
        QLineEdit *name = nullptr;
        for (auto *field : island.findChildren<QLineEdit *>()) {
            if (field->isVisible() && field->accessibleDescription() == QStringLiteral("Fixture USB device"))
                name = field;
        }
        check(name, "find the device’s saved name editor");
        name->setText(QStringLiteral("My office keyboard"));
        name->setModified(true);
        QMetaObject::invokeMethod(name, "editingFinished");
        QAbstractButton *icon = nullptr;
        for (auto *item : name->parentWidget()->findChildren<QAbstractButton *>()) {
            if (item->accessibleName() == QStringLiteral("Alert icon"))
                icon = item;
        }
        check(icon, "find the device’s icon picker");
        check(icon->mapTo(&island, QPoint()).x() == name->mapTo(&island, QPoint()).x() &&
              icon->height() == name->height(), "align the name field and icon button on one shared column");
        icon->click();
        auto *keyboard = button(QStringLiteral("Keyboard"));
        check(keyboard && button(QStringLiteral("Mouse")) && button(QStringLiteral("Headphones")),
              "offer the mouse, headphones, and keyboard icons");
        keyboard->click();
        settings.sync();
        QSettings reopened(settings.fileName(), QSettings::IniFormat);
        const auto saved = reopened.value(profileKey).toMap().value(deviceId).toMap();
        check(saved.value(QStringLiteral("customName")).toString() == QStringLiteral("My office keyboard") &&
              saved.value(QStringLiteral("customIcon")).toInt() == int(UsbIcon::Keyboard),
              "save both preferences with the same device ID");
        island.toggle();
        wait(440);
        send(DBT_DEVICEREMOVECOMPLETE);
        send(DBT_DEVICEARRIVAL);
        wait(650);
        check(shows(QStringLiteral("My office keyboard")) && logo->pixmap().toImage() != originalIcon,
              "reconnecting uses the chosen device name and icon");
        const auto customIcon = logo->pixmap().toImage();
        send(DBT_DEVICEREMOVECOMPLETE);
        wait(450);
        check(shows(QStringLiteral("My office keyboard"), QStringLiteral("Device disconnected")) &&
              logo->pixmap().toImage() == customIcon, "disconnecting uses the same saved name and icon");
        std::puts("USB arrivals, removals, device preferences, and aligned settings passed.");
        return 0;
    }
    const bool shortcutNotification = app.arguments().value(1) == QStringLiteral("--shortcut-notification");
    if (shortcutNotification || app.arguments().value(1) == QStringLiteral("--notification-pill")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create the isolated notification preferences");
        QSettings settings(directory.filePath(QStringLiteral("notification.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        if (shortcutNotification)
            settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        ControlCenter island(settings);
        island.show();
        app.processEvents();
        check(island.windowOpacity() == (shortcutNotification ? 0 : 1), "start at the configured pill visibility");
        auto *banner = island.findChild<QWidget *>(QStringLiteral("WindowsNotificationBanner"));
        check(banner && !banner->isVisible(), "the idle pill does not show a banner");
        QImage icon(96, 96, QImage::Format_ARGB32);
        icon.fill(Qt::transparent);
        for (int y = 42; y < 52; ++y)
            for (int x = 36; x < 56; ++x)
                icon.setPixelColor(x, y, Qt::blue);
        island.showWindowsNotificationForTest({QStringLiteral("Test app"), QStringLiteral("Short alert"), {}, icon});
        app.processEvents();
        check(banner->isVisible() && island.windowOpacity() > 0, "the first Windows alert reveals and expands the idle pill");
        auto *fade = qobject_cast<QGraphicsOpacityEffect *>(banner->graphicsEffect());
        check(fade && (!windowsAnimationsEnabled() || fade->opacity() < 0.5),
            "notification content fades in with the shell expansion");
        const auto *logo = banner->findChild<QLabel *>(QStringLiteral("NotificationAppIcon"));
        check(logo && logo->size() == QSize(44, 44), "the banner reserves a larger app icon");
        const auto rendered = logo->pixmap().toImage();
        int ink = 0;
        for (int x = 0; x < rendered.width(); ++x)
            ink += qAlpha(rendered.pixel(x, rendered.height() / 2)) > 32;
        check(ink >= qRound(34 * logo->devicePixelRatioF()) && rendered.height() < rendered.width(),
            "trim transparent padding and enlarge the logo without stretching it");
        const auto shortSize = banner->size();
        const auto description = QStringLiteral("A longer Windows notification wraps across multiple lines. ").repeated(5);
        island.showWindowsNotificationForTest({QStringLiteral("Another app"), QStringLiteral("Long alert"), description, {}});
        check(banner->size() == shortSize, "the second notification waits for the first one");
        const auto wait = [](int time) {
            QEventLoop loop;
            QTimer::singleShot(time, &loop, &QEventLoop::quit);
            loop.exec();
        };
        wait(500);
        check(fade->opacity() == 1, "the expanded notification reaches full opacity");
        wait(4200);
        check(banner->isVisible() && banner->height() > shortSize.height(), "long notification gets a taller pill");
        const auto labels = banner->findChildren<QLabel *>();
        check(std::any_of(labels.cbegin(), labels.cend(),
            [](const auto *label) { return label->text() == QStringLiteral("Another app"); }), "shows the notification sender");
        bool sawRetraction = false;
        for (int step = 0; step < 500; ++step) {
            const bool retracting = island.shortcutDropDirectionForTest() == -1;
            if (retracting) {
                sawRetraction = true;
                check(island.windowOpacity() > 0 && !banner->isVisible(),
                    "the notification has shrunk and the droplet remains visible while retracting");
            }
            if (!banner->isVisible() && island.windowOpacity() == (shortcutNotification ? 0 : 1) &&
                (!shortcutNotification || sawRetraction || !windowsAnimationsEnabled()))
                break;
            wait(20);
        }
        check(!banner->isVisible(), "the pill collapses after the notification times out");
        check(island.windowOpacity() == (shortcutNotification ? 0 : 1), "restore visibility after the final notification");
        check(sawRetraction == (shortcutNotification && windowsAnimationsEnabled()),
            "play the final droplet only when returning to shortcut-hidden mode");
        island.showWindowsNotificationForTest({QStringLiteral("Test app"), QStringLiteral("Clickable alert"),
            {}, {}, QStringLiteral("WinLook.Fixture.UnregisteredSender")});
        wait(500);
        const auto buttons = island.findChildren<QAbstractButton *>();
        const auto sender = std::find_if(buttons.cbegin(), buttons.cend(), [](const auto *button) {
            return button->isVisible() && button->accessibleName().contains(QStringLiteral("Open sending app"));
        });
        check(sender != buttons.cend(), "expose the sender launch action on the notification");
        (*sender)->click();
        wait(500);
        check(island.isExpanded(), "a short tap on a notification expands the pill");
        island.toggle();
        wait(530);
        island.showWindowsNotificationForTest({QStringLiteral("Test app"), QStringLiteral("Hold to open"),
            {}, {}, QStringLiteral("WinLook.Fixture.UnregisteredSender")});
        wait(500);
        check((*sender)->isVisible() && banner->isVisible(), "show a new actionable notification");
        sendPillMouse(*sender, QEvent::MouseButtonPress);
        auto *fill = (*sender)->findChild<QWidget *>(QStringLiteral("PillHoldProgress"));
        check(fill && !fill->isVisible(), "keep the hold prompt hidden at the start of a quick tap");
        wait(230);
        check(fill && fill->isVisible() && fill->accessibleName() == QStringLiteral("Hold to open Test app"),
              "show the sending app in the hold prompt before opening the notification");
        wait(440);
        sendPillMouse(*sender, QEvent::MouseButtonRelease);
        wait(500);
        check(!banner->isVisible() && !island.isExpanded(), "holding opens the notification action without a tap afterward");
        std::puts("Windows notification pill verified");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--track-waveform")) {
        QTemporaryDir directory;
        const auto path = directory.filePath(QStringLiteral("track.wav"));
        QFile file(path);
        check(file.open(QIODevice::WriteOnly), "create a temporary audio track");
        QDataStream wav(&file);
        wav.setByteOrder(QDataStream::LittleEndian);
        constexpr quint32 sampleRate = 8000;
        constexpr quint32 bytes = 4 * sampleRate * sizeof(qint16);
        wav.writeRawData("RIFF", 4);
        wav << quint32(36 + bytes);
        wav.writeRawData("WAVEfmt ", 8);
        wav << quint32(16) << quint16(1) << quint16(1) << sampleRate << (2 * sampleRate) << quint16(2) << quint16(16);
        wav.writeRawData("data", 4);
        wav << bytes;
        for (const qint16 amplitude : {0, 4096, 16384, 30000})
            for (quint32 frame = 0; frame < sampleRate; ++frame)
                wav << qint16(frame % 2 ? -amplitude : amplitude);
        file.close();
        const auto waveform = readTrackWaveform(path, 4000, [] { return false; });
        check(waveform.error == WaveformError::None && waveform.peaks.size() >= 4, "decode a complete track");
        const auto count = waveform.peaks.size();
        check(waveform.peaks[count / 8] == 0
            && qAbs(waveform.peaks[3 * count / 8] - .125f) < .001f
            && qAbs(waveform.peaks[5 * count / 8] - .5f) < .001f
            && waveform.peaks[7 * count / 8] > .9f, "measure actual peaks in the past and future parts");
        check(readTrackWaveform(path, 8000, [] { return false; }).error == WaveformError::DurationMismatch,
            "reject files that do not match the track duration");
        check(readTrackWaveform(path, 4000, [] { return true; }).peaks.isEmpty(), "cancel track analysis");
        check(findTrackWaveform(QUrl::fromLocalFile(path).toString(), {}, {}, 4000, [] { return false; }).peaks == waveform.peaks,
            "load waveform automatically from a readable local source");
        check(findTrackWaveform(QStringLiteral("Track"), {}, directory.path(), 4000, [] { return false; }).peaks == waveform.peaks,
            "resolve a matching local song and duration without a file picker");
        const auto appleAlbum = directory.filePath(QStringLiteral("Apple Music/Media/Music/Artist/Album"));
        check(QDir().mkpath(appleAlbum) && QFile::copy(path, appleAlbum + QStringLiteral("/01 Numbered song.wav")),
            "create an organized Apple Music fixture");
        check(findTrackWaveform(QStringLiteral("Numbered song"), QStringLiteral("Artist"), directory.path(),
                                4000, [] { return false; }, true).peaks == waveform.peaks,
            "discover an Apple Music import with a track-number prefix");
        std::puts("Full track waveform and automatic local source matching passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--capture-affinity")) {
        QWidget window(nullptr, Qt::Tool | Qt::FramelessWindowHint);
        window.setAttribute(Qt::WA_TranslucentBackground);
        window.setAttribute(Qt::WA_ShowWithoutActivating);
        window.setAttribute(Qt::WA_DontShowOnScreen);
        window.setGeometry(-32000, -32000, 24, 24);
        window.show();
        const auto handle = reinterpret_cast<HWND>(window.winId());
        DWORD affinity = 0;
        check(setPillCaptureExcluded(window.winId(), true) && GetWindowDisplayAffinity(handle, &affinity) &&
            affinity == WDA_EXCLUDEFROMCAPTURE, "Windows excludes a translucent WinLook window from capture");
        check(setPillCaptureExcluded(window.winId(), false) && GetWindowDisplayAffinity(handle, &affinity) &&
            affinity == WDA_NONE, "Windows restores normal capture visibility");
        std::puts("Native Windows capture affinity passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--native-pill-hotkey")) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("hotkey.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        settings.setValue(QStringLiteral("Island/PillShortcut"), QStringLiteral("Ctrl+Alt+Shift+F10"));
        settings.setValue(QStringLiteral("Island/AlwaysOnTop"), false);
        ControlCenter panel(settings);
        panel.setAttribute(Qt::WA_DontShowOnScreen);
        panel.show();
        panel.setPrimaryFullscreenForTest(true);
        check(panel.windowOpacity() == 0, "WinLook registered the global shortcut and starts hidden");
        check(panel.sendGlobalShortcutForTest(), "post a Windows hotkey message to the independent receiver");
        QEventLoop loop;
        QTimer::singleShot(480, &loop, &QEventLoop::quit);
        loop.exec();
        check(panel.windowOpacity() == 1 && !panel.isExpanded(), "the native dispatcher reveals the compact pill");
        const auto handle = reinterpret_cast<HWND>(panel.winId());
        check((GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST) != 0,
              "shortcut makes the pill topmost temporarily");
        check(panel.sendGlobalShortcutForTest(), "toggle off using the registered shortcut");
        QTimer::singleShot(480, &loop, &QEventLoop::quit);
        loop.exec();
        check(panel.windowOpacity() == 0 && !(GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST),
              "ending the shortcut restores fullscreen hiding and normal stacking");
        settings.setValue(QStringLiteral("Island/ShortcutOpensControlCenter"), true);
        check(panel.sendGlobalShortcutForTest(), "post the direct-open shortcut");
        QTimer::singleShot(480, &loop, &QEventLoop::quit);
        loop.exec();
        check(panel.isExpanded() && panel.windowOpacity() == 1 &&
              (GetWindowLongPtrW(handle, GWL_EXSTYLE) & WS_EX_TOPMOST),
              "the shortcut directly expands Control center above fullscreen");
        panel.sendGlobalShortcutForTest();
        QTimer::singleShot(480, &loop, &QEventLoop::quit);
        loop.exec();
        check(!panel.isExpanded(), "the next shortcut press collapses the panel");
        std::puts("Native Windows hotkey registration and dispatch passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--shortcut-history")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create a temporary history profile");
        const auto profile = directory.filePath(QStringLiteral("profile")).toUtf8();
        qputenv("LOCALAPPDATA", profile);
        const auto helper = LanDropBridge::pluginFolder();
        check(QDir().mkpath(helper) && QFile::copy(QCoreApplication::applicationFilePath(),
                helper + QStringLiteral("/landrop-desktop.exe")), "mark test helper as installed");
        const auto folder = directory.filePath(QStringLiteral("received"));
        check(QDir().mkpath(folder), "create test receive folder");
        QLocalServer server;
        const auto pipe = QStringLiteral("WinLook-LanDrop-v1-") +
            QString::fromLatin1(QCryptographicHash::hash(profile, QCryptographicHash::Sha256).toHex());
        check(server.listen(pipe), "start a private history pipe");
        bool retried = false;
        QObject::connect(&server, &QLocalServer::newConnection, &server, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                const auto answer = [&, socket] {
                    if (!socket->canReadLine())
                        return;
                    const auto request = QJsonDocument::fromJson(socket->readLine()).object();
                    const auto action = request.value(QStringLiteral("action")).toString();
                    QJsonObject reply;
                    if (action == QStringLiteral("transferHistory")) {
                        QJsonArray history{
                            QJsonObject{{QStringLiteral("transferId"), QStringLiteral("received-file")},
                                {QStringLiteral("direction"), QStringLiteral("incoming")},
                                {QStringLiteral("displayName"), QStringLiteral("Photo.png")},
                                {QStringLiteral("status"), QStringLiteral("completed")},
                                {QStringLiteral("receivedFolder"), folder}},
                            QJsonObject{{QStringLiteral("transferId"), QStringLiteral("failed-send")},
                                {QStringLiteral("direction"), QStringLiteral("outgoing")},
                                {QStringLiteral("displayName"), QStringLiteral("Doc.pdf")},
                                {QStringLiteral("status"), QStringLiteral("failed")},
                                {QStringLiteral("canRetry"), true}}};
                        for (int index = 0; index < 24; ++index) {
                            history.append(QJsonObject{
                                {QStringLiteral("transferId"), QString::number(index)},
                                {QStringLiteral("direction"), QStringLiteral("incoming")},
                                {QStringLiteral("displayName"), QStringLiteral("Archive %1.pdf").arg(index)},
                                {QStringLiteral("status"), QStringLiteral("completed")}});
                        }
                        reply.insert(QStringLiteral("history"), history);
                    } else if (action == QStringLiteral("settings")) {
                        reply.insert(QStringLiteral("deviceName"), QStringLiteral("Fixture PC"));
                        reply.insert(QStringLiteral("version"), QStringLiteral("0.2.2"));
                    } else if (action == QStringLiteral("retryTransfer")) {
                        retried = request.value(QStringLiteral("transferId")) == QStringLiteral("failed-send");
                        reply.insert(QStringLiteral("transferId"), QStringLiteral("failed-send"));
                    } else if (action == QStringLiteral("activeTransfers")) {
                        reply.insert(QStringLiteral("transfers"), QJsonArray{});
                    }
                    socket->write(QJsonDocument(reply).toJson(QJsonDocument::Compact) + '\n');
                    socket->flush();
                };
                QObject::connect(socket, &QLocalSocket::readyRead, socket, answer);
                answer();
            }
        });
        QSettings settings(directory.filePath(QStringLiteral("history.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        class ShortcutTestCenter : public ControlCenter {
        public:
            using ControlCenter::ControlCenter;
            bool pressPillShortcut()
            {
                return sendGlobalShortcutForTest();
            }
        };
        settings.setValue(QStringLiteral("Island/PillVisibility"), 2);
        settings.setValue(QStringLiteral("Island/OpenOnHover"), false);
        ShortcutTestCenter panel(settings);
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        const auto findButton = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->text() == name || button->accessibleName() == name))
                    return button;
            return nullptr;
        };
        const auto click = [&](const QString &name) {
            auto *button = findButton(name);
            check(button && button->isEnabled(), qPrintable(name));
            button->click();
            wait(440);
        };
        check(panel.pressPillShortcut(), "handle the registered pill shortcut message");
        if (windowsAnimationsEnabled()) {
            wait(65);
            check(panel.shortcutDropDirectionForTest() == 1, "animate the compact pill into view");
        }
        wait(440);
        check(!panel.isExpanded() && panel.windowOpacity() > 0, "reveal the compact pill without expanding it");
        click(QStringLiteral("Open control center"));
        check(panel.isExpanded() && findButton(QStringLiteral("All settings")), "open the normal panel on click");
        wait(8150);
        check(panel.isExpanded(), "keep the expanded panel visible beyond the auto-hide delay");
        check(!findButton(QStringLiteral("Commands")) && !findButton(QStringLiteral("History")),
              "the control center footer has no commands or history buttons");
        check(panel.pressPillShortcut(), "collapse the expanded panel with the shortcut");
        wait(450);
        check(!panel.isExpanded() && panel.windowOpacity() > 0, "keep the compact pill visible after collapsing");
        wait(8250);
        check(panel.windowOpacity() == 0 && panel.shortcutDropDirectionForTest() == 0,
              "hide the pill after the 8-second delay and retraction");
        panel.pressPillShortcut();
        wait(440);
        check(panel.pressPillShortcut(), "toggle off the compact pill with a second press");
        wait(440);
        check(panel.windowOpacity() == 0, "hide immediately in toggle mode");
        panel.pressPillShortcut();
        wait(440);
        click(QStringLiteral("Open control center"));
        click(QStringLiteral("All settings"));
        click(QStringLiteral("Open plugins"));
        click(QStringLiteral("View LanDrop"));
        wait(450);
        const auto checkFit = [&] {
            const auto *info = panel.findChild<QWidget *>(QStringLiteral("PluginPackagePane"));
            const auto *history = panel.findChild<QWidget *>(QStringLiteral("PluginDetailPane"));
            check(info && history && info->geometry().right() < history->geometry().left(),
                  "LanDrop package and settings are on the left with history on the right");
            const auto *bottom = history->layout()->itemAt(history->layout()->count() - 1)->widget();
            check(bottom && bottom->geometry().bottom() <= info->layout()->itemAt(1)->widget()->geometry().bottom(),
                  "the history page with its pager fits the height of the package and settings");
            return history->findChildren<QWidget *>(QStringLiteral("TransferHistoryCard")).size();
        };
        const auto visibleCount = checkFit();
        check(visibleCount > 2 && visibleCount < 26 && !findButton(QStringLiteral("View Desktop Lyrics")),
              "history is paginated and the catalog is absent from the details page");
        auto *open = findButton(QStringLiteral("Open file location"));
        auto *retry = findButton(QStringLiteral("Retry send"));
        check(open && retry, "history includes the receive location and failed-send retry");
        ReceiptLocationCapture capture;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &capture, "open");
        open->click();
        QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
        check(capture.requested == QUrl::fromLocalFile(folder), "history opens the reported receive directory");
        retry->click();
        wait(400);
        check(retried, "retry targets the selected failed transfer");
        click(QStringLiteral("Load more"));
        check(checkFit() > 0 && !findButton(QStringLiteral("Open file location")),
              "Load more shows a height-limited page of older transfers");
        click(QStringLiteral("Newer"));
        check(checkFit() == visibleCount && findButton(QStringLiteral("Open file location")),
              "Newer returns to the first history page");
        click(QStringLiteral("Back"));
        check(findButton(QStringLiteral("View LanDrop")), "Back returns directly to the plugin catalog");
        std::puts("Pill shortcut, height-limited plugin history, folder opening, and retry passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--slider-sound")) {
        SliderDragSound sound;
        sound.begin(1);
        check(!sound.move(3, 95, 100), "early small motion waits for classification");
        check(sound.move(6, 150, 100) && !sound.hasPendingTicks(), "fast movement plays the swipe and clears queued ticks");
        check(!sound.move(20, 160, 100), "a continued fast drag plays one sound in that direction");
        check(!sound.move(-1, 170, 100) && !sound.move(12, 175, 100),
              "a small reversal does not replay the swipe");
        check(!sound.move(-4, 185, 100) && sound.move(-5, 205, 100),
              "a fast return swipe plays before releasing the slider");
        check(!sound.move(-60, 250, 100) && sound.move(70, 300, 100) && sound.takeTicks() == 0,
              "alternating fast passes replay once per direction with no short ticks");
        sound.begin(0);
        check(sound.move(-50, 20, 100) && !sound.move(4, 60, 100) && !sound.move(4, 200, 100),
              "a fast first pass works in either direction and a slow return stays quiet");
        check(sound.takeTicks() == 0, "a swipe drag never adds short ticks on release");
        sound.begin(3);
        check(!sound.move(2, 50, 100) && sound.hasPendingTicks() && sound.takeTicks() == 5,
              "a small slide can play a tick after classification while held");
        check(!sound.move(2, 190, 100) && sound.takeTicks() == 2 && !sound.hasPendingTicks(),
              "separate slow steps play ticks without replaying them on release");
        sound.begin(3);
        check(sound.takeTicks() == 3, "clicking the slider track keeps a short tick");
        sound.begin(0);
        check(sound.takeTicks() == 0, "a stationary drag is silent");
        std::puts("Fast, slow, click, and stationary slider sound routing passed.");
        return 0;
    }
    const bool catalogUiOnly = app.arguments().value(1) == QStringLiteral("--plugin-catalog-ui");
    const bool catalogInstall = app.arguments().value(1) == QStringLiteral("--plugin-catalog-install");
    if (catalogUiOnly || catalogInstall || app.arguments().value(1) == QStringLiteral("--plugin-catalog")) {
        const auto wait = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        QTemporaryDir directory;
        check(directory.isValid(), "create an isolated plugin catalog profile");
        QSettings settings(directory.filePath(QStringLiteral("catalog.ini")), QSettings::IniFormat);
        qputenv("LOCALAPPDATA", directory.filePath(QStringLiteral("profile")).toUtf8());
        if (catalogInstall)
            qputenv("WINLOOK_FIXTURE_PLUGIN_DIR", directory.filePath(QStringLiteral("plugins")).toUtf8());
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        settings.setValue(QStringLiteral("Plugins/file-converter/Removed"), true);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        DesktopLyrics lyrics(settings);
        QMenu lyricsMenu;
        lyrics.addMenu(lyricsMenu);
        ControlCenter panel(settings);
        panel.attachDesktopLyrics(&lyrics);
        const auto action = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>()) {
                if (button->isVisible() && (button->text() == name || button->accessibleName() == name))
                    return button;
            }
            return nullptr;
        };
        const auto click = [&](const QString &name) {
            auto *item = action(name);
            check(item && item->isEnabled(), qPrintable(name));
            item->click();
            wait(430);
        };
        panel.show();
        panel.toggle();
        wait(450);
        click(QStringLiteral("All settings"));
        wait(450);
        auto *openPlugins = action(QStringLiteral("Open plugins"));
        check(openPlugins, "find Plugins in Settings");
        openPlugins->click();
        if (windowsAnimationsEnabled()) {
            const auto scrollAreas = panel.findChildren<QScrollArea *>();
            check(std::any_of(scrollAreas.cbegin(), scrollAreas.cend(), [](QScrollArea *area) {
                return area->isVisible() && area->graphicsEffect();
            }), "opening Plugins uses the Settings reveal");
        }
        wait(430);
        const auto loading = [&] {
            for (auto *label : panel.findChildren<QLabel *>())
                if (label->isVisible() && label->text() == QStringLiteral("Checking GitHub for plugins…")) {
                    const auto *side = panel.findChild<QWidget *>(QStringLiteral("AvailablePlugins"));
                    check(side && side->isAncestorOf(label), "GitHub status stays in the Available column");
                    check(action(QStringLiteral("View Desktop Lyrics")) || action(QStringLiteral("View Desktop lyrics")),
                          "installed plugins stay visible while GitHub is checked");
                    return true;
                }
            return false;
        };
        for (int retry = 0; retry < 168 && loading(); ++retry)
            wait(250);
        check(action(QStringLiteral("View LanDrop")) && action(QStringLiteral("View Chrome companion")) &&
              action(QStringLiteral("View Desktop Lyrics")), "list both catalog entries and the bundled lyrics");
        auto *installed = panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins"));
        auto *available = panel.findChild<QWidget *>(QStringLiteral("AvailablePlugins"));
        check(installed && available && installed->geometry().right() < available->geometry().left(),
              "installed and available plugins occupy separate columns");
        if (catalogInstall) {
            const auto verifyInstall = [&](LocalPlugin &plugin, const QString &name) {
                const auto install = QStringLiteral("Install %1").arg(name);
                auto *button = action(install);
                auto *column = panel.findChild<QWidget *>(QStringLiteral("AvailablePlugins"));
                check(!plugin.installed() && button && button->isEnabled() && column->isAncestorOf(button),
                      qPrintable(QStringLiteral("%1 has a direct GitHub install button in Available").arg(name)));
                click(install);
                for (int retry = 0; retry < 100 && !plugin.installed(); ++retry)
                    wait(250);
                check(plugin.installed(), qPrintable(QStringLiteral("install %1 directly from GitHub").arg(name)));
                wait(450);
                column = panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins"));
                auto *details = action(QStringLiteral("View %1").arg(name));
                check(details && column && column->isAncestorOf(details) && !action(install),
                      qPrintable(QStringLiteral("%1 moves to Installed after download").arg(name)));
            };
            verifyInstall(LocalPlugin::videoBookmarks(), QStringLiteral("Video Bookmarks"));
            verifyInstall(LocalPlugin::networkMeter(), QStringLiteral("Network Meter"));
            std::puts("Video Bookmarks and Network Meter installed directly from GitHub in the Plugins page.");
            return 0;
        }
        check(installed->isAncestorOf(action(QStringLiteral("View Desktop Lyrics"))) &&
              !action(QStringLiteral("Install Desktop Lyrics")), "the installed plugin has no duplicate Install button");
        const auto *converter = action(QStringLiteral("View File Converter"));
        check(converter && available->isAncestorOf(converter), "the optional File Converter starts in Available");
        const auto expectedFileeVersion = app.arguments().value(2);
        if (catalogUiOnly && !expectedFileeVersion.isEmpty()) {
            const auto labels = available->findChildren<QLabel *>();
            check(std::any_of(labels.cbegin(), labels.cend(), [&](const auto *label) {
                return label->text() == expectedFileeVersion;
            }), "File Converter displays the published catalog version");
        }
        click(QStringLiteral("View File Converter"));
        check(action(QStringLiteral("Install image converter · 12.2 MB")),
              "the converter offers the small ImageMagick download");
        click(QStringLiteral("Back"));
        const auto *back = action(QStringLiteral("Back"));
        check(back && back->text().isEmpty(), "the Plugins back button uses the Settings icon");
        click(QStringLiteral("View Chrome companion"));
        check(action(QStringLiteral("Download ZIP")), "Chrome details have a downloadable ZIP");
        installed = panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins"));
        auto *package = panel.findChild<QWidget *>(QStringLiteral("PluginPackagePane"));
        check(!installed && package && package->isAncestorOf(action(QStringLiteral("Download ZIP"))),
              "the Chrome details page shows the plugin package without the catalog");
        click(QStringLiteral("Back"));
        click(QStringLiteral("View LanDrop"));
        check(action(QStringLiteral("Install from file…")) &&
              (action(QStringLiteral("Download and reinstall")) || action(QStringLiteral("Download and install"))),
              "LanDrop details have both install methods");
        wait(600);
        for (auto *field : panel.findChildren<QLineEdit *>()) {
            if (field->isVisible() && field->accessibleName() == QStringLiteral("LanDrop device name")) {
                field->clearFocus();
                check(field->grab().save(QStringLiteral("plugin-name-dpi.png")), "capture the name field for DPI review");
                break;
            }
        }
        click(QStringLiteral("Back"));
        click(QStringLiteral("View Desktop Lyrics"));
        package = panel.findChild<QWidget *>(QStringLiteral("PluginPackagePane"));
        auto *detail = panel.findChild<QWidget *>(QStringLiteral("PluginDetailPane"));
        check(package && detail && package->geometry().right() < detail->geometry().left() &&
              package->isAncestorOf(action(QStringLiteral("Disable"))) &&
              detail->isAncestorOf(action(QStringLiteral("Style"))) &&
              !panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins")),
              "lyrics details show package on the left and settings on the right");
        click(QStringLiteral("Disable"));
        check(action(QStringLiteral("Enable")) && !lyricsMenu.actions().first()->isVisible(),
              "disabling the lyrics plugin suspends its tray controls");
        click(QStringLiteral("Enable"));
        check(lyricsMenu.actions().first()->isVisible(), "enabling lyrics restores its controls");
        click(QStringLiteral("Remove plugin"));
        check(action(QStringLiteral("Install bundled plugin")) && !lyricsMenu.actions().first()->isVisible(),
              "removing lyrics makes it available as a bundled install");
        click(QStringLiteral("Back"));
        available = nullptr;
        for (auto *column : panel.findChildren<QWidget *>(QStringLiteral("AvailablePlugins")))
            if (column->isVisible())
                available = column;
        check(available && action(QStringLiteral("Install Desktop Lyrics")) &&
              available->isAncestorOf(action(QStringLiteral("View Desktop Lyrics"))),
              "removing the plugin moves it to Available with a quick Install");
        check(panel.grab().save(QStringLiteral("plugin-columns-preview.png")), "capture the installed and available columns");
        click(QStringLiteral("Install Desktop Lyrics"));
        check(lyricsMenu.actions().first()->isVisible() &&
              !action(QStringLiteral("Install Desktop Lyrics")), "the quick install restores the bundled plugin");
        click(QStringLiteral("Back"));
        check(action(QStringLiteral("Open plugins")), "back returns to settings overview");
        if (catalogUiOnly) {
            std::puts("Plugin catalog navigation and optional File Converter checks passed.");
            return 0;
        }

        PluginCatalog catalog;
        catalog.refresh();
        for (int retry = 0; retry < 160 && catalog.loading(); ++retry)
            wait(250);
        check(catalog.error().isEmpty() && catalog.entries().size() >= 3, qPrintable(catalog.error()));
        bool bundledLyrics = false;
        for (const auto &entry : catalog.entries()) {
            if (entry.id == QStringLiteral("desktop-lyrics")) {
                bundledLyrics = entry.asset.isEmpty();
                continue;
            }
            if (entry.id == QStringLiteral("file-converter")) {
                check(entry.asset.isEmpty() && entry.checksum.isEmpty(), "ImageMagick is distributed separately");
                continue;
            }
            bool downloaded = false;
            int percent = -1;
            QString error;
            catalog.download(entry, [&](QString path, QString failure) {
                downloaded = QFileInfo(path).size() == entry.size;
                error = std::move(failure);
            }, [&](int progress) { percent = progress; });
            for (int retry = 0; retry < 240 && catalog.downloading(); ++retry)
                wait(250);
            check(downloaded && error.isEmpty() && percent == 100, qPrintable(error.isEmpty() ? entry.name : error));
        }
        check(bundledLyrics, "the GitHub catalog lists Desktop Lyrics as a bundled component");
        std::puts("Public GitHub plugin listing, detail navigation, bundled lyrics controls, and checksummed downloads passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--quick-share-cancellation")) {
        QTemporaryDir directory;
        check(directory.isValid(), "create the isolated cancellation profile");
        const auto profile = directory.filePath(QStringLiteral("profile")).toUtf8();
        qputenv("LOCALAPPDATA", profile);
        const auto helper = LanDropBridge::pluginFolder();
        check(QDir().mkpath(helper) && QFile::copy(QCoreApplication::applicationFilePath(),
            helper + QStringLiteral("/landrop-desktop.exe")), "register the isolated helper");
        const auto config = directory.filePath(QStringLiteral("cancellation.ini"));
        QSettings settings(config, QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);

        QLocalServer server;
        const auto pipe = QStringLiteral("WinLook-LanDrop-v1-") +
            QString::fromLatin1(QCryptographicHash::hash(profile, QCryptographicHash::Sha256).toHex());
        check(server.listen(pipe), "start the isolated cancellation bridge");
        auto transferId = QStringLiteral("quick-send-stalled");
        bool dropCancellation = true;
        bool terminalState = false;
        bool nativePendingTest = false;
        bool offerSent = false;
        int pendingStatusChecks = 0;
        int cancellationRequests = 0;
        QObject::connect(&server, &QLocalServer::newConnection, &server, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                const auto reply = [&, socket] {
                    if (!socket->canReadLine())
                        return;
                    const auto request = QJsonDocument::fromJson(socket->readLine()).object();
                    const auto action = request.value(QStringLiteral("action"));
                    QJsonObject response;
                    if (nativePendingTest) {
                        if (action == QStringLiteral("activeTransfers"))
                            response.insert(QStringLiteral("transfers"), QJsonArray{});
                        else if (action == QStringLiteral("list"))
                            response.insert(QStringLiteral("devices"), QJsonArray{QJsonObject{
                                {QStringLiteral("id"), QStringLiteral("native-peer")},
                                {QStringLiteral("name"), QStringLiteral("Fixture receiver")}}});
                        else if (action == QStringLiteral("send")) {
                            check(request.value(QStringLiteral("deviceId")) == QStringLiteral("native-peer"),
                                "send the drop to the selected receiver");
                            offerSent = true;
                            response.insert(QStringLiteral("transferId"), transferId);
                        } else if (action == QStringLiteral("status")) {
                            ++pendingStatusChecks;
                            response.insert(QStringLiteral("status"), QStringLiteral("awaiting_accept"));
                            response.insert(QStringLiteral("detail"), QStringLiteral("Waiting for receiver approval"));
                        } else if (action == QStringLiteral("cancelTransfer")) {
                            check(request.value(QStringLiteral("transferId")) == transferId, "cancel the pending outgoing offer");
                            ++cancellationRequests;
                            response.insert(QStringLiteral("canceled"), true);
                        }
                    } else if (action == QStringLiteral("cancelTransfer")) {
                        check(request.value(QStringLiteral("transferId")) == transferId,
                            "cancel the transfer previously shown by the helper");
                        ++cancellationRequests;
                        if (dropCancellation) {
                            socket->disconnectFromServer();
                            return;
                        }
                        response.insert(QStringLiteral("alreadyStopped"), true);
                    } else if (action == QStringLiteral("activeTransfers")) {
                        QJsonObject active{{QStringLiteral("transferId"), transferId},
                            {QStringLiteral("status"), QStringLiteral("connecting")},
                            {QStringLiteral("displayName"), QStringLiteral("Fixture Quick Share file")},
                            {QStringLiteral("transport"), QStringLiteral("quickShare")},
                            {QStringLiteral("progressPct"), 0}};
                        response.insert(QStringLiteral("transfers"), QJsonArray{active});
                        response.insert(QStringLiteral("instanceId"), QStringLiteral("fixture-cancellation"));
                        if (terminalState) {
                            active.insert(QStringLiteral("status"), QStringLiteral("failed"));
                            response.insert(QStringLiteral("lastQuickShareSend"), active);
                        }
                    }
                    socket->write(QJsonDocument(response).toJson(QJsonDocument::Compact) + '\n');
                    socket->disconnectFromServer();
                };
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QLocalSocket::readyRead, socket, reply);
                reply();
            }
        });
        const auto waitFor = [](auto predicate) {
            for (int i = 0; i < 175 && !predicate(); ++i) {
                QEventLoop loop;
                QTimer::singleShot(50, &loop, &QEventLoop::quit);
                loop.exec();
            }
            return predicate();
        };
        const auto cancelButton = [](ControlCenter &island) -> QAbstractButton * {
            for (auto *button : island.findChildren<QAbstractButton *>()) {
                if (button->isVisible() && button->accessibleName() == QStringLiteral("Cancel transfer"))
                    return button;
            }
            return nullptr;
        };
        const auto showsCanceled = [](ControlCenter &island) {
            for (const auto *label : island.findChildren<QLabel *>()) {
                if (label->isVisible() && label->text() == QStringLiteral("Transfer canceled"))
                    return true;
            }
            return false;
        };

        {
            ControlCenter island(settings);
            island.show();
            check(waitFor([&] { return cancelButton(island); }), "show Cancel while Quick Share is connecting");
            cancelButton(island)->click();
            check(!cancelButton(island), "dismiss a Quick Share transfer immediately on Cancel");
            check(waitFor([&] { return cancellationRequests >= 3; }), "retry when LanDrop drops the cancel pipe");
            check(!cancelButton(island) && !showsCanceled(island),
                "a stale snapshot cannot resurrect the card or claim cancellation was confirmed");
        }
        dropCancellation = false;
        {
            QSettings restartedSettings(config, QSettings::IniFormat);
            ControlCenter island(restartedSettings);
            island.show();
            check(waitFor([&] { return cancellationRequests >= 4; }), "retry a dismissed ID after restarting WinLook");
            check(!cancelButton(island) && !showsCanceled(island), "do not restore the dismissed 0% transfer");
            transferId = QStringLiteral("quick-send-terminal");
            terminalState = true;
            QEventLoop loop;
            QTimer::singleShot(1550, &loop, &QEventLoop::quit);
            loop.exec();
            check(!cancelButton(island), "filter active rows contradicted by a terminal Quick Share state");
            terminalState = false;
            transferId = QStringLiteral("quick-send-fresh");
            check(waitFor([&] { return cancelButton(island); }), "keep Cancel available on a new transfer");
        }
        nativePendingTest = true;
        transferId = QStringLiteral("pending-native-send");
        {
            const auto file = directory.filePath(QStringLiteral("outgoing.txt"));
            QFile sample(file);
            check(sample.open(QIODevice::WriteOnly) && sample.write("send fixture") > 0, "create test file to share");
            sample.close();
            QSettings nativeSettings(directory.filePath(QStringLiteral("native.ini")), QSettings::IniFormat);
            nativeSettings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
            nativeSettings.setValue(QStringLiteral("Island/FileDropMode"), 2);
            ControlCenter island(nativeSettings);
            island.show();
            QMimeData mime;
            mime.setUrls({QUrl::fromLocalFile(file)});
            const QPoint point(island.width() / 2, 27);
            QDragEnterEvent enter(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&island, &enter);
            QDropEvent drop(point, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(&island, &drop);
            QAbstractButton *device = nullptr;
            check(waitFor([&] {
                for (auto *candidate : island.findChildren<QAbstractButton *>()) {
                    if (candidate->isVisible() && candidate->accessibleName() == QStringLiteral("Fixture receiver"))
                        device = candidate;
                }
                return device;
            }), "show the receiver in the normal file drop flow");
            device->click();
            check(waitFor([&] { return offerSent && !island.isExpanded() && cancelButton(island); }),
                  "show Cancel in the compact pill immediately after the offer is sent");
            check(waitFor([&] { return pendingStatusChecks > 0; }) && cancelButton(island),
                  "keep Cancel while status awaits acceptance and the progress list omits the offer");
            const auto previousRequests = cancellationRequests;
            cancelButton(island)->click();
            check(waitFor([&] { return cancellationRequests == previousRequests + 1 && showsCanceled(island); }),
                  "the compact Cancel button cancels the exact offer and confirms it");
            check(!cancelButton(island), "clear the Cancel button after the pending offer ends");
        }
        std::puts("Quick Share retries, restarted-pill state, and cancellation before receiver acceptance verified.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--receipt-pill")) {
        QTemporaryDir directory;
        const auto profile = directory.filePath(QStringLiteral("profile")).toUtf8();
        check(directory.isValid(), "create isolated receipt profile");
        qputenv("LOCALAPPDATA", profile);
        const auto helper = LanDropBridge::pluginFolder();
        check(QDir().mkpath(helper) && QFile::copy(QCoreApplication::applicationFilePath(),
                helper + QStringLiteral("/landrop-desktop.exe")), "mark the isolated helper as installed");
        const auto saved = directory.filePath(QStringLiteral("Saved files"));
        check(QDir().mkpath(saved), "create the fixture receive location");
        QSettings settings(directory.filePath(QStringLiteral("receipt.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        QLocalServer server;
        const auto pipe = QStringLiteral("WinLook-LanDrop-v1-") +
            QString::fromLatin1(QCryptographicHash::hash(profile, QCryptographicHash::Sha256).toHex());
        check(server.listen(pipe), "listen on the isolated LanDrop bridge");
        bool receiving = true;
        int completed = 0;
        QObject::connect(&server, &QLocalServer::newConnection, &server, [&] {
            while (auto *socket = server.nextPendingConnection()) {
                const auto reply = [&, socket] {
                    if (!socket->canReadLine())
                        return;
                    const auto request = QJsonDocument::fromJson(socket->readLine()).object();
                    QJsonObject result;
                    if (request.value(QStringLiteral("action")) == QStringLiteral("activeTransfers")) {
                        QJsonArray transfers;
                        if (receiving)
                            transfers.append(QJsonObject{{QStringLiteral("transferId"), QStringLiteral("fixture-transfer")},
                                {QStringLiteral("displayName"), QStringLiteral("Example.jpg")},
                                {QStringLiteral("direction"), QStringLiteral("incoming")},
                                {QStringLiteral("status"), QStringLiteral("transferring")},
                                {QStringLiteral("progressPct"), 42}});
                        QJsonArray outcomes;
                        if (completed > 0)
                            outcomes.append(QJsonObject{{QStringLiteral("sequence"), completed},
                                {QStringLiteral("occurredAtMs"), QDateTime::currentMSecsSinceEpoch()},
                                {QStringLiteral("completed"), true}, {QStringLiteral("receivedFolder"), saved}});
                        result = {{QStringLiteral("instanceId"), QStringLiteral("receipt-test")},
                                  {QStringLiteral("transfers"), transfers}, {QStringLiteral("outcomes"), outcomes}};
                    }
                    socket->write(QJsonDocument(result).toJson(QJsonDocument::Compact) + '\n');
                    socket->disconnectFromServer();
                };
                QObject::connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                QObject::connect(socket, &QLocalSocket::readyRead, socket, reply);
                reply();
            }
        });
        ReceiptLocationCapture capture;
        QDesktopServices::setUrlHandler(QStringLiteral("file"), &capture, "open");
        ControlCenter panel(settings);
        const auto findAction = [&](const QString &label) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>()) {
                if (button->isVisible() && (button->accessibleName() == label || button->text() == label))
                    return button;
            }
            return nullptr;
        };
        const auto waitFor = [](const auto &predicate) -> bool {
            for (int attempt = 0; attempt < 40; ++attempt) {
                if (predicate())
                    return true;
                QEventLoop loop;
                QTimer::singleShot(100, &loop, &QEventLoop::quit);
                loop.exec();
            }
            return predicate();
        };
        panel.show();
        check(waitFor([&] { return findAction(QStringLiteral("Cancel transfer")); }), "incoming transfer is presented before completion");
        receiving = false;
        ++completed;
        const auto receiptLabel = QStringLiteral("Transfer completed. Open file location");
        check(waitFor([&] { return findAction(receiptLabel); }), "incoming completion is actionable in the compact pill");
        auto *receipt = findAction(receiptLabel);
        sendPillMouse(receipt, QEvent::MouseButtonPress);
        auto *fill = receipt->findChild<QWidget *>(QStringLiteral("PillHoldProgress"));
        check(fill && waitFor([&] { return fill->isVisible(); })
                  && fill->accessibleName() == QStringLiteral("Hold to open folder"),
              "show the folder action in the hold prompt");
        check(waitFor([&] { return capture.requested == QUrl::fromLocalFile(saved); }),
              "holding the receipt launches its folder");
        sendPillMouse(receipt, QEvent::MouseButtonRelease);
        check(capture.requested == QUrl::fromLocalFile(saved) && !panel.isExpanded(),
              "the compact receipt opens the actual destination folder");
        capture.requested = QUrl();
        panel.toggle();
        ++completed;
        const auto openLabel = QStringLiteral("Open file location");
        check(waitFor([&] { return findAction(openLabel); }), "the completion remains actionable with the panel open");
        findAction(openLabel)->click();
        check(capture.requested == QUrl::fromLocalFile(saved), "the expanded receipt opens the same destination");
        QDesktopServices::unsetUrlHandler(QStringLiteral("file"));
        std::puts("LanDrop receive completion and saved-folder actions passed.");
        return 0;
    }
    if (app.arguments().value(1) == QStringLiteral("--landrop-plugin")) {
        QTemporaryDir root;
        check(root.isValid(), "create an isolated plugin profile");
        const auto roaming = root.filePath(QStringLiteral("roaming"));
        check(QDir().mkpath(roaming + QStringLiteral("/LanDrop")), "create helper preferences directory");
        QFile state(roaming + QStringLiteral("/LanDrop/state.json"));
        check(state.open(QIODevice::WriteOnly), "write paused helper settings");
        state.write(R"({"settings":{"deviceName":"Isolated plugin test","receiveEnabled":false,"allowWifi":false,"discoveryPort":51480,"tcpPort":51481},"transfers":[]})");
        state.close();
        qputenv("LOCALAPPDATA", root.filePath(QStringLiteral("local")).toUtf8());
        qputenv("APPDATA", roaming.toUtf8());
        QSettings settings(root.filePath(QStringLiteral("test.ini")), QSettings::IniFormat);
        LanDropPlugin plugin;
        check(!LanDropBridge::installed(), "empty profile starts without a plugin");
        plugin.progress = [](const QString &, int) {};
        const auto execute = [&](const std::function<void()> &action) {
            QEventLoop loop;
            bool finished = false;
            QString outcome;
            plugin.finished = [&](const QString &error) {
                finished = true;
                outcome = error;
                QTimer::singleShot(0, &loop, &QEventLoop::quit);
            };
            QTimer::singleShot(35000, &loop, &QEventLoop::quit);
            action();
            loop.exec();
            check(finished, "plugin action completes");
            check(outcome.isEmpty(), qPrintable(outcome));
        };
        execute([&] { plugin.installFromFile(app.arguments().value(2)); });
        check(LanDropPlugin::removable() && LanDropBridge::executable().startsWith(root.path()),
              "plugin installs to the isolated per-user location");
        LanDropBridge bridge;
        QJsonObject result;
        for (int retry = 0; retry < 8 && result.isEmpty(); ++retry) {
            QEventLoop loop;
            bridge.request({{QStringLiteral("action"), QStringLiteral("settings")}},
                [&](QJsonObject reply, QString) {
                    result = std::move(reply);
                    QTimer::singleShot(250, &loop, &QEventLoop::quit);
                });
            loop.exec();
        }
        check(result.value(QStringLiteral("deviceName")).toString() == QStringLiteral("Isolated plugin test"),
              "the launched helper handles WinLook settings requests");
        execute([&] { plugin.remove(); });
        check(!LanDropBridge::installed(), "removal stops the helper and removes the plugin");
        std::puts("LanDrop local ZIP install, helper settings handshake and plugin removal passed.");
        return 0;
    }
    if (app.arguments().contains(QStringLiteral("--guide-only"))) {
        QTemporaryDir directory;
        check(directory.isValid(), "create the DPI fixture profile");
        QSettings settings(directory.filePath(QStringLiteral("guide.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter center(settings);
        center.show();
        const auto wait = [](int ms) {
            QEventLoop delay;
            QTimer::singleShot(ms, &delay, &QEventLoop::quit);
            delay.exec();
        };
        wait(1150);
        center.toggle();
        wait(420);
        QLabel *sharing = nullptr;
        for (auto *label : center.findChildren<QLabel *>()) {
            if (label->isVisible() && label->text().startsWith(QStringLiteral("Drop files onto the WinLook pill"))) {
                sharing = label;
                break;
            }
        }
        check(sharing && sharing->height() >= sharing->heightForWidth(sharing->width()), "wrapped onboarding text fits");
        const auto labels = center.findChildren<QLabel *>();
        const auto plugins = std::find_if(labels.cbegin(), labels.cend(), [](const auto *label) {
            return label->isVisible() && label->text().contains(QStringLiteral("Desktop Lyrics")) &&
                label->text().contains(QStringLiteral("File Converter")) &&
                label->text().contains(QStringLiteral("All settings → Plugins"));
        });
        check(plugins != labels.cend() && (*plugins)->height() >= (*plugins)->heightForWidth((*plugins)->width()),
            "the onboarding guide introduces plugins without clipping");
        const auto findButton = [&center](const QString &name) -> QAbstractButton * {
            for (auto *button : center.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->accessibleName() == name || button->text() == name))
                    return button;
            return nullptr;
        };
        auto *visibility = findButton(QStringLiteral("Pill visibility"));
        check(visibility && findButton(QStringLiteral("Pill shortcut")), "quick setup exposes visibility and the shortcut");
        visibility->click();
        wait(80);
        check(findButton(QStringLiteral("Shortcut · Auto-hide")) && findButton(QStringLiteral("Shortcut · Toggle")),
            "quick setup uses the real pill visibility picker");
        visibility->click();
        const auto raster = sharing->grab().toImage();
        const auto ratio = raster.devicePixelRatio();
        check(qAbs(ratio - qEnvironmentVariable("QT_SCALE_FACTOR").toDouble()) < .01, "fixture uses requested DPR");
        const int lastLine = raster.height() - qRound(sharing->fontMetrics().height() * ratio);
        int lastLineInk = 0;
        int colorFringe = 0;
        for (int y = 0; y < raster.height(); ++y) {
            for (int x = 0; x < raster.width(); ++x) {
                const auto pixel = raster.pixelColor(x, y);
                if (pixel.alpha() && qAbs(pixel.red() - pixel.green()) > 1)
                    ++colorFringe;
                if (y >= lastLine && pixel.alpha() && pixel.red() > 120)
                    ++lastLineInk;
            }
        }
        check(lastLineInk > 12 && colorFringe == 0, "last line paints with no colored antialiasing fringe");
        const QRect crop((center.width() - 480) / 2, 0, 480, qMin(center.height(), 730));
        check(center.grab(crop).save(QStringLiteral("onboarding-dpi-%1.png").arg(qRound(ratio * 100))),
              "capture the onboarding panel for visual review");
        std::printf("Wrapped onboarding text passed at %.2f device scale.\n", ratio);
        return 0;
    }

    const bool updateActionsOnly = app.arguments().contains(QStringLiteral("--update-actions"));
    if (updateActionsOnly || app.arguments().contains(QStringLiteral("--updates-layout"))) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("layout.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/SettingsColumns"), 3);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter panel(settings);
        QAction daily(QStringLiteral("Check automatically"));
        QAction startup(QStringLiteral("Check at startup"));
        QAction allowUnsigned(QStringLiteral("Allow unsigned installers"));
        QAction checkNow(QStringLiteral("Check for updates"));
        QAction install(QStringLiteral("Download and install update…"));
        install.setVisible(false);
        install.setEnabled(false);
        QAction cancel(QStringLiteral("Cancel update download"));
        cancel.setVisible(false);
        int cancelClicks = 0;
        QObject::connect(&cancel, &QAction::triggered, &panel, [&] { ++cancelClicks; });
        int installClicks = 0;
        QObject::connect(&install, &QAction::triggered, &panel, [&] { ++installClicks; });
        for (auto *action : {&daily, &startup, &allowUnsigned})
            action->setCheckable(true);
        daily.setChecked(true);
        startup.setChecked(true);
        panel.attachUpdateActions(&daily, &startup, &allowUnsigned, &checkNow, &install, &cancel);
        DesktopLyrics lyrics(settings);
        QMenu lyricsMenu;
        lyrics.addMenu(lyricsMenu);
        panel.attachDesktopLyrics(&lyrics);
        panel.setDisplays({
            {QStringLiteral("example-display-a"), QStringLiteral("Screen A"), {}, 64},
            {QStringLiteral("example-display-b"), QStringLiteral("Screen B"), {}, 79}});
        const auto wait = [](int ms) {
            QEventLoop delay;
            QTimer::singleShot(ms, &delay, &QEventLoop::quit);
            delay.exec();
        };
        const auto button = [&](const QString &name) -> QAbstractButton * {
            for (auto *child : panel.findChildren<QAbstractButton *>())
                if (child->isVisible() && (child->text() == name || child->accessibleName() == name))
                    return child;
            return nullptr;
        };
        const auto label = [&](const QString &value) -> QLabel * {
            for (auto *child : panel.findChildren<QLabel *>())
                if (child->isVisible() && child->text() == value)
                    return child;
            return nullptr;
        };
        panel.show();
        wait(50);
        auto *pill = button(QStringLiteral("Open control center"));
        check(pill, "compact pill present");
        const auto idle = pill->size();
        check(!button(QStringLiteral("Install update")), "hide install before an update is found");
        install.setVisible(true);
        panel.showUpdateStatus(QStringLiteral("Update found · WinLook 0.3"), false, true);
        wait(275);
        check(label(QStringLiteral("Update found · WinLook 0.3")) && pill->width() > idle.width(), "update grows the compact pill");
        auto *compactInstall = button(QStringLiteral("Install update"));
        check(compactInstall && !compactInstall->isEnabled(), "offer a disabled button when installer approval is required");
        install.setEnabled(true);
        check(compactInstall->isEnabled() &&
              panel.childAt(compactInstall->mapTo(&panel, compactInstall->rect().center())) == compactInstall,
              "the compact install button receives pointer input");
        compactInstall->click();
        check(installClicks == 1 && !panel.isExpanded(), "the compact install action goes directly to the updater");
        panel.showUpdateStatus(QStringLiteral("Downloading WinLook 0.3…"), true);
        panel.setUpdateDownloadProgress(37);
        cancel.setVisible(true);
        auto *cancelButton = button(QStringLiteral("Cancel update download"));
        check(label(QStringLiteral("37%")) && cancelButton &&
              panel.childAt(cancelButton->mapTo(&panel, cancelButton->rect().center())) == cancelButton,
              "show the byte percentage and an interactive cancel button in the pill");
        const auto bars = panel.findChildren<QProgressBar *>();
        check(std::any_of(bars.cbegin(), bars.cend(), [](const auto *bar) {
            return bar->isVisible() && bar->accessibleName() == QStringLiteral("Update download progress") && bar->value() == 37;
        }), "render the measured download progress");
        cancelButton->click();
        check(cancelClicks == 1 && !panel.isExpanded(), "cancel directly without opening the panel");
        cancel.setVisible(false);
        panel.showUpdateStatus(QStringLiteral("Installing WinLook 0.3…"), true);
        install.setEnabled(false);
        wait(275);
        check(label(QStringLiteral("Installing WinLook 0.3…")) && !button(QStringLiteral("Install update")),
              "the pill clears download controls during installer handoff");
        check(!button(QStringLiteral("Cancel update download")) && !label(QStringLiteral("37%")),
              "remove progress and cancel once setup starts");
        panel.toggle();
        wait(380);
        panel.showUpdateStatus({});
        check(button(QStringLiteral("All settings")), "full settings button present");
        button(QStringLiteral("All settings"))->click();
        wait(440);
        auto *updatesPage = button(QStringLiteral("Open updates"));
        check(updatesPage, "open the grouped Updates page");
        updatesPage->click();
        wait(440);
        for (auto *action : {&daily, &startup, &allowUnsigned}) {
            auto *toggle = button(action->text());
            check(toggle && toggle->isChecked() == action->isChecked(), "update toggle mirrors its tray action");
            toggle->click();
            check(toggle->isChecked() == action->isChecked(), "update toggle changes its action");
        }
        check(!daily.isChecked() && !startup.isChecked() && allowUnsigned.isChecked(),
              "daily check, startup check, and unsigned approval remain independent");
        bool checked = false;
        QObject::connect(&checkNow, &QAction::triggered, &panel, [&] { checked = true; });
        auto *manual = button(QStringLiteral("Check for updates"));
        check(manual, "manual update check available");
        manual->click();
        check(checked, "manual update action works with both automatic checks off");
        auto *settingsInstall = button(QStringLiteral("Install update"));
        check(settingsInstall && !settingsInstall->isEnabled(), "settings show the update action while keeping it disabled during setup");
        install.setEnabled(true);
        settingsInstall->click();
        check(installClicks == 2, "settings use the same install action as the pill");
        install.setVisible(false);
        check(!button(QStringLiteral("Install update")), "settings hide install when the update is cleared");
        if (updateActionsOnly) {
            ReleaseUpdate release;
            release.version = QStringLiteral("0.3");
            release.notes = QStringLiteral("### What’s new\n\nImproved playback controls.");
            install.setVisible(true);
            panel.setAvailableUpdate(release);
            panel.showUpdateStatus(QStringLiteral("Update found · WinLook 0.3"), false, true);
            wait(60);
            check(label(QStringLiteral("What’s new\nImproved playback controls.")) &&
                  button(QStringLiteral("Install update")) && !button(checkNow.text()),
                  "show the changelog and install action in expanded settings instead of update preferences");
            button(QStringLiteral("Install update"))->click();
            check(installClicks == 3, "install from the expanded release card");
            panel.showUpdateStatus(QStringLiteral("Downloading WinLook 0.3…"), true);
            cancel.setVisible(true);
            panel.setUpdateDownloadProgress(60);
            check(button(QStringLiteral("Cancel download")) && !button(QStringLiteral("Install update")),
                  "switch the expanded release card to download controls");
            cancel.setVisible(false);
            install.setVisible(false);
            panel.setAvailableUpdate({});
            panel.showUpdateStatus({});
            check(button(checkNow.text()) && !button(QStringLiteral("Cancel download")),
                  "restore the update preferences when the release card clears");
            panel.toggle();
            wait(420);
            panel.toggle();
            wait(420);
            install.setVisible(true);
            panel.setAvailableUpdate(release);
            check(panel.isExpanded() && label(QStringLiteral("Update found · WinLook 0.3")) &&
                  button(QStringLiteral("Install update")), "show an arriving update in the open control center");
            install.setVisible(false);
            panel.setAvailableUpdate({});
            panel.toggle();
            wait(420);
            panel.showUpdatedWelcome(release);
            wait(275);
            auto *continueButton = button(QStringLiteral("Continue"));
            check(label(QStringLiteral("Welcome to WinLook 0.3")) && continueButton,
                  "click-to-open users get a welcome pill with Continue");
            continueButton->click();
            wait(420);
            check(label(QStringLiteral("What’s new\nImproved playback controls.")) &&
                  button(QStringLiteral("Done")), "Continue opens the changelog in the expanded control center");
            button(QStringLiteral("Done"))->click();
            check(!label(QStringLiteral("Welcome to WinLook 0.3")), "Done dismisses the post-update changelog");
            panel.toggle();
            wait(400);
            settings.setValue(QStringLiteral("Island/OpenOnHover"), true);
            panel.showUpdatedWelcome(release);
            wait(260);
            check(label(QStringLiteral("Hover to see what’s new")) && !button(QStringLiteral("Continue")),
                  "hover-to-open users get the hover hint");
            const auto startShell = panel.paintedShellForTest();
            const auto startGeometry = panel.geometry();
            const auto cursor = startShell.center().toPoint();
            QCursor::setPos(cursor);
            panel.setAttribute(Qt::WA_UnderMouse, true);
            QEnterEvent enter(panel.mapFromGlobal(cursor), panel.mapFromGlobal(cursor), cursor);
            QCoreApplication::sendEvent(&panel, &enter);
            int opened = 0;
            QObject::connect(&panel, &ControlCenter::panelOpened, &panel, [&] { ++opened; });
            for (int frame = 0; frame < 20; ++frame) {
                wait(25);
                const auto shell = panel.paintedShellForTest();
                check(panel.x() == startGeometry.x() && panel.width() == startGeometry.width(),
                      "native window position and width stay fixed throughout expansion");
                check(qAbs(shell.center().x() - startShell.center().x()) <= 1.0,
                      "the shell stays centered as the backing window grows");
            }
            check(panel.isExpanded() && opened == 1, "hover opens the welcome changelog once");
            // Resizing the backing window can deliver Leave even when the pointer is still inside.
            panel.setAttribute(Qt::WA_UnderMouse, false);
            QEvent leave(QEvent::Leave);
            QCoreApplication::sendEvent(&panel, &leave);
            wait(950);
            check(panel.isExpanded() && opened == 1, "a synthetic leave cannot collapse the hovered changelog");
            QCursor::setPos(startShell.topLeft().toPoint() - QPoint(10, 8));
            wait(900);
            check(!panel.isExpanded(), "moving away collapses the hovered changelog");
            std::puts("Compact and expanded update actions and post-update welcome passed.");
            return 0;
        }
        auto *back = button(QStringLiteral("Back"));
        check(back, "return to the Settings overview");
        back->click();
        wait(440);
        QList<QWidget *> stacks;
        for (const auto &title : {QStringLiteral("Quick actions"), QStringLiteral("Panel layout"),
                                  QStringLiteral("Window and sound"), QStringLiteral("Pill shortcut"),
                                  QStringLiteral("More settings"), QStringLiteral("Plugins")}) {
            auto *heading = label(title);
            check(heading, "settings card heading present");
            auto *card = heading->parentWidget();
            auto *stack = card->parentWidget();
            if (!stacks.contains(stack))
                stacks.append(stack);
        }
        QList<int> heights;
        for (const auto *stack : std::as_const(stacks)) {
            int bottom = 0;
            for (const auto *card : stack->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly))
                if (card->isVisible())
                    bottom = qMax(bottom, card->geometry().bottom());
            heights.append(bottom);
        }
        check(heights.size() == 3, "settings fill three columns");
        const auto limits = std::minmax_element(heights.cbegin(), heights.cend());
        std::printf("Settings column heights %d, %d, %d.\n", heights[0], heights[1], heights[2]);
        const int groupHeight = label(QStringLiteral("More settings"))->parentWidget()->height();
        check(*limits.second - *limits.first <= qMax(110, groupHeight), "settings card columns are balanced");
        check(!label(QStringLiteral("Installing WinLook 0.3…")) || panel.isExpanded(), "update status survives opening settings");
        auto image = panel.grab(QRect((panel.width() - 1215) / 2, 0, 1215, qMin(930, panel.height())));
        check(image.save(QStringLiteral("update-settings-columns.png")), "capture column layout for review");
        std::puts("Update settings, pill status, and balanced columns passed.");
        return 0;
    }
    if (app.arguments().contains(QStringLiteral("--lyrics-placement-dismiss"))) {
        QTemporaryDir directory;
        QSettings settings(directory.filePath(QStringLiteral("arrange.ini")), QSettings::IniFormat);
        settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        settings.setValue(QStringLiteral("Island/OpenOnHover"), false);
        QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
        ControlCenter panel(settings);
        const auto wait = [](int ms) {
            QEventLoop delay;
            QTimer::singleShot(ms, &delay, &QEventLoop::quit);
            delay.exec();
        };
        const auto visible = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : panel.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->accessibleName() == name || button->text() == name))
                    return button;
            return nullptr;
        };
        QWidget external;
        external.show();
        panel.show();
        wait(50);
        auto *pillButton = visible(QStringLiteral("Open control center"));
        check(pillButton, "find Click to expand pill");
        pillButton->click();
        wait(430);
        check(panel.isActiveWindow(), "click-to-expand claims activation");
        auto *allSettings = visible(QStringLiteral("All settings"));
        check(allSettings, "panel stays open after expanding");
        allSettings->click();
        wait(430);
        auto *columnButton = visible(QStringLiteral("Settings columns"));
        if (!columnButton)
            columnButton = visible(QStringLiteral("3 columns"));
        check(columnButton, "inside click opens settings");
        columnButton->click();
        wait(50);
        check(QApplication::activePopupWidget(), "opening a selector keeps the parent panel open");
        QKeyEvent escape(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
        QCoreApplication::sendEvent(QApplication::activePopupWidget(), &escape);
        wait(50);
        check(visible(QStringLiteral("Settings columns")) || visible(QStringLiteral("3 columns")),
              "keyboard dismissal keeps settings open");
        external.activateWindow();
        wait(430);
        check(visible(QStringLiteral("Open control center")), "outside activation dismisses settings");
        visible(QStringLiteral("Open control center"))->click();
        wait(430);
        check(visible(QStringLiteral("All settings")), "panel can reopen after outside dismissal");
        external.activateWindow();
        wait(430);
        check(visible(QStringLiteral("Open control center")), "outside activation also dismisses the main panel");
        visible(QStringLiteral("Open control center"))->click();
        wait(430);
        visible(QStringLiteral("All settings"))->click();
        wait(430);
        columnButton = visible(QStringLiteral("Settings columns"));
        check(columnButton, "open selector again for outside click");
        columnButton->click();
        auto *popup = QApplication::activePopupWidget();
        check(popup, "selector grabs the pointer");
        const QPoint clickOutside(panel.frameGeometry().left() - 20, panel.frameGeometry().bottom() + 20);
        QMouseEvent outsidePress(QEvent::MouseButtonPress, popup->mapFromGlobal(clickOutside), clickOutside,
                                 Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(popup, &outsidePress);
        wait(430);
        check(visible(QStringLiteral("Open control center")), "outside click dismisses the panel behind a selector");
        panel.hide();

        DesktopLyrics lyrics(settings);
        QMenu lyricsMenu;
        lyrics.addMenu(lyricsMenu);
        auto *screen = QGuiApplication::primaryScreen();
        check(screen && screen->availableGeometry().width() >= 1300, "load the 1440-pixel offscreen display");
        const QRect area = screen->availableGeometry().adjusted(16, 16, -16, -16);
        const auto choose = [](QDialog *dialog, const QString &option) {
            for (auto *button : dialog->findChildren<QToolButton *>()) {
                if (!button->menu())
                    continue;
                for (auto *action : button->menu()->actions()) {
                    if (action->text() == option) {
                        action->trigger();
                        return;
                    }
                }
            }
            check(false, qPrintable(option));
        };
        const auto original = lyrics.fixedPlacement(*screen).bounds.size();
        lyrics.arrangePlacement();
        wait(50);
        auto *preview = lyrics.placementPreview.data();
        check(preview && preview->isVisible(), "arrange opens the custom placement preview");
        const int initialFont = preview->findChild<QLabel *>()->font().pixelSize();
        choose(preview, QStringLiteral("Bottom right"));
        check(preview->geometry().bottomRight() == area.bottomRight(), "snap to bottom right edge");
        choose(preview, QStringLiteral("140%"));
        check(preview->findChild<QLabel *>()->font().pixelSize() > initialFont, "scale increases preview text");
        check(preview->geometry().bottomRight() == area.bottomRight(), "scaling keeps the selected snap edge");
        const auto clickPreviewButton = [&](QWidget *dialog, const QString &name) {
            for (auto *button : dialog->findChildren<QAbstractButton *>()) {
                if (button->text() == name) {
                    button->click();
                    return;
                }
            }
            check(false, qPrintable(name));
        };
        clickPreviewButton(preview, QStringLiteral("Save"));
        wait(50);
        const auto saved = lyrics.fixedPlacement(*screen);
        check(lyrics.customSize(*screen) == 140 && saved.bounds.width() > original.width() &&
              saved.bounds.bottomRight() == area.bottomRight(), "save applies position and size to the overlay");
        DesktopLyrics reopened(settings);
        QMenu reopenedMenu;
        reopened.addMenu(reopenedMenu);
        reopened.arrangePlacement();
        wait(50);
        preview = reopened.placementPreview.data();
        check(preview && preview->geometry() == saved.bounds, "position and size restore from a reopened profile");
        choose(preview, QStringLiteral("65%"));
        choose(preview, QStringLiteral("Center"));
        check((preview->geometry().center() - area.center()).manhattanLength() <= 2,
              "snap to center also works at a smaller size");
        check(preview->findChild<QLabel *>()->font().pixelSize() < initialFont, "scale decreases preview text");
        clickPreviewButton(preview, QStringLiteral("Cancel"));
        wait(50);
        check(reopened.fixedPlacement(*screen).bounds == saved.bounds, "cancel leaves saved settings intact");

        const auto partial = DesktopLyrics::parseTtml(QByteArrayLiteral(
            "<tt><body><p begin='1s' end='5s'><span begin='1s' end='1.3s'>getting</span>-out "
            "<span begin='4s' end='5s'>tomorrow</span></p></body></tt>"));
        const auto whole = DesktopLyrics::parseTtml(QByteArrayLiteral(
            "<tt><body><p begin='1s' end='5s'><span begin='1s' end='1.3s'>getting-out</span> "
            "<span begin='4s' end='5s'>tomorrow</span></p></body></tt>"));
        const auto separate = DesktopLyrics::parseTtml(QByteArrayLiteral(
            "<tt><body><p begin='1s' end='5s'><span begin='1s' end='1.3s'>getting</span>-"
            "<span begin='2s' end='2.4s'>out</span> <span begin='4s' end='5s'>tomorrow</span></p></body></tt>"));
        check(partial.size() == 1 && partial.first().words.size() == 2 &&
              partial.first().words.first().length == 11, "missing suffix timing inherits the joined compound");
        check(separate.size() == 1 && separate.first().words.size() == 3 &&
              separate.first().words.at(1).start == 8 && separate.first().words.at(1).begin == 2000,
              "independently timed suffix retains its own range and timing");
        lyrics.motion = DesktopLyrics::Motion::Spring;
        lyrics.animationsEnabled = true;
        lyrics.currentLine = 0;
        lyrics.currentGap = -1;
        lyrics.resize(600, 180);
        lyrics.placement = {lyrics.geometry(), false};
        const auto draw = [&](const auto &lines, qint64 ms) {
            lyrics.lines = lines;
            lyrics.position = ms;
            QImage image(lyrics.size(), QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            lyrics.render(&image);
            return image;
        };
        const auto expected = draw(whole, 3150);
        check(expected != draw(separate, 1750), "independent suffix stays dim until its cue");
        check(expected == draw(partial, 3150), "joined suffix stays lit after the word animation");
        check(expected == draw(separate, 3150), "separately timed suffix stays lit after settling");
        std::puts("Outside dismissal, snap/size persistence, and hyphenated word lighting passed");
        return 0;
    }
    Playback snapshotClock;
    snapshotClock.playing = true;
    constexpr qint64 day = 100'000'000;
    const auto report = [&](DesktopLyrics::Playhead &clock, qint64 raw, qint64 now, bool reset = false) {
        snapshotClock.position = raw;
        snapshotClock.observedAt = day + now;
        clock.observe(snapshotClock, now, 0, reset);
    };
    DesktopLyrics::Playhead clock;
    const std::pair<qint64, qint64> apple[] = {
        {0, 91000}, {3, 91000}, {195, 92000}, {202, 92000}, {346, 92000},
        {497, 92000}, {648, 92000}, {798, 92000}, {949, 92000}, {1099, 92000},
        {1217, 93000}, {1218, 93000}, {1411, 93000}, {1648, 93000}, {1799, 93000},
        {1948, 93000}, {2099, 93000}, {2245, 94000}, {2249, 94000},
        {2414, 94000}, {2568, 94000}, {2897, 94000}, {3115, 94000}, {3271, 95000},
    };
    report(clock, apple[0].second, apple[0].first, true);
    for (std::size_t i = 1; i < std::size(apple); ++i) {
        const auto [time, raw] = apple[i];
        const auto [previousTime, previousRaw] = apple[i - 1];
        for (auto frame = previousTime; frame < time; frame += 16)
            check(clock.estimate(frame + 1) > clock.estimate(frame), "Apple playhead interpolates continuously at word frames");
        const auto before = clock.estimate(time);
        report(clock, raw, time);
        check(clock.estimate(time) >= before, "rounded Apple sample never restarts a word");
        if (raw == previousRaw)
            check(clock.estimate(time) == before, "identical scrubber readings keep the interpolation anchor");
    }
    check(qAbs(clock.estimate(3300) - 95000) < 180, "the stable Apple clock stays near the newly reported second");

    DesktopLyrics::Playhead jitter;
    report(jitter, 12400, 0, true);
    report(jitter, 12567, 175);
    const auto before = jitter.estimate(350);
    report(jitter, 12422, 350);
    check(jitter.estimate(350) == before && jitter.estimate(400) > before, "sub-second regression is corrected without a rewind");
    report(jitter, 7100, 600);
    check(jitter.estimate(600) == 7100, "an external backwards seek is followed");
    jitter.seekTo(6800, 650);
    check(jitter.estimate(650) == 6800, "confirmed short seek jumps immediately");
    report(jitter, 12550, 720);
    check(jitter.estimate(720) == 6870, "a stale sample after a seek cannot bounce back");
    report(jitter, 6900, 750);
    check(jitter.estimate(750) == 6900, "the new position confirms the seek");

    snapshotClock.playing = false;
    report(jitter, 6970, 820, true);
    check(jitter.estimate(2100) == 6970, "pausing stops the playhead");
    snapshotClock.playing = true;
    snapshotClock.rate = 0.5;
    report(jitter, 100, 2200, true);
    check(jitter.estimate(2400) == 200, "a new track resets the clock and honors playback speed");

    snapshotClock.rate = 1;
    DesktopLyrics::Playhead stalled;
    report(stalled, 1000, 0, true);
    report(stalled, 1000, 150);
    const auto capped = stalled.estimate(1700);
    report(stalled, 1000, 1700);
    check(capped == 2250 && stalled.estimate(1900) == capped, "a stalled source does not animate far ahead");
    std::puts("Lyric playhead checks passed for recorded Apple Music samples, seeks, jitter, pause, and stalls.");
    QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
    QTemporaryDir directory;
    check(directory.isValid(), "create an isolated settings directory");
    qputenv("LOCALAPPDATA", directory.path().toUtf8());
    QSettings settings(directory.filePath(QStringLiteral("settings.ini")), QSettings::IniFormat);
    settings.setValue(QStringLiteral("Island/OnboardingComplete"), true);
    settings.setValue(QStringLiteral("Island/ResumeLanDropReceiving"), false);
    settings.setValue(QStringLiteral("Island/InterfaceSounds"), false);
    settings.setValue(QStringLiteral("DesktopLyrics/Enabled"), true);
    settings.setValue(QStringLiteral("DesktopLyrics/Placement"), 1);
    BrowserBridge browser(settings);
    std::puts("Bridge created.");
    auto key = browser.pairingKey();
    check(!key.isEmpty(), "bind the isolated loopback bridge");
    ControlCenter pill(settings);
    std::puts("Panel created.");
    pill.attachBrowserBridge(&browser);
    DesktopLyrics lyrics(settings);
    QMenu lyricMenu;
    lyrics.addMenu(lyricMenu);
    pill.attachDesktopLyrics(&lyrics);
    pill.show();
    QCoreApplication::processEvents();
    std::puts("Panel shown.");
    auto *target = pill.findChild<QAbstractButton *>(QString(), Qt::FindDirectChildrenOnly);
    check(target && target->accessibleName() == QStringLiteral("Open control center"), "compact target present");
    const QPoint center = target->geometry().center();
    const auto colorAt = [&] { return pill.grab().toImage().pixelColor(center); };
    const auto wait = [&](int ms) {
        QEventLoop delay;
        QTimer::singleShot(ms, &delay, &QEventLoop::quit);
        delay.exec();
    };
    const auto base = colorAt();
    QEnterEvent pillEnter(center, center, pill.mapToGlobal(center));
    QCoreApplication::sendEvent(&pill, &pillEnter);
    const QPoint click = target->rect().center();
    QEnterEvent buttonEnter(click, center, pill.mapToGlobal(center));
    QCoreApplication::sendEvent(target, &buttonEnter);
    wait(220);
    check(colorAt() == base && !pill.isExpanded(), "ordinary hover does not tint or open the click-mode pill");
    QMimeData mime;
    mime.setUrls({QUrl::fromLocalFile(directory.filePath(QStringLiteral("test-drop.txt")))});
    QDragEnterEvent drag(center, Qt::CopyAction, &mime, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(&pill, &drag);
    wait(220);
    check(drag.isAccepted() && colorAt() != base, "valid file drag still highlights the pill");
    QDragLeaveEvent leave;
    QCoreApplication::sendEvent(&pill, &leave);
    wait(220);
    check(colorAt() == base, "drag tint clears after leaving");
    std::puts("Hover and drag checks passed.");

    Playback sample;
    sample.identity = QStringLiteral("test-chrome");
    sample.sourceId = QStringLiteral("Chrome.exe");
    sample.source = QStringLiteral("Google Chrome");
    sample.playing = true;
    sample.title = QStringLiteral("Homecoming");
    sample.artist = QStringLiteral("Kanye West - Topic");
    sample.duration = 203000;
    pill.setPlayback(sample);

    const auto hasVisibleLabel = [&](const QString &text) {
        const auto labels = pill.findChildren<QLabel *>();
        return std::any_of(labels.cbegin(), labels.cend(), [&](QLabel *label) {
            return label->isVisible() && (label->text() == text || label->toolTip() == text);
        });
    };
    check(hasVisibleLabel(QStringLiteral("Kanye West")), "Topic suffix without companion metadata");
    check(!hasVisibleLabel(sample.artist), "raw channel label is hidden");

    QNetworkAccessManager client;
    QNetworkRequest request(QUrl(QStringLiteral("http://127.0.0.1:%1/v1/player").arg(browser.server.serverPort())));
    request.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    request.setRawHeader("Authorization", "Bearer " + key.toLatin1());
    const auto send = [&](const QJsonObject &snapshot) {
        QEventLoop event;
        auto *reply = client.post(request, QJsonDocument(snapshot).toJson(QJsonDocument::Compact));
        QObject::connect(reply, &QNetworkReply::finished, &event, &QEventLoop::quit);
        QTimer::singleShot(1700, &event, &QEventLoop::quit);
        event.exec();
        check(reply->isFinished() && reply->error() == QNetworkReply::NoError, "receive bridge snapshot");
        reply->deleteLater();
    };
    QJsonObject snapshot{
        {QStringLiteral("tab"), QStringLiteral("test-tab")},
        {QStringLiteral("id"), QStringLiteral("YOzAdMs5dEc")},
        {QStringLiteral("title"), sample.title},
        {QStringLiteral("provider"), QStringLiteral("YouTube")},
        {QStringLiteral("playing"), true},
    };
    send(snapshot);
    check(browser.matching(sample).id == QStringLiteral("YOzAdMs5dEc"), "older companion snapshot matches");
    std::puts("Baseline metadata delivered.");
    snapshot.insert(QStringLiteral("songTitle"), sample.title);
    snapshot.insert(QStringLiteral("artist"), QStringLiteral("Kanye West"));
    snapshot.insert(QStringLiteral("album"), QStringLiteral("Graduation"));
    send(snapshot);
    check(browser.matching(sample).album == QStringLiteral("Graduation"), "updated browser metadata reaches the active session");
    check(hasVisibleLabel(QStringLiteral("Kanye West · Graduation")), "pill uses the credited album");
    pill.toggle();
    std::puts("Panel toggle called.");
    QEventLoop fade;
    QTimer::singleShot(470, &fade, &QEventLoop::quit);
    fade.exec();
    check(hasVisibleLabel(QStringLiteral("Kanye West · Graduation")), "expanded player uses the credited album");

    const auto findButton = [&](const QString &name) -> QAbstractButton * {
        for (auto *button : pill.findChildren<QAbstractButton *>()) {
            if (button->isVisible() && button->accessibleName() == name)
                return button;
        }
        return nullptr;
    };
    auto *settingsButton = findButton(QStringLiteral("All settings"));
    check(settingsButton, "find Settings button");
    settingsButton->click();
    wait(450);
    const auto visibleMenu = [](const QString &name) {
        auto *popup = QApplication::activePopupWidget();
        return popup && popup->isVisible() && popup->accessibleName() == name;
    };
    const auto scrollTo = [](QWidget *button) {
        for (auto *parent = button->parentWidget(); parent; parent = parent->parentWidget()) {
            if (auto *scroll = qobject_cast<QScrollArea *>(parent)) {
                scroll->ensureWidgetVisible(button);
                break;
            }
        }
        QCoreApplication::processEvents();
    };
    const auto outsidePress = [&](QWidget *button, bool suppressReplay) {
        auto *popup = QApplication::activePopupWidget();
        check(popup, "an open settings popup receives pointer presses");
        const QPoint global = button->mapToGlobal(button->rect().center());
        const QPoint local = popup->mapFromGlobal(global);
        check(!popup->rect().contains(local), "the anchor is outside the popup");
        QMouseEvent press(QEvent::MouseButtonPress, local, global, Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
        QCoreApplication::sendEvent(popup, &press);
        check(!popup->isVisible() && popup->testAttribute(Qt::WA_NoMouseReplay) == suppressReplay,
              "Qt closes the popup and suppresses replay only over its own anchor");
    };

    const auto clickSettingsPage = [&](const QString &name) {
        for (auto *button : pill.findChildren<QAbstractButton *>()) {
            if (button->isVisible() && (button->text().compare(name, Qt::CaseInsensitive) == 0 ||
                                       button->accessibleName().compare(name, Qt::CaseInsensitive) == 0)) {
                button->click();
                wait(430);
                return;
            }
        }
        check(false, qPrintable(name));
    };
    auto *columns = findButton(QStringLiteral("Control center columns"));
    auto *settingsColumns = findButton(QStringLiteral("Settings columns"));
    check(columns && settingsColumns, "settings column selectors are present");
    scrollTo(columns);
    columns->click();
    check(visibleMenu(QStringLiteral("Control center columns")), "column selector opens");
    outsidePress(columns, true);
    check(!QApplication::activePopupWidget(), "clicking the column selector again closes it");
    columns->click();
    check(visibleMenu(QStringLiteral("Control center columns")), "a third click opens columns again");
    settingsColumns->click();
    check(visibleMenu(QStringLiteral("Settings columns")), "different column selector switches menus");
    settingsColumns->click();
    check(!QApplication::activePopupWidget(), "the same button toggles on keyboard activation too");

    clickSettingsPage(QStringLiteral("Open plugins"));
    clickSettingsPage(QStringLiteral("View Desktop lyrics"));
    auto *style = findButton(QStringLiteral("Style"));
    auto *placement = findButton(QStringLiteral("Placement"));
    check(style && placement, "lyrics selectors are present in plugin details");
    scrollTo(style);
    style->click();
    check(visibleMenu(QStringLiteral("Style")), "lyrics style selector opens");
    outsidePress(style, true);
    check(!QApplication::activePopupWidget(), "clicking the lyrics style selector again closes it");
    scrollTo(placement);
    placement->click();
    check(visibleMenu(QStringLiteral("Placement")), "lyrics placement selector opens");
    QKeyEvent escapeMenu(QEvent::KeyPress, Qt::Key_Escape, Qt::NoModifier);
    QCoreApplication::sendEvent(QApplication::activePopupWidget(), &escapeMenu);
    check(!QApplication::activePopupWidget(), "Escape still dismisses selectors");
    clickSettingsPage(QStringLiteral("Back"));
    clickSettingsPage(QStringLiteral("Back"));
    std::puts("Settings column and lyrics dropdown toggle checks passed.");

    auto *weather = findButton(QStringLiteral("Weather"));
    auto *hourly = findButton(QStringLiteral("Hourly weather"));
    check(weather && hourly, "both weather toggles are present");
    auto *card = weather->parentWidget();
    QPointer<QWidget> cardLife(card);
    QPointer<QAbstractButton> weatherLife(weather), hourlyLife(hourly);
    check(card && card->isAncestorOf(hourly), "two weather rows share a card");
    const QPoint top(8, weather->geometry().center().y());
    const QPoint bottom(8, hourly->mapTo(card, hourly->rect().center()).y());
    const auto rowColors = [&] {
        const auto image = card->grab().toImage();
        return std::pair{image.pixelColor(top), image.pixelColor(bottom)};
    };
    const auto plain = rowColors();
    std::puts("Weather card grabbed.");
    QEnterEvent cardEnter(top, top, card->mapToGlobal(top));
    QEnterEvent weatherEnter(top, top, card->mapToGlobal(top));
    QCoreApplication::sendEvent(card, &cardEnter);
    QCoreApplication::sendEvent(weather, &weatherEnter);
    wait(225);
    const auto highlighted = rowColors();
    std::puts("Weather hover rendered.");
    std::printf("Weather lifetimes %d %d %d expanded %d\n", bool(cardLife), bool(weatherLife), bool(hourlyLife), pill.isExpanded());
    check(highlighted.first == highlighted.second && highlighted.first != plain.first &&
          highlighted.second != plain.second, "hover produces one tint across both rows");
    check(cardLife && weatherLife && hourlyLife && pill.isExpanded(), "weather card is still alive after showing hover");
    QEvent weatherLeave(QEvent::Leave);
    QCoreApplication::sendEvent(weather, &weatherLeave);
    std::puts("Weather leave sent.");
    QEnterEvent hourlyEnter(hourly->rect().center(), bottom, card->mapToGlobal(bottom));
    QCoreApplication::sendEvent(hourly, &hourlyEnter);
    std::puts("Hourly enter sent.");
    wait(225);
    std::puts("Hourly wait complete.");
    check(rowColors() == highlighted, "moving between the two controls keeps the card tint");
    QEvent cardLeave(QEvent::Leave);
    QCoreApplication::sendEvent(card, &cardLeave);
    wait(225);
    check(rowColors() == plain, "leaving clears the card tint");
    std::puts("Weather leave rendered.");
    const bool wasHourlyEnabled = hourly->isChecked();
    weather->click();
    check(!weather->isChecked() && hourly->isChecked() == wasHourlyEnabled,
          "weather and hourly remain independent");
    hourly->click();
    check(!weather->isChecked() && hourly->isChecked() != wasHourlyEnabled,
          "hourly toggle does not change the main weather setting");
    std::puts("Weather card hover and both toggle checks passed.");


    const auto opening = DesktopLyrics::parseLrc(QStringLiteral(
        "[00:02.800]<00:02.800>Opening<00:03.139>\n"
        "[00:06.950]<00:06.950>Main lyric<00:08.200>\n"
        "[00:12.558]Next line"));
    check(opening.size() == 3 && opening.first().end == 3139, "fixture reproduces the real 339 ms opening cue");
    const auto trackKey = QStringList{sample.title, sample.artist, sample.album}.join(QChar(0x1f)).toCaseFolded();
    lyrics.library.insert(trackKey, opening);
    for (qint64 position : {qint64(0), qint64(2799), qint64(2800), qint64(3000), qint64(3139), qint64(6949)}) {
        sample.position = position;
        lyrics.setPlayback(sample);
        check(lyrics.currentGap == 0 && lyrics.currentLine == -1, "intro countdown has no opening lyric flash");
    }
    sample.position = 6950;
    lyrics.setPlayback(sample);
    check(lyrics.currentGap == -1 && lyrics.currentLine == 1, "next vocal appears at its timestamp");

    const auto ttml = DesktopLyrics::parseTtml(QByteArrayLiteral(
        "<tt><body><div><p begin=\"0s\" end=\"5s\"><span begin=\"4s\" end=\"5s\">Verse</span></p></div></body></tt>"));
    check(ttml.size() == 1 && ttml.first().time == 4000, "word-timed intro waits for the first word");
    const auto realIntro = DesktopLyrics::parseLrc(QStringLiteral(
        "[00:01.000]<00:01.000>Longer first phrase<00:02.000>\n[00:06.000]Second phrase"));
    const auto gaps = DesktopLyrics::instrumentalGaps(realIntro);
    check(gaps.size() == 2 && gaps.first().end == 1000 && gaps.last().start == 2000,
          "ordinary opening verses and later instrumental gaps are preserved");
    const auto cue = DesktopLyrics::parseLrc(QStringLiteral("[00:00.000][Instrumental]\n[00:04.000]First vocal"));
    check(cue.size() == 2 && cue.first().text.isEmpty(), "instrument markings do not appear as sung lyrics");
    const auto padded = [](const QByteArray &cue) {
        return DesktopLyrics::parseTtml(QByteArrayLiteral(
            "<tt><body><div><p begin='2.800s' end='3.850s'><span begin='2.800s' end='3.139s'>")
            + cue + QByteArrayLiteral(
            "</span></p><p begin='6s' end='7s'>Actual verse</p>"
            "<p begin='8s' end='10s'>Second line</p></div></body></tt>"));
    };
    const auto paddedIntro = padded("Opening");
    check(paddedIntro.size() == 3 && paddedIntro.first().end == 3139,
          "fully timed TTML opening uses the sung word end over silent paragraph padding");
    const auto rest = DesktopLyrics::instrumentalGaps(paddedIntro);
    check(rest.size() == 1 && rest.first().start == 0 && rest.first().end == 6000,
          "isolated opener under 450ms stays in the countdown across a rest just under 3 seconds");
    const auto repeated = DesktopLyrics::parseLrc(QStringLiteral(
        "[00:00.100]Lead cue\n[00:00.350]\n[00:02.000]Another cue\n[00:02.300]\n[00:07.000]Verse"));
    const auto repeatedRest = DesktopLyrics::instrumentalGaps(repeated);
    check(repeatedRest.size() == 1 && repeatedRest.first().start == 0 && repeatedRest.first().end == 7000,
          "successive isolated opening cues keep a single countdown");
    const auto nearby = DesktopLyrics::parseLrc(QStringLiteral(
        "[00:02.800]<00:02.800>Real<00:03.139>\n[00:03.380]vocals\n[00:06.000]continue"));
    check(DesktopLyrics::instrumentalGaps(nearby).first().end == 2800,
          "a short real first word followed by continuous vocals keeps its timestamp");
    const auto untimed = DesktopLyrics::parseTtml(QByteArrayLiteral(
        "<tt><body><div><p begin='2.8s' end='3.85s'><span begin='2.8s' end='3.139s'>Real</span> words</p>"
        "<p begin='6s'>Verse</p></div></body></tt>"));
    check(untimed.first().end == 3850, "partial word timing retains the paragraph end");
    const auto sampleAt = [&](qint64 time) {
        lyrics.playhead.seekTo(time, lyrics.playheadClock.elapsed());
        lyrics.refresh();
    };
    lyrics.motion = DesktopLyrics::Motion::None;
    lyrics.style = DesktopLyrics::Style::Clean;
    lyrics.placement.compact = false;
    lyrics.timingOffset = 1200;
    lyrics.lines = paddedIntro;
    lyrics.gaps = rest;
    for (qint64 time : {1400, 1600, 1938, 2400, 4799}) {
        sampleAt(time);
        check(lyrics.currentGap == 0 && lyrics.currentLine == -1,
              "opening dots remain visible throughout with the Apple Music timing lead");
    }
    sampleAt(4800);
    check(lyrics.currentGap == -1 && lyrics.currentLine == 1,
          "dots hand off exactly at the first eligible vocal");
    const auto frame = [&] {
        QImage result(lyrics.size(), QImage::Format_ARGB32_Premultiplied);
        result.fill(Qt::transparent);
        lyrics.render(&result);
        return result;
    };
    const auto verse = frame();
    lyrics.lines = padded("Completely different ignored text");
    check(frame() == verse, "suppressed opening cue cannot reappear as a previous context line");
    sampleAt(2100);
    const auto dots = frame();
    QImage reused = verse;
    lyrics.render(&reused);
    check(reused == dots, "dots erase the previous verse from a reused transparent frame");
    std::puts("Opening countdown repaint checks passed.");
    std::puts("WinLook bridge, compact and expanded credits, and lyric opening checks passed.");
    pill.hide();
    {
        QSettings first(directory.filePath(QStringLiteral("onboarding.ini")), QSettings::IniFormat);
        first.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        first.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        ControlCenter welcome(first);
        const auto findVisibleButton = [](ControlCenter &center, const QString &name) -> QAbstractButton * {
            for (auto *button : center.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->accessibleName() == name || button->text() == name))
                    return button;
            return nullptr;
        };
        const auto labelVisible = [](ControlCenter &center, const QString &text) {
            for (auto *label : center.findChildren<QLabel *>())
                if (label->isVisible() && label->text() == text)
                    return true;
            return false;
        };
        welcome.show();
        QCoreApplication::processEvents();
        check(!welcome.isExpanded(), "first launch starts compact");
        const QRect animationArea((welcome.width() - 320) / 2, 0, 320, 122);
        if (windowsAnimationsEnabled()) {
            check(!labelVisible(welcome, QStringLiteral("Hover over me")), "welcome text waits for the drop");
            wait(345);
            const auto fall = welcome.grab(animationArea).toImage();
            check(fall.save(QStringLiteral("onboarding-drop.png")), "save offscreen drop preview");
            const auto hasAlpha = [&](int from, int to) {
                for (int x = from; x < to; ++x)
                    for (int y = 0; y < fall.height(); ++y)
                        if (fall.pixelColor(x, y).alpha() != 0)
                            return true;
                return false;
            };
            const int centerX = fall.width() / 2;
            check(hasAlpha(centerX - 18, centerX + 18) &&
                  !hasAlpha(0, centerX - 18) && !hasAlpha(centerX + 18, fall.width()),
                  "falling drip is visible without side particles");
            wait(194);
            const auto bounce = welcome.grab(animationArea).toImage();
            check(bounce != fall && bounce.save(QStringLiteral("onboarding-bounce.png")), "drop and rebound render differently");
        }
        wait(1120);
        check(labelVisible(welcome, QStringLiteral("Welcome to WinLook")) &&
              labelVisible(welcome, QStringLiteral("Hover over me")), "drop resolves into a real welcome pill");
        check(welcome.grab(animationArea).save(QStringLiteral("onboarding-welcome.png")), "save offscreen welcome");
        auto *introButton = findVisibleButton(welcome, QStringLiteral("Welcome to WinLook. Open quick setup"));
        check(introButton, "welcome pill is accessible as a button");
        const QPoint introCenter = introButton->geometry().center();
        QCursor::setPos(welcome.mapToGlobal(introCenter));
        welcome.setAttribute(Qt::WA_UnderMouse, true);
        QEnterEvent enter(introCenter, introCenter, welcome.mapToGlobal(introCenter));
        QCoreApplication::sendEvent(&welcome, &enter);
        wait(780);
        check(welcome.isExpanded() && labelVisible(welcome, QStringLiteral("Quick setup")), "hover opens first-run settings");
        check(findVisibleButton(welcome, QStringLiteral("Hover to open")) &&
              findVisibleButton(welcome, QStringLiteral("Run at startup")) &&
              findVisibleButton(welcome, QStringLiteral("WinLook sounds")), "three real settings are exposed");
        check(!findVisibleButton(welcome, QStringLiteral("Control center columns")), "full settings stay behind their button");
        check(!first.value(QStringLiteral("Island/OpenOnHover"), false).toBool(), "intro hover preserves the normal opening preference");
        check(labelVisible(welcome, QStringLiteral("Share files from the pill")) &&
              labelVisible(welcome, QStringLiteral("Control your PC")) &&
              labelVisible(welcome, QStringLiteral("Play music and show lyrics")),
              "Quick setup includes the sharing, control, and playback guide");
        QLabel *sharingTip = nullptr;
        for (auto *label : welcome.findChildren<QLabel *>()) {
            if (label->isVisible() && label->text().startsWith(QStringLiteral("Drop files onto the WinLook pill"))) {
                sharingTip = label;
                break;
            }
        }
        check(sharingTip && sharingTip->wordWrap() && sharingTip->text().contains(QStringLiteral("Quick Share")) &&
              sharingTip->text().contains(QStringLiteral("LocalSend")) && sharingTip->text().contains(QStringLiteral("LanDrop device")) &&
              sharingTip->text().contains(QStringLiteral("requires the LanDrop helper")) &&
              sharingTip->height() >= sharingTip->heightForWidth(sharingTip->width()),
              "the sharing guide wraps and names each supported protocol and its helper requirement");
        const auto guideRaster = sharingTip->grab().toImage();
        const auto dpr = guideRaster.devicePixelRatio();
        const int lastLine = guideRaster.height() - qRound(sharingTip->fontMetrics().height() * dpr);
        int finalLineInk = 0;
        for (int y = lastLine; y < guideRaster.height(); ++y) {
            for (int x = 0; x < guideRaster.width(); ++x) {
                const auto color = guideRaster.pixelColor(x, y);
                if (color.alpha() > 0 && color.red() > 120 && qAbs(color.red() - color.green()) <= 1)
                    ++finalLineInk;
            }
        }
        check(finalLineInk > 12, "wrapped guide text paints through the final line");
        check(welcome.grab().save(QStringLiteral("onboarding-preview.png")), "save offscreen quick setup");
        auto *allSettings = findVisibleButton(welcome, QStringLiteral("All settings"));
        check(allSettings, "quick setup provides All settings");
        allSettings->click();
        wait(420);
        check(first.value(QStringLiteral("Island/OnboardingComplete")).toBool() &&
              findVisibleButton(welcome, QStringLiteral("Control center columns")), "full settings open and onboarding is saved");
        check(!labelVisible(welcome, QStringLiteral("Share files from the pill")), "the guide belongs to Quick setup");
        welcome.hide();
        first.sync();

        QSettings reopened(first.fileName(), QSettings::IniFormat);
        ControlCenter returning(reopened);
        returning.show();
        wait(75);
        check(!labelVisible(returning, QStringLiteral("Hover over me")) &&
              findVisibleButton(returning, QStringLiteral("Open control center")), "saved onboarding is skipped later");
    }
    {
        QSettings quick(directory.filePath(QStringLiteral("quick-done.ini")), QSettings::IniFormat);
        quick.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        ControlCenter welcome(quick);
        welcome.show();
        wait(1180);
        auto *intro = welcome.findChild<QAbstractButton *>(QString(), Qt::FindDirectChildrenOnly);
        check(intro && intro->isVisible(), "welcome remains clickable in addition to hover");
        intro->click();
        wait(390);
        const auto buttonNamed = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : welcome.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->accessibleName() == name || button->text() == name))
                    return button;
            return nullptr;
        };
        auto *pickHover = buttonNamed(QStringLiteral("Hover to open"));
        check(pickHover, "the opening preference is present");
        pickHover->click();
        wait(80);
        check(quick.value(QStringLiteral("Island/OpenOnHover")).toBool(), "the quick setup changes the real hover preference");
        auto *done = buttonNamed(QStringLiteral("Done"));
        check(done, "quick setup provides Done");
        done->click();
        wait(375);
        check(!welcome.isExpanded() && quick.value(QStringLiteral("Island/OnboardingComplete")).toBool(),
              "Done saves and exits onboarding");
    }
    std::puts("First-launch onboarding checks passed.");
    {
        QSettings replay(directory.filePath(QStringLiteral("onboarding-replay.ini")), QSettings::IniFormat);
        replay.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        replay.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        replay.setValue(QStringLiteral("Island/Theme"), QStringLiteral("Dark"));
        replay.setValue(QStringLiteral("Island/OpenOnHover"), false);
        replay.setValue(QStringLiteral("Island/PanelColumns"), 2);
        replay.sync();
        const auto preferences = [&] {
            QMap<QString, QVariant> values;
            for (const auto &key : replay.allKeys())
                values.insert(key, replay.value(key));
            return values;
        };
        const auto savedPreferences = preferences();
        ControlCenter center(replay);
        center.show();
        const auto buttonNamed = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : center.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->accessibleName() == name || button->text() == name))
                    return button;
            return nullptr;
        };
        for (int attempt = 0; attempt < 2; ++attempt) {
            check(!center.isExpanded() && buttonNamed(QStringLiteral("Open control center")),
                  "a completed profile starts with the regular compact pill");
            center.toggle();
            wait(405);
            auto *all = buttonNamed(QStringLiteral("All settings"));
            check(all, "the normal control center opens full settings");
            all->click();
            wait(405);
            const auto name = QStringLiteral("Replay welcome animation");
            auto *replayButton = buttonNamed(name);
            check(replayButton, "full settings expose the replay action");
            scrollTo(replayButton);
            replayButton->click();
            check(preferences() == savedPreferences, "starting replay leaves saved settings unchanged");
            if (windowsAnimationsEnabled()) {
                wait(620);
                const auto welcomeName = QStringLiteral("Welcome to WinLook. Open quick setup");
                check(!center.isExpanded() && !buttonNamed(welcomeName), "the welcome prompt waits for the fall to finish");
                const QRect frame((center.width() - 320) / 2, 0, 320, 122);
                const auto fall = center.grab(frame).toImage();
                wait(200);
                check(fall != center.grab(frame).toImage(), "replay paints changing frames after settings close");
                wait(700);
            } else {
                wait(75);
            }
            auto *welcome = buttonNamed(QStringLiteral("Welcome to WinLook. Open quick setup"));
            check(welcome && !center.isExpanded(), "the replay settles into the welcome pill");
            welcome->click();
            wait(410);
            check(center.isExpanded() && !buttonNamed(name), "welcome leads to Quick setup without another replay button");
            auto *done = buttonNamed(QStringLiteral("Done"));
            check(done, "replayed Quick setup can be dismissed");
            done->click();
            wait(410);
            check(preferences() == savedPreferences, "finishing replay leaves saved settings unchanged");
        }
    }
    std::puts("Welcome replay checks passed twice with a completed profile and unchanged preferences.");
    const auto verifySliderColumns = [&](int columns, bool customOrder, bool showVolume, bool showFocus, int serial) {
        QSettings layout(directory.filePath(QStringLiteral("slider-layout-%1.ini").arg(serial)), QSettings::IniFormat);
        layout.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        layout.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        layout.setValue(QStringLiteral("Island/PanelColumns"), columns);
        layout.setValue(QStringLiteral("Island/SectionVisible/2"), showVolume);
        layout.setValue(QStringLiteral("Island/SectionVisible/4"), showFocus);
        if (customOrder)
            layout.setValue(QStringLiteral("Island/SectionOrder"), QStringList{
                QStringLiteral("4"), QStringLiteral("3"), QStringLiteral("5"), QStringLiteral("0"),
                QStringLiteral("1"), QStringLiteral("2"), QStringLiteral("6"), QStringLiteral("7")});
        ControlCenter center(layout);
        center.setDisplays({
            {QStringLiteral("example-display-a"), QStringLiteral("Screen A"), {}, 64},
            {QStringLiteral("example-display-b"), QStringLiteral("Screen B"), {}, 79}});
        center.show();
        const auto *card = center.findChild<QAbstractButton *>(QString(), Qt::FindDirectChildrenOnly);
        check(card && card->isVisible(), "open panel for slider placement");
        center.toggle();
        wait(410);
        const auto sliderNamed = [&](const QString &name) -> QSlider * {
            for (auto *slider : center.findChildren<QSlider *>())
                if (slider->isVisible() && slider->accessibleName() == name)
                    return slider;
            return nullptr;
        };
        const auto *volume = sliderNamed(QStringLiteral("Volume"));
        const auto *timer = sliderNamed(QStringLiteral("Focus timer remaining seconds"));
        const auto *first = sliderNamed(QStringLiteral("Monitor 1 · Screen A"));
        const auto *second = sliderNamed(QStringLiteral("Monitor 2 · Screen B"));
        check(bool(volume) == showVolume && bool(timer) == showFocus && first && second,
              "panel layout respects independent Volume and Focus visibility and keeps both monitors");
        if (!volume || !timer)
            return;
        const auto *volumeModule = volume->parentWidget()->parentWidget();
        const auto *focusModule = timer->parentWidget()->parentWidget();
        const auto *audioColumn = volumeModule->parentWidget();
        check(audioColumn == focusModule->parentWidget(), "Volume and Focus use the same column");
        const auto *placement = audioColumn->layout();
        check(placement && placement->indexOf(volumeModule) >= 0 &&
              placement->indexOf(focusModule) == placement->indexOf(volumeModule) + 1,
              "Focus is immediately after Volume in the actual column");
        check(audioColumn->isAncestorOf(first) == (columns == 1) &&
              audioColumn->isAncestorOf(second) == (columns == 1),
              "monitor sliders occupy a different column whenever the panel has more than one");
    };
    verifySliderColumns(2, false, true, true, 0);
    verifySliderColumns(2, true, true, true, 1);
    verifySliderColumns(1, true, true, true, 2);
    verifySliderColumns(2, true, false, true, 3);
    verifySliderColumns(2, true, true, false, 4);
    std::puts("Focus timer panel placement checks passed.");
    {
        class WakeTestCenter : public ControlCenter {
        public:
            using ControlCenter::ControlCenter;
            void receive(UINT message, WPARAM value)
            {
                MSG event{};
                event.message = message;
                event.wParam = value;
                qintptr result = 0;
                nativeEvent(QByteArrayLiteral("windows_generic_MSG"), &event, &result);
            }
        };
        QSettings profile(directory.filePath(QStringLiteral("wake.ini")), QSettings::IniFormat);
        profile.setValue(QStringLiteral("Island/OnboardingComplete"), true);
        profile.setValue(QStringLiteral("Island/InterfaceSounds"), false);
        WakeTestCenter device(profile);
        device.show();
        const auto label = [&](const QString &text) {
            for (auto *child : device.findChildren<QLabel *>()) {
                if (child->isVisible() && (child->text() == text || child->toolTip() == text))
                    return true;
            }
            return false;
        };
        const auto greetingVisible = [&] {
            const int hour = QTime::currentTime().hour();
            const auto greeting = hour >= 5 && hour < 12 ? QStringLiteral("Good Morning")
                : hour >= 12 && hour < 17 ? QStringLiteral("Good Afternoon") : QStringLiteral("Good Evening");
            return label(greeting);
        };
        device.receive(WM_POWERBROADCAST, PBT_APMRESUMEAUTOMATIC);
        wait(520);
        check(!greetingVisible(), "unattended wakes do not show the greeting");
        device.showStartupGreeting();
        wait(800);
        check(greetingVisible(), "starting WinLook shows the local time-of-day greeting");
        device.receive(WM_WTSSESSION_CHANGE, WTS_SESSION_LOCK);
        device.receive(WM_POWERBROADCAST, PBT_APMRESUMESUSPEND);
        wait(520);
        check(!greetingVisible(), "a locked session waits for unlock");
        device.receive(WM_WTSSESSION_CHANGE, WTS_SESSION_UNLOCK);
        wait(800);
        check(greetingVisible(), "unlock shows the local time-of-day greeting");
        wchar_t localUser[UNLEN + 1]{};
        DWORD length = DWORD(std::size(localUser));
        check(GetUserNameW(localUser, &length), "Windows reports a local username");
        QString expectedName = QString::fromWCharArray(localUser);
        LPBYTE data = nullptr;
        if (NetUserGetInfo(nullptr, localUser, 10, &data) == NERR_Success) {
            const auto *info = reinterpret_cast<const USER_INFO_10 *>(data);
            if (info && info->usri10_full_name) {
                const auto display = QString::fromWCharArray(info->usri10_full_name).simplified();
                if (!display.isEmpty())
                    expectedName = display;
            }
        }
        if (data)
            NetApiBufferFree(data);
        check(label(expectedName), "greeting uses the account on the current Windows device");
        device.receive(WM_POWERBROADCAST, PBT_APMRESUMESUSPEND);
        wait(3300);
        check(!greetingVisible(), "duplicate resume does not prolong the greeting");
        device.receive(WM_POWERBROADCAST, PBT_APMSUSPEND);
        device.receive(WM_POWERBROADCAST, PBT_APMRESUMESUSPEND);
        wait(800);
        check(greetingVisible(), "user-initiated resume also greets an unlocked session");
        const auto wakeButton = [&](const QString &name) -> QAbstractButton * {
            for (auto *button : device.findChildren<QAbstractButton *>())
                if (button->isVisible() && (button->text() == name || button->accessibleName() == name))
                    return button;
            return nullptr;
        };
        const auto savedKeys = profile.allKeys();
        for (int run = 0; run < 2; ++run) {
            device.toggle();
            wait(385);
            auto *all = wakeButton(QStringLiteral("All settings"));
            check(all, "Control center opens full settings");
            all->click();
            wait(390);
            auto *replay = wakeButton(QStringLiteral("Replay wake greeting"));
            check(replay && wakeButton(QStringLiteral("Replay welcome animation")), "both replay actions are in Settings");
            scrollTo(replay);
            replay->click();
            wait(790);
            check(!device.isExpanded() && greetingVisible() && label(expectedName),
                  "replay closes Settings and shows the current Windows name");
            check(profile.allKeys() == savedKeys &&
                  profile.value(QStringLiteral("Island/OnboardingComplete")).toBool(),
                  "wake replay leaves saved setup alone");
        }
        wait(3350);
        check(!greetingVisible(), "preview expires after its normal display time");
        std::puts("Wake replay: two user-initiated replays worked.");
    }
    std::puts("Windows wake greeting checks passed.");
    return 0;
}

#include "youtube_check.moc"
