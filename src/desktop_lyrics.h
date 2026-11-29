#pragma once

#include "native_windows.h"
#include "desktop_lyrics_geometry.h"

#include <QColor>
#include <QElapsedTimer>
#include <QFutureWatcher>
#include <QNetworkAccessManager>
#include <QPointer>
#include <QTimer>
#include <QWidget>
#include <functional>

class QMenu;
class QDialog;
class QSettings;
class QScreen;

class DesktopLyrics : public QWidget
{
    Q_OBJECT
public:
    enum class LookupFeedback { Idle, Searching, Found, Missing, Error };
    static constexpr int resultDurationMs = 1700;
    struct SettingsControls {
        QAction *status = nullptr;
        QAction *enabled = nullptr;
        QAction *online = nullptr;
        QAction *backup = nullptr;
        QAction *retry = nullptr;
        QAction *lighting = nullptr;
        QAction *import = nullptr;
        QMenu *timing = nullptr;
        QMenu *style = nullptr;
        QMenu *alignment = nullptr;
        QMenu *animation = nullptr;
        QMenu *placement = nullptr;
        QMenu *display = nullptr;
    };
    explicit DesktopLyrics(QSettings &settings);
    void addMenu(QMenu &trayMenu);
    void setPluginEnabled(bool enabled);
    bool isAvailable() const { return pluginEnabled; }
    bool isEnabledForAllSongs() const { return enabled; }
    bool hasCurrentSong() const { return !trackKey.isEmpty(); }
    bool isCurrentSongDisabled() const;
    void setEnabledForAllSongs(bool enabled);
    void setCurrentSongDisabled(bool disabled);
    const SettingsControls &settingsControls() const { return controls; }
    void setPanelOcclusionProvider(std::function<LyricsOcclusion()> provider);
    void setPlayback(const Playback &playback);
    void acknowledgeSeek(const QString &identity, qint64 position, bool accepted);
signals:
    void lookupFeedbackChanged(LookupFeedback feedback);

protected:
    void paintEvent(QPaintEvent *event) override;

public:
    struct Word {
        int start;
        int length;
        qint64 begin;
        qint64 end;
    };
    struct Line {
        qint64 time;
        QString text;
        QVector<Word> words;
        qint64 end = -1;
    };
    struct InstrumentalGap {
        qint64 start;
        qint64 end;
    };
    struct Playhead {
        void observe(const Playback &sample, qint64 now, qint64 deliveryDelay, bool reset);
        void seekTo(qint64 position, qint64 now);
        double estimate(qint64 now) const;

    public:
        double anchorPosition = 0;
        double speed = 0;
        double reportedRate = 0;
        qint64 anchorTime = 0;
        qint64 sampleStamp = 0;
        qint64 reportedPosition = 0;
        qint64 lastAdvance = 0;
        qint64 holdAt = -1;
        qint64 seekGraceUntil = 0;
        bool awaitingFirstAdvance = true;
    };
    enum class Style { Adaptive, Clean, Editorial, Compact };
    enum class TextAlignment { Center, Leading };
    enum class Motion { Spring, HeldNote, Staggered, SoftFocus, EditorialTilt, Caption, None };
    enum class Anchor { Smart, BottomCenter, BottomLeft, BottomRight, TopCenter, MiddleCenter, Custom };
    enum class LookupStage { Exact, Search, SearchTitle, LyricsPlus, AppleCatalog, Zarz };
    enum class LyricSource { Local, Lrclib, LyricsPlus, Zarz };
    struct OnlineLyrics {
        QVector<Line> lines;
        LyricSource source;
        QString plainText;
        bool checkedBackupSources;
    };

