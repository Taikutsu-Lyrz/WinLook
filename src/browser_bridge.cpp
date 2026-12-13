#include "browser_bridge.h"

#include <QDateTime>
#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSettings>
#include <QTcpSocket>
#include <QTimer>
#include <QUuid>
#include <utility>

namespace {
constexpr int requestLimit = 48 * 1024;
constexpr qint64 freshness = 12000;
const QString keySetting = QStringLiteral("Island/BrowserPairingKey");

bool videoId(const QString &value)
{
    static const QRegularExpression pattern(QStringLiteral("^[A-Za-z0-9_-]{11}$"));
    return pattern.match(value).hasMatch();
}

QString normalizedTitle(QString title)
{
    static const QRegularExpression suffix(QStringLiteral("\\s*[-–—|]\\s*YouTube(?: Music)?\\s*$"),
                                          QRegularExpression::CaseInsensitiveOption);
    return title.remove(suffix).normalized(QString::NormalizationForm_KC).simplified().toCaseFolded();
}

void sendReply(QTcpSocket *socket, QByteArray status, const QJsonObject &response = {})
{
    const auto data = QJsonDocument(response).toJson(QJsonDocument::Compact);
    socket->write("HTTP/1.1 " + status + "\r\nConnection: close\r\nContent-Type: application/json\r\n"
                  "Cache-Control: no-store\r\nContent-Length: " + QByteArray::number(data.size())
                  + "\r\n\r\n" + data);
    socket->disconnectFromHost();
}
}

BrowserBridge::BrowserBridge(QSettings &settings, quint16 port)
    : settings(settings), key(settings.value(keySetting).toString()), listenPort(port)
{
    server.setMaxPendingConnections(8);
    connect(&server, &QTcpServer::newConnection, this, &BrowserBridge::accept);
    if (!key.isEmpty())
        listen();
}

void BrowserBridge::setPluginEnabled(bool enabled)
{
    if (pluginEnabled == enabled)
        return;
    pluginEnabled = enabled;
    if (enabled) {
        if (!key.isEmpty())
            listen();
    } else {
        server.close();
        tracks.clear();
        commands.clear();
        if (bookmarkPoll)
            sendReply(bookmarkPoll, "503 Plugin Disabled");
        bookmarkPoll.clear();
        finishBookmark({}, QStringLiteral("Enable the Chrome companion first."));
    }
    emit trackUpdated();
    emit pluginAvailabilityChanged(enabled);
}

bool BrowserBridge::listen()
{
    return pluginEnabled && (server.isListening() || server.listen(QHostAddress::LocalHost, listenPort));
}

QString BrowserBridge::pairingKey()
{
    if (!listen())
        return {};
    if (key.isEmpty()) {
        QByteArray bytes;
        for (int index = 0; index < 8; ++index) {
            const auto random = QRandomGenerator::system()->generate();
            bytes.append(reinterpret_cast<const char *>(&random), sizeof(random));
        }
        key = QString::fromLatin1(bytes.toHex());
        settings.setValue(keySetting, key);
    }
    return key;
}

void BrowserBridge::accept()
{
    while (auto *socket = server.nextPendingConnection()) {
        auto *deadline = new QTimer(socket);
        deadline->setSingleShot(true);
        connect(deadline, &QTimer::timeout, socket, &QTcpSocket::abort);
        deadline->start(1800);
        connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        connect(socket, &QTcpSocket::readyRead, socket, [this, socket, deadline, data = QByteArray(), received = false]() mutable {
            if (received)
                return;
            if (!pluginEnabled) {
                sendReply(socket, "503 Plugin Disabled");
                return;
            }
            data += socket->readAll();
            if (data.size() > requestLimit) {
                sendReply(socket, "413 Payload Too Large");
                return;
            }
            const auto boundary = data.indexOf("\r\n\r\n");
            if (boundary < 0)
                return;
            const auto lines = data.left(boundary).split('\n');
            const auto route = lines.value(0).trimmed();
            const bool bookmarks = route == "POST /v1/bookmarks HTTP/1.1";
            if (!bookmarks && route != "POST /v1/player HTTP/1.1") {
                sendReply(socket, "404 Not Found");
                return;
            }
            QHash<QByteArray, QByteArray> headers;
            for (const auto &line : lines) {
                const auto separator = line.indexOf(':');
                if (separator > 0)
                    headers.insert(line.left(separator).trimmed().toLower(), line.mid(separator + 1).trimmed());
            }
            if (key.isEmpty() || headers.value("authorization") != "Bearer " + key.toLatin1()) {
                sendReply(socket, "401 Unauthorized");
                return;
            }
            bool validLength = false;
            const auto length = headers.value("content-length").toInt(&validLength);
            if (!validLength || length <= 0 || length > requestLimit) {
                sendReply(socket, "400 Bad Request");
                return;
            }
            if (data.size() < boundary + 4 + length)
                return;
            const auto body = QJsonDocument::fromJson(data.mid(boundary + 4, length));
            if (!body.isObject()) {
                sendReply(socket, "400 Bad Request");
                return;
            }
            received = true;
            if (bookmarks) {
                deadline->stop();
                bookmarkExchange(socket, body.object());
            } else {
                sendReply(socket, "200 OK", snapshot(body.object()));
            }
        });
    }
}

