#pragma once

#include <QtGlobal>
#include <deque>

class SliderDragSound
{
public:
    static constexpr int swipeWindowMs = 100;

    void begin(int initialDistance)
    {
        tickDistance = initialDistance;
        windowDistance = 0;
        recentMoves.clear();
        direction = 0;
        playedDirection = 0;
    }

    bool move(int delta, qint64 elapsedMs, int range)
    {
        if (!delta)
            return false;
        const int nextDirection = delta > 0 ? 1 : -1;
        const int distance = qAbs(delta);
        if (!playedDirection)
            tickDistance = qMin(12, tickDistance + distance);
        if (nextDirection != direction) {
            recentMoves.clear();
            windowDistance = 0;
            direction = nextDirection;
        }
        if (direction == playedDirection)
            return false;
        while (!recentMoves.empty() && elapsedMs - recentMoves.front().time > swipeWindowMs) {
            windowDistance -= recentMoves.front().distance;
            recentMoves.pop_front();
        }
        recentMoves.push_back({elapsedMs, distance});
        windowDistance += distance;
        if (windowDistance < qMax(3, (range + 11) / 12))
            return false;
        playedDirection = direction;
        tickDistance = 0;
        return true;
    }

    bool hasPendingTicks() const { return tickDistance > 0; }

    int takeTicks()
    {
        const auto distance = tickDistance;
        tickDistance = 0;
        return distance;
    }

private:
    struct Movement {
        qint64 time;
        int distance;
    };
    std::deque<Movement> recentMoves;
    int tickDistance = 0;
    int windowDistance = 0;
    int direction = 0;
    int playedDirection = 0;
};
