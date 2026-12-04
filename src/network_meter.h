#pragma once

#include <QList>
#include <QString>
#include <limits>
#include <memory>

struct NetworkInterface {
    QString id, name, network;
    quint64 luid = 0, received = 0, sent = 0;
    quint64 routeMetric = std::numeric_limits<quint64>::max();
    bool connected = false, physical = false;
};

class NetworkAdapterSource {
public:
    virtual ~NetworkAdapterSource() = default;
    virtual QList<NetworkInterface> read() = 0;
    virtual bool select(quint64 luid) = 0;
};

struct NetworkSession {
    quint64 downloaded = 0, uploaded = 0;
    double downloadRate = 0, uploadRate = 0;
    void reset(qint64 now);
    void rebaseline();
    void sample(const NetworkInterface *interface, qint64 now);
    qint64 elapsed(qint64 now) const;

private:
    QString adapterId, networkId;
    quint64 luid = 0, received = 0, sent = 0;
    qint64 last = -1, started = -1;
};

class NetworkMeter {
public:
    NetworkMeter();
    ~NetworkMeter();
    void setEnabled(bool enabled);
    void setAdapter(const QString &adapter);
    void reset();
    void setSuspended(bool suspended);
    void sample();
    bool isEnabled() const { return enabled; }
    const NetworkSession &session() const { return traffic; }
    qint64 elapsed() const;
    const QList<NetworkInterface> &adapters() const { return interfaces; }
    QString measuredAdapter() const { return currentAdapter; }
    static const NetworkInterface *choose(const QList<NetworkInterface> &interfaces, const QString &adapter);
    static QString rate(double bytesPerSecond);
    static QString bytes(quint64 count);
    static QString duration(qint64 milliseconds);

private:
    std::unique_ptr<NetworkAdapterSource> source;
    QList<NetworkInterface> interfaces;
    NetworkSession traffic;
    QString requestedAdapter, currentAdapter;
    bool enabled = false, suspended = false;
};
