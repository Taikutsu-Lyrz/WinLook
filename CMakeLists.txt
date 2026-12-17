cmake_minimum_required(VERSION 3.24)
project(WinLook VERSION 0.2.15 LANGUAGES C CXX)

set(WINLOOK_UPDATE_REPOSITORY "Taikutsu-Lyrz/WinLook" CACHE STRING "GitHub owner/repository for WinLook update checks")
set(WINLOOK_UPDATE_SIGNER_SHA256 "" CACHE STRING "SHA-256 fingerprint of the WinLook installer signing certificate")
string(LENGTH "${WINLOOK_UPDATE_SIGNER_SHA256}" winlook_signer_length)
if(NOT WINLOOK_UPDATE_SIGNER_SHA256 STREQUAL "" AND
    (NOT winlook_signer_length EQUAL 64 OR NOT WINLOOK_UPDATE_SIGNER_SHA256 MATCHES "^[A-Fa-f0-9]+$"))
    message(FATAL_ERROR "WINLOOK_UPDATE_SIGNER_SHA256 must be a 64-digit hexadecimal certificate fingerprint.")
endif()
if(NOT WINLOOK_UPDATE_REPOSITORY STREQUAL "" AND
    NOT WINLOOK_UPDATE_REPOSITORY MATCHES "^[A-Za-z0-9][A-Za-z0-9-]*/[A-Za-z0-9_][A-Za-z0-9_.-]*$")
    message(FATAL_ERROR "WINLOOK_UPDATE_REPOSITORY must be a GitHub owner/repository, for example owner/WinLook.")
endif()

if(NOT WIN32 OR NOT MSVC)
    message(FATAL_ERROR "WinLook requires Windows and MSVC.")
endif()
enable_language(RC)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
find_package(Qt6 6.8 REQUIRED COMPONENTS Widgets Svg Network)
qt_standard_project_setup()

include(FetchContent)
FetchContent_Declare(libyaml
    URL https://codeload.github.com/yaml/libyaml/tar.gz/refs/tags/0.2.5
    URL_HASH SHA256=fa240dbf262be053f3898006d502d514936c818e422afdcf33921c63bed9bf2e
    DOWNLOAD_EXTRACT_TIMESTAMP TRUE
    SOURCE_SUBDIR cmake
)
FetchContent_MakeAvailable(libyaml)
add_library(winlook_yaml STATIC)
foreach(unit api dumper emitter loader parser reader scanner writer)
    target_sources(winlook_yaml PRIVATE "${libyaml_SOURCE_DIR}/src/${unit}.c")
endforeach()
target_include_directories(winlook_yaml SYSTEM PUBLIC "${libyaml_SOURCE_DIR}/include")
target_compile_definitions(winlook_yaml PUBLIC YAML_DECLARE_STATIC PRIVATE _CRT_SECURE_NO_WARNINGS
    YAML_VERSION_MAJOR=0 YAML_VERSION_MINOR=2 YAML_VERSION_PATCH=5 YAML_VERSION_STRING="0.2.5")

