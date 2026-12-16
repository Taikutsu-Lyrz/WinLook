# WinLook

WinLook is a Windows control center that sits in a compact pill at the top of your screen. Expand it to control playback, adjust volume and brightness, start a focus timer, or share files nearby. In **All settings → More settings → Displays**, choose which monitors show the pill.

## Screenshots

[![Expanded WinLook control center with playback, weather, quick actions, volume, brightness, and the focus timer](docs/screenshots/control-center.png)](docs/screenshots/control-center.png)

| All settings | Compact pill |
| --- | --- |
| [![WinLook settings with panel layout, display selection, shortcut, quick actions, and plugins](docs/screenshots/all-settings.png)](docs/screenshots/all-settings.png) | [![WinLook’s collapsed pill at the top center of the Windows desktop](docs/screenshots/compact-pill.png)](docs/screenshots/compact-pill.png) |

## Install

Download the Windows x64 installer from the [latest GitHub release](https://github.com/Taikutsu-Lyrz/WinLook/releases/latest). Setup uses the WebView2 Runtime already on your PC or downloads it from Microsoft if needed. The installer includes the LanDrop helper and Quick Share runtime. File conversion engines are available separately.

After setup, open **WinLook** from Start. Use the pill or the WinLook tray menu to open the control center. To launch it when you sign in, turn on **All settings → Window and sound → Run at startup**.

WinLook uses a per-user Windows logon task with no configured delay. If it cannot register the task, it uses the Windows Startup folder.

## Pill shortcut and visibility

Press **Ctrl+Alt+Space** from any app to reveal the compact pill on the displays selected in **Pill displays**. Choose click or hover to expand under **All settings → Window and sound**. Change the key combination and visibility under **Pill shortcut**.

Enable **Open Control center directly** in **Pill shortcut** to open the expanded panel in one keypress. Press the shortcut again to collapse it.

Choose **System**, **Light**, **Dark**, or **True Black** under **All settings → Window and sound → Appearance** or from the tray menu. **Hide idle pill** is independent of the color theme.

When an agent and music are active together, the agent appears on the left and music on the right. Click the small agent pill to focus its window, or the small waveform to toggle playback. Drag the smaller pill toward the larger one past halfway and release to swap their sizes. Both stay on the same side. A transfer takes the leftmost slot when present.

In click-to-open mode, tap the compact pill to expand Control center. Hold it to open the app or folder behind an agent update, notification, or completed transfer.

| Pill visibility | Behavior |
| --- | --- |
| **Always visible** | The compact pill stays on screen. |
| **Shortcut · Auto-hide** | The compact pill hides after eight seconds when first revealed or after you collapse the panel. |
| **Shortcut · Toggle** | Press the shortcut again to hide the pill, including when Control center is open. Collapsing with the arrow leaves the compact pill visible until you press the shortcut. |

The shortcut modes keep the panel visible while it is expanded. The shortcut can also bring the pill above fullscreen apps on the selected displays. **Window and sound** lets you hide the pill on the main screen when an app goes fullscreen or exclude it from screenshots and recordings made with compatible Windows capture tools.

## Updates

WinLook checks the public GitHub release feed at startup and can check daily. Both checks can be turned off in **All settings → Updates**. Use **Check for updates** there to check immediately.

When an update is available, choose **Install update** in the pill or under **All settings → Updates**. The pill shows download progress and lets you cancel before verification. The updater checks the download against GitHub’s SHA-256 digest and reopens WinLook after setup. Unsigned builds require **Allow unsigned installers** to be enabled. If a LanDrop transfer is active, let it finish before installing.

## Windows notifications

Turn on **Show Windows notifications in the pill** under **All settings → More settings → Alerts** to show new Windows app notifications. The pill expands to fit the text and collapses after a few seconds. If the shortcut had hidden the pill, it retracts after the banner collapses when animations are enabled. WinLook keeps the preview in memory and leaves the original notification in Windows Notification Center.

In the same settings card, **Always show notification banners** temporarily raises banners above other windows in all three visibility modes, including fullscreen. When the banner ends, WinLook restores your usual visibility and stacking settings. Capture preferences still apply. With this override off, **Show when the pill is hidden** allows banners in shortcut modes. **Show in fullscreen** lets banners appear even when fullscreen normally hides the pill. **Include in screenshots and recordings** allows the notification banner to be captured when the pill itself is excluded. It applies to Windows capture tools that honor the pill’s exclusion setting.

To silence the bottom-right banners, choose **Set up Do not disturb** and turn it on in Windows. Alarms, calls, reminders, and priority apps follow your Windows notification settings.

Turn on **Keep notification history** under **All settings → More settings → Alerts**. **View history** opens the latest saved notifications (up to 100) on this PC. Entries are shown in two columns when there’s room. Select an entry to read or delete it. The separate **Save notification message text** option is off by default and only affects future Windows notifications. Turning history off stops recording; clear history to erase existing records.

## Clipboard history

Open **All settings → More settings → Clipboard history** and turn on **Keep clipboard history**. The pill briefly shows the type of copy and, when Windows can identify it, the source app. The Settings page shows recent text, links, file references, and image previews in two columns when there’s room. **Details** opens within Settings, with full text or a bounded, rounded image preview. Use **Copy again**, individual deletion, or **Clear clipboard history** from the history controls. Unsupported clipboard formats are identified without storing their contents, and large images are downscaled. History is off by default and stored on this PC only. Apps can mark private copies to exclude them, but unmarked copies can still be private. Disabling history stops recording without deleting existing entries.

## Plugins

In **All settings**, select **Plugins** under **More settings** to view installed and available add-ons. WinLook reads the public catalog without a GitHub sign-in. Open a plugin’s details to manage it, download an available package, or restore a bundled component. [WinLook Plugins catalog](https://github.com/Taikutsu-Lyrz/WinLook-Plugins)

| Plugin | What it does |
| --- | --- |
| **LanDrop** | Shares files with LanDrop, LocalSend, and compatible Quick Share devices. Its details page includes transfer history. |
| **Desktop Lyrics** | Displays synced lyrics and lets you adjust their appearance, placement, and timing. |
| **Chrome companion** | Adds YouTube and YouTube Music playback data and controls after pairing. |
| **YouTube Downloader** | Download permitted public videos with guided tool setup. |
| **File Converter** | Converts dropped files offline through a separate executable. |
| **Agent Status** | Shows Codex, OpenCode, Claude Code, Cursor, and DeepSeek Harness activity in the pill and reports detected usage limits or interrupted runs. Review OpenCode permissions in the pill and optionally reply to Codex and Claude Code permission hooks. Answer OpenCode questions from Control center. [Adapter setup](agent-status/README.md) |
| **Video Bookmarks** | Save your spot in videos, articles, and PDFs from the pill. |
| **Network Meter** | Show live download and upload rates for one Windows network adapter. |
| **Screen Tools** | Copy a pixel color with Eyedropper or select a region for offline Windows OCR. |
| **Peripheral Battery** | See charge levels and low-battery alerts for wireless peripherals that expose battery data. |
| **Desktop Widgets** | Add a desktop clock and system monitor. Install Peripheral Battery to use its widget as well. |

Install these add-ons in **All settings → Plugins**. Screen Tools adds Eyedropper and OCR to Quick Actions, and Desktop Widgets adds **Widgets** under **More settings**. Windows OCR uses installed recognition languages and processes captures locally.

The default Plugins view separates **Installed** and **Available**. Choose **All**, **Installed**, **Not installed**, **Enabled**, or **Disabled** to use both columns for matching items. Sort by name or status and search within the results.

### YouTube Downloader

Open **All settings → Plugins**, choose **Not installed**, and install **YouTube Downloader**. Review the setup prompt before any missing tools are downloaded. WinLook reuses tools it finds and can install the official yt-dlp executable, FFmpeg with ffprobe, and Deno when it finds no JavaScript runtime. The official yt-dlp executable already includes its JavaScript helper scripts. WinLook checks SHA-256 and uses a per-user folder without changing PATH. The plugin page has a **Dependencies** card that lists yt-dlp, FFmpeg with ffprobe, and the JavaScript runtime. For each one it shows what it does, whether it's installed, its version, and whether WinLook manages it. Use **Install all missing** to set everything up in one step, or install, update, remove, or show each tool individually. Tools installed by other apps are detected and left alone. If setup is canceled or interrupted, completed tools are kept and the rest can be installed later. Until setup is finished, the downloader's main button reads **Set up downloader**. Paste a public YouTube link or select **Current video** with the paired Chrome companion. Check the link, choose an MP4 quality or MP3 bitrate, and select **Download**. Use **Cancel** to stop a job. FFmpeg is required for MP3 and for merging separate audio and video tracks.

Collapse the panel to follow a video download in the pill. WinLook shows the connection status, download percentage when available, and processing stage. Select **Cancel** to stop the download. Click **Download complete** to open the saved media file.

The plugin checks tool downloads against upstream SHA-256 checksums. A supported JavaScript runtime such as Node.js or Deno can make additional formats available. The companion supplies a video ID. WinLook never requests browser cookies. YouTube may require sign-in or restrict a format. In those cases, use YouTube’s own playback or download options. Only save media you have permission to download.

In plugin details, choose a folder, opt into playlists, manage metadata, clear local download history or remove managed tools. Removing the plugin leaves saved media alone. The default folder is **Downloads → WinLook Media**.

Thanks to [Faridoon Yoldash](https://github.com/FYoldash) for the downloader engine and filter and sort features in [PR #2](https://github.com/Taikutsu-Lyrz/WinLook/pull/2). External tools are provided by [yt-dlp](https://github.com/yt-dlp/yt-dlp) [FFmpeg Builds](https://github.com/yt-dlp/FFmpeg-Builds), and [Deno](https://github.com/denoland/deno).

## Video Bookmarks

1. In **All settings → Plugins**, select **Install** on Video Bookmarks. For an offline install, download `WinLookVideoBookmarks.dll` from the [WinLook release matching your installer](https://github.com/Taikutsu-Lyrz/WinLook/releases) and select **Install from file**. Load or reload Chrome Companion 1.6.3 and pair it with WinLook.
2. Select **Bookmark** in the pill’s **Quick Actions**. It captures a video’s current time or an article’s scroll position. When multiple background videos qualify, choose one to capture its current time. Drag or hide the tile under **All settings → Quick actions**.
3. Open **Plugins → Video Bookmarks → View bookmarks** to reopen an item, copy its link, or edit its title, position, and note. **Undo deletion** restores the last deleted bookmark while WinLook is running.

The Bookmark tile works in YouTube tabs and Chrome’s standalone YouTube web app. YouTube links include the saved time for seekable videos. To capture another site, open the Chrome companion on that tab and select **Allow bookmarks on this site**. WinLook tries to restore article scroll positions and seek within the same HTML5 video when reopening. When Chrome can’t read a position, WinLook prompts you to enter a link and an optional note. Enter the current PDF page to save a link that asks the viewer to open at that page.

Bookmarks stay on this PC. WinLook asks the companion to inspect pages only when you save or reopen a bookmark.

## Share files

WinLook uses LanDrop, another project by Taikutsu Lyrz, as its background helper. If you need to restore or replace the helper manually, LanDrop’s plugin details include **Install from file…** for a local ZIP. [LanDrop project](https://github.com/Taikutsu-Lyrz/LanDrop)

1. **Send from Windows.** Drop files onto the WinLook pill and select a device. For Android Quick Share, open **Quick Share > Receive** on the phone so the PC can find it, then accept the transfer on the phone.
2. **Receive on Windows.** Turn on the **LanDrop** tile in WinLook. On Android, share a file with **Quick Share** and select the PC named **(LanDrop)**. Check that the verification codes match, then select **Accept** in the pill.
3. **Check progress.** Expand the pill to see the file name, sender or recipient, size, and progress. Select **Cancel** to stop an active transfer.

Open **All settings → Plugins → LanDrop → View details** to see recent LanDrop, LocalSend, and Quick Share transfers. Select **Load more** for older transfers or **Newer** to return to the previous page. Select **Open file location** on a completed receive, or **Retry send** on a failed send with saved retry information. WinLook asks you to select a recipient again when it can restore the files but needs to rediscover the original device.

Quick Share saves received files in **Downloads > LanDrop Quick Share**, with a folder for each transfer. LanDrop and LocalSend can discover devices on the local network. Compatible Android Quick Share devices can also discover over Bluetooth and negotiate a temporary direct Wi-Fi link without joining the same router. Availability depends on the PC’s wireless adapters and the phone’s Quick Share version.

## Convert files

Open **All settings → Plugins → File Converter → View details** and connect an engine:

| Option | Setup and supported conversions |
| --- | --- |
| **WinLook converter** | Choose **Connect WinLook converter…** and select `WinLookConverter.exe`. The helper uses WinLook’s installed Qt runtime. It writes PNG, JPEG, BMP, and ICO, exports DOCX text or UTF-8 TXT to PDF or HTML, and extracts DOCX to TXT. It also converts JSON to JSON Lines or YAML 1.2, and JSON Lines to JSON. DOCX export preserves text only. |
| **ImageMagick** | Choose **Install image converter** for the verified 12.2 MB download. It writes 18 image formats, including WebP, AVIF, TIFF, JPEG XL, and QOI. It can read PSD files. Animated or multipage images use the first frame or page. [ImageMagick release](https://github.com/ImageMagick/ImageMagick/releases/tag/7.1.2-36) |
| **Filee CLI** | Extract the portable ZIP or use an existing installation. Under **More formats with Filee**, choose **Connect Filee CLI…** and select `filee-cli.exe` beside its companion files. WinLook runs the CLI directly and caches its format list. Available conversions depend on the Filee engines you have. [Official Filee Windows portable ZIP](https://github.com/KnifeLemon/Filee/releases/download/v2.5.0/Filee-2.5.0-win-Portable.zip) |

Use **File drop** in plugin details to choose **Ask every time**, **Left to share, right to convert**, **Share only**, or **Convert only**. Drop files onto the pill, choose an output format, and select **Convert**. Files save next to the originals by default. You can choose another folder before converting.

The converter workflow was inspired by Filee, developed by Myeonggu Kim (KnifeLemon) and contributors. [Filee source](https://github.com/KnifeLemon/Filee)

## Network Meter

In **All settings → Plugins**, select **Install** on Network Meter. For an offline install, use **Install from file** with `WinLookNetworkMeter.dll` from the [WinLook release matching your installer](https://github.com/Taikutsu-Lyrz/WinLook/releases). Turn on **Show network meter** in the plugin details to see live download and upload rates in the compact pill. Expand the pill to see the measured adapter, session totals, and elapsed time. Use **Panel layout → Network Meter** to hide the expanded card and keep the compact rates. **Reset session** clears both totals and restarts the session clock. A new session starts when you turn the meter on or launch WinLook with it enabled.

Automatic selection prefers a connected physical adapter and uses Windows default-route metrics to choose between adapters of the same kind. Use the **Adapter** selector to measure a particular connection, including a VPN. WinLook reads Windows byte counters for one adapter at a time, so rates include local traffic on that adapter and can differ from internet-only usage. The meter makes no network requests and stops sampling when switched off. Switching adapters keeps the session totals and starts with a fresh counter baseline. The pill shows **Disconnected** when no eligible adapter is available for the current selection.

Compact rates appear when the pill is idle. Sampling continues while the pill shows another activity.

## Controls

- **Media.** Click the player name in the music card to choose a Windows media session or **Follow active player**. Playback controls, the waveform, and desktop lyrics follow your selection. WinLook automatically builds the full waveform when it finds a matching readable local file, including in Apple Music’s default library, or when the Chrome companion can read the YouTube track. For streams that only expose live levels, the waveform fills in as the selected player plays, and the shape stays available when you replay the track during the same session.
- **Desktop lyrics.** Open **All settings → Desktop lyrics** to choose a style, animation, monitor, and placement. In the music card, use **Lyrics** to turn lyrics on or off globally or for the current song. WinLook remembers the per-song setting. Smart placement avoids windows and desktop icons and uses a compact caption in tight spaces. **Word lighting** lifts sung words and gives held notes a soft glow. Load a local `.lrc` or `.ttml` file, or enable [LRCLIB](https://lrclib.net/docs) lookup. **Try more lyrics sources** enables fallback lookups with LyricsPlus and Zarz LRC. The fallback sends song details to LyricsPlus and Apple’s public catalog, and a matched track ID to Zarz LRC. WinLook uses word timing when available and falls back to line timing. The timing adjustment is saved per song. The widget and online lookup start off.
- **Volume and brightness.** Adjust the default audio output and each detected display. Pin volume, brightness, or the focus timer for access while the pill is collapsed. With interface sounds enabled, small slider movements play a short tick and fast sweeps use a longer sound, including on the return pass.
- **Microphone.** Select the Microphone tile to mute or unmute the default Windows input. Its corner arrow opens the input picker. Reorder or hide the tile under **All settings → Quick actions**.
- **Battery alerts.** On a PC with a battery, the pill briefly shows charger connections and disconnections, low and critical battery, and full charge. Open **More settings → Alerts** to choose **Soft swell**, **Double ripple**, or **Rolling ribbon** and replay the preview. The wave fills to the current percentage. Set the low and charge targets or turn alerts off on the same page.
- **USB device alerts.** The pill briefly shows when a USB device connects or disconnects. Open **More settings → Devices** to change the name or pick an icon used for both alerts. WinLook saves those preferences locally by Windows device ID. Turn alerts off under **More settings → Alerts → USB device alerts**.
- **Instrumental countdown.** Three dots fill before the first vocal and during confirmed breaks between lines. They follow the playback position and the song’s timing adjustment.
- **Focus and weather.** Set a timer up to 25 minutes, or choose a city to show the forecast and the next four hours. Turn hourly weather on or off under **All settings → Panel layout**.
- **Customize.** Open **All settings → Panel layout** to reorder or hide cards and set separate column counts for the control center and Settings overview. Control center and Settings can use up to four columns, with fewer on smaller displays.

## Optional Chrome companion

1. Open **All settings → Chrome companion → Open extension folder** in WinLook.
2. In Chrome, go to `chrome://extensions`, turn on **Developer mode**, and select **Load unpacked**. Choose the folder WinLook opened.
3. In WinLook, choose **Copy pairing key**. Open **WinLook Companion** from Chrome’s extensions menu, paste the key, and click **Connect**. The popup confirms when bookmarks are ready.
4. Refresh any open YouTube or YouTube Music tabs.

The extension shares playback state with WinLook over a local connection after pairing.

For YouTube playback controls, use Companion 1.6.3 or later. After updating an unpacked extension, reload it in `chrome://extensions` and refresh the player tabs. **Next** uses the player or playlist. **Previous** restarts the video after five seconds of playback. Press it again near the beginning to return to the previous video when available.

## Build from source

The Video Bookmarks and Network Meter plugin files are produced in the build tree under `optional-plugins/Release`. Ship them separately from the base installer. WinLook accepts plugin files produced with the same build and checks their SHA-256 before installation and loading.

Use a Windows x64 development environment with CMake, MSVC, a Windows SDK with C++/WinRT headers, and Qt 6.8 or newer.

```powershell
cmake -S . -B build -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.8.3/msvc2022_64
cmake --build build --config Release --parallel
cmake --install build --config Release --prefix dist
```

Run `dist/WinLook.exe` from the staged folder so Qt can find its DLLs and plugins.

To build the optional converter separately, run `cmake --build build --config Release --target WinLookConverter`. Connect `build/Release/WinLookConverter.exe` from the plugin details. Keep it outside the base installer’s staging directory.

For a complete installer with file transfers:

1. Build the LanDrop source that accompanies the release with `npm ci` and `npm run tauri -- build --bundles nsis`. The helper is `src-tauri/target/release/landrop-desktop.exe`.
2. Configure WinLook with `-DLANDROP_EXECUTABLE=<path to landrop-desktop.exe>` and `-DQUICK_SHARE_RUNTIME=<path to the x64 embedded Python runtime and Quick Share packages>`. See the [LanDrop build notes](https://github.com/Taikutsu-Lyrz/LanDrop#experimental-quick-share-on-windows) for the Python dependencies.
3. Install into a fresh staging directory and copy the Visual C++ x64 app-local runtime DLLs into the staging root and its `LanDrop` folder. The staged helper goes at `LanDrop/landrop-desktop.exe`, with the embedded Python runtime under `LanDrop/quick-share`.
4. Compile `packaging/WinLook.iss` with Inno Setup. Pass `/DPackageDir=<stage>` and `/DWebView2Installer=<Microsoft Evergreen Bootstrapper>`. [Get the bootstrapper from Microsoft](https://developer.microsoft.com/en-us/microsoft-edge/webview2/).

## Contributions

- **[Faridoon Yoldash (FYoldash)](https://github.com/FYoldash)** contributed Screen Tools, Peripheral Battery, Desktop Widgets, plugin search, shortcut and panel-closing improvements, USB receiver battery support, and resource optimizations. See [pull request #1](https://github.com/Taikutsu-Lyrz/WinLook/pull/1) for the original contributions.

## License and credits

WinLook and LanDrop are developed by Taikutsu Lyrz. Taikutsu Lyrz also designed WinLook’s interface. The original WinLook code and design assets are available under the GNU General Public License, version 3 or later. See [LICENSE](LICENSE).

- The interface is built with [Qt Widgets](https://doc.qt.io/qt-6.8/qtwidgets-index.html). See [Taikutsu Lyrz’s original control center design](https://www.figma.com/design/UtCQpWnPy6jwsGqiHtaUo/Untitled?node-id=1-20) and [Qt licensing](https://doc.qt.io/qt-6.8/licensing.html).
- **File conversion.** Myeonggu Kim (KnifeLemon) and the Filee contributors inspired the converter workflow. WinLook supports the optional Filee CLI and can download ImageMagick separately. [Filee](https://github.com/KnifeLemon/Filee) · [ImageMagick](https://imagemagick.org/)
- **Sound.** The long slider swipe uses an original synthesized cue. Chisper’s *UI Picker Wheel Ticks* was an audio reference and appeared in earlier development builds. [Original sound on Pixabay](https://pixabay.com/sound-effects/film-special-effects-ui-picker-wheel-ticks-634806/) · [Pixabay Content License](https://pixabay.com/service/terms/#license)
- **Quick Share.** The runtime includes digitaldanis’s MultiDrop, distributed by its authors under GPL-3.0-or-later. [MultiDrop](https://github.com/digitaldanis/multidrop)
- **Desktop lyrics.** BetterLyrics by jayfunc and contributors served as a reference. Optional online lookups use LRCLIB, LyricsPlus, Apple’s catalog, and Zarz-LRC. [BetterLyrics](https://github.com/jayfunc/BetterLyrics) · [LRCLIB](https://lrclib.net/docs) · [LyricsPlus](https://github.com/ibratabian17/lyricsplus) · [Zarz-LRC](https://lyrics.zarz.moe/)
- **Weather and typography.** Open-Meteo provides the weather data. WinLook uses [Inter](https://github.com/rsms/inter) for interface text and Nunito for additional display styles. Both use the SIL Open Font License. [Inter license](assets/Inter-OFL.txt) · [Open-Meteo](https://open-meteo.com/) · [Nunito](https://github.com/googlefonts/nunito) · [Font license](assets/Nunito-OFL.txt)

Third-party components retain their own licenses. See [third-party notices and source links](THIRD_PARTY.md) and the [release checklist](RELEASING.md).

The Agent Status plugin was inspired by [OpenBar](https://github.com/wrr-studio/OpenBar).
