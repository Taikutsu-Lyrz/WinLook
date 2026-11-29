#pragma once

#include <QAbstractAnimation>
#include <QVariant>
#include <functional>
#include <utility>

// Paces every Qt animation on the main thread with the desktop compositor's frames.
void installDisplayLinkedAnimations();

// Normalized step response of a spring that settles at progress 1.
qreal springEase(qreal progress, qreal damping);
qreal springOpenEase(qreal progress);
qreal springCloseEase(qreal progress);
qreal springPillEase(qreal progress);

class Spring : public QAbstractAnimation {
public:
    explicit Spring(qreal value = 0) : position(value), goal(value) {}

    void onChange(std::function<void()> changed) { notify = std::move(changed); }
    QVariant currentValue() const { return position; }
    qreal value() const { return position; }
    qreal target() const { return goal; }

    // response is the undamped period in seconds; damping 1 is critically damped.
    void animateTo(qreal target, qreal response, qreal damping);
    void jumpTo(qreal value);
    int duration() const override { return -1; }

protected:
    void updateCurrentTime(int time) override;
    void updateState(State next, State previous) override;

private:
    qreal position, goal, velocity = 0;
    qreal stiffness = 0, friction = 0;
    int lastTime = 0;
    std::function<void()> notify;
};
