#include "windows_notifications.h"

#include <QBuffer>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QCache>
#include <QHash>
#include <QImageReader>
#include <QPromise>
#include <QSet>
#include <QStringList>
#include <QThreadPool>
#include <QTimer>
#include <algorithm>
#include <chrono>
#include <utility>
#include <vector>
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <winrt/Windows.ApplicationModel.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.Notifications.h>
#include <winrt/Windows.UI.Notifications.Management.h>

namespace {
using namespace winrt::Windows::ApplicationModel;
using namespace winrt::Windows::Foundation;
using namespace winrt::Windows::Storage::Streams;
using namespace winrt::Windows::UI::Notifications;
using namespace winrt::Windows::UI::Notifications::Management;
using NativeNotification = winrt::Windows::UI::Notifications::UserNotification;
using NotificationList = Collections::IVectorView<NativeNotification>;

QString text(const winrt::hstring &value)
{
    return QString::fromWCharArray(value.c_str(), value.size());
}

QImage shellIcon(const winrt::hstring &appId)
{
    if (appId.empty())
        return {};
    winrt::com_ptr<IShellItemImageFactory> factory;
    if (FAILED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, appId.c_str(), IID_PPV_ARGS(factory.put())))) {
        const QFileInfo executable(text(appId));
        if (!executable.isAbsolute() || executable.absoluteFilePath().startsWith(QStringLiteral("//")) ||
            executable.suffix().compare(QStringLiteral("exe"), Qt::CaseInsensitive) != 0 || !executable.isFile() ||
            FAILED(SHCreateItemFromParsingName(appId.c_str(), nullptr, IID_PPV_ARGS(factory.put()))))
            return {};
    }
    HBITMAP bitmap = nullptr;
    if (FAILED(factory->GetImage({64, 64}, SIIGBF_ICONONLY, &bitmap)))
        return {};
    const auto image = QImage::fromHBITMAP(bitmap);
    DeleteObject(bitmap);
    return image;
}

QImage displayLogo(const AppDisplayInfo &display)
{
    using namespace std::chrono_literals;
    const auto logo = display.GetLogo({64, 64});
    if (!logo)
        return {};
    const auto opening = logo.OpenReadAsync();
    if (opening.wait_for(900ms) != AsyncStatus::Completed)
        return {};
    const auto stream = opening.GetResults();
    const auto size = stream.Size();
    if (size == 0 || size > 1024 * 1024)
        return {};
    DataReader reader(stream.GetInputStreamAt(0));
    const auto loading = reader.LoadAsync(uint32_t(size));
    if (loading.wait_for(900ms) != AsyncStatus::Completed || loading.GetResults() != size)
        return {};
    QByteArray bytes(qsizetype(size), Qt::Uninitialized);
    auto *start = reinterpret_cast<uint8_t *>(bytes.data());
    reader.ReadBytes({start, start + size});
    QBuffer source(&bytes);
    source.open(QIODevice::ReadOnly);
    QImageReader image(&source);
    const auto dimensions = image.size();
    if (!dimensions.isValid() || dimensions.width() > 512 || dimensions.height() > 512)
        return {};
    return image.read();
}

QImage loadAppIcon(const winrt::hstring &appId, AppDisplayInfo display = nullptr)
{
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED)))
        return {};
    struct Apartment {
        ~Apartment() { CoUninitialize(); }
    } apartment;
    try {
        if (!display && !appId.empty()) {
            const auto app = AppInfo::GetFromAppUserModelId(appId);
            if (app)
                display = app.DisplayInfo();
        }
        if (display) {
            auto image = displayLogo(display);
            if (!image.isNull())
                return image;
        }
    } catch (const winrt::hresult_error &) {
        // The sender's logo may be unavailable even when its Shell entry still exists.
    }
    return shellIcon(appId);
}
}

struct WindowsNotifications::State {
    explicit State(WindowsNotifications &owner) : owner(owner)
    {
        timer.setSingleShot(true);
        timer.setTimerType(Qt::CoarseTimer);
        QObject::connect(&timer, &QTimer::timeout, &timer, [this] { poll(); });
    }

