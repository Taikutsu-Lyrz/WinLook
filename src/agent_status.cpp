#include "agent_status.h"

#include <QDir>
#include <QDirIterator>
#include <QCryptographicHash>
#include <QUuid>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>

namespace {
QString rolloutKey(const QString &name)
{
    static const QRegularExpression pattern(QStringLiteral(
        "^rollout-\\d{4}-\\d\\d-\\d\\dT\\d\\d-\\d\\d-\\d\\d-([a-f0-9]{8}(?:-[a-f0-9]{4}){3}-[a-f0-9]{12})(?:_[a-f0-9-]+)?\\.jsonl$"));
    const auto match = pattern.match(name);
    if (!match.hasMatch()) return {};
    return QString::fromLatin1(QCryptographicHash::hash(
        QByteArray("Codex\0", 6) + match.captured(1).toLatin1(), QCryptographicHash::Sha256).toHex());
}

struct TerminalRecord {
    QString state;
    qint64 at = 0;
};

TerminalRecord codexTerminal(const QString &path, qint64 started)
{
    if (path.isEmpty() || started <= 0) return {};
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) return {};
    constexpr qint64 maximum = 768 * 1024;
    const auto offset = qMax<qint64>(0, file.size() - maximum);
    if (!file.seek(offset)) return {};
    auto data = file.read(maximum);
    if (offset > 0) {
        const auto first = data.indexOf('\n');
        if (first < 0) return {};
        data.remove(0, first + 1);
    }
    TerminalRecord terminal;
    qsizetype from = 0;
    while (from < data.size()) {
        const auto end = data.indexOf('\n', from);
        if (end < 0) break;  // the app-server may still be appending this line
        const auto line = data.mid(from, end - from);
        from = end + 1;
        // Never interpret user messages, assistant responses, or command output as status.
        if (!line.contains("\"event_msg\"") ||
            !(line.contains("\"task_started\"") || line.contains("\"task_complete\"") || line.contains("\"turn_aborted\"")))
            continue;
        const auto row = QJsonDocument::fromJson(line).object();
        if (row.value("type").toString() != "event_msg") continue;
        const auto payload = row.value("payload").toObject();
        const auto type = payload.value("type").toString();
        const auto date = QDateTime::fromString(row.value("timestamp").toString(), Qt::ISODateWithMs);
        if (!date.isValid()) continue;
        const auto when = date.toMSecsSinceEpoch();
        if (type == "task_started") {
            terminal = {};
            continue;
        }
        if (when < started) continue;
        if (type == "turn_aborted") {
            terminal = {QStringLiteral("interrupted"), when};
            continue;
        }
        if (type != "task_complete") continue;
        const auto error = payload.value("error").toObject();
        if (error.isEmpty()) {
            if (terminal.state != "interrupted")
                terminal = {QStringLiteral("done"), when};
            continue;
        }
        const auto code = error.value("codex_error_info").toString();
        terminal = {code == "usage_limit_exceeded" ? QStringLiteral("usage_limit") : QStringLiteral("error"), when};
    }
    return terminal;
}
}

AgentStatus::AgentStatus(QObject *parent) : QObject(parent)
{
    hooks.setSocketOptions(QLocalServer::UserAccessOption);
    connect(&hooks, &QLocalServer::newConnection, this, [this] {
        while (auto *socket = hooks.nextPendingConnection()) {
            socket->setReadBufferSize(16384);
            connect(socket, &QLocalSocket::disconnected, this, [this, socket] {
                socket->deleteLater();
                if (requests.remove(socket)) debounce.start();
            });
            QTimer::singleShot(16000, socket, [socket] { socket->abort(); });
            const auto receive = [this, socket] {
                if (requests.contains(socket) || !socket->canReadLine()) return;
                const auto body = QJsonDocument::fromJson(socket->readLine()).object();
                AgentSession request;
                request.client = body.value("client").toString();
                request.detail = body.value("detail").toString();
                if (!enabled || !hookReplies || requests.size() >= 6 ||
                    (request.client != "Codex" && request.client != "Claude Code") ||
                    request.detail.isEmpty() || request.detail.size() > 2000) {
                    socket->abort();
                    return;
                }
                request.key = request.token = QUuid::createUuid().toString(QUuid::Id128);
                request.state = QStringLiteral("approval");
                request.updated = QDateTime::currentDateTimeUtc();
                request.project = body.value("project").toString().simplified().left(100);
                requests.insert(socket, request);
                debounce.start();
            };
            connect(socket, &QLocalSocket::readyRead, this, receive);
            receive();
        }
    });
    debounce.setSingleShot(true);
    debounce.setInterval(60);
    expiry.setSingleShot(true);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this] { debounce.start(); });
    connect(&debounce, &QTimer::timeout, this, [this] { refresh(); });
    connect(&expiry, &QTimer::timeout, this, [this] { refresh(); });
}

