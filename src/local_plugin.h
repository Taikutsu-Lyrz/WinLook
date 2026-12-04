#pragma once

#include <QLibrary>

class LocalPlugin {
public:
    static LocalPlugin &networkMeter();
    static LocalPlugin &videoBookmarks();

    QString path() const;
    QString fileName() const { return name; }
    bool matchesChecksum(const QByteArray &checksum) const { return checksum == digest; }
    bool installed() const;
    bool install(const QString &source);
    bool remove();
    QFunctionPointer resolve(const char *symbol);

private:
    LocalPlugin(const QString &name, const QByteArray &digest);
    const QString name;
    const QByteArray digest;
    void *module = nullptr;
};
