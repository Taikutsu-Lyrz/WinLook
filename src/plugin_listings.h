#pragma once

#include "plugin_catalog.h"

class LocalPlugin;

inline const auto agentStatusPluginId = QStringLiteral("agent-status");
inline const auto videoBookmarksPluginId = QStringLiteral("video-bookmarks");
inline const auto networkMeterPluginId = QStringLiteral("network-meter");
inline const auto screenToolsPluginId = QStringLiteral("screen-tools");
inline const auto peripheralBatteryPluginId = QStringLiteral("peripheral-battery");
inline const auto desktopWidgetsPluginId = QStringLiteral("desktop-widgets");
inline const auto downloadId = QStringLiteral("youtube-downloader");
inline const auto converterPluginId = QStringLiteral("file-converter");

LocalPlugin *optionalPlugin(const QString &id);
PluginEntry bundledPluginListing(const QString &id);
PluginEntry catalogListing(const PluginCatalog &pluginCatalog, const QString &id);
