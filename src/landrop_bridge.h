#pragma once

#include <QJsonObject>
#include <QObject>
#include <functional>

class LanDropBridge : public QObject {
public:
    using Reply = std::function<void(QJsonObject, QString)>;

    void request(const QJsonObject &request, Reply reply, int timeoutMs = 2000);
    static QString pluginFolder();
    static QString executable();
    static QString installedVersion();
    static bool installed() { return !executable().isEmpty(); }
    // Returns an empty string on success or a user-facing error.
    static QString startBackground();
};