    void updateAccess(Access next)
    {
        if (status == next)
            return;
        status = next;
        if (next != Access::Allowed) {
            ++iconGeneration;
            waitingIcons.clear();
            loadingIcons.clear();
        }
        if (owner.accessChanged)
            owner.accessChanged(next);
    }

    void showQueued()
    {
        while (!waitingIcons.isEmpty() && !loadingIcons.value(waitingIcons.front().first)) {
            auto [key, toast] = waitingIcons.takeFirst();
            if (const auto *icon = icons.object(key))
                toast.icon = *icon;
            if (owner.received)
                owner.received(std::move(toast));
        }
    }

    void queueToast(const winrt::hstring &appId, const AppDisplayInfo &display, WindowsNotification toast)
    {
        const auto key = text(appId);
        if (waitingIcons.size() == 32)
            waitingIcons.takeFirst();
        waitingIcons.append({key, std::move(toast)});
        if (!icons.contains(key) && !loadingIcons.contains(key)) {
            loadingIcons.insert(key, true);
            auto *watcher = new QFutureWatcher<QImage>(&iconCallbacks);
            QObject::connect(watcher, &QFutureWatcher<QImage>::finished, &iconCallbacks, [this, watcher, key, generation = iconGeneration] {
                watcher->deleteLater();
                if (generation != iconGeneration)
                    return;
                loadingIcons.remove(key);
                auto image = watcher->result();
                if (!image.isNull()) {
                    const auto bytes = image.sizeInBytes();
                    icons.insert(key, new QImage(std::move(image)), bytes);
                }
                showQueued();
            });
            QTimer::singleShot(2400, watcher, [this, key, generation = iconGeneration] {
                if (generation != iconGeneration || !loadingIcons.contains(key))
                    return;
                loadingIcons[key] = false;
                showQueued();
            });
            QPromise<QImage> promise;
            watcher->setFuture(promise.future());
            promise.start();
            QThreadPool::globalInstance()->start([promise = std::move(promise), appId, display]() mutable {
                promise.addResult(loadAppIcon(appId, display));
                promise.finish();
            });
        }
        showQueued();
    }

    void read(const NotificationList &notifications)
    {
        std::vector<NativeNotification> added;
        for (const auto &notification : notifications) {
            if (notification.CreationTime() >= enabledAt && !seen.contains(notification.Id()))
                added.push_back(notification);
        }
        std::sort(added.begin(), added.end(), [](const auto &a, const auto &b) {
            return a.CreationTime() < b.CreationTime();
        });
        for (const auto &notification : std::as_const(added)) {
            const auto id = notification.Id();
            if (recent.size() == 512)
                seen.remove(recent.takeFirst());
            recent.append(id);
            seen.insert(id);
            try {
                const auto app = notification.AppInfo();
                const auto binding = notification.Notification().Visual().GetBinding(KnownNotificationBindings::ToastGeneric());
                if (!app || !binding)
                    continue;
                const auto appId = app.AppUserModelId();
                const auto key = text(appId);
                const auto display = app.DisplayInfo();
                auto name = text(display.DisplayName()).simplified().left(128);
                if (name == QStringLiteral("WinLook") || key == QStringLiteral("WinLook"))
                    continue;
                if (name.isEmpty())
                    name = QStringLiteral("Windows");
                QStringList lines;
                for (const auto &element : binding.GetTextElements()) {
                    const auto line = text(element.Text()).simplified().left(768);
                    if (!line.isEmpty() && !lines.contains(line))
                        lines.append(line);
                    if (lines.size() == 6)
                        break;
                }
                if (lines.isEmpty())
                    continue;
                const auto title = lines.takeFirst();
                queueToast(appId, display, {name, title, lines.join(u'\n'), {}, key});
            } catch (const winrt::hresult_error &) {
                // A sender can be uninstalled while Windows still retains its toast.
            }
        }
    }

