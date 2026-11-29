#include "landrop_plugin.h"

#include <QDir>
#include <QFileInfo>
#include <QJsonObject>
#include <QTimer>

namespace {
const auto executableName = QStringLiteral("landrop-desktop.exe");

QString pluginRoot(const QString &staged)
{
    const QDir base(staged);
    if (QFileInfo(base.filePath(executableName)).isFile())
        return staged;
    const auto folders = base.entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const auto &name : folders) {
        const auto candidate = base.filePath(name);
        if (QFileInfo(QDir(candidate).filePath(executableName)).isFile())
            return candidate;
    }
    return {};
}
}

QString LanDropPlugin::folder()
{
    return LanDropBridge::pluginFolder();
}

bool LanDropPlugin::removable()
{
    const auto path = folder();
    return !path.isEmpty() && QFileInfo(QDir(path).filePath(executableName)).isExecutable();
}

void LanDropPlugin::installFromFile(const QString &archive)
{
    if (working)
        return;
    working = true;
    extract(archive);
}

void LanDropPlugin::extract(const QString &archive)
{
    progress(QStringLiteral("Unpacking LanDrop…"), -1);
    const auto target = folder();
    if (target.isEmpty() || !QDir().mkpath(QFileInfo(target).absolutePath())) {
        fail(QStringLiteral("Couldn’t create the plugin folder"));
        return;
    }
    staging = std::make_unique<QTemporaryDir>(target + QStringLiteral(".staging-XXXXXX"));
    if (!staging->isValid()) {
        fail(QStringLiteral("Couldn’t prepare the plugin files"));
        return;
    }
    const auto staged = staging->path();
    // Windows' bsdtar refuses absolute and parent-relative entries unless -P is given.
    auto *unpack = new QProcess(this);
    unpack->setProgram(QDir(qEnvironmentVariable("SystemRoot")).filePath(QStringLiteral("System32/tar.exe")));
    unpack->setArguments({QStringLiteral("-xf"), QDir::toNativeSeparators(archive),
                          QStringLiteral("-C"), QDir::toNativeSeparators(staged)});
    connect(unpack, &QProcess::finished, this, [this, unpack, staged](int code, QProcess::ExitStatus status) {
        unpack->deleteLater();
        if (status != QProcess::NormalExit || code != 0) {
            QDir(staged).removeRecursively();
            fail(QStringLiteral("Couldn’t unpack the plugin"));
            return;
        }
        replaceInstalled(staged);
    });
    connect(unpack, &QProcess::errorOccurred, this, [this, unpack, staged](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart)
            return;
        unpack->deleteLater();
        QDir(staged).removeRecursively();
        fail(QStringLiteral("Windows can’t unpack the plugin"));
    });
    unpack->start();
}

void LanDropPlugin::replaceInstalled(const QString &staged)
{
    const auto root = pluginRoot(staged);
    if (root.isEmpty()) {
        QDir(staged).removeRecursively();
        fail(QStringLiteral("That file isn’t a LanDrop plugin"));
        return;
    }
    progress(QStringLiteral("Installing LanDrop…"), -1);
    stopRunning([this, root, staged](bool wasReceiving, QString error) {
        if (!error.isEmpty()) {
            QDir(staged).removeRecursively();
            fail(error);
            return;
        }
        swapIn(root, staged, wasReceiving, 25);
    });
}

void LanDropPlugin::stopRunning(std::function<void(bool, QString)> done)
{
    bridge.request({{QStringLiteral("action"), QStringLiteral("receiveState")}},
                   [this, done](QJsonObject state, QString error) {
        if (!error.isEmpty()) {
            done(false, {});
            return;
        }
        const bool wasReceiving = state.value(QStringLiteral("receiving")).toBool();
        bridge.request({{QStringLiteral("action"), QStringLiteral("setReceiving")},
                        {QStringLiteral("enabled"), false}, {QStringLiteral("stopBackground"), true}},
                       [done, wasReceiving](QJsonObject result, QString error) {
            if (result.value(QStringLiteral("stopped")).toBool())
                done(wasReceiving, {});
            else
                done(false, result.value(QStringLiteral("error")).toString(
                                error.isEmpty() ? QStringLiteral("LanDrop is busy. Try again.") : error));
        }, 10000);
    });
}

void LanDropPlugin::swapIn(const QString &root, const QString &staged, bool wasReceiving, int attempts)
{
    const auto target = folder();
    const auto previous = target + QStringLiteral(".old");
    QDir(previous).removeRecursively();
    QDir().mkpath(QFileInfo(target).absolutePath());
    if (QFileInfo::exists(target) && !QDir().rename(target, previous)) {
        if (attempts > 0) {
            QTimer::singleShot(200, this, [=, this] { swapIn(root, staged, wasReceiving, attempts - 1); });
            return;
        }
        QDir(staged).removeRecursively();
        fail(QStringLiteral("LanDrop is still running. Try again."));
        return;
    }
    if (!QDir().rename(root, target)) {
        QDir().rename(previous, target);
        QDir(staged).removeRecursively();
        fail(QStringLiteral("Couldn’t install the plugin"));
        return;
    }
    QDir(previous).removeRecursively();
    QDir(staged).removeRecursively();
    restart(wasReceiving, 15);
}

void LanDropPlugin::restart(bool wasReceiving, int retries)
{
    if (retries == 15 && !LanDropBridge::startBackground().isEmpty()) {
        fail(QStringLiteral("The plugin was installed but couldn’t start"));
        return;
    }
    if (!wasReceiving) {
        succeed();
        return;
    }
    bridge.request({{QStringLiteral("action"), QStringLiteral("setReceiving")},
                    {QStringLiteral("enabled"), true}, {QStringLiteral("stopBackground"), false}},
                   [this, retries](QJsonObject result, QString error) {
        if (result.value(QStringLiteral("receiving")).toBool())
            succeed();
        else if (!error.isEmpty() && retries > 0)
            QTimer::singleShot(400, this, [this, retries] { restart(true, retries - 1); });
        else
            fail(result.value(QStringLiteral("error")).toString(
                QStringLiteral("LanDrop was installed. Turn on receiving to try again.")));
    });
}

void LanDropPlugin::remove()
{
    if (working || !removable())
        return;
    working = true;
    progress(QStringLiteral("Removing LanDrop…"), -1);
    stopRunning([this](bool, QString error) {
        if (error.isEmpty())
            deleteWhenStopped(25);
        else
            fail(error);
    });
}

void LanDropPlugin::deleteWhenStopped(int attempts)
{
    if (QDir(folder()).removeRecursively() || !QFileInfo::exists(folder())) {
        succeed();
        return;
    }
    if (attempts > 0)
        QTimer::singleShot(200, this, [this, attempts] { deleteWhenStopped(attempts - 1); });
    else
        fail(QStringLiteral("Couldn’t remove every plugin file"));
}

void LanDropPlugin::fail(const QString &error)
{
    working = false;
    staging.reset();
    if (finished)
        finished(error);
}

void LanDropPlugin::succeed()
{
    working = false;
    staging.reset();
    if (finished)
        finished({});
}