void BrowserBridge::setBookmarksEnabled(bool enabled)
{
    bookmarksEnabled = enabled;
    if (!enabled) {
        if (bookmarkPoll)
            sendReply(bookmarkPoll, "200 OK");
        bookmarkPoll.clear();
        finishBookmark({}, QStringLiteral("Video Bookmarks is disabled."));
    }
}

void BrowserBridge::requestBookmark(QJsonObject command, BookmarkReply reply)
{
    if (!pluginEnabled || !bookmarksEnabled || key.isEmpty() || !listen()) {
        reply({{QStringLiteral("notDispatched"), true}}, QStringLiteral("Enable and pair the Chrome companion first."));
        return;
    }
    if (bookmarkReply) {
        reply({}, QStringLiteral("A video bookmark action is already running."));
        return;
    }
    const auto id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    command.insert(QStringLiteral("request"), id);
    bookmarkRequestId = id;
    bookmarkCommand = command;
    bookmarkReply = std::move(reply);
    dispatchBookmark();
    const auto unavailable = QStringLiteral("Open WinLook Companion in Chrome and check its pairing status.");
    QTimer::singleShot(6500, this, [this, id, unavailable] {
        if (bookmarkRequestId == id && !bookmarkCommand.isEmpty())
            finishBookmark({{QStringLiteral("notDispatched"), true}}, unavailable);
    });
    QTimer::singleShot(command.value(QStringLiteral("action")).toString() == QStringLiteral("open") ? 19000 : 8000, this, [this, id, unavailable] {
        if (bookmarkRequestId == id)
            finishBookmark({}, unavailable);
    });
}

void BrowserBridge::bookmarkExchange(QTcpSocket *socket, const QJsonObject &body)
{
    const auto type = body.value(QStringLiteral("type")).toString();
    if (type == QStringLiteral("probe")) {
        sendReply(socket, "200 OK", {{QStringLiteral("connected"), true}, {QStringLiteral("enabled"), bookmarksEnabled}});
        return;
    }
    if (!bookmarksEnabled) {
        sendReply(socket, "200 OK");
        return;
    }
    if (type == QStringLiteral("result")) {
        sendReply(socket, "200 OK");
        if (!bookmarkRequestId.isEmpty() && body.value(QStringLiteral("request")).toString() == bookmarkRequestId)
            finishBookmark(body.value(QStringLiteral("result")).toObject());
        return;
    }
    if (type != QStringLiteral("poll")) {
        sendReply(socket, "400 Bad Request");
        return;
    }
    if (bookmarkPoll)
        sendReply(bookmarkPoll, "200 OK");
    bookmarkPoll = socket;
    connect(socket, &QTcpSocket::disconnected, this, [this, socket] {
        if (bookmarkPoll == socket)
            bookmarkPoll.clear();
    });
    QTimer::singleShot(12000, socket, [this, socket] {
        if (bookmarkPoll == socket) {
            bookmarkPoll.clear();
            sendReply(socket, "200 OK", {{QStringLiteral("enabled"), true}});
        }
    });
    dispatchBookmark();
}

void BrowserBridge::dispatchBookmark()
{
    if (!bookmarkPoll || bookmarkCommand.isEmpty())
        return;
    const auto socket = bookmarkPoll;
    bookmarkPoll.clear();
    sendReply(socket, "200 OK", std::exchange(bookmarkCommand, QJsonObject{}));
}

