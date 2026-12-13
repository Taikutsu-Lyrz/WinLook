#pragma once

#include <QByteArray>
#include <QDateTime>
#include <QImage>
#include <QList>
#include <QObject>
#include <QStringList>
#include <QUrl>
#include <functional>

class QMimeData;
class QSettings;

class ClipboardHistory final : public QObject {
public:
    struct Entry {
        QString kind, text, source;
        QList<QUrl> urls;
        // Keep a single compressed copy while the history is closed.
        QSize imageSize;
        QImage decodedImage() const { return QImage::fromData(imagePng, "PNG"); }
        QStringList formats;
        QDateTime time;
        QByteArray imagePng;
    };

    explicit ClipboardHistory(QSettings &settings, QObject *parent = nullptr);
    void setEnabled(bool enabled);
    bool enabled() const { return tracking; }
    const QList<Entry> &entries() const { return items; }
    bool clear();
    bool remove(qsizetype index);
    bool copyAgain(qsizetype index);
    static Entry fromMimeData(const QMimeData &mime, const QString &source = {});

    std::function<void()> changed;
    std::function<void(const Entry &)> copied;

private:
    void load();
    void save();
    bool writeSnapshot(const QByteArray &bytes) const;
    void clipboardChanged();
    void capture(quint64 generation, quint32 sequence, int attempts);
    void append(Entry item);

    QString storageFile;
    QList<Entry> items;
    quint64 captureGeneration = 0;
    bool tracking = false;
    bool restoring = false;
};

