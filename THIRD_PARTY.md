# Third-party notices

WinLook's license applies to its original code. Bundled components retain their own licenses.

| Component | Use and source |
| --- | --- |
| Qt 6.8.3 | WinLook uses the Qt Core, GUI, Widgets, Network and SVG modules and their runtime plugins. See the [Qt 6.8 licensing and notices](https://doc.qt.io/qt-6.8/licensing.html) and the [Qt 6.8.3 source archive](https://download.qt.io/archive/qt/6.8/6.8.3/single/). |
| LanDrop 0.2.11 | File-transfer helper by Taikutsu Lyrz. [Source for the bundled Windows helper](https://github.com/Taikutsu-Lyrz/WinLook/releases/download/v0.2.4/LanDrop-0.2.11-source.zip) · [LanDrop project](https://github.com/Taikutsu-Lyrz/LanDrop). |
| MultiDrop 0.2.1 | Quick Share backend by digitaldanis, under GPL-3.0-or-later. [Bundled source revision and license](https://github.com/digitaldanis/multidrop/tree/60119f5d32ae2c68ca755c04776e0d62b6a43489). |
| Python and Quick Share packages | The embedded Python distribution includes its license under `LanDrop/quick-share/LICENSE.txt`. Python packages keep their version metadata and license files under `LanDrop/quick-share/packages`. [Python source releases](https://www.python.org/downloads/source/). |
| Windows runtimes | Setup includes the Microsoft WebView2 Evergreen Bootstrapper and uses the Microsoft Visual C++ app-local runtime. [WebView2 distribution documentation](https://learn.microsoft.com/en-us/microsoft-edge/webview2/concepts/distribution) and [Visual C++ redistribution documentation](https://learn.microsoft.com/en-us/cpp/windows/redistributing-visual-cpp-files). |
| Nunito | Font by the Nunito Project Authors, distributed under the [SIL Open Font License](assets/Nunito-OFL.txt). |
| LibYAML 0.2.5 | Parses LRCLIB's word-timed Lyricsfile data. [Source and MIT license](https://github.com/yaml/libyaml/tree/0.2.5). |
| Filee | Inspiration for the optional converter by Myeonggu Kim (KnifeLemon) and Filee contributors. WinLook runs an installed or extracted Filee CLI as an optional external engine. [Filee project](https://github.com/KnifeLemon/Filee) and [MIT license](https://github.com/KnifeLemon/Filee/blob/main/LICENSE). |
| ImageMagick | Optional offline image conversion engine. WinLook downloads the portable command-line build from ImageMagick and installs its license and notices. [Official 7.1.2-36 release](https://github.com/ImageMagick/ImageMagick/releases/tag/7.1.2-36) and [ImageMagick license](https://imagemagick.org/license/). |
| Open-Meteo | Weather data provider. [Open-Meteo terms and attribution](https://open-meteo.com/en/terms). |
| UI Picker Wheel Ticks | Chisper’s sound was a reference for the long slider swipe and appeared in earlier development builds. This source ships an original synthesized cue. [Source on Pixabay](https://pixabay.com/sound-effects/film-special-effects-ui-picker-wheel-ticks-634806/) and [Pixabay Content License](https://pixabay.com/service/terms/#license). |
| BetterLyrics | Desktop lyrics reference by jayfunc and contributors. [BetterLyrics project](https://github.com/jayfunc/BetterLyrics). |
| LRCLIB | Optional online lyrics lookup. [LRCLIB API documentation](https://lrclib.net/docs). |
| LyricsPlus | Optional timed lyrics lookup provided by ibratabian17 and contributors. [LyricsPlus project](https://github.com/ibratabian17/lyricsplus). |
| Apple catalog and Zarz-LRC | WinLook can match track metadata through Apple's catalog and request timed lyrics from Zarz-LRC by Zarz Eleutherius. [Apple Search API](https://developer.apple.com/library/archive/documentation/AudioVideo/Conceptual/iTuneSearchAPI/) · [Zarz-LRC](https://lyrics.zarz.moe/). |

## YouTube Downloader

Thanks to [Faridoon Yoldash](https://github.com/FYoldash) for the downloader engine and filter and sort features in [PR #2](https://github.com/Taikutsu-Lyrz/WinLook/pull/2). External tools are provided by [yt-dlp](https://github.com/yt-dlp/yt-dlp) and [FFmpeg Builds](https://github.com/yt-dlp/FFmpeg-Builds).

WinLook downloads the command-line tools only on request. Their upstream licenses apply to the downloaded binaries.

## Inter

[Inter](https://github.com/rsms/inter) by the Inter Project Authors is distributed under the [SIL Open Font License 1.1](assets/Inter-OFL.txt).

## Agent Status icons

Codex, Claude Code, OpenCode, Cursor and DeepSeek marks are adapted for light and dark themes from [Lobe Icons](https://github.com/lobehub/lobe-icons), @lobehub/icons-static-svg 1.107.0. Copyright 2023 LobeHub. [MIT license](agent-status/icons/LICENSE.txt). Brand marks belong to their respective owners.
