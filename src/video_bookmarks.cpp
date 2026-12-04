#include "video_bookmarks.h"
#include "local_plugin.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSettings>
#include <QUrlQuery>
#include <QUuid>
#include <algorithm>
#include <cmath>

namespace {
constexpr double timeLimit = 365 * 24 * 60 * 60;
constexpr int maxPdfPage = 999999;
}

std::optional<VideoBookmark> VideoBookmark::fromCapture(const QJsonObject &video)
{
    const auto page = video.value(QStringLiteral("url")).toString();
    const QUrl url(page, QUrl::StrictMode);
    const auto type = video.value(QStringLiteral("kind")).toString();
    const bool web = (url.scheme() == QStringLiteral("https") || url.scheme() == QStringLiteral("http")) &&
        !url.host().isEmpty() && url.userInfo().isEmpty();
    const bool localPdf = type == QStringLiteral("pdf") && url.isLocalFile() && url.host().isEmpty() &&
        QFileInfo(url.toLocalFile()).isAbsolute() && url.path().endsWith(QStringLiteral(".pdf"), Qt::CaseInsensitive);
    if (page.size() > 8192 || !url.isValid() || (!web && !localPdf))
        return std::nullopt;
    VideoBookmark result;
    result.id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    result.title = video.value(QStringLiteral("title")).toString().simplified().left(250);
    result.page = page;
    result.site = localPdf ? QStringLiteral("Local file") : url.host();
    if (result.title.isEmpty())
        result.title = result.site;
    result.saved = QDateTime::currentDateTimeUtc();
    if (type == QStringLiteral("article")) {
        result.kind = Kind::Article;
        result.readingProgress = video.value(QStringLiteral("progress")).toDouble(-1);
        if (!(result.readingProgress >= 0 && result.readingProgress <= 1))
            return std::nullopt;
        result.section = video.value(QStringLiteral("section")).toString().simplified().left(150);
        const auto offset = video.value(QStringLiteral("sectionOffset"));
        if (!result.section.isEmpty() && offset.isDouble() && std::abs(offset.toDouble()) <= 10000000)
            result.sectionOffset = offset.toDouble();
        return result;
    }
    if (type == QStringLiteral("pdf")) {
        result.kind = Kind::Pdf;
        result.pdfPage = video.value(QStringLiteral("pageNumber")).toInt(-1);
        if (result.pdfPage <= 0 || result.pdfPage > maxPdfPage)
            return std::nullopt;
        return result;
    }
    if (type == QStringLiteral("link")) {
        result.kind = Kind::Link;
        return result;
    }
    const auto seconds = video.value(QStringLiteral("seconds")).toDouble(-1);
    if ((!type.isEmpty() && type != QStringLiteral("video")) || !std::isfinite(seconds) || seconds < 0 || seconds >= timeLimit)
        return std::nullopt;
    result.seconds = seconds;
    result.seekable = video.value(QStringLiteral("seekable")).toBool();
    const auto id = video.value(QStringLiteral("youtubeId")).toString();
    if (result.site == QStringLiteral("www.youtube.com") || result.site == QStringLiteral("music.youtube.com")) {
        static const QRegularExpression validId(QStringLiteral("^[A-Za-z0-9_-]{11}$"));
        static const QRegularExpression directVideo(QStringLiteral("^/(?:shorts|live|embed)/([A-Za-z0-9_-]{11})/?$"));
        const auto pathId = directVideo.match(url.path());
        const auto pageId = pathId.hasMatch() ? pathId.captured(1) : QUrlQuery(url).queryItemValue(QStringLiteral("v"));
        if (url.scheme() != QStringLiteral("https") || !validId.match(id).hasMatch() || pageId != id)
            return std::nullopt;
        result.youtubeId = id;
    } else {
        const auto key = video.value(QStringLiteral("sourceKey")).toString();
        static const QRegularExpression validKey(QStringLiteral("^[a-f0-9]{64}$"));
        if (validKey.match(key).hasMatch())
            result.sourceKey = key;
        result.seekable = result.seekable && !result.sourceKey.isEmpty();
    }
    return result;
}

QString VideoBookmark::timestamp(double seconds)
{
    const auto whole = qint64(seconds);
    const QLatin1Char zero('0');
    return QStringLiteral("%1:%2:%3").arg(whole / 3600, 2, 10, zero)
        .arg(whole / 60 % 60, 2, 10, zero).arg(whole % 60, 2, 10, zero);
}

