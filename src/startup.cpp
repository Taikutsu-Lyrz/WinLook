#include "startup.h"

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTimer>
#include <QXmlStreamWriter>
#include <iterator>
#include <optional>
#include <windows.h>
#include <sddl.h>
#include <shlobj.h>
#include <taskschd.h>
#include <wrl/client.h>

namespace {
const auto legacyKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const auto legacyName = QStringLiteral("WinLook");
const auto startupPreference = QStringLiteral("Startup/Enabled");
const auto signInArgument = QStringLiteral("--sign-in");
using Microsoft::WRL::ComPtr;

class ComApartment
{
public:
    ComApartment() : result(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)) {}
    ~ComApartment()
    {
        if (SUCCEEDED(result))
            CoUninitialize();
    }
    bool available() const { return SUCCEEDED(result) || result == RPC_E_CHANGED_MODE; }

private:
    HRESULT result;
};

QString startupShortcut()
{
    PWSTR folder = nullptr;
    const auto result = SHGetKnownFolderPath(FOLDERID_Startup, KF_FLAG_CREATE, nullptr, &folder);
    const auto path = SUCCEEDED(result) ? QDir(QString::fromWCharArray(folder)).filePath(QStringLiteral("WinLook.lnk"))
                                        : QString();
    CoTaskMemFree(folder);
    return path;
}

bool matchesStartupExecutable(const QString &target)
{
    const QFileInfo file(target);
    const auto expected = QFileInfo(QCoreApplication::applicationFilePath()).canonicalFilePath();
    return file.isAbsolute() && !expected.isEmpty()
        && file.canonicalFilePath().compare(expected, Qt::CaseInsensitive) == 0;
}

bool shortcutStartsWinLook(const QString &path)
{
    if (!QFileInfo(path).isShortcut())
        return false;
    const ComApartment apartment;
    if (!apartment.available())
        return false;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    wchar_t target[32768]{};
    wchar_t arguments[128]{};
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        && SUCCEEDED(link.As(&file))
        && SUCCEEDED(file->Load(QDir::toNativeSeparators(path).toStdWString().c_str(), STGM_READ))
        && SUCCEEDED(link->GetArguments(arguments, std::size(arguments)))
        && (!arguments[0] || QString::fromWCharArray(arguments) == signInArgument)
        && SUCCEEDED(link->GetPath(target, std::size(target), nullptr, 0))
        && matchesStartupExecutable(QString::fromWCharArray(target));
}

bool saveShortcut(const QString &path)
{
    const QFileInfo executable(QCoreApplication::applicationFilePath());
    const auto target = QDir::toNativeSeparators(executable.absoluteFilePath()).toStdWString();
    const auto workingDirectory = QDir::toNativeSeparators(executable.absolutePath()).toStdWString();
    const auto linkPath = QDir::toNativeSeparators(path).toStdWString();
    const ComApartment apartment;
    if (!apartment.available())
        return false;

    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    return SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))
        && SUCCEEDED(link->SetPath(target.c_str()))
        && SUCCEEDED(link->SetArguments(L"--sign-in"))
        && SUCCEEDED(link->SetWorkingDirectory(workingDirectory.c_str()))
        && SUCCEEDED(link->SetDescription(L"Open WinLook when you sign in"))
        && SUCCEEDED(link.As(&file))
        && SUCCEEDED(file->Save(linkPath.c_str(), TRUE));
}

bool ownsLegacyEntry(const QSettings &legacy)
{
    const auto command = legacy.value(legacyName).toString().trimmed();
    if (command.size() < 3 || !command.startsWith(u'"') || !command.endsWith(u'"'))
        return false;
    const auto path = command.mid(1, command.size() - 2);
    return !path.contains(u'"') && matchesStartupExecutable(path);
}

bool removeLegacyEntry(QSettings &legacy)
{
    if (!ownsLegacyEntry(legacy))
        return true;
    legacy.remove(legacyName);
    legacy.sync();
    return legacy.status() == QSettings::NoError;
}

QString currentUserSid()
{
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
        return {};
    DWORD size = 0;
    GetTokenInformation(token, TokenUser, nullptr, 0, &size);
    QByteArray buffer(size, Qt::Uninitialized);
    const bool read = size && GetTokenInformation(token, TokenUser, buffer.data(), size, &size);
    CloseHandle(token);
    LPWSTR sid = nullptr;
    if (!read || !ConvertSidToStringSidW(reinterpret_cast<const TOKEN_USER *>(buffer.constData())->User.Sid, &sid))
        return {};
    const auto result = QString::fromWCharArray(sid);
    LocalFree(sid);
    return result;
}

class AutomationString
{
public:
    AutomationString() = default;
    explicit AutomationString(const QString &text)
        : value(SysAllocStringLen(reinterpret_cast<const wchar_t *>(text.utf16()), UINT(text.size()))) {}
    ~AutomationString() { SysFreeString(value); }
    AutomationString(const AutomationString &) = delete;
    AutomationString &operator=(const AutomationString &) = delete;
    BSTR value = nullptr;
    QString text() const { return value ? QString::fromWCharArray(value, SysStringLen(value)) : QString(); }
};

