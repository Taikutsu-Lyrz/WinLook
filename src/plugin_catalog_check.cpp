#include "plugin_catalog_check.h"
#include "fixture_helpers.h"
#include "control_center.h"
#include "desktop_lyrics.h"
#include "local_plugin.h"
#include "motion.h"
#include "plugin_listings.h"

#include <QApplication>
#include <QFileInfo>
#include <QFontDatabase>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QScrollArea>
#include <QSettings>
#include <QTimer>
#include <algorithm>

int runPluginCatalogChecks(QApplication &app)
{
    if (app.arguments().value(1) == QStringLiteral("--plugin-catalog-metadata")) {
        for (auto *plugin : {&LocalPlugin::downloader(), &LocalPlugin::peripheralBattery()})
            check(plugin->packageVersion() == "1.1", "report the verified 1.1 modules offline");
        for (auto *plugin : {&LocalPlugin::networkMeter(), &LocalPlugin::videoBookmarks(),
                             &LocalPlugin::desktopWidgets(), &LocalPlugin::screenTools()})
            check(plugin->packageVersion() == "1.0", "report the verified 1.0 modules offline");
        const auto asset = LocalPlugin::downloader().fileName();
        QJsonObject item{{"id", downloadId}, {"asset", asset}, {"sha256", QString(64, u'a')},
                         {"name", "Downloader"}, {"version", "1.1"}};
        const auto parse = [&] {
            const QJsonDocument doc(QJsonObject{{"schema", 1}, {"plugins", QJsonArray{item}}});
            const auto entries = PluginCatalog::parsePlugins(doc.toJson(), "v1", {{asset, 100}});
            check(entries.size() == 1, "keep catalog entry visible");
            return entries.first();
        };
        check(parse().asset == asset, "accept legacy catalogs without requirements");
        item["winlookVersion"] = "0.2.9";
        check(parse().asset == asset && parse().winlookVersion == "0.2.9", "compare versions numerically");
        item["winlookVersion"] = QStringLiteral(WINLOOK_VERSION);
        check(parse().asset == asset, "allow minimum version equality");
        item["winlookVersion"] = "100.0.0";
        check(parse().asset.isEmpty() && parse().compatibilityIssue.contains("100.0.0"), "explain newer host requirement");
        item["winlookVersion"] = "1.2bad";
        check(parse().asset.isEmpty() && !parse().compatibilityIssue.isEmpty(), "reject malformed requirement");
        std::puts("Plugin versions and catalog compatibility passed.");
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
        if (catalogInstall || catalogUiOnly)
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
        if (catalogInstall) {
            auto *weather = action(QStringLiteral("Weather"));
            auto *hourly = action(QStringLiteral("Hourly weather"));
            auto *music = action(QStringLiteral("Music"));
            check(weather && hourly && music, "find both Weather controls and the next row");
            auto *group = weather->parentWidget();
            const int musicY = music->y();
            const int hourlyY = hourly->mapTo(&panel, QPoint()).y();
            const auto origin = weather->mapToGlobal(weather->rect().center());
            const auto drag = [&](int dy, bool release = false) {
                const auto point = origin + QPoint(0, dy);
                QMouseEvent event(release ? QEvent::MouseButtonRelease : QEvent::MouseMove,
                                  weather->mapFromGlobal(point), point, release ? Qt::LeftButton : Qt::NoButton,
                                  release ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
                QCoreApplication::sendEvent(weather, &event);
            };
            sendPillMouse(weather, QEvent::MouseButtonPress);
            drag(22);
            wait(260);
            check(group->y() == 22 && hourly->mapTo(&panel, QPoint()).y() == hourlyY + 22 && music->y() == musicY,
                  "drag the entire Weather card without crossing halfway");
            drag(32);
            wait(260);
            check(music->y() == 0 && group->y() == 32 && !settings.contains(QStringLiteral("Island/SectionOrder")),
                  "move the neighbor before release, without committing the preview");
            drag(32, true);
            wait(260);
            check(group->y() == music->height() + 7 && settings.value(QStringLiteral("Island/SectionOrder"))
                      .toStringList().value(1) == QStringLiteral("5"), "snap and save the grouped Weather card");
        }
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
        if (catalogUiOnly) {
            const auto columnsFilled = [&] {
                for (const auto &name : {QStringLiteral("InstalledPlugins"), QStringLiteral("AvailablePlugins")}) {
                    auto *side = panel.findChild<QWidget *>(name);
                    check(side, "filtered column exists");
                    bool visible = false;
                    for (auto *item : side->findChildren<QAbstractButton *>())
                        visible |= item->isVisible() && item->text() == QStringLiteral("View details");
                    check(visible, "filtered cards use both columns");
                }
            };
            click(QStringLiteral("Filter plugins by status"));
            click(QStringLiteral("Not installed"));
            check(!action(QStringLiteral("View Desktop Lyrics")) && action(QStringLiteral("View YouTube Downloader")),
                  "available excludes installed plugins");
            columnsFilled();
            click(QStringLiteral("Sort plugins"));
            click(QStringLiteral("Name Z–A"));
            columnsFilled();
            click(QStringLiteral("Filter plugins by status"));
            click(QStringLiteral("Enabled"));
            check(action(QStringLiteral("View Desktop Lyrics")) && !action(QStringLiteral("View YouTube Downloader")),
                  "enabled excludes uninstalled plugins");
            columnsFilled();
            click(QStringLiteral("Filter plugins by status"));
            click(QStringLiteral("Default"));
            installed = panel.findChild<QWidget *>(QStringLiteral("InstalledPlugins"));
            available = panel.findChild<QWidget *>(QStringLiteral("AvailablePlugins"));
            check(installed && available && installed->isAncestorOf(action(QStringLiteral("View Desktop Lyrics"))) &&
                available->isAncestorOf(action(QStringLiteral("View YouTube Downloader"))), "restore default split");
        }
        if (catalogInstall) {
            click(QStringLiteral("Search plugins"));
            auto *search = panel.findChild<QLineEdit *>(QStringLiteral("PluginSearchField"));
            check(search && search->isVisible(), "show the plugin search field");
            const auto fullShell = panel.paintedShellForTest();
            search->setText(QStringLiteral("Network Meter"));
            wait(60);
            const auto intermediate = panel.paintedShellForTest();
            wait(300);
            const auto filteredShell = panel.paintedShellForTest();
            check(filteredShell.topLeft() == fullShell.topLeft() && filteredShell.width() == fullShell.width() &&
                  filteredShell.height() < fullShell.height(), "shrink the plugin page around filtered results");
            if (windowsAnimationsEnabled())
                check(intermediate.height() > filteredShell.height() && intermediate.height() < fullShell.height(),
                      "animate intermediate heights during filtering");
            const auto *results = panel.findChild<QWidget *>(QStringLiteral("AvailablePlugins"));
            check(results && results->mapTo(&panel, QPoint()).y() - search->mapTo(&panel, QPoint()).y()
                      <= search->height() + 24,
                  "keep filtered results just beneath the search field");
            search->clear();
            wait(350);
            check(panel.paintedShellForTest() == fullShell, "expand the plugin page when the filter clears");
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
            verifyInstall(LocalPlugin::downloader(), QStringLiteral("YouTube Downloader"));
            verifyInstall(LocalPlugin::videoBookmarks(), QStringLiteral("Video Bookmarks"));
            verifyInstall(LocalPlugin::networkMeter(), QStringLiteral("Network Meter"));
            verifyInstall(LocalPlugin::screenTools(), QStringLiteral("Screen Tools"));
            verifyInstall(LocalPlugin::peripheralBattery(), QStringLiteral("Peripheral Battery"));
            verifyInstall(LocalPlugin::desktopWidgets(), QStringLiteral("Desktop Widgets"));
            click(QStringLiteral("Done"));
            click(QStringLiteral("Open widgets"));
            click(QStringLiteral("Add Clock"));
            const auto clockVisible = [] {
                for (auto *widget : QApplication::topLevelWidgets())
                    if (widget->isVisible() && widget->objectName() == QStringLiteral("DesktopClockWidget"))
                        return true;
                return false;
            };
            check(clockVisible(), "add a clock through the installed Desktop Widgets plugin");
            click(QStringLiteral("Remove Clock"));
            check(!clockVisible(), "remove the clock from the desktop");
            std::puts("All six optional modules installed directly from GitHub in the Plugins page.");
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
            if (entry.id == QStringLiteral("agent-status")) continue;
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
    return 1;
}
