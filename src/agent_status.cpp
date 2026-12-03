#include "agent_status.h"

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <algorithm>

AgentStatus::AgentStatus(QObject *parent) : QObject(parent)
{
    debounce.setSingleShot(true);
    debounce.setInterval(60);
    expiry.setSingleShot(true);
    connect(&watcher, &QFileSystemWatcher::directoryChanged, this, [this] { debounce.start(); });
    connect(&debounce, &QTimer::timeout, this, [this] { refresh(); });
    connect(&expiry, &QTimer::timeout, this, [this] { refresh(); });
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
    if (!enabled) {
        debounce.stop();
        expiry.stop();
        if (!watcher.directories().isEmpty())
            watcher.removePaths(watcher.directories());
    }
    refresh();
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
        for (const auto &info : files.first(qMin<qsizetype>(80, files.size()))) {
            if (!key.match(info.completeBaseName()).hasMatch() || info.size() > 32768)
                continue;
            QFile file(info.absoluteFilePath());
            if (!file.open(QIODevice::ReadOnly))
                continue;
            const auto object = QJsonDocument::fromJson(file.read(32768)).object();
            const auto client = object.value(QStringLiteral("client")).toString();
            const auto state = object.value(QStringLiteral("state")).toString();
            if ((client != QStringLiteral("Codex") && client != QStringLiteral("Claude Code") &&
                 client != QStringLiteral("OpenCode") && client != QStringLiteral("DeepSeek Harness")) ||
                label(state).isEmpty())
                continue;
            const auto modified = info.lastModified();
            const bool openCode = client == QStringLiteral("OpenCode");
            const bool completed = state == QStringLiteral("done");
            const bool ended = completed || state == QStringLiteral("interrupted") || state == QStringLiteral("error");
            const auto finished = object.value(QStringLiteral("finished")).toInteger();
            const auto lifetime = ended ? 10000 : 8 * 60 * 60 * 1000;
            const auto modifiedAge = modified.msecsTo(now);
            const auto age = ended && finished > 0
                ? qMax(modifiedAge, now.toMSecsSinceEpoch() - finished) : modifiedAge;
            if (age < -10000 || age >= lifetime)
                continue;
            const auto expires = lifetime - age;
            nextExpiry = nextExpiry ? qMin(nextExpiry, expires) : expires;
            const auto project = object.value(QStringLiteral("project")).toString().simplified().left(100);
            const auto request = object.value(QStringLiteral("token")).toString();
            const bool canReply = openCode && token.match(request).hasMatch() &&
                (state == QStringLiteral("question") || state == QStringLiteral("approval"));
            const bool deepSeek = client == QStringLiteral("DeepSeek Harness");
            const bool codex = client == QStringLiteral("Codex");
            const bool hasChatDetails = codex || openCode || deepSeek;
            auto title = hasChatDetails ? object.value(QStringLiteral("title")).toString().simplified().left(120) : QString();
            static const QRegularExpression defaultOpenCodeTitle(
                QStringLiteral("^(New session|Child session) - \\d{4}-\\d{2}-\\d{2}T\\d{2}:\\d{2}:\\d{2}(?:\\.\\d+)?Z$"));
            if (openCode) {
                const auto match = defaultOpenCodeTitle.match(title);
                if (match.hasMatch())
                    title = match.captured(1);
            }
            next.append({info.completeBaseName(), client, project, state, canReply ? request : QString(),
                canReply ? object.value(QStringLiteral("detail")).toString().left(2000) : QString(),
                canReply ? object.value(QStringLiteral("questions")).toArray() : QJsonArray(),
                modified, canReply && object.value(QStringLiteral("replyFailed")).toBool(),
                title, hasChatDetails && completed ? object.value(QStringLiteral("preview")).toString().left(720) : QString(),
                hasChatDetails ? object.value(QStringLiteral("started")).toInteger() : 0,
                hasChatDetails ? finished : 0,
                quint32(qBound<qint64>(0, object.value(QStringLiteral("processId")).toInteger(), UINT32_MAX)),
                object.value(QStringLiteral("windowsTerminal")).toBool(),
                (deepSeek || codex) && state == QStringLiteral("working")
                    ? object.value(QStringLiteral("activity")).toString().simplified().left(80) : QString()});
        }
        const auto priority = [](const AgentSession &session) {
            if (session.state == QStringLiteral("approval") || session.state == QStringLiteral("question"))
                return 0;
            return session.state == QStringLiteral("error") ? 1 : session.state == QStringLiteral("working") ? 2 : 3;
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
    if (live == active.cend())
        return false;
    const auto path = folder() + QStringLiteral("/replies/") + session.token + QStringLiteral(".json");
    if (QFile::exists(path))
        return false;
    QSaveFile output(path);
    const auto bytes = QJsonDocument(QJsonObject{{QStringLiteral("token"), session.token},
        {QStringLiteral("decision"), decision}, {QStringLiteral("answers"), answers}}).toJson(QJsonDocument::Compact);
    return output.open(QIODevice::WriteOnly) && output.write(bytes) == bytes.size() && output.commit();
}
