#pragma once

#include <QJsonObject>
#include <QObject>
#include <QTime>
#include <QTimer>
#include <QVector>
#include <functional>

class QNetworkAccessManager;
class QNetworkReply;
class QSettings;
class QUrl;
class QWidget;

class Weather : public QObject {
public:
    struct Hour {
        QTime localTime;
        int temperature;
        int rainChance;
    };
    static constexpr int hourCount = 4;
    explicit Weather(QSettings &settings, QWidget *window);
    void chooseCity();
    void start();
    QString summary() const;
    QString place() const;
    const QVector<Hour> &hourly() const { return hours; }
    int rainMinutes() const { return rain; }
    std::function<void()> updated;

private:
    static QVector<Hour> nextHours(const QJsonObject &forecast, qint64 now);
    void lookup(const QString &name);
    void refresh();
    void get(const QUrl &url, std::function<void(QJsonObject)> finished);

    QSettings &settings;
    QWidget *window;
    QTimer refreshTimer;
    QNetworkAccessManager *network = nullptr;
    QNetworkReply *forecast = nullptr;
    QString city;
    QString temperatures;
    QString status;
    QVector<Hour> hours;
    double latitude = 0;
    double longitude = 0;
    int rain = -1;
    bool choosing = false;
};