void BrowserBridge::finishBookmark(QJsonObject result, const QString &error)
{
    bookmarkCommand = {};
    bookmarkRequestId.clear();
    if (auto callback = std::exchange(bookmarkReply, BookmarkReply{}))
        callback(std::move(result), error);
}

QJsonObject BrowserBridge::snapshot(const QJsonObject &body)
{
    BrowserTrack track;
    track.tab = body.value(QStringLiteral("tab")).toString().left(80);
    track.id = body.value(QStringLiteral("id")).toString();
    track.title = body.value(QStringLiteral("title")).toString().trimmed().left(200);
    track.provider = body.value(QStringLiteral("provider")).toString();
    track.songTitle = body.value(QStringLiteral("songTitle")).toString().simplified().left(200);
    track.artist = body.value(QStringLiteral("artist")).toString().simplified().left(200);
    track.album = body.value(QStringLiteral("album")).toString().simplified().left(200);
    track.playing = body.value(QStringLiteral("playing")).toBool();
    track.canSetPlaying = body.value(QStringLiteral("canSetPlaying")).toBool();
    const auto videoDuration = body.value(QStringLiteral("durationMs")).toInteger();
    if (videoDuration > 0 && videoDuration <= 24 * 60 * 60 * 1000) {
        track.duration = videoDuration;
        track.position = qBound<qint64>(0, body.value(QStringLiteral("positionMs")).toInteger(), track.duration);
    }
    const auto favorite = body.value(QStringLiteral("favorite"));
    if (favorite.isBool())
        track.favorite = favorite.toBool() ? 1 : 0;
    const auto shuffle = body.value(QStringLiteral("shuffle"));
    if (shuffle.isBool())
        track.shuffle = shuffle.toBool() ? 1 : 0;
    const auto repeat = body.value(QStringLiteral("repeatMode")).toInt(-1);
    if (repeat >= 0 && repeat <= 2)
        track.repeatMode = repeat;
    track.seek = body.value(QStringLiteral("seek")).toBool();
    track.next = body.value(QStringLiteral("next")).toBool();
    track.previous = body.value(QStringLiteral("previous")).toBool();
    if (track.tab.isEmpty() || !videoId(track.id) || track.title.isEmpty()
        || (track.provider != QStringLiteral("YouTube") && track.provider != QStringLiteral("YouTube Music")))
        return {};
    for (const auto &entry : body.value(QStringLiteral("queue")).toArray()) {
        const auto item = entry.toObject();
        const auto id = item.value(QStringLiteral("id")).toString();
        const auto title = item.value(QStringLiteral("title")).toString().trimmed().left(200);
        if (videoId(id) && !title.isEmpty() && id != track.id)
            track.queue.append({id, title});
        if (track.queue.size() >= 30)
            break;
    }
    track.seen = QDateTime::currentMSecsSinceEpoch();
    for (auto it = tracks.begin(); it != tracks.end();) {
        if (track.seen - it->seen > freshness)
            it = tracks.erase(it);
        else
            ++it;
    }
    for (auto it = commands.begin(); it != commands.end();) {
        while (!it->isEmpty() && it->head().until < track.seen)
            it->dequeue();
        if (it->isEmpty())
            it = commands.erase(it);
        else
            ++it;
    }
    const auto prior = tracks.constFind(track.tab);
    const auto waveform = body.value(QStringLiteral("waveform")).toObject();
    const auto samples = waveform.value(QStringLiteral("peaks")).toArray();
    const auto duration = waveform.value(QStringLiteral("duration")).toInteger();
    if (samples.size() == 240 && duration > 0 && duration <= 12 * 60 * 1000) {
        bool valid = true;
        for (const auto &sample : samples) {
            const int peak = sample.toInt(-1);
            if (peak < 0 || peak > 255) {
                valid = false;
                break;
            }
            track.waveform.append(float(peak) / 255.0f);
        }
        if (valid)
            track.waveformDuration = duration;
        else
            track.waveform.clear();
    }
    if (track.waveform.isEmpty() && prior != tracks.cend() && prior->id == track.id) {
        track.waveform = prior->waveform;
        track.waveformDuration = prior->waveformDuration;
    }
    const bool changed = prior == tracks.cend() || prior->id != track.id || prior->title != track.title
        || prior->provider != track.provider || prior->songTitle != track.songTitle || prior->artist != track.artist
        || prior->album != track.album || prior->queue != track.queue || prior->favorite != track.favorite
        || prior->playing != track.playing || prior->canSetPlaying != track.canSetPlaying
        || prior->shuffle != track.shuffle || prior->repeatMode != track.repeatMode
        || prior->seek != track.seek || prior->previous != track.previous || prior->next != track.next || prior->waveform != track.waveform
        || prior->waveformDuration != track.waveformDuration || prior->duration != track.duration
        || prior->position != track.position;
    if (tracks.size() < 32 || tracks.contains(track.tab))
        tracks.insert(track.tab, track);
    if (body.value(QStringLiteral("commandFailed")).toBool())
        emit commandFailed(QStringLiteral("The YouTube tab could not apply that action."));
    if (changed)
        emit trackUpdated();
    if (auto pending = commands.find(track.tab); pending != commands.end()) {
        while (!pending->isEmpty()) {
            const auto command = pending->dequeue().value;
            if (command.value(QStringLiteral("track")).toString() == track.id)
                return command;
        }
    }
    return {};
}

