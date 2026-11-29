#pragma once

#include <QString>
#include <QVector>
#include <functional>

enum class WaveformError { None, Unreadable, DurationMismatch };

struct TrackWaveform {
    QVector<float> peaks;
    WaveformError error = WaveformError::Unreadable;
};

TrackWaveform readTrackWaveform(const QString &path, qint64 expectedDurationMs, const std::function<bool()> &canceled);
TrackWaveform findTrackWaveform(const QString &title, const QString &artist, const QString &musicFolder,
                                qint64 expectedDurationMs, const std::function<bool()> &canceled,
                                bool appleMusic = false);