option(WINLOOK_TEST_FIXTURE "Build the offscreen UI regression fixture" OFF)
add_library(WinLookNetworkMeter MODULE src/network_meter_windows.cpp)
add_library(WinLookVideoBookmarks MODULE src/video_bookmarks_store.cpp)
add_library(WinLookScreenTools MODULE src/screen_tools_windows.cpp)
add_library(WinLookPeripheralBattery MODULE src/peripheral_battery_windows.cpp)
add_library(WinLookDesktopWidgets MODULE src/desktop_widgets_windows.cpp)
add_library(WinLookDownloader MODULE src/youtube_downloader.cpp src/youtube_downloader.h)
target_link_libraries(WinLookDownloader PRIVATE Qt6::Network)
foreach(module WinLookDownloader WinLookNetworkMeter WinLookVideoBookmarks WinLookScreenTools WinLookPeripheralBattery WinLookDesktopWidgets)
    target_compile_options(${module} PRIVATE /utf-8 /W4)
    target_compile_definitions(${module} PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
    target_link_libraries(${module} PRIVATE Qt6::Core)
    set_target_properties(${module} PROPERTIES RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/optional-plugins"
        LIBRARY_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/optional-plugins")
endforeach()
target_link_libraries(WinLookNetworkMeter PRIVATE iphlpapi)
target_link_libraries(WinLookScreenTools PRIVATE Qt6::Gui windowsapp ole32)
target_link_libraries(WinLookPeripheralBattery PRIVATE cfgmgr32 windowsapp ole32 setupapi hid)
target_link_libraries(WinLookDesktopWidgets PRIVATE Qt6::Gui Qt6::Widgets dxgi iphlpapi ole32 oleaut32 wbemuuid advapi32)
set(WINLOOK_PUBLISHED_PLUGIN_DIR "" CACHE PATH "Folder with verified, compatible release plugin DLLs")
if(WINLOOK_PUBLISHED_PLUGIN_DIR)
    set(network_dll "${WINLOOK_PUBLISHED_PLUGIN_DIR}/WinLookNetworkMeter.dll")
    set(bookmarks_dll "${WINLOOK_PUBLISHED_PLUGIN_DIR}/WinLookVideoBookmarks.dll")
    set(plugin_digest_dependencies "${network_dll}" "${bookmarks_dll}")
else()
    set(network_dll "$<TARGET_FILE:WinLookNetworkMeter>")
    set(bookmarks_dll "$<TARGET_FILE:WinLookVideoBookmarks>")
    set(plugin_digest_dependencies WinLookNetworkMeter WinLookVideoBookmarks)
endif()
set(plugin_digests "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>/plugin_digests.h")
set(WINLOOK_ADDON_PLUGIN_DIR "" CACHE PATH "Folder with verified Screen Tools, Peripheral Battery and Desktop Widgets DLLs")
if(WINLOOK_ADDON_PLUGIN_DIR)
    set(screen_tools_dll "${WINLOOK_ADDON_PLUGIN_DIR}/WinLookScreenTools.dll")
    set(peripheral_dll "${WINLOOK_ADDON_PLUGIN_DIR}/WinLookPeripheralBattery.dll")
    set(widgets_dll "${WINLOOK_ADDON_PLUGIN_DIR}/WinLookDesktopWidgets.dll")
    list(APPEND plugin_digest_dependencies "${screen_tools_dll}" "${peripheral_dll}" "${widgets_dll}")
else()
    set(screen_tools_dll "$<TARGET_FILE:WinLookScreenTools>")
    set(peripheral_dll "$<TARGET_FILE:WinLookPeripheralBattery>")
    set(widgets_dll "$<TARGET_FILE:WinLookDesktopWidgets>")
    list(APPEND plugin_digest_dependencies WinLookScreenTools WinLookPeripheralBattery WinLookDesktopWidgets)
endif()
set(WINLOOK_DOWNLOADER_DLL "" CACHE FILEPATH "Verified optional downloader for release builds")
if(WINLOOK_DOWNLOADER_DLL)
    list(APPEND plugin_digest_dependencies "${WINLOOK_DOWNLOADER_DLL}")
else()
    set(WINLOOK_DOWNLOADER_DLL "$<TARGET_FILE:WinLookDownloader>")
    list(APPEND plugin_digest_dependencies WinLookDownloader)
endif()
add_custom_command(OUTPUT "${plugin_digests}"
    COMMAND "${CMAKE_COMMAND}"
        "-DDOWNLOADER_DLL=${WINLOOK_DOWNLOADER_DLL}"
        "-DNETWORK_DLL=${network_dll}" "-DBOOKMARKS_DLL=${bookmarks_dll}"
        "-DSCREEN_TOOLS_DLL=${screen_tools_dll}" "-DPERIPHERAL_DLL=${peripheral_dll}" "-DWIDGETS_DLL=${widgets_dll}"
        "-DOUTPUT=${plugin_digests}" -P "${CMAKE_CURRENT_SOURCE_DIR}/packaging/plugin-digests.cmake"
    DEPENDS ${plugin_digest_dependencies} packaging/plugin-digests.cmake
    VERBATIM)
set(winlook_entry src/main.cpp)
if(WINLOOK_TEST_FIXTURE)
    set(winlook_entry src/youtube_check.cpp src/plugin_catalog_check.cpp)
endif()
qt_add_executable(WinLook WIN32
    ${winlook_entry}
    assets/WinLook.rc
    src/startup.cpp
    src/startup.h
    src/control_center.cpp
    src/clipboard_history.cpp
    src/clipboard_history.h
    src/download_engine.h
    src/youtube_downloader.cpp
    src/youtube_downloader.h
    src/agent_status.cpp
    src/agent_status.h
    src/video_bookmarks.cpp
    src/video_bookmarks.h
    src/network_meter.cpp
    src/network_meter.h
    src/desktop_widgets.cpp
    src/desktop_widgets.h
    src/peripheral_battery.cpp
    src/peripheral_battery.h
    src/screen_tools.cpp
    src/screen_tools.h
    src/local_plugin.cpp
    src/local_plugin.h
    "${plugin_digests}"
    src/control_center.h
    src/crisp_text.h
    src/desktop_lyrics.cpp
    src/desktop_lyrics.h
    src/desktop_lyrics_geometry.cpp
    src/desktop_lyrics_geometry.h
    src/landrop_bridge.cpp
    src/landrop_bridge.h
    src/landrop_plugin.cpp
    src/landrop_plugin.h
    src/plugin_listings.cpp
    src/plugin_listings.h
    src/plugin_catalog.cpp
    src/plugin_catalog.h
    src/file_converter.cpp
    src/file_converter.h
    src/motion.cpp
    src/motion.h
    src/slider_drag_sound.h
    src/browser_bridge.cpp
    src/browser_bridge.h
    src/native_windows.cpp
    src/native_windows.h
    src/track_waveform.cpp
    src/track_waveform.h
    src/release_updates.cpp
    src/release_updates.h
    src/update_installer.cpp
    src/update_installer.h
    src/weather.cpp
    src/weather.h
    src/windows_notifications.cpp
    src/windows_notifications.h
)
target_compile_options(WinLook PRIVATE /utf-8 /W4)
target_compile_definitions(WinLook PRIVATE WINLOOK_DOWNLOADER_HOST)
target_include_directories(WinLook PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/$<CONFIG>")
if(WINLOOK_TEST_FIXTURE)
    target_compile_definitions(WinLook PRIVATE WINLOOK_TEST_FIXTURE)
endif()
target_compile_definitions(WinLook PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN
    WINLOOK_VERSION="${PROJECT_VERSION}" WINLOOK_UPDATE_REPOSITORY="${WINLOOK_UPDATE_REPOSITORY}"
    WINLOOK_UPDATE_SIGNER_SHA256="${WINLOOK_UPDATE_SIGNER_SHA256}")
target_link_libraries(WinLook PRIVATE Qt6::Widgets Qt6::Svg Qt6::Network winlook_yaml cfgmgr32 gdi32
    crypt32 dwmapi dxva2 imagehlp netapi32 oleacc wbemuuid windowsapp ole32 oleaut32 shell32 taskschd uuid winmm wintrust wtsapi32 xaudio2
    mfuuid)
file(GLOB_RECURSE DESIGN_ASSETS CONFIGURE_DEPENDS RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/assets/*.svg")
qt_add_resources(WinLook "island_design" PREFIX "/" FILES ${DESIGN_ASSETS} assets/Inter.ttf assets/Phone.svg assets/FileTransferArrows.svg assets/MidnightCityRecordArtwork.svg assets/MidnightCityRecordArtwork1.svg assets/Nunito.ttf assets/WinLook.ico)
qt_add_resources(WinLook "slider_sounds" PREFIX "/" OPTIONS -no-compress
    FILES assets/slider-tock.wav assets/slider-swipe.wav assets/button-click.wav assets/toggle-on.wav assets/toggle-off.wav
        assets/transfer-complete.wav assets/transfer-failed.wav assets/transfer-incoming.wav
        assets/notification-chime.wav)

# Build the converter separately. The base installer stages only WinLook.
option(WINLOOK_BUILD_CONVERTER "Build the optional WinLook file converter executable" ON)
if(WINLOOK_BUILD_CONVERTER)
    add_executable(WinLookConverter src/converter_main.cpp src/converter_formats.h)
    target_compile_options(WinLookConverter PRIVATE /utf-8 /W4)
    target_link_libraries(WinLookConverter PRIVATE Qt6::Widgets)
endif()

install(TARGETS WinLook RUNTIME DESTINATION .)
set(LANDROP_EXECUTABLE "" CACHE FILEPATH "LanDrop executable built with the WinLook background bridge")
if(LANDROP_EXECUTABLE)
    install(PROGRAMS "${LANDROP_EXECUTABLE}" DESTINATION LanDrop RENAME landrop-desktop.exe)
    get_filename_component(landrop_bundle_dir "${LANDROP_EXECUTABLE}" DIRECTORY)
    install(FILES "${landrop_bundle_dir}/plugin-version.txt" "${landrop_bundle_dir}/SOURCE.txt"
        DESTINATION LanDrop OPTIONAL)
endif()
set(QUICK_SHARE_RUNTIME "" CACHE PATH "Directory containing the isolated Quick Share Python runtime")
if(QUICK_SHARE_RUNTIME)
    if(NOT LANDROP_EXECUTABLE OR NOT EXISTS "${QUICK_SHARE_RUNTIME}/python.exe")
        message(FATAL_ERROR "The Quick Share runtime needs a LanDrop helper and its own python.exe.")
    endif()
    install(DIRECTORY "${QUICK_SHARE_RUNTIME}/" DESTINATION LanDrop/quick-share
        PATTERN "__pycache__" EXCLUDE)
endif()
install(FILES assets/Inter-OFL.txt assets/Nunito-OFL.txt DESTINATION .)
install(FILES LICENSE THIRD_PARTY.md DESTINATION .)
install(FILES "${libyaml_SOURCE_DIR}/License" DESTINATION . RENAME libyaml-LICENSE.txt)
install(DIRECTORY chrome-extension agent-status DESTINATION .)
add_custom_command(TARGET WinLook POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/chrome-extension" "$<TARGET_FILE_DIR:WinLook>/chrome-extension"
    COMMAND "${CMAKE_COMMAND}" -E copy_directory
            "${CMAKE_CURRENT_SOURCE_DIR}/agent-status" "$<TARGET_FILE_DIR:WinLook>/agent-status"
    VERBATIM)
find_program(WINDEPLOYQT_EXECUTABLE windeployqt
    HINTS "${Qt6_DIR}/../../../bin" REQUIRED)
install(CODE "
    execute_process(
        COMMAND \"${WINDEPLOYQT_EXECUTABLE}\" --no-translations --no-opengl-sw
                \"\${CMAKE_INSTALL_PREFIX}/WinLook.exe\"
        COMMAND_ERROR_IS_FATAL ANY
    )
")
