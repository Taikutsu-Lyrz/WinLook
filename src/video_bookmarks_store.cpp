#include <QByteArray>
#include <QSettings>

namespace {
const auto storageKey = QString::fromLatin1("Plugins/video-bookmarks/Items");
}

extern "C" __declspec(dllexport) void readBookmarkStorage(QSettings &settings, QByteArray &output)
{
    output = settings.value(storageKey).toByteArray();
}

extern "C" __declspec(dllexport) bool writeBookmarkStorage(QSettings &settings, const QByteArray &input)
{
    settings.setValue(storageKey, input);
    settings.sync();
    return settings.status() == QSettings::NoError;
}
