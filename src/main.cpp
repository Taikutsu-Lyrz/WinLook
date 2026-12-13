#include "control_center.h"
#include "motion.h"
#include "browser_bridge.h"
#include "desktop_lyrics.h"
#include "local_plugin.h"
#include "release_updates.h"
#include "startup.h"
#include "update_installer.h"

#include "idle_memory.h"
#include <QActionGroup>
#include <QApplication>
#include <QClipboard>
#include <QCursor>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFontDatabase>
#include <QIcon>
#include <QLockFile>
#include <QMenu>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QSystemTrayIcon>
#include <QThread>
#include <QTimer>
#include <QUrl>
#include <QVersionNumber>
#include <functional>
#include <string_view>
#include <utility>

namespace {
void configureApplicationIdentity()
{
    QCoreApplication::setOrganizationName(QStringLiteral("WinLook"));
    QCoreApplication::setApplicationName(QStringLiteral("WinLook"));
    QCoreApplication::setApplicationVersion(QStringLiteral(WINLOOK_VERSION));
}
}

int main(int argc, char *argv[])
{
    if (argc == 3 && std::string_view(argv[1]) == "--install-plugin") {
        QCoreApplication maintenance(argc, argv);
        configureApplicationIdentity();
        const auto file = maintenance.arguments().value(2);
        for (auto *plugin : {&LocalPlugin::networkMeter(), &LocalPlugin::videoBookmarks(), &LocalPlugin::screenTools(),
                             &LocalPlugin::peripheralBattery(), &LocalPlugin::desktopWidgets(), &LocalPlugin::downloader()}) {
            if (plugin->install(file))
                return 0;
        }
        return 1;
    }
    const auto argument = argc == 2 ? std::string_view(argv[1]) : std::string_view();
    if (argument == "--repair-startup" || argument == "--remove-startup") {
        QCoreApplication maintenance(argc, argv);
        configureApplicationIdentity();
        if (argument == "--remove-startup")
            return setStartsAtSignIn(false) ? 0 : 1;
        migrateStartupRegistration();
        return 0;
    }

    QApplication app(argc, argv);
    QPixmapCache::setCacheLimit(4096); // KiB
    configureApplicationIdentity();
    if (argument == "--sign-in" && !signInLaunchAllowed())
        return 0;

    QLockFile instance(QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                       + QStringLiteral("/WinLook-%1.lock").arg(qEnvironmentVariable("USERNAME")));
    if (!instance.tryLock())
        return 0;

    if (argument == "--sign-in")
        prioritizeStartup();
    else
        QTimer::singleShot(1200, &app, migrateStartupRegistration);
    installDisplayLinkedAnimations();
    app.setQuitOnLastWindowClosed(false);
    app.setWindowIcon(QIcon(QStringLiteral(":/assets/WinLook.ico")));
    QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Nunito.ttf"));
    QFontDatabase::addApplicationFont(QStringLiteral(":/assets/Inter.ttf"));
    QSettings settings;
    const auto currentVersion = app.applicationVersion();
    const auto versionKey = QStringLiteral("Updates/LastRunVersion");
    const auto previousVersion = QVersionNumber::fromString(settings.value(versionKey).toString());
    const bool upgraded = argument == "--updated" ||
        (!previousVersion.isNull() && previousVersion.normalized() < QVersionNumber::fromString(currentVersion).normalized());
    const auto pendingVersionKey = QStringLiteral("Updates/DownloadedVersion");
    const auto pendingNotesKey = QStringLiteral("Updates/DownloadedNotes");
    BrowserBridge browser(settings);
    DesktopLyrics desktopLyrics(settings);
    ControlCenter island(settings);
    island.attachBrowserBridge(&browser);
    QMenu menu;
    QSystemTrayIcon tray(app.windowIcon());
    tray.setToolTip(QStringLiteral("WinLook Control Center"));
    tray.setContextMenu(&menu);
    desktopLyrics.addMenu(menu);
    island.attachDesktopLyrics(&desktopLyrics);
    auto *chromeMenu = menu.addMenu(QStringLiteral("Chrome companion"));
    chromeMenu->menuAction()->setVisible(browser.isPluginEnabled());
    QObject::connect(&browser, &BrowserBridge::pluginAvailabilityChanged,
                     chromeMenu->menuAction(), &QAction::setVisible);
    auto *chromeFolder = chromeMenu->addAction(QStringLiteral("Open extension folder"), &app, [&] {
        const auto folder = QCoreApplication::applicationDirPath() + QStringLiteral("/chrome-extension");
        if (!QFileInfo(folder + QStringLiteral("/manifest.json")).isFile()) {
            tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("Chrome companion folder is missing from this build."));
            return;
        }
        if (!QDesktopServices::openUrl(QUrl::fromLocalFile(folder)))
            tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("Could not open the Chrome companion folder."));
    });
    auto *chromeKey = chromeMenu->addAction(QStringLiteral("Copy pairing key"), &app, [&] {
        const auto key = browser.pairingKey();
        if (key.isEmpty()) {
            tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("The local browser bridge port is unavailable."));
            return;
        }
        QApplication::clipboard()->setText(key);
        tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("Paste the pairing key into WinLook Companion in Chrome."));
    });
    QObject::connect(&island, &ControlCenter::chromeCompanionFolderRequested, chromeFolder, &QAction::trigger);
    QObject::connect(&island, &ControlCenter::chromeCompanionKeyRequested, chromeKey, &QAction::trigger);
    QObject::connect(&browser, &BrowserBridge::commandFailed, &tray, [&tray](const QString &message) {
        tray.showMessage(QStringLiteral("WinLook"), message, QSystemTrayIcon::Information);
    });
    auto *show = menu.addAction(QStringLiteral("Show control center"));
    show->setCheckable(true);
    show->setChecked(true);
    QObject::connect(show, &QAction::toggled, &island, &QWidget::setVisible);
    menu.addAction(QStringLiteral("Expand or collapse"), &island, [&] {
        if (island.isVisible()) {
            island.raise();
            island.toggle();
        } else
            show->setChecked(true);
    });
    auto *themes = menu.addMenu(QStringLiteral("Appearance"));
    auto *themeGroup = new QActionGroup(themes);
    const auto savedTheme = settings.value(QStringLiteral("Island/Theme"), QStringLiteral("System")).toString();
    for (const auto &theme : {QStringLiteral("System"), QStringLiteral("Light"), QStringLiteral("Dark"), QStringLiteral("True Black")}) {
        auto *action = themes->addAction(theme);
        themeGroup->addAction(action);
        action->setCheckable(true);
        action->setChecked(theme == savedTheme);
        QObject::connect(&island, &ControlCenter::themeChanged, action, [action, theme](const QString &current) {
            action->setChecked(theme == current);
        });
        QObject::connect(action, &QAction::triggered, &island, [&island, theme] { island.setTheme(theme); });
    }
    QObject::connect(&tray, &QSystemTrayIcon::activated, &island, [&](QSystemTrayIcon::ActivationReason reason) {
        if (reason == QSystemTrayIcon::Trigger) {
            if (island.isVisible()) {
                island.raise();
                island.toggle();
            } else
                show->setChecked(true);
        }
    });
    QObject::connect(&island, &ControlCenter::showTrayMenu, &menu, [&](const QPoint &point) { menu.popup(point); });
    QObject::connect(&island, &ControlCenter::focusFinished, &tray, [&tray] {
        tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("Focus session finished."),
                         QSystemTrayIcon::Information);
    });

    ReleaseUpdates updates(settings);
    bool installing = false;
    ReleaseUpdate latestRelease;
    std::function<void()> syncInstallAction;
    UpdateInstaller updateInstaller(&app, [&](const QString &message, bool inProgress) {
        installing = inProgress;
        island.showUpdateStatus(message, inProgress);
        if (syncInstallAction)
            syncInstallAction();
        if (!inProgress || !island.isVisible())
            tray.showMessage(QStringLiteral("WinLook updates"), message);
    }, [&](auto done) { island.prepareForUpdate(std::move(done)); },
       [&](int percent) { island.setUpdateDownloadProgress(percent); });
    auto *updateMenu = menu.addMenu(QStringLiteral("Updates"));
    auto *checkUpdates = updateMenu->addAction(QStringLiteral("Check for updates"), &updates, [&updates] { updates.check(true); });
    auto *automatic = updateMenu->addAction(QStringLiteral("Check automatically"));
    automatic->setCheckable(true);
    automatic->setChecked(updates.automaticChecksEnabled());
    QObject::connect(automatic, &QAction::toggled, &updates, &ReleaseUpdates::setAutomaticChecksEnabled);
    auto *startupCheck = updateMenu->addAction(QStringLiteral("Check at startup"));
    startupCheck->setCheckable(true);
    startupCheck->setChecked(updates.startupCheckEnabled());
    QObject::connect(startupCheck, &QAction::toggled, &updates, &ReleaseUpdates::setStartupCheckEnabled);
    const auto unsignedPreference = QStringLiteral("Updates/AllowUnsigned");
    auto *unsignedInstallers = new QAction(QStringLiteral("Allow unsigned installers"), &updates);
    unsignedInstallers->setCheckable(true);
    unsignedInstallers->setChecked(settings.value(unsignedPreference, false).toBool());
    auto *openRelease = updateMenu->addAction(QStringLiteral("Open release on GitHub"), &tray, [&] {
        if (!latestRelease.page.isEmpty() && !QDesktopServices::openUrl(latestRelease.page))
            tray.showMessage(QStringLiteral("WinLook"), QStringLiteral("Couldn’t open the GitHub release page."));
    });
    auto *installUpdate = updateMenu->addAction(QStringLiteral("Download and install update…"), &updateInstaller, [&] {
        if (!updateInstaller.canInstall(latestRelease, unsignedInstallers->isChecked()))
            return;
        settings.setValue(pendingVersionKey, latestRelease.version);
        settings.setValue(pendingNotesKey, latestRelease.notes);
        settings.sync();
        updateInstaller.install(latestRelease, unsignedInstallers->isChecked());
    });
    auto *cancelUpdate = updateMenu->addAction(QStringLiteral("Cancel update download"), &updateInstaller,
                                               &UpdateInstaller::cancelDownload);
    syncInstallAction = [&] {
        const bool available = !latestRelease.version.isEmpty();
        const bool canInstall = updateInstaller.canInstall(latestRelease, unsignedInstallers->isChecked());
        installUpdate->setVisible(available && !updateInstaller.downloading());
        installUpdate->setEnabled(canInstall && !installing);
        cancelUpdate->setVisible(updateInstaller.downloading());
        installUpdate->setToolTip(installing ? QStringLiteral("An update is in progress")
            : canInstall ? QStringLiteral("Download and install WinLook %1").arg(latestRelease.version)
            : updateInstaller.canInstall(latestRelease, true)
                ? QStringLiteral("Enable Allow unsigned installers in Updates to install this release")
                : QStringLiteral("This release does not have a verified installer"));
    };
    QObject::connect(unsignedInstallers, &QAction::toggled, &updates, [&](bool allowed) {
        settings.setValue(unsignedPreference, allowed);
        syncInstallAction();
    });
    openRelease->setVisible(false);
    syncInstallAction();
    island.attachUpdateActions(automatic, startupCheck, unsignedInstallers, checkUpdates, installUpdate, cancelUpdate);
    QObject::connect(&updates, &ReleaseUpdates::resultReady, &tray,
                     [&](UpdateCheckResult result, const ReleaseUpdate &release, bool userInitiated) {
        if (result == UpdateCheckResult::Available) {
            latestRelease = release;
            openRelease->setVisible(true);
            syncInstallAction();
            const auto title = QStringLiteral("Update found · WinLook %1").arg(release.version);
            island.setAvailableUpdate(release);
            if (!installing)
                island.showUpdateStatus(title, false, true);
            if (!island.isExpanded())
                tray.showMessage(title, QStringLiteral("Open WinLook to view release notes and install the update."));
        } else if (userInitiated) {
            const auto message = result == UpdateCheckResult::Current ? QStringLiteral("You’re up to date.")
                : updates.configured() ? QStringLiteral("Couldn’t check GitHub for a WinLook release.")
                                       : QStringLiteral("This build has no GitHub release feed configured.");
            if (result == UpdateCheckResult::Current) {
                latestRelease = {};
                island.setAvailableUpdate(latestRelease);
                openRelease->setVisible(false);
                syncInstallAction();
            }
            if (!installing)
                island.showUpdateStatus(message);
            tray.showMessage(QStringLiteral("WinLook updates"), message);
        }
    });

    QThread displayThread;
    auto *displays = new BrightnessWorker;
    displays->moveToThread(&displayThread);
    QObject::connect(&displayThread, &QThread::finished, displays, &QObject::deleteLater);
    bool displayPending = false;
    bool displayRescan = false;
    bool displaysReady = false;
    const auto scanDisplays = [&] {
        if (displayPending) {
            displayRescan = true;
            return;
        }
        if (!displayThread.isRunning())
            displayThread.start();
        displayPending = true;
        QMetaObject::invokeMethod(displays, &BrightnessWorker::scan, Qt::QueuedConnection);
    };
    QObject::connect(displays, &BrightnessWorker::displaysChanged, &island, [&](const QVector<DisplayLevel> &levels) {
        island.setDisplays(levels);
        displayPending = false;
        displaysReady = true;
        if (std::exchange(displayRescan, false))
            scanDisplays();
    });
    QObject::connect(&island, &ControlCenter::brightnessRequested, displays, &BrightnessWorker::setLevel);
    QObject::connect(displays, &BrightnessWorker::levelChanged, &island, &ControlCenter::acknowledgeBrightness);
    bool displayReadPending = false;
    const auto refreshBrightness = [&] {
        if (!displaysReady || displayPending || displayReadPending || island.isEditingBrightness())
            return;
        displayReadPending = true;
        QMetaObject::invokeMethod(displays, &BrightnessWorker::refreshLevels, Qt::QueuedConnection);
    };
    QObject::connect(displays, &BrightnessWorker::levelsRead, &island, [&](const QVector<DisplayLevel> &levels) {
        displayReadPending = false;
        island.updateDisplayLevels(levels);
    });
    const auto screenChanged = [&](QScreen *) {
        if (displaysReady || displayPending || island.isExpanded() || island.wantsBrightnessPins())
            QTimer::singleShot(350, &app, scanDisplays);
    };
    QObject::connect(&app, &QGuiApplication::screenAdded, &app, screenChanged);
    QObject::connect(&app, &QGuiApplication::screenRemoved, &app, screenChanged);
    QObject::connect(&app, &QGuiApplication::primaryScreenChanged, &app, screenChanged);
    menu.addAction(QStringLiteral("Refresh displays"), &app, scanDisplays);

    QThread mediaThread;
    auto *media = new MediaWorker;
    media->moveToThread(&mediaThread);
    QObject::connect(&mediaThread, &QThread::finished, media, &QObject::deleteLater);
    QObject::connect(media, &MediaWorker::playbackChanged, &island, &ControlCenter::setPlayback);
    Playback selectedPlayback;
    Playback lyricsPlayback;
    QObject::connect(media, &MediaWorker::playbackChanged, &desktopLyrics, [&](const Playback &sample) {
        selectedPlayback = sample;
        lyricsPlayback = browser.playbackForLyrics(selectedPlayback);
        desktopLyrics.setPlayback(lyricsPlayback);
    });
    QObject::connect(&browser, &BrowserBridge::trackUpdated, &desktopLyrics, [&] {
        auto updated = browser.playbackForLyrics(selectedPlayback);
        if (updated.title != lyricsPlayback.title || updated.artist != lyricsPlayback.artist ||
            updated.album != lyricsPlayback.album || updated.source != lyricsPlayback.source) {
            lyricsPlayback = std::move(updated);
            desktopLyrics.setPlayback(lyricsPlayback);
        }
    });
    QObject::connect(media, &MediaWorker::seekFinished, &island, &ControlCenter::acknowledgeSeek);
    QObject::connect(media, &MediaWorker::seekFinished, &desktopLyrics, &DesktopLyrics::acknowledgeSeek);
    QObject::connect(&island, &ControlCenter::playbackCommand, &app,
        [&](const QString &identity, MediaCommand command, qint64 position) {
            QMetaObject::invokeMethod(media, [media, identity, command, position] {
                media->control(identity, command, position);
            });
        });
    QObject::connect(&island, &ControlCenter::sourcesRequested, media, &MediaWorker::requestSources);
    QObject::connect(media, &MediaWorker::sourcesChanged, &island, &ControlCenter::showSources);
    QObject::connect(&island, &ControlCenter::sourceSelected, &app, [&](const QString &id) {
        QMetaObject::invokeMethod(media, [media, id] { media->selectSource(id); });
    });

    QThread systemThread;
    auto *system = new SystemWorker;
    system->moveToThread(&systemThread);
    QObject::connect(&systemThread, &QThread::finished, system, &QObject::deleteLater);
    QObject::connect(&island, &ControlCenter::volumeRequested, system, &SystemWorker::setVolume);
    QObject::connect(&island, &ControlCenter::muteRequested, system, &SystemWorker::toggleMute);
    QObject::connect(&island, &ControlCenter::audioOutputsRequested, system, &SystemWorker::requestAudioOutputs);
    QObject::connect(&island, &ControlCenter::audioOutputSelected, system, &SystemWorker::selectAudioOutput);
    QObject::connect(system, &SystemWorker::audioOutputsChanged, &island, &ControlCenter::showAudioOutputs);
    QObject::connect(&island, &ControlCenter::audioInputsRequested, system, &SystemWorker::requestAudioInputs);
    QObject::connect(&island, &ControlCenter::audioInputSelected, system, &SystemWorker::selectAudioInput);
    QObject::connect(&island, &ControlCenter::microphoneMuteRequested, system, &SystemWorker::toggleMicrophoneMute);
    QObject::connect(system, &SystemWorker::audioInputsChanged, &island, &ControlCenter::showAudioInputs);
    QObject::connect(system, &SystemWorker::microphoneChangeFailed, &island, [&island] {
        island.showStatus(QStringLiteral("Couldn’t change the microphone"));
    });
    QObject::connect(system, &SystemWorker::alertsChanged, &island, &ControlCenter::updateAlerts);
    QObject::connect(system, &SystemWorker::audioOutputFailed, &island, [&island] {
        island.showStatus(QStringLiteral("Couldn’t switch audio output"));
    });
    QObject::connect(system, &SystemWorker::statusChanged, &island, &ControlCenter::setSystemStatus);
    QObject::connect(system, &SystemWorker::volumeApplied, &island, &ControlCenter::acknowledgeVolume);
    QObject::connect(system, &SystemWorker::audioPeak, &island, &ControlCenter::setAudioPeak);
    QObject::connect(&island, &ControlCenter::audioMeterRequested, &app, [&](const QString &sourceId) {
        if (!systemThread.isRunning()) {
            if (sourceId.isEmpty())
                return;
            systemThread.start();
        }
        const bool release = sourceId.isEmpty() && !island.isExpanded();
        QMetaObject::invokeMethod(system, [system, sourceId, release] {
            system->watchAudioPeak(sourceId);
            if (release)
                system->releaseIdleControls();
        }, Qt::QueuedConnection);
    });
    QThread radioThread;
    auto *radios = new SystemWorker;
    radios->moveToThread(&radioThread);
    QObject::connect(&radioThread, &QThread::finished, radios, &QObject::deleteLater);
    bool radioPending = false;
    QObject::connect(radios, &SystemWorker::statusChanged, &island, [&](const SystemStatus &status) {
        radioPending = false;
        island.setRadioStatus(status);
    });
    QObject::connect(&island, &ControlCenter::radioRequested, &app,
                     [radios](RadioControl control) { requestRadioToggle(radios, control); });
    QObject::connect(radios, &SystemWorker::radioSettingsNeeded, &app, [](RadioControl control) {
        const auto page = control == RadioControl::Wifi ? QStringLiteral("ms-settings:network-wifi")
                                                       : QStringLiteral("ms-settings:bluetooth");
        QDesktopServices::openUrl(QUrl(page));
    });
    const auto refreshSound = [&] {
        if (!systemThread.isRunning())
            systemThread.start();
        QMetaObject::invokeMethod(system, [system] { system->refresh(false); }, Qt::QueuedConnection);
    };
    const auto refreshRadios = [&] {
        if (radioPending)
            return;
        if (!radioThread.isRunning())
            radioThread.start();
        radioPending = true;
        QMetaObject::invokeMethod(radios, [radios] { radios->refresh(true); }, Qt::QueuedConnection);
    };
    menu.addSeparator();
    menu.addAction(QStringLiteral("Quit WinLook"), &app, &QApplication::quit);

    mediaThread.start();
    QMetaObject::invokeMethod(media, &MediaWorker::startWatching, Qt::QueuedConnection);

    QTimer alerts;
    alerts.setInterval(3500);
    alerts.setTimerType(Qt::CoarseTimer);
    const auto refreshAlerts = [&] {
        if (!island.isVisible())
            return;
        if (!systemThread.isRunning())
            systemThread.start();
        QMetaObject::invokeMethod(system, &SystemWorker::refreshAlerts, Qt::QueuedConnection);
    };
    QObject::connect(&alerts, &QTimer::timeout, &app, refreshAlerts);
    QObject::connect(&island, &ControlCenter::powerStatusChanged, &app, refreshAlerts);
    QTimer pinnedRefresh;
    pinnedRefresh.setInterval(850);
    pinnedRefresh.setTimerType(Qt::CoarseTimer);
    const auto refreshPins = [&] {
        if (!island.isVisible() || island.isExpanded())
            return;
        if (island.hasPinnedVolume())
            refreshSound();
        if (island.hasPinnedBrightness())
            refreshBrightness();
    };
    QObject::connect(&pinnedRefresh, &QTimer::timeout, &app, refreshPins);
    QObject::connect(&island, &ControlCenter::pinnedControlsChanged, &app, [&] {
        if (island.isVisible() && (island.hasPinnedVolume() || island.hasPinnedBrightness())) {
            if (!pinnedRefresh.isActive())
                pinnedRefresh.start();
            refreshPins();
        } else {
            pinnedRefresh.stop();
        }
        if (island.isVisible() && island.wantsBrightnessPins() && !displaysReady && !displayPending)
            scanDisplays();
    });
    QTimer refresh;
    refresh.setInterval(150);
    int cycle = 0;
    QObject::connect(&refresh, &QTimer::timeout, &app, [&] {
        if (!island.isExpanded())
            return;
        refreshSound();
        if (++cycle % 5 == 0)
            refreshBrightness();
        if (cycle % 35 == 0)
            refreshRadios();
    });
    QTimer timeline;
    timeline.setInterval(160);
    QObject::connect(&timeline, &QTimer::timeout, &island, &ControlCenter::tick);
    // Run after deleteLater has disposed of the panel. A busy plugin gets
    // another chance after completion without keeping an idle poll running.
    IdleMemory idleMemory;
    QTimer reclaim;
    reclaim.setSingleShot(true);
    reclaim.setTimerType(Qt::VeryCoarseTimer);
    QObject::connect(&reclaim, &QTimer::timeout, &app, [&] {
        if (island.isExpanded())
            return;
        if (!island.releaseIdleResources()) {
            reclaim.start(30000);
            return;
        }
        idleMemory.trim();
    });
    QTimer controlIdle;
    controlIdle.setSingleShot(true);
    controlIdle.setInterval(16000);
    controlIdle.setTimerType(Qt::VeryCoarseTimer);
    QObject::connect(&controlIdle, &QTimer::timeout, &app, [&] {
        if (displayPending || island.isEditingBrightness()) {
            controlIdle.start();
            return;
        }
        if (displaysReady && (!island.isVisible() || !island.hasPinnedBrightness())) {
            displaysReady = false;
            QMetaObject::invokeMethod(displays, &BrightnessWorker::shutdown, Qt::QueuedConnection);
        }
        island.releaseIdlePanel();
        reclaim.start(4000);
        if (systemThread.isRunning() && !island.isVisible())
            QMetaObject::invokeMethod(system, &SystemWorker::releaseIdleControls, Qt::QueuedConnection);
        if (radioThread.isRunning())
            QMetaObject::invokeMethod(radios, &SystemWorker::shutdown, Qt::QueuedConnection);
    });
    QObject::connect(&island, &ControlCenter::panelOpened, &app, [&] {
        reclaim.stop();
        controlIdle.stop();
        refreshSound();
        if (displaysReady)
            refreshBrightness();
        else if (!displayPending)
            scanDisplays();
        refreshRadios();
        if (!refresh.isActive())
            refresh.start();
        if (!timeline.isActive())
            timeline.start();
    });
    QObject::connect(&island, &ControlCenter::panelClosed, &app, [&] {
        refresh.stop();
        timeline.stop();
        controlIdle.start();
    });
    tray.show();
    island.show();
    if (!island.isExpanded())
        controlIdle.start();
    if (upgraded) {
        ReleaseUpdate installed;
        installed.version = currentVersion;
        if (settings.value(pendingVersionKey).toString() == currentVersion)
            installed.notes = settings.value(pendingNotesKey).toString();
        const auto repository = QStringLiteral(WINLOOK_UPDATE_REPOSITORY);
        if (!repository.isEmpty())
            installed.page = QUrl(QStringLiteral("https://github.com/%1/releases/tag/v%2").arg(repository, currentVersion));
        island.showUpdatedWelcome(installed);
        if (installed.notes.isEmpty())
            updates.loadInstalledNotes(currentVersion, [&island, currentVersion](const QString &notes) {
                island.setInstalledReleaseNotes(currentVersion, notes);
            });
    } else {
        island.showStartupGreeting();
    }
    if (settings.value(pendingVersionKey).toString() == currentVersion) {
        settings.remove(pendingVersionKey);
        settings.remove(pendingNotesKey);
    }
    settings.setValue(versionKey, currentVersion);
    alerts.start();
    refreshAlerts();

    const int result = app.exec();
    refresh.stop();
    timeline.stop();
    controlIdle.stop();
    QMetaObject::invokeMethod(media, &MediaWorker::shutdown, Qt::BlockingQueuedConnection);
    if (displayThread.isRunning())
        QMetaObject::invokeMethod(displays, &BrightnessWorker::shutdown, Qt::BlockingQueuedConnection);
    else
        delete displays;
    if (systemThread.isRunning())
        QMetaObject::invokeMethod(system, &SystemWorker::shutdown, Qt::BlockingQueuedConnection);
    else
        delete system;
    if (radioThread.isRunning())
        QMetaObject::invokeMethod(radios, &SystemWorker::shutdown, Qt::BlockingQueuedConnection);
    else
        delete radios;
    for (auto *thread : {&mediaThread, &displayThread, &systemThread, &radioThread})
        thread->quit();
    for (auto *thread : {&mediaThread, &displayThread, &systemThread, &radioThread})
        thread->wait();
    return result;
}