std::optional<double> VideoBookmark::parseTimestamp(const QString &text)
{
    static const QRegularExpression format(QStringLiteral("^(\\d{1,4}):([0-5]\\d):([0-5]\\d(?:\\.\\d{1,9})?)$"));
    const auto match = format.match(text.trimmed());
    if (!match.hasMatch())
        return std::nullopt;
    const auto seconds = 3600.0 * match.captured(1).toInt() + 60.0 * match.captured(2).toInt() + match.captured(3).toDouble();
    return seconds < timeLimit ? std::optional(seconds) : std::nullopt;
}

QUrl VideoBookmark::timestampedLink() const
{
    if (youtubeId.isEmpty() || !seekable)
        return {};
    QUrl result(QStringLiteral("https://") + site + QStringLiteral("/watch"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("v"), youtubeId);
    query.addQueryItem(QStringLiteral("t"), QString::number(qint64(seconds)) + u's');
    result.setQuery(query);
    return result;
}

QJsonObject VideoBookmark::toJson() const
{
    QJsonObject result{{QStringLiteral("id"), id}, {QStringLiteral("title"), title}, {QStringLiteral("url"), page},
        {QStringLiteral("site"), site}, {QStringLiteral("note"), note}, {QStringLiteral("youtubeId"), youtubeId},
        {QStringLiteral("sourceKey"), sourceKey}, {QStringLiteral("seconds"), seconds},
        {QStringLiteral("seekable"), seekable}, {QStringLiteral("saved"), saved.toString(Qt::ISODateWithMs)}};
    if (kind == Kind::Article) {
        result.insert(QStringLiteral("kind"), QStringLiteral("article"));
        result.insert(QStringLiteral("progress"), readingProgress);
        result.insert(QStringLiteral("section"), section);
        if (sectionOffset)
            result.insert(QStringLiteral("sectionOffset"), *sectionOffset);
    } else if (kind == Kind::Pdf) {
        result.insert(QStringLiteral("kind"), QStringLiteral("pdf"));
        result.insert(QStringLiteral("pageNumber"), pdfPage);
    } else if (kind == Kind::Link) {
        result.insert(QStringLiteral("kind"), QStringLiteral("link"));
    }
    return result;
}

QUrl VideoBookmark::shareableLink() const
{
    if (kind == Kind::Pdf) {
        auto url = QUrl(page);
        url.setFragment(QStringLiteral("page=%1").arg(pdfPage));
        return url;
    }
    return kind == Kind::Link ? QUrl(page) : timestampedLink();
}

QString VideoBookmark::positionLabel() const
{
    switch (kind) {
    case Kind::Video: return timestamp(seconds);
    case Kind::Article: return QStringLiteral("%1% down").arg(qRound(readingProgress * 100));
    case Kind::Pdf: return QStringLiteral("Page %1").arg(pdfPage);
    case Kind::Link: return QStringLiteral("Page link");
    }
    return {};
}

QList<VideoBookmark> VideoBookmarks::entries() const
{
    const auto read = reinterpret_cast<void (*)(QSettings &, QByteArray &)>(
        LocalPlugin::videoBookmarks().resolve("readBookmarkStorage"));
    if (!read)
        return {};
    QByteArray data;
    read(settings, data);
    const auto saved = QJsonDocument::fromJson(data).array();
    QList<VideoBookmark> result;
    for (const auto &value : saved) {
        const auto record = value.toObject();
        auto item = VideoBookmark::fromCapture(record);
        if (!item)
            continue;
        item->id = record.value(QStringLiteral("id")).toString();
        item->note = record.value(QStringLiteral("note")).toString().left(500);
        item->saved = QDateTime::fromString(record.value(QStringLiteral("saved")).toString(), Qt::ISODateWithMs);
        if (!item->id.isEmpty() && item->saved.isValid())
            result.append(*item);
    }
    std::stable_sort(result.begin(), result.end(), [](const auto &a, const auto &b) { return a.saved > b.saved; });
    return result;
}

bool VideoBookmarks::write(const QList<VideoBookmark> &items)
{
    const auto writeStore = reinterpret_cast<bool (*)(QSettings &, const QByteArray &)>(
        LocalPlugin::videoBookmarks().resolve("writeBookmarkStorage"));
    if (!writeStore)
        return false;
    QJsonArray rows;
    for (const auto &item : items)
        rows.append(item.toJson());
    return writeStore(settings, QJsonDocument(rows).toJson(QJsonDocument::Compact));
}

bool VideoBookmarks::save(const VideoBookmark &bookmark)
{
    auto items = entries();
    const auto existing = std::find_if(items.begin(), items.end(), [&](const auto &item) { return item.id == bookmark.id; });
    if (existing == items.end())
        items.prepend(bookmark);
    else
        *existing = bookmark;
    return write(items);
}

bool VideoBookmarks::remove(const QString &id)
{
    auto items = entries();
    return items.removeIf([&](const auto &item) { return item.id == id; }) > 0 && write(items);
}
