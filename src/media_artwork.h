#pragma once

#include <QByteArray>
#include <QCryptographicHash>
#include <QDeadlineTimer>
#include <QStringList>
#include <array>
#include <optional>
#include <utility>

class MediaArtwork {
public:
    void select(const QStringList &track, const QStringList &album, bool sessionChanged)
    {
        if (key == track && !sessionChanged)
            return;
        if (!fingerprint.isEmpty()) {
            previousFingerprint = std::exchange(fingerprint, {});
            previousAlbum = currentAlbum;
            previousTrack = key;
        }
        key = track;
        currentAlbum = album;
        image.clear();
        tries = 0;
        pending = false;
        dirty = false;
        retry = QDeadlineTimer(0);
    }

    void requestRefresh()
    {
        if (key.isEmpty())
            return;
        if (pending) {
            dirty = true;
        } else {
            tries = 0;
            retry = QDeadlineTimer(0);
        }
    }

    std::optional<quint64> begin()
    {
        if (key.isEmpty() || pending || !retry.hasExpired())
            return std::nullopt;
        pending = true;
        return ++requestId;
    }

    bool complete(quint64 completedRequest, QByteArray candidate)
    {
        if (completedRequest != requestId || !pending)
            return false;
        pending = false;

        auto received = candidate.isEmpty() ? QByteArray()
            : QCryptographicHash::hash(candidate, QCryptographicHash::Sha256);
        const bool sameAsPrevious = !received.isEmpty() && received == previousFingerprint;
        const bool sharedAlbum = !currentAlbum.isEmpty() && currentAlbum == previousAlbum;
        // A provider may still return the previous track's thumbnail during a track change.
        const bool usable = !received.isEmpty() && (!sameAsPrevious || sharedAlbum || key == previousTrack);
        const bool changed = usable && fingerprint != received;
        if (changed) {
            fingerprint = std::move(received);
            image = std::move(candidate);
        }

        static constexpr std::array backoff{90, 180, 350, 650, 1200, 2500, 6000};
        if (std::exchange(dirty, false)) {
            tries = 0;
            retry = QDeadlineTimer(0);
        } else if (tries < backoff.size() && (!usable || (sameAsPrevious && tries < 3))) {
            retry = QDeadlineTimer(backoff[tries++]);
        } else {
            retry = QDeadlineTimer(QDeadlineTimer::Forever);
        }
        return changed;
    }

    int nextReadIn(int fallback) const
    {
        return key.isEmpty() || pending || retry.isForever()
            ? fallback : qMin(fallback, qMax(1, static_cast<int>(retry.remainingTime())));
    }

    const QByteArray &data() const { return image; }

private:
    QStringList key;
    QStringList currentAlbum;
    QStringList previousAlbum;
    QStringList previousTrack;
    QByteArray image;
    QByteArray fingerprint;
    QByteArray previousFingerprint;
    QDeadlineTimer retry{QDeadlineTimer::Forever};
    quint64 requestId = 0;
    std::size_t tries = 0;
    bool pending = false;
    bool dirty = false;
};
