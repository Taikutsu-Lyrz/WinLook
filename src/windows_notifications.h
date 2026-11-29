#pragma once

#include <QImage>
#include <QString>
#include <functional>
#include <memory>

struct WindowsNotification {
    QString app;
    QString title;
    QString body;
    QImage icon;
};

class WindowsNotifications {
public:
    enum class Access { Off, Checking, Allowed, Denied, Unavailable };

    WindowsNotifications();
    ~WindowsNotifications();
    void setEnabled(bool enabled, bool prompt = false);
    Access access() const;
#ifdef WINLOOK_TEST_FIXTURE
    static QImage appIconForTest(const QString &appId);
#endif
    std::function<void(WindowsNotification)> received;
    std::function<void(Access)> accessChanged;

private:
    struct State;
    std::unique_ptr<State> state;
};