AgentStatus::~AgentStatus()
{
    changed = {};
    if (hooks.isListening()) {
        hooks.close();
        QFile::remove(folder() + QStringLiteral("/permissions.pipe"));
    }
    for (auto *socket : hooks.findChildren<QLocalSocket *>())
        socket->disconnect(this);
}

QString AgentStatus::folder()
{
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    return local.isEmpty() ? QString() : QDir(local).filePath(QStringLiteral("WinLook/AgentStatus"));
}

QString AgentStatus::label(const QString &state)
{
    if (state == QStringLiteral("approval")) return QStringLiteral("Permission needed");
    if (state == QStringLiteral("question")) return QStringLiteral("Waiting for your answer");
    if (state == QStringLiteral("working")) return QStringLiteral("Working");
    if (state == QStringLiteral("done")) return QStringLiteral("Finished");
    if (state == QStringLiteral("interrupted")) return QStringLiteral("Interrupted");
    if (state == QStringLiteral("error")) return QStringLiteral("Needs attention");
    if (state == QStringLiteral("usage_limit")) return QStringLiteral("Usage limit hit");
    return {};
}

void AgentStatus::setEnabled(bool value)
{
    if (enabled == value)
        return;
    enabled = value;
    const auto path = folder();
    if (enabled && !path.isEmpty() && QDir().mkpath(path + QStringLiteral("/replies")))
        watcher.addPath(path);
    listenForHooks();
    if (!enabled) {
        debounce.stop();
        expiry.stop();
        if (!watcher.directories().isEmpty())
            watcher.removePaths(watcher.directories());
    }
    refresh();
}

void AgentStatus::enableHookReplies(bool value)
{
    hookReplies = value;
    listenForHooks();
}

void AgentStatus::listenForHooks()
{
    if (folder().isEmpty()) return;
    const auto endpoint = folder() + QStringLiteral("/permissions.pipe");
    if (!enabled || !hookReplies) {
        if (hooks.isListening()) {
            hooks.close();
            QFile::remove(endpoint);
            for (auto *socket : requests.keys()) socket->abort();
            requests.clear();
            refresh();
        }
        return;
    }
    if (hooks.isListening()) return;
    const auto name = QStringLiteral("WinLook-") + QUuid::createUuid().toString(QUuid::Id128);
    if (!hooks.listen(name)) return;
    QSaveFile file(endpoint);
    if (!file.open(QIODevice::WriteOnly) || file.write(name.toLatin1()) != name.size() || !file.commit())
        hooks.close();
}

