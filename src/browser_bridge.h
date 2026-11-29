#pragma once

#include "native_windows.h"

#include <QHash>
#include <QJsonObject>
#include <QQueue>
#include <QTcpServer>

class QSettings;

struct BrowserQueueItem {
    QString id;
    QString title;
    bool operator==(const BrowserQueueItem &) const = default;
};

struct BrowserTrack {
    QString tab;
    QString id;
    QString title;
    QString provider;
    QString songTitle;
    QString artist;
    QString album;
    QVector<BrowserQueueItem> queue;
    QVector<float> waveform;
    qint64 waveformDuration = 0;
    qint64 duration = 0;
    qint64 position = 0;
    int favorite = -1;
    int shuffle = -1;
    int repeatMode = -1;
    bool seek = false;
    bool previous = false;
    bool playing = false;
    qint64 seen = 0;
};

class BrowserBridge : public QObject {
    Q_OBJECT
public:
    explicit BrowserBridge(QSettings &settings);
    void setPluginEnabled(bool enabled);
    bool isPluginEnabled() const { return pluginEnabled; }
    QString pairingKey();
    BrowserTrack matching(const Playback &playback) const;
    Playback playbackForLyrics(Playback playback) const;
    void favorite(const BrowserTrack &track, bool enabled);
    void play(const BrowserTrack &track, const QString &id);
    void control(const BrowserTrack &track, MediaCommand command);
signals:
    void trackUpdated();
    void pluginAvailabilityChanged(bool enabled);
    void commandFailed(const QString &message);
public:
    struct Pending {
        QJsonObject value;
        qint64 until = 0;
    };
    QJsonObject snapshot(const QJsonObject &body);
    void accept();
    bool listen();
    void enqueue(const BrowserTrack &track, QJsonObject command);

    QSettings &settings;
    QTcpServer server;
    QString key;
    bool pluginEnabled = true;
    QHash<QString, BrowserTrack> tracks;
    QHash<QString, QQueue<Pending>> commands;
};
