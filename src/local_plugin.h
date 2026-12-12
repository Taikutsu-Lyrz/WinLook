#pragma once

#include <QLibrary>
#include <QMutex>

class LocalPlugin {
public:
    static LocalPlugin &downloader();
    static LocalPlugin &networkMeter();
    static LocalPlugin &videoBookmarks();
    static LocalPlugin &screenTools();
    static LocalPlugin &peripheralBattery();
    static LocalPlugin &desktopWidgets();

    QString path() const;
    QString fileName() const { return name; }
    bool matchesChecksum(const QByteArray &checksum) const { return checksum == digest; }
    bool installed() const;
    bool install(const QString &source);
    bool remove();
    QFunctionPointer resolve(const char *symbol);

private:
    LocalPlugin(const QString &name, const QByteArray &digest, bool resident = false);
    const QString name;
    const QByteArray digest;
    const bool resident;
    mutable QRecursiveMutex mutex;
    void *module = nullptr;
};