void AgentStatus::refresh()
{
    QList<AgentSession> next;
    const auto now = QDateTime::currentDateTimeUtc();
    qint64 nextExpiry = 0;
    if (enabled && !folder().isEmpty()) {
        static const QRegularExpression key(QStringLiteral("^[a-f0-9]{64}$"));
        static const QRegularExpression token(QStringLiteral("^[a-f0-9]{32}$"));
        const auto files = QDir(folder()).entryInfoList({QStringLiteral("*.json")},
            QDir::Files | QDir::NoSymLinks, QDir::Time);
        const auto selectedFiles = files.first(qMin<qsizetype>(80, files.size()));
        const auto codexHome = qEnvironmentVariable("CODEX_HOME", QDir::homePath() + QStringLiteral("/.codex"));
        const auto codexRoot = QFileInfo(QDir(codexHome).filePath(QStringLiteral("sessions"))).canonicalFilePath();
        for (const auto &info : selectedFiles) {
            if (!key.match(info.completeBaseName()).hasMatch() || info.size() > 32768)
                continue;
            QFile file(info.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const auto object = QJsonDocument::fromJson(file.read(32768)).object();
            const auto client = object.value(QStringLiteral("client")).toString();
            auto state = object.value(QStringLiteral("state")).toString();
            if ((client != QStringLiteral("Codex") && client != QStringLiteral("Claude Code") &&
                 client != QStringLiteral("OpenCode") && client != QStringLiteral("Cursor") &&
                 client != QStringLiteral("DeepSeek Harness")) ||
                label(state).isEmpty())
                continue;
            const auto modified = info.lastModified();
            const bool openCode = client == QStringLiteral("OpenCode");
            auto finished = object.value(QStringLiteral("finished")).toInteger();
            const auto started = object.value(QStringLiteral("started")).toInteger();
            if (client == "Codex" && (state == "working" || state == "done" || state == "interrupted" || state == "error") &&
                started > 0 && !codexRoot.isEmpty() && modified.secsTo(now) < 8 * 60 * 60) {
                const auto matchKey = info.completeBaseName();
                const QFileInfo hint(object.value("transcript").toString());
                const auto resolved = hint.canonicalFilePath();
                if (hint.isFile() && rolloutKey(hint.fileName()) == matchKey &&
                    QDir::fromNativeSeparators(resolved).startsWith(QDir::fromNativeSeparators(codexRoot) + u'/', Qt::CaseInsensitive))
                    codexRollouts.insert(matchKey, resolved);
                if (!codexRollouts.contains(matchKey) && now.toMSecsSinceEpoch() - lastRolloutScan >= 30000) {
                    // Older installed hooks may not publish a path. Search once, then use only matching paths.
                    lastRolloutScan = now.toMSecsSinceEpoch();
                    QDirIterator it(codexRoot, {QStringLiteral("rollout-*.jsonl")},
                        QDir::Files | QDir::NoSymLinks, QDirIterator::Subdirectories);
                    codexRollouts.clear();
                    for (int searched = 0; searched < 4000 && it.hasNext(); ++searched) {
                        it.next();
                        const auto key = rolloutKey(it.fileName());
                        if (key.isEmpty() || it.fileInfo().lastModified().secsTo(now) >= 8 * 60 * 60) continue;
                        const auto previous = codexRollouts.value(key);
                        if (previous.isEmpty() || QFileInfo(previous).lastModified() < it.fileInfo().lastModified())
                            codexRollouts.insert(key, it.filePath());
                    }
                }
                const auto path = codexRollouts.value(matchKey);
                if (state == "working")
                    nextExpiry = nextExpiry ? qMin<qint64>(nextExpiry, 2500) : 2500;
                if (!path.isEmpty()) {
                    const QFileInfo rollout(path);
                    auto &result = codexChecks[matchKey];
                    if (result.path != path || result.started != started || result.size != rollout.size() ||
                        result.modified != rollout.lastModified()) {
                        const auto observed = codexTerminal(path, started);
                        result = {path, observed.state, rollout.lastModified(), rollout.size(), started, observed.at};
                    }
                    if (result.finished > 0) {
                        state = result.state;
                        finished = result.finished;
                    }
                    if (codexChecks.size() > 120)
                        codexChecks.clear();
                }
            }
            const bool completed = state == QStringLiteral("done");
            const bool ended = completed || state == "interrupted" || state == "error" || state == "usage_limit";
            const auto lifetime = state == "usage_limit" ? 60 * 60 * 1000
                : ended ? 10000 : 8 * 60 * 60 * 1000;
            const auto modifiedAge = modified.msecsTo(now);
            const auto age = ended && finished > 0
                ? qMax(modifiedAge, now.toMSecsSinceEpoch() - finished) : modifiedAge;
            if (age < -10000 || age >= lifetime)
                continue;
            const auto expires = lifetime - age;
            nextExpiry = nextExpiry ? qMin(nextExpiry, expires) : expires;
            const auto terminalAge = finished > 0 ? now.toMSecsSinceEpoch() - finished : modifiedAge;
            if (state == "usage_limit" && terminalAge < 10000)
                nextExpiry = qMin<qint64>(nextExpiry, 10000 - terminalAge);
            const auto project = object.value(QStringLiteral("project")).toString().simplified().left(100);
            const auto request = object.value(QStringLiteral("token")).toString();
            const bool canReply = openCode && token.match(request).hasMatch() &&
                (state == QStringLiteral("question") || state == QStringLiteral("approval"));
            const bool deepSeek = client == QStringLiteral("DeepSeek Harness");
            const bool codex = client == QStringLiteral("Codex");
            const bool cursor = client == QStringLiteral("Cursor");
            const bool hasChatDetails = codex || openCode || deepSeek || cursor;
            auto title = hasChatDetails ? object.value(QStringLiteral("title")).toString().simplified().left(120) : QString();
            static const QRegularExpression defaultOpenCodeTitle(
                QStringLiteral("^(New session|Child session) - \\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}(?:\\.\\d+)?Z$"));
            if (openCode) {
                const auto match = defaultOpenCodeTitle.match(title);
                if (match.hasMatch())
                    title = match.captured(1);
            }
            next.append({info.completeBaseName(), client, project, state, canReply ? request : QString(),
                openCode && state == "approval" ? object.value(QStringLiteral("detail")).toString().left(2000) : QString(),
                canReply ? object.value(QStringLiteral("questions")).toArray() : QJsonArray(),
                modified, canReply && object.value(QStringLiteral("replyFailed")).toBool(),
                title, hasChatDetails && completed ? object.value(QStringLiteral("preview")).toString().left(720) : QString(),
                hasChatDetails ? object.value(QStringLiteral("started")).toInteger() : 0,
                hasChatDetails ? finished : 0,
                quint32(qBound<qint64>(0, object.value(QStringLiteral("processId")).toInteger(), UINT32_MAX)),
                object.value(QStringLiteral("windowsTerminal")).toBool(),
                (deepSeek || codex || cursor) && state == QStringLiteral("working")
                    ? object.value(QStringLiteral("activity")).toString().simplified().left(80) : QString(),
                canReply && state == "approval" ? object.value("alwaysScope").toString() : QString()});
        }
        for (const auto &request : std::as_const(requests)) next.append(request);
        const auto priority = [&](const AgentSession &session) {
            if (session.state == QStringLiteral("approval") && !session.token.isEmpty()) return -1;
            if (session.state == QStringLiteral("approval") || session.state == QStringLiteral("question"))
                return 0;
            if (session.state == "usage_limit") {
                const auto at = session.finished > 0 ? session.finished : session.updated.toMSecsSinceEpoch();
                return now.toMSecsSinceEpoch() - at < 10000 ? 1 : 3;
            }
            return session.state == "error" ? 1 : session.state == "working" ? 2 : 4;
        };
        std::stable_sort(next.begin(), next.end(), [&](const AgentSession &a, const AgentSession &b) {
            return priority(a) < priority(b);
        });
    }
    if (nextExpiry)
        expiry.start(int(nextExpiry));
    if (next != active) {
        active = std::move(next);
        if (changed)
            changed();
    }
}

bool AgentStatus::sendReply(const AgentSession &session, const QString &decision, const QJsonArray &answers)
{
    if (!enabled || session.token.isEmpty())
        return false;
    refresh();
    const auto live = std::find_if(active.cbegin(), active.cend(), [&](const AgentSession &item) {
        return item.key == session.key && item.token == session.token && item.state == session.state;
    });
    if (live == active.cend() || live->detail != session.detail || live->alwaysScope != session.alwaysScope ||
        live->client != session.client || live->questions != session.questions)
        return false;
    if (session.client != "OpenCode") {
        if (!hookReplies || (decision != "once" && decision != "reject")) return false;
        auto *socket = requests.key(session);
        if (!socket || socket->state() != QLocalSocket::ConnectedState) return false;
        requests.remove(socket);
        const auto reply = decision.toLatin1() + '\n';
        const bool sent = socket->write(reply) == reply.size();
        socket->disconnectFromServer();
        debounce.start();
        return sent;
    }
    if (session.state == "approval") {
        if (session.detail.trimmed().isEmpty() || (decision != "once" && decision != "reject" &&
            !(decision == "always" && !session.alwaysScope.isEmpty()))) return false;
    } else if (decision != "answer") return false;
    const auto path = folder() + QStringLiteral("/replies/") + session.token + QStringLiteral(".json");
    if (QFile::exists(path))
        return false;
    QSaveFile output(path);
    const auto bytes = QJsonDocument(QJsonObject{{QStringLiteral("token"), session.token},
        {QStringLiteral("decision"), decision}, {QStringLiteral("answers"), answers}}).toJson(QJsonDocument::Compact);
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit();
}