    void poll()
    {
        try {
            if (!listener)
                listener = UserNotificationListener::Current();
            if (permission && permission.Status() == AsyncStatus::Started) {
                timer.start(160);
                return;
            }
            permission = nullptr;
            const auto permitted = listener.GetAccessStatus();
            if (permitted == UserNotificationListenerAccessStatus::Unspecified && askForAccess) {
                askForAccess = false;
                permission = listener.RequestAccessAsync();
                timer.start(160);
                return;
            }
            askForAccess = false;
            if (permitted != UserNotificationListenerAccessStatus::Allowed) {
                listing = nullptr;
                enabledAt = winrt::clock::now();
                updateAccess(Access::Denied);
                timer.start(5000);
                return;
            }
            updateAccess(Access::Allowed);
            if (!listing) {
                listing = listener.GetNotificationsAsync(NotificationKinds::Toast);
                timer.start(90);
                return;
            }
            if (listing.Status() == AsyncStatus::Started) {
                timer.start(160);
                return;
            }
            auto finished = std::exchange(listing, nullptr);
            read(finished.GetResults());
            timer.start(1400);
        } catch (const winrt::hresult_error &) {
            listing = nullptr;
            permission = nullptr;
            listener = nullptr;
            updateAccess(Access::Unavailable);
            timer.start(5000);
        }
    }

    WindowsNotifications &owner;
    QTimer timer;
    Access status = Access::Off;
    bool askForAccess = false;
    DateTime enabledAt{};
    UserNotificationListener listener{nullptr};
    IAsyncOperation<UserNotificationListenerAccessStatus> permission{nullptr};
    IAsyncOperation<NotificationList> listing{nullptr};
    QSet<quint32> seen;
    QList<quint32> recent;
    QCache<QString, QImage> icons{2 * 1024 * 1024};
    quint64 iconGeneration = 0;
    QList<std::pair<QString, WindowsNotification>> waitingIcons;
    QHash<QString, bool> loadingIcons;
    QObject iconCallbacks;
};

WindowsNotifications::WindowsNotifications() : state(std::make_unique<State>(*this)) {}
WindowsNotifications::~WindowsNotifications() = default;

WindowsNotifications::Access WindowsNotifications::access() const
{
    return state->status;
}

void WindowsNotifications::queueWithAppIcon(const QString &appId, WindowsNotification notice)
{
    state->queueToast(winrt::hstring(appId.toStdWString()), nullptr, std::move(notice));
}

bool WindowsNotifications::openSender(const QString &appId)
{
    if (appId.isEmpty() || appId.size() > 1024 || appId.contains(QChar::Null))
        return false;
    const auto identity = appId.toStdWString();
    winrt::com_ptr<IShellItem> item;
    if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, 0, identity.c_str(), IID_PPV_ARGS(item.put())))) {
        PIDLIST_ABSOLUTE identifier = nullptr;
        if (SUCCEEDED(SHGetIDListFromObject(item.get(), &identifier))) {
            SHELLEXECUTEINFOW launch{};
            launch.cbSize = sizeof(launch);
            launch.fMask = SEE_MASK_INVOKEIDLIST | SEE_MASK_FLAG_NO_UI;
            launch.lpIDList = identifier;
            launch.nShow = SW_SHOWNORMAL;
            const bool opened = ShellExecuteExW(&launch);
            CoTaskMemFree(identifier);
            return opened;
        }
    }
    return false;
}

#ifdef WINLOOK_TEST_FIXTURE
QImage WindowsNotifications::appIconForTest(const QString &appId)
{
    return loadAppIcon(winrt::hstring(appId.toStdWString()));
}
#endif

void WindowsNotifications::setEnabled(bool enabled, bool prompt)
{
    state->timer.stop();
    if (state->listing) {
        try { state->listing.Cancel(); } catch (const winrt::hresult_error &) {}
        state->listing = nullptr;
    }
    state->askForAccess = enabled && prompt;
    if (enabled) {
        state->enabledAt = winrt::clock::now();
        state->updateAccess(Access::Checking);
        state->timer.start(0);
    } else {
        state->permission = nullptr;
        state->seen.clear();
        state->recent.clear();
        state->icons.clear();
        state->updateAccess(Access::Off);
    }
}
