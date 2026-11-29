#pragma once

#include <QByteArray>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

class QSettings;

struct ReleaseUpdate {
    QString version;
    QUrl page;
    QUrl installer;
    QByteArray sha256;
    qint64 bytes = 0;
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

signals:
    void resultReady(UpdateCheckResult result, const ReleaseUpdate &release, bool userInitiated);

private:
    void checkAutomatically();
    void report(UpdateCheckResult result, const ReleaseUpdate &release = {});

    QSettings &settings;
    QNetworkAccessManager network;
    QTimer nextCheck;
    bool requestPending = false;
    bool userRequestedResult = false;
    QString notifiedVersion;
};
