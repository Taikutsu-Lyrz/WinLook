#include "local_plugin.h"
#include "plugin_digests.h"

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <windows.h>

namespace {
QByteArray readPackage(const QString &path)
{
    QFile file(path);
    constexpr qsizetype sizeLimit = 4 * 1024 * 1024;
    if (!file.open(QIODevice::ReadOnly) || file.size() > sizeLimit)
        return {};
    const auto bytes = file.read(sizeLimit + 1);
    return bytes.size() <= sizeLimit && file.atEnd() ? bytes : QByteArray{};
}

QByteArray sha256(const QByteArray &bytes)
{
    return QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex();
}
}

LocalPlugin::LocalPlugin(const QString &name, const QByteArray &digest, const QString &version, bool resident)
    : name(name), digest(digest), version(version), resident(resident)
{
    if (resident)
        QFile::remove(path() + QStringLiteral(".retired"));
}

LocalPlugin &LocalPlugin::downloader()
{
    static LocalPlugin plugin(QStringLiteral("WinLookDownloader.dll"), WINLOOK_DOWNLOADER_DIGEST, QStringLiteral("1.1"), true);
    return plugin;
}

LocalPlugin &LocalPlugin::networkMeter()
{
    static LocalPlugin plugin(QStringLiteral("WinLookNetworkMeter.dll"), WINLOOK_NETWORK_DIGEST, QStringLiteral("1.0"));
    return plugin;
}

LocalPlugin &LocalPlugin::videoBookmarks()
{
    static LocalPlugin plugin(QStringLiteral("WinLookVideoBookmarks.dll"), WINLOOK_BOOKMARKS_DIGEST, QStringLiteral("1.0"));
    return plugin;
}

LocalPlugin &LocalPlugin::screenTools()
{
    static LocalPlugin plugin(QStringLiteral("WinLookScreenTools.dll"), WINLOOK_SCREEN_TOOLS_DIGEST, QStringLiteral("1.0"), true);
    return plugin;
}

LocalPlugin &LocalPlugin::peripheralBattery()
{
    static LocalPlugin plugin(QStringLiteral("WinLookPeripheralBattery.dll"), WINLOOK_PERIPHERAL_DIGEST, QStringLiteral("1.1"), true);
    return plugin;
}

LocalPlugin &LocalPlugin::desktopWidgets()
{
    static LocalPlugin plugin(QStringLiteral("WinLookDesktopWidgets.dll"), WINLOOK_WIDGETS_DIGEST, QStringLiteral("1.0"), true);
    return plugin;
}

QString LocalPlugin::path() const
{
#ifdef WINLOOK_TEST_FIXTURE
    const auto isolated = qEnvironmentVariable("WINLOOK_FIXTURE_PLUGIN_DIR");
    if (!isolated.isEmpty())
        return QDir(isolated).filePath(name);
#endif
    const auto directory = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    return QDir(directory).filePath(QStringLiteral("plugins/") + name);
}

bool LocalPlugin::installed() const
{
    const QMutexLocker lock(&mutex);
    return module ? !resident || QFile::exists(path()) : sha256(readPackage(path())) == digest;
}

bool LocalPlugin::install(const QString &source)
{
    const QMutexLocker lock(&mutex);
    const auto bytes = readPackage(source);
    if (sha256(bytes) != digest)
        return false;
    if (installed())
        return true;
    const QFileInfo target(path());
    if (!QDir().mkpath(target.absolutePath()))
        return false;
    QSaveFile file(target.absoluteFilePath());
    return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size() && file.commit();
}

bool LocalPlugin::remove()
{
    const QMutexLocker lock(&mutex);
    // Worker calls and C++ objects can still be using a verified add-on's code.
    // Retire its file and let Windows unmap the library at process exit.
    if (resident && module)
        return !QFile::exists(path()) || QFile::remove(path()) ||
            QFile::rename(path(), path() + QStringLiteral(".retired"));
    if (module && !FreeLibrary(static_cast<HMODULE>(module)))
        return false;
    module = nullptr;
    return !QFile::exists(path()) || QFile::remove(path());
}

QFunctionPointer LocalPlugin::resolve(const char *symbol)
{
    const QMutexLocker lock(&mutex);
    if (resident && module && !QFile::exists(path()))
        return nullptr;
    if (!module) {
        const auto absolute = QDir::toNativeSeparators(QFileInfo(path()).absoluteFilePath());
        // Hold the verified file open without write or delete sharing until the loader maps it.
        const auto file = CreateFileW(reinterpret_cast<LPCWSTR>(absolute.utf16()), GENERIC_READ, FILE_SHARE_READ,
            nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file == INVALID_HANDLE_VALUE)
            return nullptr;
        if (installed())
            module = LoadLibraryExW(reinterpret_cast<LPCWSTR>(absolute.utf16()), nullptr,
                LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
        CloseHandle(file);
    }
    return module ? reinterpret_cast<QFunctionPointer>(GetProcAddress(static_cast<HMODULE>(module), symbol)) : nullptr;
}
