#pragma once

#include <QAbstractButton>
#include <QCoreApplication>
#include <QMouseEvent>
#include <cstdio>
#include <cstdlib>

inline void check(bool passed, const char *reason)
{
    if (!passed) {
        std::fprintf(stderr, "Check failed: %s\n", reason);
        std::exit(1);
    }
}

inline void sendPillMouse(QAbstractButton *button, QEvent::Type type)
{
    const QPointF local = button->rect().center();
    const QPointF global = button->mapToGlobal(local.toPoint());
    QMouseEvent event(type, local, global, Qt::LeftButton,
                      type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QCoreApplication::sendEvent(button, &event);
}
