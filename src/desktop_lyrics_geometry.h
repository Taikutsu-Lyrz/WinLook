#pragma once

#include <QRect>
#include <QVector>
#include <QtGlobal>

class QScreen;

struct LyricsPlacement {
    QRect bounds;
    bool compact = false;
    qreal scale = 1.0;
};

struct LyricsOcclusion {
    quintptr window = 0;
    QRect bounds;
};

QVector<QRect> desktopIconBounds();
QVector<QRect> desktopWindowBounds(quintptr overlay, quintptr backing = 0);
QVector<QRect> screenObstacles(const QScreen &screen, const QVector<QRect> &nativeBounds);
LyricsPlacement fitLyrics(const QRect &workArea, const QVector<QRect> &obstacles,
                          LyricsPlacement previous, bool compactOnly);