QString startupTaskXml(const QString &sid, const QFileInfo &executable)
{
    QString xml;
    QXmlStreamWriter out(&xml);
    out.writeStartElement(QStringLiteral("Task"));
    out.writeDefaultNamespace(QStringLiteral("http://schemas.microsoft.com/windows/2004/02/mit/task"));
    out.writeAttribute(QStringLiteral("version"), QStringLiteral("1.2"));
    out.writeStartElement(QStringLiteral("RegistrationInfo"));
    out.writeTextElement(QStringLiteral("Description"), QStringLiteral("Open WinLook when this user signs in."));
    out.writeEndElement();
    out.writeStartElement(QStringLiteral("Triggers"));
    out.writeStartElement(QStringLiteral("LogonTrigger"));
    out.writeTextElement(QStringLiteral("UserId"), sid);
    out.writeEndElement();
    out.writeEndElement();
    out.writeStartElement(QStringLiteral("Principals"));
    out.writeStartElement(QStringLiteral("Principal"));
    out.writeAttribute(QStringLiteral("id"), QStringLiteral("CurrentUser"));
    out.writeTextElement(QStringLiteral("UserId"), sid);
    out.writeTextElement(QStringLiteral("LogonType"), QStringLiteral("InteractiveToken"));
    out.writeTextElement(QStringLiteral("RunLevel"), QStringLiteral("LeastPrivilege"));
    out.writeEndElement();
    out.writeEndElement();
    out.writeStartElement(QStringLiteral("Settings"));
    out.writeTextElement(QStringLiteral("MultipleInstancesPolicy"), QStringLiteral("IgnoreNew"));
    out.writeTextElement(QStringLiteral("DisallowStartIfOnBatteries"), QStringLiteral("false"));
    out.writeTextElement(QStringLiteral("StopIfGoingOnBatteries"), QStringLiteral("false"));
    out.writeTextElement(QStringLiteral("ExecutionTimeLimit"), QStringLiteral("PT0S"));
    out.writeTextElement(QStringLiteral("Priority"), QStringLiteral("5"));
    out.writeEndElement();
    out.writeStartElement(QStringLiteral("Actions"));
    out.writeAttribute(QStringLiteral("Context"), QStringLiteral("CurrentUser"));
    out.writeStartElement(QStringLiteral("Exec"));
    out.writeTextElement(QStringLiteral("Command"), QDir::toNativeSeparators(executable.absoluteFilePath()));
    out.writeTextElement(QStringLiteral("Arguments"), signInArgument);
    out.writeTextElement(QStringLiteral("WorkingDirectory"), QDir::toNativeSeparators(executable.absolutePath()));
    out.writeEndElement();
    out.writeEndElement();
    out.writeEndElement();
    return xml;
}

enum class TaskState { Unavailable, Missing, Foreign, Disabled, Enabled };

class StartupTask
{
public:
    StartupTask() : sid(currentUserSid()), name(QStringLiteral("WinLook.ControlCenter.") + sid)
    {
        if (!apartment.available() || sid.isEmpty())
            return;
        ComPtr<ITaskService> service;
        const VARIANT empty{};
        const AutomationString root(QStringLiteral("\\"));
        if (SUCCEEDED(CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&service))) &&
            SUCCEEDED(service->Connect(empty, empty, empty, empty)))
            service->GetFolder(root.value, &folder);
    }

    TaskState state() const
    {
        if (!folder)
            return TaskState::Unavailable;
        ComPtr<IRegisteredTask> task;
        const auto result = folder->GetTask(name.value, &task);
        if (result == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND))
            return TaskState::Missing;
        if (FAILED(result))
            return TaskState::Unavailable;

        ComPtr<ITaskDefinition> definition;
        ComPtr<IActionCollection> actions;
        ComPtr<IAction> firstAction;
        ComPtr<IExecAction> executable;
        LONG count = 0;
        AutomationString path, arguments;
        if (FAILED(task->get_Definition(&definition)) || FAILED(definition->get_Actions(&actions)) ||
            FAILED(actions->get_Count(&count)) || count != 1 || FAILED(actions->get_Item(1, &firstAction)) ||
            FAILED(firstAction.As(&executable)) || FAILED(executable->get_Path(&path.value)) ||
            FAILED(executable->get_Arguments(&arguments.value)) || arguments.text() != signInArgument ||
            !matchesStartupExecutable(path.text()))
            return TaskState::Foreign;
        VARIANT_BOOL enabled = VARIANT_FALSE;
        if (FAILED(task->get_Enabled(&enabled)))
            return TaskState::Unavailable;
        return enabled ? TaskState::Enabled : TaskState::Disabled;
    }

    bool enable(TaskState current) const
    {
        if (current == TaskState::Enabled)
            return true;
        if (current != TaskState::Missing && current != TaskState::Disabled)
            return false;

        const AutomationString user(sid);
        const AutomationString xml(startupTaskXml(sid, QFileInfo(QCoreApplication::applicationFilePath())));
        VARIANT identity{};
        identity.vt = VT_BSTR;
        identity.bstrVal = user.value;
        const VARIANT empty{};
        ComPtr<IRegisteredTask> registered;
        const LONG flags = (current == TaskState::Missing ? TASK_CREATE : TASK_UPDATE) |
                           TASK_IGNORE_REGISTRATION_TRIGGERS;
        return SUCCEEDED(folder->RegisterTask(name.value, xml.value, flags, identity, empty,
                                             TASK_LOGON_INTERACTIVE_TOKEN, empty, &registered)) &&
               state() == TaskState::Enabled;
    }

    bool remove(TaskState current) const
    {
        return (current != TaskState::Enabled && current != TaskState::Disabled) ||
               SUCCEEDED(folder->DeleteTask(name.value, 0));
    }

