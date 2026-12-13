#pragma once

#include <QDateTime>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QList>
#include <QObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QTimer>
#include <functional>

struct AgentSession {
    QString key, client, project, state, token, detail;
    QJsonArray questions;
    QDateTime updated;
    bool replyFailed = false;
    QString title, preview;
    qint64 started = 0, finished = 0;
    quint32 processId = 0;
    bool windowsTerminal = false;
    QString activity, alwaysScope;
    bool operator==(const AgentSession &) const = default;
};

class AgentStatus : public QObject {
public:
    explicit AgentStatus(QObject *parent);
    ~AgentStatus() override;
    void setEnabled(bool enabled);
    void enableHookReplies(bool enabled);
    bool sendReply(const AgentSession &session, const QString &decision, const QJsonArray &answers = {});
    const QList<AgentSession> &sessions() const { return active; }
    static QString folder();
    static QString label(const QString &state);
    std::function<void()> changed;

private:
    void refresh();
    void listenForHooks();
    QLocalServer hooks;
    QHash<QLocalSocket *, AgentSession> requests;
    bool hookReplies = false;
    QFileSystemWatcher watcher;
    QTimer debounce, expiry;
    QHash<QString, QString> codexRollouts;
    struct RolloutCheck {
        QString path, state;
        QDateTime modified;
        qint64 size = -1, started = 0, finished = 0;
    };
    QHash<QString, RolloutCheck> codexChecks;
    qint64 lastRolloutScan = 0;
    QList<AgentSession> active;
    bool enabled = false;
};
