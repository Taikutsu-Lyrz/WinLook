#include "weather.h"

#include <QDateTime>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QSettings>
#include <QTimeZone>
#include <QUrlQuery>
#include <QWidget>
#include <utility>

namespace {
constexpr auto cityKey = "Weather/City";
constexpr auto latitudeKey = "Weather/Latitude";
constexpr auto longitudeKey = "Weather/Longitude";
}

Weather::Weather(QSettings &settings, QWidget *window) : settings(settings), window(window)
{
    city = settings.value(cityKey).toString();
    latitude = settings.value(latitudeKey).toDouble();
    longitude = settings.value(longitudeKey).toDouble();
    refreshTimer.setTimerType(Qt::VeryCoarseTimer);
    refreshTimer.setInterval(15 * 60 * 1000);
    connect(&refreshTimer, &QTimer::timeout, this, &Weather::refresh);
}

void Weather::start()
{
    if (city.isEmpty() || refreshTimer.isActive())
        return;
    refreshTimer.start();
    refresh();
}

QString Weather::place() const { return city; }

QVector<Weather::Hour> Weather::nextHours(const QJsonObject &forecast, qint64 now)
{
    const auto hourly = forecast.value(QStringLiteral("hourly")).toObject();
    const auto times = hourly.value(QStringLiteral("time")).toArray();
    const auto temperatures = hourly.value(QStringLiteral("temperature_2m")).toArray();
    const auto chances = hourly.value(QStringLiteral("precipitation_probability")).toArray();
    QTimeZone zone(forecast.value(QStringLiteral("timezone")).toString().toUtf8());
    if (!zone.isValid())
        zone = QTimeZone::fromSecondsAheadOfUtc(forecast.value(QStringLiteral("utc_offset_seconds")).toInt());

    QVector<Hour> result;
    for (qsizetype i = 0; i < qMin(times.size(), temperatures.size()) && result.size() < hourCount; ++i) {
        const auto timestamp = times[i].toInteger();
        if (timestamp <= now || !temperatures[i].isDouble())
            continue;
        const auto chance = i < chances.size() && chances[i].isDouble() ? qBound(0, chances[i].toInt(), 100) : -1;
        result.push_back({QDateTime::fromSecsSinceEpoch(timestamp, zone).time(), qRound(temperatures[i].toDouble()), chance});
    }
    return result;
}

QString Weather::summary() const
{
    if (!status.isEmpty())
        return status;
    if (city.isEmpty())
        return QStringLiteral("Choose a city for your forecast");
    if (rain >= 0 && !temperatures.isEmpty())
        return temperatures + (rain < 10 ? QStringLiteral(" · Rain soon") : QStringLiteral(" · Rain in ~%1 min").arg(rain));
    return temperatures.isEmpty() ? QStringLiteral("Loading forecast…") : temperatures;
}

void Weather::chooseCity()
{
    if (choosing)
        return;
    bool accepted = false;
    const auto query = QInputDialog::getText(window, QStringLiteral("Weather location"),
        QStringLiteral("City or postal code"), QLineEdit::Normal, city.section(u',', 0, 0), &accepted).trimmed();
    if (accepted && !query.isEmpty())
        lookup(query);
}