    static QVector<Line> parseLrc(const QString &contents);
    static QVector<Line> parseTtml(const QByteArray &contents);
    static QVector<Line> parseLyricsfile(const QByteArray &contents);
    static QVector<Line> prepareTimeline(QVector<Line> lines);
    QVector<Line> decodeRecord(const QJsonObject &record) const;
    bool usableTimeline(const QVector<Line> &candidate) const;
    static QVector<InstrumentalGap> instrumentalGaps(const QVector<Line> &lines);
    int gapAt(qint64 time) const;
    void loadTrack();
    void startLookup(LookupStage stage, qint64 appleId = 0);
    void completeLookup(LookupStage stage, const QByteArray &payload);
    void continueLookup(LookupStage stage, bool unavailable);
    void finishLookup(LookupFeedback feedback);
    void setLookupFeedback(LookupFeedback feedback);
    void importLyrics();
    void readPlainLyrics();
    void abortLookup();
    void updateLookupStatus();
    void updateTrackControls();
    QString timingKey() const;
    int defaultTimingOffset() const;
    void setTimingOffset(qint64 milliseconds);
    void editTimingOffset();
    void refresh();
    void placeOnDesktop();
    void scanIcons();
    void sampleWallpaper();
    void updateDisplays();
    QString displayId(const QScreen &screen) const;
    QScreen *selectedScreen() const;
    void arrangePlacement();
    QPointF customOrigin(const QScreen &screen) const;
    LyricsPlacement fixedPlacement(const QScreen &screen) const;
    int customSize(const QScreen &screen) const;
    bool usesSmartPlacement() const { return anchor == Anchor::Smart; }

    QSettings &settings;
    QNetworkAccessManager network;
    QPointer<QNetworkReply> request;
    QPointer<QAction> lookupStatus;
    QPointer<QAction> plainLyricsAction;
    SettingsControls controls;
    std::function<LyricsOcclusion()> panelOcclusion;
    QAction *timingStatus = nullptr;
    QAction *earlierTiming = nullptr;
    QAction *laterTiming = nullptr;
    QAction *customTiming = nullptr;
    QAction *resetTiming = nullptr;
    QAction *customPlacement = nullptr;
    QPointer<QDialog> placementPreview;
    QByteArray response;
    QTimer clock;
    QTimer placementClock;
    QTimer wallpaperClock;
    QTimer revealLyrics;
    QTimer lookupDeadline;
    QElapsedTimer lookupElapsed;
    quint64 lookupRevision = 0;
    QFutureWatcher<QVector<QRect>> iconScan;
    QElapsedTimer playheadClock;
    QElapsedTimer transition;
    Playhead playhead;
    Playback playback;
    QString trackKey;
    bool currentSongDisabled = false;
    QHash<QString, QVector<Line>> library;
    QHash<QString, OnlineLyrics> onlineLibrary;
    QHash<QString, qint64> recentMisses;
    QVector<Line> lines;
    QString pendingPlainLyrics;
    QString plainLyrics;
    QVector<InstrumentalGap> gaps;
    QString wallpaperKey;
    QString placementScreen;
    QString preferredDisplay;
    QHash<QString, MonitorIdentity> monitorIdentities;
    QVector<QRect> iconBounds;
    LyricsPlacement placement;
    qint64 nextIconScan = 0;
    qint64 position = 0;
    qint64 timingOffset = 0;
    QColor wallpaperColor = QColor(29, 29, 31);
    QColor ink = QColor(247, 247, 245);
    bool lightWallpaper = false;
    bool detailedWallpaper = false;
    int currentLine = -1;
    int currentGap = -1;
    int outgoingLine = -1;
    int transitionDuration = 0;
    Style style;
    TextAlignment textAlignment;
    Motion motion;
    bool enabled;
    bool pluginEnabled = true;
    QPointer<QAction> menuAction;
    bool online;
    bool backupSources;
    Anchor anchor;
    bool wordLighting;
    bool iconsReady = false;
    bool animationsEnabled = true;
    bool showingPlainLyrics = false;
    LookupFeedback lookupFeedback = LookupFeedback::Idle;
    LyricSource lyricSource = LyricSource::Local;
    bool lookupHadError = false;
};
