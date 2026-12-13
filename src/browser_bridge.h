#pragma once

#include "native_windows.h"

#include <QHash>
#include <QJsonObject>
#include <QQueue>
#include <QPointer>
#include <QTcpServer>
#include <functional>

class QSettings;
class QTcpSocket;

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
    bool next = false;
    bool canSetPlaying = false;
    bool playing = false;
    qint64 seen = 0;
};

class BrowserBridge : public QObject {
    Q_OBJECT
public:
    explicit BrowserBridge(QSettings &settings, quint16 listenPort = 47381);
    void setPluginEnabled(bool enabled);
    bool isPluginEnabled() const { return pluginEnabled; }
    QString pairingKey();
    BrowserTrack matching(const Playback &playback) const;
    Playback playbackForLyrics(Playback playback) const;
    void favorite(const BrowserTrack &track, bool enabled);
    void play(const BrowserTrack &track, const QString &id);
    void control(const BrowserTrack &track, MediaCommand command);
    using BookmarkReply = std::function<void(QJsonObject, QString)>;
    void setBookmarksEnabled(bool enabled);
    void requestBookmark(QJsonObject command, BookmarkReply reply);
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

private:
    void bookmarkExchange(QTcpSocket *socket, const QJsonObject &body);
    void dispatchBookmark();
    void finishBookmark(QJsonObject result, const QString &error = {});

    bool bookmarksEnabled = false;
    QPointer<QTcpSocket> bookmarkPoll;
    QJsonObject bookmarkCommand;
    BookmarkReply bookmarkReply;
    QString bookmarkRequestId;
    quint16 listenPort;
};
