#include "motion.h"

#include <QAnimationDriver>
#include <QCoreApplication>
#include <QPointer>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <mutex>
#include <numbers>
#include <thread>
#include <windows.h>
#include <dwmapi.h>

namespace {
class DisplayLinkedDriver : public QAnimationDriver {
public:
    DisplayLinkedDriver() : QAnimationDriver(qApp)
    {
        worker = std::thread([this] { run(); });
    }

    ~DisplayLinkedDriver() override
    {
        uninstall();
        {
            std::lock_guard lock(mutex);
            quitting = true;
        }
        wake.notify_all();
        worker.join();
    }

protected:
    void start() override
    {
        QAnimationDriver::start();
        {
            std::lock_guard lock(mutex);
            active = true;
        }
        wake.notify_all();
    }

    void stop() override
    {
        {
            std::lock_guard lock(mutex);
            active = false;
        }
        QAnimationDriver::stop();
    }

private:
    void run()
    {
        LARGE_INTEGER frequency{};
        QueryPerformanceFrequency(&frequency);
        for (;;) {
            {
                std::unique_lock lock(mutex);
                wake.wait(lock, [this] { return active || quitting; });
                if (quitting)
                    return;
            }
            LARGE_INTEGER before{}, after{};
            QueryPerformanceCounter(&before);
            const bool flushed = SUCCEEDED(DwmFlush());
            QueryPerformanceCounter(&after);
            const double waitedMs = double(after.QuadPart - before.QuadPart) * 1000.0 / double(frequency.QuadPart);
            // DwmFlush returns at once when nothing is being composed, so fall back to the refresh period.
            if (!flushed || waitedMs < 1.0)
                Sleep(DWORD(qBound(1.0, refreshPeriodMs() - waitedMs, 16.0)));
            if (!pending.exchange(true)) {
                QMetaObject::invokeMethod(this, [this] {
                    pending = false;
                    if (isRunning())
                        advance();
                }, Qt::QueuedConnection);
            }
        }
    }

    static double refreshPeriodMs()
    {
        DWM_TIMING_INFO timing{};
        timing.cbSize = sizeof(timing);
        if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &timing)) && timing.rateRefresh.uiNumerator > 0)
            return 1000.0 * timing.rateRefresh.uiDenominator / timing.rateRefresh.uiNumerator;
        return 1000.0 / 60.0;
    }

    std::thread worker;
    std::mutex mutex;
    std::condition_variable wake;
    bool active = false;
    bool quitting = false;
    std::atomic_bool pending = false;
};
}

void installDisplayLinkedAnimations()
{
    (new DisplayLinkedDriver)->install();
}

qreal springEase(qreal progress, qreal damping)
{
    if (progress <= 0)
        return 0;
    if (progress >= 1)
        return 1;
    // Rates chosen so the remaining travel is ~0.1% at progress 1.
    if (damping >= 1) {
        constexpr qreal natural = 9.2;
        return 1 - std::exp(-natural * progress) * (1 + natural * progress);
    }
    constexpr qreal decay = 6.9;
    const qreal damped = decay / damping * std::sqrt(1 - damping * damping);
    return 1 - std::exp(-decay * progress)
        * (std::cos(damped * progress) + decay / damped * std::sin(damped * progress));
}

qreal springOpenEase(qreal progress) { return springEase(progress, 0.8); }
qreal springCloseEase(qreal progress) { return springEase(progress, 1.0); }
qreal springPillEase(qreal progress) { return springEase(progress, 0.74); }

void Spring::animateTo(qreal target, qreal response, qreal damping)
{
    goal = target;
    const qreal omega = 2 * std::numbers::pi / qMax(0.02, response);
    stiffness = omega * omega;
    friction = 2 * damping * omega;
    if (state() != Running) {
        if (qAbs(position - goal) < 1e-4 && qAbs(velocity) < 1e-3) {
            jumpTo(goal);
            return;
        }
        start();
    }
}

void Spring::jumpTo(qreal value)
{
    stop();
    velocity = 0;
    goal = value;
    if (position != value) {
        position = value;
        if (notify)
            notify();
    }
}

void Spring::updateState(State next, State previous)
{
    QAbstractAnimation::updateState(next, previous);
    if (next == Running)
        lastTime = currentTime();
}

void Spring::updateCurrentTime(int time)
{
    qreal remaining = qBound(0, time - lastTime, 50) / 1000.0;
    lastTime = time;
    constexpr qreal step = 1.0 / 480;
    while (remaining > 0) {
        const qreal h = qMin(step, remaining);
        velocity += (-stiffness * (position - goal) - friction * velocity) * h;
        position += velocity * h;
        remaining -= h;
    }
    if (qAbs(position - goal) < 5e-4 && qAbs(velocity) < 5e-3) {
        position = goal;
        velocity = 0;
        stop();
    }
    if (notify)
        notify();
}
