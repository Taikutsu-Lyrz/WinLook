#include "landrop_bridge.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QLocalSocket>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTimer>
#include <QVersionNumber>
#include <memory>
#include <utility>
#include <windows.h>

namespace {
constexpr qint64 maxReply = 2 * 1024 * 1024;

QVersionNumber helperVersion(const QString &program)
{
    if (program.isEmpty())
        return {};
    QFile file(QFileInfo(program).absolutePath() + QStringLiteral("/plugin-version.txt"));
    return file.open(QIODevice::ReadOnly)
        ? QVersionNumber::fromString(QString::fromLatin1(file.read(64)).trimmed()) : QVersionNumber{};
}

QString pipeName()
{
    const auto profile = qEnvironmentVariable("LOCALAPPDATA").toUtf8();
    if (profile.isEmpty())
        return {};
    return QStringLiteral("WinLook-LanDrop-v1-")
        + QString::fromLatin1(QCryptographicHash::hash(profile, QCryptographicHash::Sha256).toHex());
}

bool pipeServerIsCurrentUser(const QLocalSocket &socket)
{
    // On Windows, QLocalSocket exposes the connected named pipe's HANDLE.
    const auto pipe = reinterpret_cast<HANDLE>(socket.socketDescriptor());
    ULONG serverId = 0;
    if (!GetNamedPipeServerProcessId(pipe, &serverId))
        return false;

    const std::unique_ptr<void, decltype(&CloseHandle)> server(
        OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, serverId), &CloseHandle);
    HANDLE rawToken = nullptr;
    if (!server || !OpenProcessToken(server.get(), TOKEN_QUERY, &rawToken))
        return false;
    const std::unique_ptr<void, decltype(&CloseHandle)> token(rawToken, &CloseHandle);

    constexpr DWORD size = sizeof(TOKEN_USER) + SECURITY_MAX_SID_SIZE;
    alignas(TOKEN_USER) BYTE serverUser[size];
    alignas(TOKEN_USER) BYTE currentUser[size];
    DWORD used = 0;
    if (!GetTokenInformation(token.get(), TokenUser, serverUser, size, &used)
        || !GetTokenInformation(GetCurrentProcessToken(), TokenUser, currentUser, size, &used))
        return false;
    return EqualSid(reinterpret_cast<const TOKEN_USER *>(serverUser)->User.Sid,
                    reinterpret_cast<const TOKEN_USER *>(currentUser)->User.Sid);
}
}

void LanDropBridge::request(const QJsonObject &request, Reply reply, int timeoutMs)
{
    const auto name = pipeName();
    if (name.isEmpty()) {
        reply({}, QStringLiteral("Windows user profile is unavailable"));
        return;
    }

    auto *socket = new QLocalSocket(this);
    socket->setReadBufferSize(maxReply + 1);
    auto *timer = new QTimer(socket);
    timer->setSingleShot(true);
    struct RequestState {
        Reply reply;
        bool peerVerified = false;
    };
    const auto state = std::make_shared<RequestState>(RequestState{std::move(reply)});
    const auto finish = [socket, timer, state](QJsonObject result, QString error = {}) {
        auto callback = std::exchange(state->reply, {});
        if (!callback)
            return;
        timer->stop();
        socket->deleteLater();
        callback(std::move(result), std::move(error));
    };
    const auto readReply = [socket, finish, state] {
        if (!state->peerVerified || !state->reply)
            return;
        if (!socket->canReadLine()) {
            if (socket->bytesAvailable() >= maxReply)
                finish({}, QStringLiteral("LanDrop sent an invalid response"));
            return;
        }
        const auto response = QJsonDocument::fromJson(socket->readLine(maxReply + 1));
        if (response.isObject())
            finish(response.object());
        else
            finish({}, QStringLiteral("LanDrop sent an invalid response"));
    };
    connect(socket, &QLocalSocket::connected, this, [socket, request, state, finish, readReply] {
        if (!state->reply)
            return;
        if (!pipeServerIsCurrentUser(*socket)) {
            socket->blockSignals(true);
            socket->abort();
            finish({}, QStringLiteral("Couldn’t verify the LanDrop connection"));
            return;
        }
        state->peerVerified = true;
        socket->write(QJsonDocument(request).toJson(QJsonDocument::Compact) + '\n');
        readReply();
    });
    connect(socket, &QLocalSocket::readyRead, this, readReply);
    const auto disconnected = [socket, finish, readReply, state] {
        if (state->peerVerified && socket->canReadLine())
            readReply();
        else
            finish({}, state->peerVerified ? QStringLiteral("Lost connection to the LanDrop helper")
                                          : QStringLiteral("Couldn’t connect to the LanDrop helper"));
    };
    connect(socket, &QLocalSocket::errorOccurred, this, disconnected);
    connect(socket, &QLocalSocket::disconnected, this, disconnected);
    connect(timer, &QTimer::timeout, this, [finish] { finish({}, QStringLiteral("LanDrop didn’t respond")); });
    timer->start(timeoutMs);
    socket->connectToServer(name, QIODevice::ReadWrite);
}

QString LanDropBridge::pluginFolder()
{
    const auto profile = qEnvironmentVariable("LOCALAPPDATA");
    return QDir::isAbsolutePath(profile)
        ? QDir(profile).filePath(QStringLiteral("WinLook/Plugins/LanDrop")) : QString{};
}

QString LanDropBridge::executable()
{
    const auto profile = qEnvironmentVariable("LOCALAPPDATA");
    const auto programIn = [](const QString &folder) {
        if (folder.isEmpty())
            return QString{};
        const auto program = QDir(folder).filePath(QStringLiteral("landrop-desktop.exe"));
        return QFileInfo(program).isExecutable() ? program : QString{};
    };
    const auto downloaded = programIn(pluginFolder());
    const auto bundled = programIn(QCoreApplication::applicationDirPath() + QStringLiteral("/LanDrop"));
    if (!bundled.isEmpty() && (downloaded.isEmpty() || helperVersion(bundled) > helperVersion(downloaded)))
        return bundled;
    if (!downloaded.isEmpty())
        return downloaded;
    return QDir::isAbsolutePath(profile) ? programIn(QDir(profile).filePath(QStringLiteral("LanDrop"))) : QString{};
}

QString LanDropBridge::installedVersion()
{
    return helperVersion(executable()).toString();
}

QString LanDropBridge::startBackground()
{
    const auto program = executable();
    if (program.isEmpty())
        return QStringLiteral("Install the LanDrop helper to share files");
    QProcess process;
    process.setProgram(program);
    process.setArguments({QStringLiteral("--winlook-background")});
    process.setWorkingDirectory(QFileInfo(program).absolutePath());
    const auto runtime = QFileInfo(program).absolutePath() + QStringLiteral("/quick-share/python.exe");
    if (QFileInfo(runtime).isExecutable()) {
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert(QStringLiteral("LANDROP_QUICK_SHARE_PYTHON"), runtime);
        process.setProcessEnvironment(environment);
    }
    process.setCreateProcessArgumentsModifier([](QProcess::CreateProcessArguments *args) {
        args->flags = (args->flags & ~CREATE_NEW_CONSOLE) | CREATE_NO_WINDOW;
    });
    return process.startDetached() ? QString{} : QStringLiteral("Couldn’t start the LanDrop helper");
}
