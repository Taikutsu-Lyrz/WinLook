#include "clipboard_history.h"

#include <QBuffer>
#include <QClipboard>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMimeData>
#include <QPixmap>
#include <QSaveFile>
#include <QSettings>
#include <QTimer>
#include <windows.h>
#include <algorithm>
#include <cstring>
#include <iterator>

namespace {
constexpr qsizetype maxEntries = 30;
constexpr qsizetype maxText = 16000;
constexpr qsizetype maxFormats = 12;
constexpr qsizetype maxUrls = 32;
constexpr qsizetype maxStore = 2 * 1024 * 1024;
constexpr qsizetype maxPng = 420 * 1024;
constexpr SIZE_T maxImageBytes = 64 * 1024 * 1024;
constexpr SIZE_T maxTextBytes = 1024 * 1024;
constexpr qint64 maxImagePixels = 16 * 1024 * 1024;

bool protectedFormat(const QString &name)
{
    const auto key = name.toLower();
    return key.contains(QStringLiteral("excludeclipboardcontentfrommonitorprocessing")) ||
           key.contains(QStringLiteral("org.nspasteboard.concealedtype")) ||
           key.contains(QStringLiteral("org.nspasteboard.transienttype")) ||
           key.contains(QStringLiteral("x-kde-passwordmanagerhint")) ||
           key.contains(QStringLiteral("clipboard viewer ignore")) ||
           key.contains(QStringLiteral("x-keepass"));
}

bool safeUrl(const QUrl &url)
{
    if (!url.isValid() || url.toEncoded().size() > 4096)
        return false;
    return url.isLocalFile() || ((url.scheme() == QStringLiteral("http") ||
        url.scheme() == QStringLiteral("https")) && !url.host().isEmpty() && url.userInfo().isEmpty());
}

bool saneImage(qint64 width, qint64 height)
{
    return width > 0 && height > 0 && width <= 8192 && height <= 8192 && width * height <= maxImagePixels;
}

void boundImage(ClipboardHistory::Entry &entry, QImage image)
{
    if (!saneImage(image.width(), image.height()))
        return;
    if (image.width() > 640 || image.height() > 640)
        image = image.scaled(640, 640, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    image = image.convertToFormat(QImage::Format_ARGB32);
    while (!image.isNull()) {
        QByteArray png;
        QBuffer buffer(&png);
        if (!buffer.open(QIODevice::WriteOnly) || !image.save(&buffer, "PNG"))
            break;
        if (png.size() <= maxPng) {
            entry.imageSize = image.size();
            entry.imagePng = std::move(png);
            return;
        }
        const auto size = image.size() * .7;
        if (size.width() < 8 || size.height() < 8)
            break;
        image = image.scaled(size, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
}

// Windows can republish a screenshot within seconds, changing the clipboard
// owner or available formats. Compare the bounded pixels instead of PNG metadata.
constexpr qint64 imageDuplicateWindowMs = 3000;

bool sameRecentImage(const ClipboardHistory::Entry &older, const ClipboardHistory::Entry &newer)
{
    const qint64 age = older.time.msecsTo(newer.time);
    return older.kind == QStringLiteral("image") && newer.kind == older.kind &&
        age >= 0 && age <= imageDuplicateWindowMs &&
        (older.source.isEmpty() || newer.source.isEmpty() || older.source == newer.source) &&
        older.imageSize.isValid() && older.imageSize == newer.imageSize &&
        (older.imagePng == newer.imagePng ||
         older.decodedImage().convertToFormat(QImage::Format_ARGB32) ==
             newer.decodedImage().convertToFormat(QImage::Format_ARGB32));
}

QByteArray serialize(const QList<ClipboardHistory::Entry> &items)
{
    QJsonArray rows;
    for (const auto &item : items) {
        QJsonArray urls;
        for (const auto &url : item.urls)
            urls.append(QString::fromUtf8(url.toEncoded()));
        rows.append(QJsonObject{
            {"kind", item.kind}, {"source", item.source}, {"text", item.text},
            {"time", item.time.toUTC().toString(Qt::ISODateWithMs)},
            {"formats", QJsonArray::fromStringList(item.formats)}, {"urls", urls},
            {"image", QString::fromLatin1(item.imagePng.toBase64())}});
    }
    return QJsonDocument(rows).toJson(QJsonDocument::Compact);
}

QString winOwner(DWORD pid)
{
    if (!pid)
        return {};
    const auto process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!process)
        return {};
    wchar_t path[1024] {};
    DWORD length = DWORD(std::size(path));
    const bool ok = QueryFullProcessImageNameW(process, 0, path, &length);
    CloseHandle(process);
    if (!ok || length == 0)
        return {};
    const auto owner = QFileInfo(QString::fromWCharArray(path, int(length))).completeBaseName().left(80);
    if (owner.compare(QStringLiteral("explorer"), Qt::CaseInsensitive) == 0)
        return QStringLiteral("File Explorer");
    return owner;
}

bool sensitiveOwner(const QString &name)
{
    static const QStringList known{
        QStringLiteral("1password"), QStringLiteral("keepass"), QStringLiteral("keepassxc"),
        QStringLiteral("bitwarden"), QStringLiteral("dashlane"), QStringLiteral("lastpass")};
    return known.contains(name.toLower());
}

struct NativeClipboard {
    enum State { Retry, Blocked, Ready };
    State state = Blocked;
    QString source;
    bool imageAllowed = true;
    bool textAllowed = true;
    bool urlsAllowed = true;
};

bool checkImageFormat(UINT format, bool png = false)
{
    if (!IsClipboardFormatAvailable(format))
        return true;
    const auto handle = GetClipboardData(format);
    if (!handle)
        return false;
    if (format == CF_BITMAP) {
        BITMAP bitmap{};
        return GetObjectW(handle, sizeof(bitmap), &bitmap) == sizeof(bitmap) &&
            saneImage(bitmap.bmWidth, bitmap.bmHeight);
    }
    const auto size = GlobalSize(handle);
    if (size <= 24 || size > maxImageBytes)
        return false;
    const auto *bytes = static_cast<const unsigned char *>(GlobalLock(handle));
    if (!bytes)
        return false;
    bool safe = false;
    if (png) {
        constexpr unsigned char signature[] = {137, 80, 78, 71, 13, 10, 26, 10};
        if (std::memcmp(bytes, signature, sizeof(signature)) == 0) {
            const auto big = [](const unsigned char *p) -> qint64 {
                return (qint64(p[0]) << 24) | (qint64(p[1]) << 16) | (qint64(p[2]) << 8) | p[3];
            };
            safe = saneImage(big(bytes + 16), big(bytes + 20));
        }
    } else {
        BITMAPINFOHEADER header{};
        if (size >= sizeof(header)) {
            std::memcpy(&header, bytes, sizeof(header));
            const auto height = qint64(header.biHeight);
            safe = header.biSize >= sizeof(header) && saneImage(header.biWidth, height < 0 ? -height : height);
        }
    }
    GlobalUnlock(handle);
    return safe;
}

bool checkGlobalSize(UINT format, SIZE_T limit)
{
    if (!format || !IsClipboardFormatAvailable(format))
        return true;
    const auto data = GetClipboardData(format);
    const auto size = data ? GlobalSize(data) : 0;
    return size > 0 && size <= limit;
}

NativeClipboard inspectWindowsClipboard(quint32 expected)
{
    // Owner is the window that supplied the clipboard, not the foreground window.
    if (!expected || GetClipboardSequenceNumber() != expected)
        return {};
    if (!OpenClipboard(nullptr))
        return {NativeClipboard::Retry};
    struct Close { ~Close() { CloseClipboard(); } } close;
    if (GetClipboardSequenceNumber() != expected)
        return {};
    const auto exclusion = RegisterClipboardFormatW(L"ExcludeClipboardContentFromMonitorProcessing");
    const auto include = RegisterClipboardFormatW(L"CanIncludeInClipboardHistory");
    if (!exclusion || !include || IsClipboardFormatAvailable(exclusion))
        return {};
    if (IsClipboardFormatAvailable(include)) {
        const auto handle = GetClipboardData(include);
        if (!handle || GlobalSize(handle) < sizeof(DWORD))
            return {};
        const auto *flag = static_cast<const DWORD *>(GlobalLock(handle));
        if (!flag)
            return {};
        const bool permitted = *flag == 1;
        GlobalUnlock(handle);
        if (!permitted)
            return {};
    }
    // Look for native opt-out metadata before asking for any clipboard payloads.
    wchar_t name[256];
    for (UINT format = EnumClipboardFormats(0); format; format = EnumClipboardFormats(format)) {
        const auto length = GetClipboardFormatNameW(format, name, int(std::size(name)));
        if (length > 0 && protectedFormat(QString::fromWCharArray(name, length)))
            return {};
    }
    DWORD pid = 0;
    if (const auto hwnd = GetClipboardOwner())
        GetWindowThreadProcessId(hwnd, &pid);
    const auto source = winOwner(pid);
    if (pid == GetCurrentProcessId() || sensitiveOwner(source))
        return {};
    const auto png = RegisterClipboardFormatW(L"PNG");
    const auto uri = RegisterClipboardFormatW(L"UniformResourceLocatorW");
    // Check declared sizes first. Oversize or unverifiable data falls back to format metadata only.
    const bool images = checkImageFormat(CF_DIBV5) && checkImageFormat(CF_DIB) &&
        checkImageFormat(CF_BITMAP) && (!png || checkImageFormat(png, true));
    return {NativeClipboard::Ready, source, images, checkGlobalSize(CF_UNICODETEXT, maxTextBytes) &&
        checkGlobalSize(CF_TEXT, maxTextBytes), checkGlobalSize(CF_HDROP, maxTextBytes) &&
        checkGlobalSize(uri, maxTextBytes)};
}

ClipboardHistory::Entry readMime(const QMimeData &mime, const QString &source,
                                  bool canImage, bool canText, bool canUrls)
{
    ClipboardHistory::Entry item;
    const auto formats = mime.formats();
    for (const auto &format : formats) {
        if (protectedFormat(format))
            return {};
        if (format.contains(QStringLiteral("CanIncludeInClipboardHistory"), Qt::CaseInsensitive) &&
            mime.data(format) != QByteArray("\x01\0\0\0", 4))
            return {};
    }
    item.source = source.simplified().left(80);
    item.time = QDateTime::currentDateTimeUtc();
    for (const auto &format : formats) {
        if (item.formats.size() == maxFormats)
            break;
        item.formats.append(format.left(96));
    }
    if (canImage && mime.hasImage()) {
        const auto image = mime.imageData();
        if (image.canConvert<QImage>())
            boundImage(item, qvariant_cast<QImage>(image));
        else if (image.canConvert<QPixmap>())
            boundImage(item, qvariant_cast<QPixmap>(image).toImage());
        if (!item.imagePng.isEmpty())
            item.kind = QStringLiteral("image");
    }
    if (item.kind.isEmpty() && canUrls && mime.hasUrls()) {
        for (const auto &url : mime.urls()) {
            if (item.urls.size() == maxUrls)
                break;
            if (safeUrl(url))
                item.urls.append(url);
        }
        if (!item.urls.isEmpty()) {
            item.kind = std::any_of(item.urls.cbegin(), item.urls.cend(),
                [](const QUrl &url) { return url.isLocalFile(); }) ? QStringLiteral("files") : QStringLiteral("link");
        }
    }
    if (item.kind.isEmpty() && canText && mime.hasText()) {
        item.text = mime.text().left(maxText);
        if (!item.text.isEmpty()) {
            const QUrl link(item.text.trimmed(), QUrl::StrictMode);
            if (!link.isLocalFile() && safeUrl(link)) {
                item.kind = QStringLiteral("link");
                item.urls.append(link);
            } else {
                item.kind = QStringLiteral("text");
            }
        }
    }
    if (item.kind.isEmpty() && !item.formats.isEmpty())
        item.kind = QStringLiteral("other");
    return item;
}
}

ClipboardHistory::ClipboardHistory(QSettings &settings, QObject *parent) : QObject(parent)
{
    const auto local = qEnvironmentVariable("LOCALAPPDATA");
    if (settings.format() == QSettings::IniFormat)
        storageFile = settings.fileName() + QStringLiteral(".clipboard-history.json");
    else if (!local.isEmpty())
        storageFile = QDir(local).filePath(QStringLiteral("WinLook/ClipboardHistory/history.json"));
    load();
    if (auto *clipboard = QGuiApplication::clipboard())
        connect(clipboard, &QClipboard::dataChanged, this, [this] { clipboardChanged(); });
}

void ClipboardHistory::setEnabled(bool enabled)
{
    tracking = enabled;
    ++captureGeneration;
}

void ClipboardHistory::clipboardChanged()
{
    if (!tracking || restoring)
        return;
    const auto generation = ++captureGeneration;
    if (QGuiApplication::platformName() != QStringLiteral("windows")) {
        capture(generation, 0, 0);
        return;
    }
    const quint32 sequence = GetClipboardSequenceNumber();
    // Clipboard owners can still hold the handle while Windows delivers the change.
    QTimer::singleShot(35, this, [this, generation, sequence] { capture(generation, sequence, 2); });
}

void ClipboardHistory::capture(quint64 generation, quint32 sequence, int attempts)
{
    if (!tracking || generation != captureGeneration)
        return;
    const bool windows = QGuiApplication::platformName() == QStringLiteral("windows");
    NativeClipboard native{NativeClipboard::Ready};
    if (windows) {
        native = inspectWindowsClipboard(sequence);
        if (native.state == NativeClipboard::Retry && attempts > 0) {
            QTimer::singleShot(35, this, [this, generation, sequence, attempts] { capture(generation, sequence, attempts - 1); });
            return;
        }
        if (native.state != NativeClipboard::Ready || GetClipboardSequenceNumber() != sequence)
            return;
    }
    const auto *mime = QGuiApplication::clipboard()->mimeData();
    if (!mime)
        return;
    auto item = readMime(*mime, native.source, native.imageAllowed, native.textAllowed, native.urlsAllowed);
    if (!item.kind.isEmpty() && generation == captureGeneration &&
        (!windows || GetClipboardSequenceNumber() == sequence))
        append(std::move(item));
}

ClipboardHistory::Entry ClipboardHistory::fromMimeData(const QMimeData &mime, const QString &source)
{
    return readMime(mime, source, true, true, true);
}

void ClipboardHistory::append(Entry item)
{
    if (item.kind == QStringLiteral("image")) {
        for (auto &old : items) {
            if (old.time.msecsTo(item.time) > imageDuplicateWindowMs)
                break;
            if (!sameRecentImage(old, item))
                continue;
            if (old.source.isEmpty() && !item.source.isEmpty()) {
                old.source = item.source;
                save();
                if (changed)
                    changed();
            }
            return;
        }
    }
    if (!items.isEmpty()) {
        const auto &old = items.front();
        if (old.kind == item.kind && old.text == item.text && old.urls == item.urls &&
            old.formats == item.formats && old.imagePng == item.imagePng && old.source == item.source &&
            old.time.msecsTo(item.time) >= 0 && old.time.msecsTo(item.time) < 650)
            return;
    }
    items.prepend(std::move(item));
    while (items.size() > maxEntries)
        items.removeLast();
    save();
    if (copied && !items.isEmpty()) {
        const auto latest = items.front();
        copied(latest);
    }
    if (changed)
        changed();
}

bool ClipboardHistory::clear()
{
    ++captureGeneration;
    if (!storageFile.isEmpty() && QFileInfo::exists(storageFile) && !QFile::remove(storageFile)) {
        QSaveFile empty(storageFile);
        if (!empty.open(QIODevice::WriteOnly) || empty.write("[]", 2) != 2 || !empty.commit())
            return false;
    }
    items.clear();
    if (changed)
        changed();
    return true;
}

bool ClipboardHistory::remove(qsizetype index)
{
    if (index < 0 || index >= items.size())
        return false;
    auto next = items;
    next.removeAt(index);
    if (!writeSnapshot(serialize(next)))
        return false;
    ++captureGeneration;
    items = std::move(next);
    if (changed)
        changed();
    return true;
}

bool ClipboardHistory::copyAgain(qsizetype index)
{
    if (index < 0 || index >= items.size())
        return false;
    const auto item = items.at(index);
    if (item.kind == QStringLiteral("other"))
        return false;
    QImage image;
    if (!item.imagePng.isEmpty()) {
        image = item.decodedImage();
        if (image.isNull())
            return false;
    }
    auto *mime = new QMimeData;
    if (!image.isNull())
        mime->setImageData(image);
    if (!item.urls.isEmpty())
        mime->setUrls(item.urls);
    if (!item.text.isEmpty())
        mime->setText(item.text);
    restoring = true;
    QGuiApplication::clipboard()->setMimeData(mime);
    restoring = false;
    return true;
}

void ClipboardHistory::save()
{
    auto bytes = serialize(items);
    while (bytes.size() > maxStore && items.size() > 1) {
        items.removeLast();
        bytes = serialize(items);
    }
    writeSnapshot(bytes);
}

bool ClipboardHistory::writeSnapshot(const QByteArray &bytes) const
{
    if (storageFile.isEmpty() || bytes.size() > maxStore ||
        !QDir().mkpath(QFileInfo(storageFile).absolutePath()))
        return false;
    QSaveFile file(storageFile);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    return file.write(bytes) == bytes.size() && file.commit();
}

void ClipboardHistory::load()
{
    QFile file(storageFile);
    if (storageFile.isEmpty() || !file.open(QIODevice::ReadOnly) || file.size() > maxStore)
        return;
    const auto rows = QJsonDocument::fromJson(file.read(maxStore + 1)).array();
    const QStringList kinds{QStringLiteral("text"), QStringLiteral("link"), QStringLiteral("files"),
        QStringLiteral("image"), QStringLiteral("other")};
    for (qsizetype i = 0; i < qMin(rows.size(), maxEntries); ++i) {
        const auto row = rows.at(i).toObject();
        Entry item;
        item.kind = row.value("kind").toString();
        item.time = QDateTime::fromString(row.value("time").toString(), Qt::ISODateWithMs);
        if (!kinds.contains(item.kind) || !item.time.isValid())
            continue;
        item.source = row.value("source").toString().left(80);
        item.text = row.value("text").toString().left(maxText);
        for (const auto &format : row.value("formats").toArray()) {
            if (item.formats.size() == maxFormats) break;
            item.formats.append(format.toString().left(96));
        }
        for (const auto &url : row.value("urls").toArray()) {
            if (item.urls.size() == maxUrls) break;
            const QUrl parsed(url.toString(), QUrl::StrictMode);
            if (safeUrl(parsed)) item.urls.append(parsed);
        }
        if (item.kind == QStringLiteral("image")) {
            item.imagePng = QByteArray::fromBase64(row.value("image").toString().toLatin1());
            if (item.imagePng.isEmpty() || item.imagePng.size() > maxPng)
                continue;
            QBuffer wrapped(&item.imagePng);
            if (!wrapped.open(QIODevice::ReadOnly))
                continue;
            QImageReader reader(&wrapped, "PNG");
            const auto size = reader.size();
            if (size.width() <= 0 || size.height() <= 0 || size.width() > 640 || size.height() > 640)
                continue;
            if (reader.read().isNull())
                continue;
            item.imageSize = size;
        }
        if (!items.isEmpty() && sameRecentImage(item, items.back())) {
            auto &newer = items.back();
            if (newer.source.isEmpty())
                newer.source = item.source;
            continue;
        }
        items.append(std::move(item));
    }
}

