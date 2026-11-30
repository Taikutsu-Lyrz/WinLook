#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>
#include <functional>

class QSettings;

struct ReleaseUpdate {
    QString version;
    QUrl page;
    QUrl installer;
    QByteArray sha256;
    qint64 bytes = 0;
    QString notes;
};

enum class UpdateCheckResult { Unavailable, Current, Available };

class ReleaseUpdates : public QObject {
    Q_OBJECT
public:
    explicit ReleaseUpdates(QSettings &settings);
    bool configured() const;
    bool automaticChecksEnabled() const;
    void setAutomaticChecksEnabled(bool enabled);
    bool startupCheckEnabled() const;
    void setStartupCheckEnabled(bool enabled);
    void check(bool userInitiated);
    void loadInstalledNotes(const QString &version, std::function<void(QString)> received);

signals:
    void resultReady(UpdateCheckResult result, const ReleaseUpdate &release, bool userInitiated);

private:
    void checkAutomatically();
    void fetchRelease(const QUrl &endpoint, std::function<void(QByteArray)> received);
    void report(UpdateCheckResult result, const ReleaseUpdate &release = {});

    QSettings &settings;
    QNetworkAccessManager network;
    QTimer nextCheck;
    bool requestPending = false;
    bool userRequestedResult = false;
    QString notifiedVersion;
};
