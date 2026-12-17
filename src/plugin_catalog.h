#pragma once

#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTemporaryDir>
#include <functional>
#include <memory>

struct PluginEntry
{
    QString id, name, description, version, asset, release;
    QByteArray checksum;
    qint64 size = 0;
    QString winlookVersion;
    QString compatibilityIssue;
};

class PluginCatalog final : public QObject
{
public:
    explicit PluginCatalog(QObject *parent = nullptr) : QObject(parent) {}

    const QList<PluginEntry> &entries() const { return available; }
    const QString &error() const { return lastError; }
    bool loading() const { return refreshing; }
    bool downloading() const { return downloadingArchive; }
    static QList<PluginEntry> parsePlugins(const QByteArray &manifest, const QString &tag,
                                          const QHash<QString, qint64> &assets);
    void refresh();
    void download(const PluginEntry &plugin, std::function<void(QString path, QString error)> finished,
                  std::function<void(int percent)> progress = {});
    std::function<void()> changed;

private:
    using Response = std::function<void(QByteArray, QString)>;
    void fetch(const QUrl &url, qint64 limit, Response reply);
    void finishRefresh(QList<PluginEntry> entries, QString error = {});

    QList<PluginEntry> available;
    QString lastError;
    QNetworkAccessManager network;
    std::unique_ptr<QTemporaryDir> downloadFolder;
    bool refreshing = false;
    bool downloadingArchive = false;
};
