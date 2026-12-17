#include "plugin_listings.h"
#include "local_plugin.h"

LocalPlugin *optionalPlugin(const QString &id)
{
    if (id == downloadId)
        return &LocalPlugin::downloader();
    if (id == videoBookmarksPluginId)
        return &LocalPlugin::videoBookmarks();
    if (id == networkMeterPluginId)
        return &LocalPlugin::networkMeter();
    if (id == screenToolsPluginId)
        return &LocalPlugin::screenTools();
    if (id == peripheralBatteryPluginId)
        return &LocalPlugin::peripheralBattery();
    if (id == desktopWidgetsPluginId)
        return &LocalPlugin::desktopWidgets();
    return nullptr;
}

PluginEntry bundledPluginListing(const QString &id)
{
    if (id == downloadId)
        return {id, QStringLiteral("YouTube Downloader"), QStringLiteral("Save public videos as MP4 or MP3. WinLook installs yt-dlp, FFmpeg, and a JavaScript runtime for you."), {}, {}, {}, {}, 0};
    if (id == QStringLiteral("landrop"))
        return {id, QStringLiteral("LanDrop"), QStringLiteral("Share files from the pill with LanDrop, LocalSend, and compatible Quick Share devices."),
                {}, {}, {}, {}, 0};
    if (id == QStringLiteral("desktop-lyrics"))
        return {id, QStringLiteral("Desktop Lyrics"), QStringLiteral("Show synced lyrics on your desktop and adjust their style, placement, monitor, and timing."),
                {}, {}, {}, {}, 0};
    if (id == QStringLiteral("chrome-companion"))
        return {id, QStringLiteral("Chrome companion"), QStringLiteral("Add YouTube and YouTube Music metadata and playback controls to WinLook."),
                {}, {}, {}, {}, 0};
    if (id == agentStatusPluginId)
        return {id, QStringLiteral("Agent Status"), QStringLiteral("See coding agent activity and requests for attention in the pill."),
                {}, {}, {}, {}, 0};
    if (id == videoBookmarksPluginId)
        return {id, QStringLiteral("Video Bookmarks"), QStringLiteral("Save your spot in videos, articles, and PDFs."),
                {}, {}, {}, {}, 0};
    if (id == networkMeterPluginId)
        return {id, QStringLiteral("Network Meter"), QStringLiteral("Show live traffic and session totals for one Windows network adapter."),
                {}, {}, {}, {}, 0};
    if (id == desktopWidgetsPluginId)
        return {id, QStringLiteral("Desktop Widgets"), QStringLiteral("Add a system monitor and clock to the desktop, with a battery widget for supported peripherals."),
                {}, {}, {}, {}, 0};
    if (id == converterPluginId)
        return {id, QStringLiteral("File Converter"), QStringLiteral("Convert images, documents, and other files offline with a connected converter."),
                {}, {}, {}, {}, 0};
    if (id == screenToolsPluginId)
        return {id, QStringLiteral("Screen Tools"), QStringLiteral("Pick any pixel on screen to copy its #HEX color, or drag-select a region to copy text offline with Windows OCR."),
                {}, {}, {}, {}, 0};
    if (id == peripheralBatteryPluginId)
        return {id, QStringLiteral("Peripheral Battery"), QStringLiteral("Show battery percentage, charging status, and low-battery alerts for wireless peripherals."),
                {}, {}, {}, {}, 0};
    return {id, QStringLiteral("Plugin"), {}, {}, {}, {}, {}, 0};
}

PluginEntry catalogListing(const PluginCatalog &pluginCatalog, const QString &id)
{
    for (const auto &entry : pluginCatalog.entries()) {
        if (entry.id != id)
            continue;
        const auto *plugin = optionalPlugin(id);
        if (!plugin || !entry.compatibilityIssue.isEmpty() || (entry.asset == plugin->fileName() && plugin->matchesChecksum(entry.checksum)))
            return entry;
        auto incompatible = entry;
        incompatible.asset.clear();
        incompatible.compatibilityIssue = QStringLiteral("Catalog file does not match this WinLook build");
        return incompatible;
    }
    return bundledPluginListing(id);
}
