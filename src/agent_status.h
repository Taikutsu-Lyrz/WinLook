#pragma once

#include <QDateTime>
#include <QFileSystemWatcher>
#include <QJsonArray>
#include <QList>
#include <QObject>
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
    QString activity;
    bool operator==(const AgentSession &) const = default;
};

class AgentStatus : public QObject {
public:
    explicit AgentStatus(QObject *parent);
    void setEnabled(bool enabled);
    bool sendReply(const AgentSession &session, const QString &decision, const QJsonArray &answers = {});
    const QList<AgentSession> &sessions() const { return active; }
    static QString folder();
    static QString label(const QString &state);
    std::function<void()> changed;

private:
    void refresh();
    QFileSystemWatcher watcher;
    QTimer debounce, expiry;
    QList<AgentSession> active;
    bool enabled = false;
};
