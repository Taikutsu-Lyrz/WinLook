#pragma once

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QUrl>
#include <optional>

class QSettings;

struct VideoBookmark {
    enum class Kind { Video, Article, Pdf, Link };
    QString id, title, page, site, note, youtubeId, sourceKey;
    QString section;
    Kind kind = Kind::Video;
    double seconds = 0;
    double readingProgress = -1;
    std::optional<double> sectionOffset;
    int pdfPage = 0;
    bool seekable = false;
    QDateTime saved;

    static std::optional<VideoBookmark> fromCapture(const QJsonObject &capture);
    static QString timestamp(double seconds);
    static std::optional<double> parseTimestamp(const QString &text);
    QUrl timestampedLink() const;
    QUrl shareableLink() const;
    QString positionLabel() const;
    QJsonObject toJson() const;
};

class VideoBookmarks {
public:
    explicit VideoBookmarks(QSettings &settings) : settings(settings) {}
    QList<VideoBookmark> entries() const;
    bool save(const VideoBookmark &bookmark);
    bool remove(const QString &id);

private:
    bool write(const QList<VideoBookmark> &items);
    QSettings &settings;
};
