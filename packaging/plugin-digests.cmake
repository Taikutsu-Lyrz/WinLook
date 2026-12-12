cmake_minimum_required(VERSION 3.24)

file(SHA256 "${NETWORK_DLL}" network_digest)
file(SHA256 "${BOOKMARKS_DLL}" bookmarks_digest)
file(SHA256 "${SCREEN_TOOLS_DLL}" screen_tools_digest)
file(SHA256 "${PERIPHERAL_DLL}" peripheral_digest)
file(SHA256 "${WIDGETS_DLL}" widgets_digest)
file(SHA256 "${DOWNLOADER_DLL}" downloader_digest)
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT
    "#pragma once\n#define WINLOOK_DOWNLOADER_DIGEST \"@downloader_digest@\"\n#define WINLOOK_NETWORK_DIGEST \"@network_digest@\"\n#define WINLOOK_BOOKMARKS_DIGEST \"@bookmarks_digest@\"\n#define WINLOOK_SCREEN_TOOLS_DIGEST \"@screen_tools_digest@\"\n#define WINLOOK_PERIPHERAL_DIGEST \"@peripheral_digest@\"\n#define WINLOOK_WIDGETS_DIGEST \"@widgets_digest@\"\n"
    @ONLY)