private:
    const ComApartment apartment;
    const QString sid;
    const AutomationString name;
    ComPtr<ITaskFolder> folder;
};

bool saveStartupPreference(bool enabled)
{
    QSettings preferences;
    preferences.setValue(startupPreference, enabled ? 1 : 0);
    preferences.sync();
    return preferences.status() == QSettings::NoError;
}
}

namespace {
std::optional<bool> cachedStartsAtSignIn;
QElapsedTimer startupCacheTimer;

void invalidateStartupCache()
{
    cachedStartsAtSignIn.reset();
    startupCacheTimer.invalidate();
}
} // namespace

bool startsAtSignIn()
{
    const QSettings preferences;
    const auto choice = preferences.value(startupPreference);
    if (choice.isValid() && !choice.toBool())
        return false;
    if (cachedStartsAtSignIn.has_value() && startupCacheTimer.isValid() && startupCacheTimer.elapsed() < 60'000)
        return *cachedStartsAtSignIn;
    bool result = false;
    const auto state = StartupTask().state();
    if (state == TaskState::Enabled || state == TaskState::Disabled) {
        result = state == TaskState::Enabled;
    } else {
        QSettings legacy(legacyKey, QSettings::NativeFormat);
        result = shortcutStartsWinLook(startupShortcut()) || ownsLegacyEntry(legacy);
    }
    cachedStartsAtSignIn = result;
    startupCacheTimer.start();
    return result;
}

bool setStartsAtSignIn(bool enabled)
{
    invalidateStartupCache();
    const StartupTask task;
    const auto state = task.state();
    const auto path = startupShortcut();
    QSettings legacy(legacyKey, QSettings::NativeFormat);
    const bool ownsShortcut = shortcutStartsWinLook(path);
    if (!enabled) {
        // If the scheduler is temporarily unavailable, a remaining task sees this
        // preference and exits before creating the window.
        if (!saveStartupPreference(false))
            return false;
        const bool removedTask = task.remove(state);
        const bool removedLegacy = removeLegacyEntry(legacy);
        const bool removedShortcut = !ownsShortcut || QFile::remove(path);
        const bool ok = removedTask && removedLegacy && removedShortcut;
        if (ok) {
            cachedStartsAtSignIn = false;
            startupCacheTimer.start();
        }
        return ok;
    }

    if (task.enable(state)) {
        if (ownsShortcut)
            QFile::remove(path);
        removeLegacyEntry(legacy);
    } else {
        if (!ownsShortcut && !ownsLegacyEntry(legacy)) {
            const QFileInfo shortcut(path);
            if (path.isEmpty() || shortcut.isShortcut() || shortcut.isSymbolicLink() || shortcut.exists() ||
                !saveShortcut(path) || !shortcutStartsWinLook(path))
                return false;
        }
    }
    const bool ok = saveStartupPreference(true);
    if (ok) {
        cachedStartsAtSignIn = true;
        startupCacheTimer.start();
    }
    return ok;
}

void migrateStartupRegistration()
{
    invalidateStartupCache();
    const QSettings preferences;
    const auto choice = preferences.value(startupPreference);
    if (choice.isValid() && !choice.toBool())
        return;

    const auto path = startupShortcut();
    const bool ownsShortcut = shortcutStartsWinLook(path);
    QSettings legacy(legacyKey, QSettings::NativeFormat);
    if (!choice.toBool() && !ownsShortcut && !ownsLegacyEntry(legacy))
        return;

    const auto state = StartupTask().state();
    if (state == TaskState::Enabled || state == TaskState::Disabled) {
        if (ownsShortcut)
            QFile::remove(path);
        removeLegacyEntry(legacy);
    } else {
        setStartsAtSignIn(true);
    }
}

bool signInLaunchAllowed()
{
    const QSettings preferences;
    return preferences.value(startupPreference, true).toBool();
}

void prioritizeStartup()
{
    const auto process = GetCurrentProcess();
    if (GetPriorityClass(process) != NORMAL_PRIORITY_CLASS ||
        !SetPriorityClass(process, ABOVE_NORMAL_PRIORITY_CLASS))
        return;
    QTimer::singleShot(30'000, QCoreApplication::instance(), [] {
        const auto current = GetCurrentProcess();
        if (GetPriorityClass(current) == ABOVE_NORMAL_PRIORITY_CLASS)
            SetPriorityClass(current, NORMAL_PRIORITY_CLASS);
    });
}
