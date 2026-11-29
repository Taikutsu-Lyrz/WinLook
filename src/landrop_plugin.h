#pragma once

#include "landrop_bridge.h"

#include <QObject>
#include <QProcess>
#include <QTemporaryDir>
#include <functional>
#include <memory>

class LanDropPlugin : public QObject {
public:
    using QObject::QObject;

    static QString folder();
    static bool removable();
    bool busy() const { return working; }

    void installFromFile(const QString &archive);
    void remove();

    std::function<void(const QString &status, int percent)> progress;
    std::function<void(const QString &error)> finished;

private:
    void extract(const QString &archive);
    void replaceInstalled(const QString &staged);
    void stopRunning(std::function<void(bool wasReceiving, QString error)> done);
    void swapIn(const QString &root, const QString &staged, bool wasReceiving, int attempts);
    void restart(bool wasReceiving, int retries);
    void deleteWhenStopped(int attempts);
    void fail(const QString &error);
    void succeed();

    LanDropBridge bridge;
    std::unique_ptr<QTemporaryDir> staging;
    bool working = false;
};