BrowserTrack BrowserBridge::matching(const Playback &playback) const
{
    if (!pluginEnabled)
        return {};
    const auto browser = playback.sourceId.toLower() + u' ' + playback.source.toLower();
    if (!browser.contains(QStringLiteral("chrome")))
        return {};
    const auto target = normalizedTitle(playback.title);
    const auto now = QDateTime::currentMSecsSinceEpoch();
    BrowserTrack best;
    bool ambiguous = false;
    for (const auto &track : tracks) {
        if (now - track.seen > freshness || normalizedTitle(track.title) != target)
            continue;
        if (best.tab.isEmpty() || (track.playing && !best.playing)) {
            best = track;
            ambiguous = false;
        } else if (track.playing == best.playing) {
            ambiguous |= track.id != best.id;
            if (track.seen > best.seen)
                best = track;
        }
    }
    return ambiguous ? BrowserTrack{} : best;
}

Playback BrowserBridge::playbackForLyrics(Playback playback) const
{
    const auto track = matching(playback);
    if (track.id.isEmpty())
        return playback;
    if (!track.songTitle.isEmpty())
        playback.title = track.songTitle;
    if (!track.artist.isEmpty())
        playback.artist = track.artist;
    if (!track.album.isEmpty())
        playback.album = track.album;
    playback.source = track.provider;
    return playback;
}

void BrowserBridge::enqueue(const BrowserTrack &track, QJsonObject command)
{
    if (track.tab.isEmpty())
        return;
    command.insert(QStringLiteral("track"), track.id);
    auto &pending = commands[track.tab];
    if (pending.size() >= 5)
        pending.dequeue();
    pending.enqueue({command, QDateTime::currentMSecsSinceEpoch() + 5500});
}

void BrowserBridge::favorite(const BrowserTrack &track, bool enabled)
{
    enqueue(track, {{QStringLiteral("action"), QStringLiteral("favorite")}, {QStringLiteral("enabled"), enabled}});
}

void BrowserBridge::play(const BrowserTrack &track, const QString &id)
{
    if (videoId(id))
        enqueue(track, {{QStringLiteral("action"), QStringLiteral("play")}, {QStringLiteral("id"), id}});
}

void BrowserBridge::control(const BrowserTrack &track, MediaCommand command)
{
    if (command == MediaCommand::Toggle && track.canSetPlaying) {
        enqueue(track, {{QStringLiteral("action"), QStringLiteral("set-playing")},
                        {QStringLiteral("playing"), !track.playing}});
        return;
    }
    QString action;
    if (command == MediaCommand::Next && track.next)
        action = QStringLiteral("next");
    else if (command == MediaCommand::Previous)
        action = QStringLiteral("previous");
    else if (command == MediaCommand::Shuffle)
        action = QStringLiteral("shuffle");
    else if (command == MediaCommand::Repeat)
        action = QStringLiteral("repeat");
    if (!action.isEmpty())
        enqueue(track, {{QStringLiteral("action"), action}});
}
