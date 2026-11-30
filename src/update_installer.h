#pragma once

#include <QByteArray>
#include <QObject>
#include <QPointer>
#include <QUrl>
#include <functional>

struct ReleaseUpdate;
class QNetworkAccessManager;
class QNetworkReply;

class UpdateInstaller final : public QObject {
public:
    using Status = std::function<void(const QString &, bool)>;
    using Prepare = std::function<void(std::function<void(QString)>)>;
    using Progress = std::function<void(int)>;

    UpdateInstaller(QObject *parent, Status status, Prepare prepare, Progress progress = {});
    bool canInstall(const ReleaseUpdate &release, bool allowUnsigned = false) const;
    void install(const ReleaseUpdate &release, bool allowUnsigned = false);
    bool downloading() const;
    void cancelDownload();

private:
    QNetworkAccessManager *network;
    Status status;
    Prepare prepare;
    Progress progress;
    QPointer<QNetworkReply> activeDownload;
    bool canceled = false;
    QByteArray signer;
    bool busy = false;
};
