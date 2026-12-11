#pragma once

#include <QColor>
#include <QImage>
#include <QObject>
#include <QString>
#include <QVector>
#include <memory>

struct OcrLanguageInfo {
    QString tag;
    QString displayName;
};

struct OcrResult {
    bool ok = false;
    bool engineUnavailable = false;
    QString text;
    QString error;
    int lineCount = 0;
};

class ScreenTools : public QObject {
    Q_OBJECT
public:
    struct Palette {
        bool dark = true;
        QColor shell;
        QColor outline;
        QColor card;
        QColor foreground;
        QColor subtle;
        QColor accent;
    };

    explicit ScreenTools(QObject *parent = nullptr);
    ~ScreenTools() override;

    bool active() const;
    void cancel();
    void startEyedropper(const Palette &palette, bool lowercaseHex = false);
    void startInstantOcr(const Palette &palette, const QString &languageTag = {});

    static QString formatHex(const QColor &color, bool lowercase = false);
    static QString formatRgb(const QColor &color);
    static QVector<OcrLanguageInfo> availableOcrLanguages();
    static OcrResult recognizeImage(const QImage &image, const QString &languageTag = {});

signals:
    void colorPicked(const QColor &color, const QString &hex);
    void ocrStarted();
    void ocrFinished(const OcrResult &result);
    void canceled();

private:
    struct State;
    std::unique_ptr<State> state;
};
