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

    UpdateInstaller(QObject *parent, Status status);
    bool canInstall(const ReleaseUpdate &release, bool allowUnsigned = false) const;
    void install(const ReleaseUpdate &release, bool allowUnsigned = false);

private:
    QNetworkAccessManager *network;
    Status status;
    QByteArray signer;
    bool busy = false;
};