void Weather::lookup(const QString &name)
{
    choosing = true;
    status = QStringLiteral("Finding locations…");
    updated();
    QUrl url(QStringLiteral("https://geocoding-api.open-meteo.com/v1/search"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("name"), name);
    url.setQuery(query);
    get(url, [this](const QJsonObject &data) {
        const auto results = data.value(QStringLiteral("results")).toArray();
        choosing = false;
        status.clear();
        if (results.isEmpty()) {
            status = data.isEmpty() ? QStringLiteral("Location search unavailable") : QStringLiteral("No matching cities");
            updated();
            return;
        }
        QStringList labels;
        for (const auto &entry : results) {
            const auto location = entry.toObject();
            QStringList parts;
            for (const auto &field : {"name", "admin1", "country"}) {
                const auto part = location.value(QLatin1String(field)).toString();
                if (!part.isEmpty() && !parts.contains(part))
                    parts.append(part);
            }
            labels.append(parts.join(QStringLiteral(", ")));
        }
        choosing = true;
        bool accepted = false;
        const auto choice = QInputDialog::getItem(window, QStringLiteral("Weather location"),
            QStringLiteral("Choose a match"), labels, 0, false, &accepted);
        choosing = false;
        if (!accepted) {
            updated();
            return;
        }
        const auto location = results.at(labels.indexOf(choice)).toObject();
        city = choice;
        latitude = location.value(QStringLiteral("latitude")).toDouble();
        longitude = location.value(QStringLiteral("longitude")).toDouble();
        settings.setValue(cityKey, city);
        settings.setValue(latitudeKey, latitude);
        settings.setValue(longitudeKey, longitude);
        if (forecast) {
            auto *previous = forecast;
            forecast = nullptr;
            previous->abort();
        }
        rain = -1;
        temperatures.clear();
        hours.clear();
        refreshTimer.start();
        updated();
        refresh();
    });
}

void Weather::refresh()
{
    if (forecast || city.isEmpty())
        return;
    QUrl url(QStringLiteral("https://api.open-meteo.com/v1/forecast"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("latitude"), QString::number(latitude));
    query.addQueryItem(QStringLiteral("longitude"), QString::number(longitude));
    query.addQueryItem(QStringLiteral("current"), QStringLiteral("temperature_2m"));
    query.addQueryItem(QStringLiteral("daily"), QStringLiteral("temperature_2m_max,temperature_2m_min"));
    query.addQueryItem(QStringLiteral("hourly"), QStringLiteral("temperature_2m,precipitation_probability"));
    query.addQueryItem(QStringLiteral("minutely_15"), QStringLiteral("rain,showers"));
    query.addQueryItem(QStringLiteral("forecast_days"), QStringLiteral("2"));
    query.addQueryItem(QStringLiteral("timezone"), QStringLiteral("auto"));
    query.addQueryItem(QStringLiteral("timeformat"), QStringLiteral("unixtime"));
    url.setQuery(query);

    if (!network)
        network = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setTransferTimeout(8000);
    const auto reply = network->get(request);
    forecast = reply;
    connect(reply, &QNetworkReply::finished, this, [this, reply] {
        reply->deleteLater();
        if (forecast != reply)
            return;
        forecast = nullptr;
        const auto data = QJsonDocument::fromJson(reply->readAll()).object();
        const auto current = data.value(QStringLiteral("current")).toObject().value(QStringLiteral("temperature_2m"));
        const auto daily = data.value(QStringLiteral("daily")).toObject();
        const auto high = daily.value(QStringLiteral("temperature_2m_max")).toArray();
        const auto low = daily.value(QStringLiteral("temperature_2m_min")).toArray();
        if (reply->error() != QNetworkReply::NoError || !current.isDouble() || high.isEmpty() || low.isEmpty()
            || !high.first().isDouble() || !low.first().isDouble()) {
            status = QStringLiteral("Forecast unavailable");
            rain = -1;
            hours.clear();
            updated();
            return;
        }
        status.clear();
        temperatures = QStringLiteral("%1 °C · High %2° · Low %3°")
            .arg(qRound(current.toDouble())).arg(qRound(high.first().toDouble())).arg(qRound(low.first().toDouble()));
        const auto shortTerm = data.value(QStringLiteral("minutely_15")).toObject();
        const auto times = shortTerm.value(QStringLiteral("time")).toArray();
        const auto rainAmounts = shortTerm.value(QStringLiteral("rain")).toArray();
        const auto showers = shortTerm.value(QStringLiteral("showers")).toArray();
        const auto now = QDateTime::currentSecsSinceEpoch();
        hours = nextHours(data, now);
        rain = -1;
        for (qsizetype i = 0; i < qMin(times.size(), qMin(rainAmounts.size(), showers.size())); ++i) {
            const auto seconds = times.at(i).toInteger() - now;
            if (seconds < -899 || seconds > 3600)
                continue;
            if (rainAmounts.at(i).toDouble() + showers.at(i).toDouble() >= 0.1) {
                rain = qMax(0, static_cast<int>((seconds + 59) / 60));
                break;
            }
        }
        updated();
    });
}

void Weather::get(const QUrl &url, std::function<void(QJsonObject)> finished)
{
    if (!network)
        network = new QNetworkAccessManager(this);
    QNetworkRequest request(url);
    request.setTransferTimeout(8000);
    auto *reply = network->get(request);
    connect(reply, &QNetworkReply::finished, this, [reply, finished = std::move(finished)] {
        reply->deleteLater();
        finished(reply->error() == QNetworkReply::NoError ? QJsonDocument::fromJson(reply->readAll()).object()
                                                         : QJsonObject{});
    });
}
