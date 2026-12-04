cmake_minimum_required(VERSION 3.24)

file(SHA256 "${NETWORK_DLL}" network_digest)
file(SHA256 "${BOOKMARKS_DLL}" bookmarks_digest)
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT
    "#pragma once\n#define WINLOOK_NETWORK_DIGEST \"@network_digest@\"\n#define WINLOOK_BOOKMARKS_DIGEST \"@bookmarks_digest@\"\n"
    @ONLY)
