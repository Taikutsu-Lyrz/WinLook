#pragma once

#include <QByteArray>
#include <QObject>
#include <QUrl>
#include <functional>

struct ReleaseUpdate;
class QNetworkAccessManager;

class UpdateInstaller final : public QObject {
public:
    using Status = std::function<void(const QString &, bool)>;
    using Prepare = std::function<void(std::function<void(QString)>)>;

    UpdateInstaller(QObject *parent, Status status, Prepare prepare);
    bool canInstall(const ReleaseUpdate &release, bool allowUnsigned = false) const;
    void install(const ReleaseUpdate &release, bool allowUnsigned = false);

private:
    QNetworkAccessManager *network;
    Status status;
    Prepare prepare;
    QByteArray signer;
    bool busy = false;
};
