# Releasing WinLook

GitHub Actions builds and tests the Windows x64 installer on pull requests and pushes to main. Open the run in Actions to download the `WinLook-Windows-x64` artifact.

To publish a release, update the version in `CMakeLists.txt` and `packaging/WinLook.iss`. Add user-facing notes under `docs/release-notes/<version>.md`, then commit and push the matching `v<version>` tag. The workflow runs the updater UI tests and a clean install on a Windows runner. It verifies the uploaded assets before making the release public and visible to WinLook’s updater. The runner builds WinLook from the tagged commit and uses the checksum-pinned LanDrop package and matching source configured in `packaging/build-release.ps1`. When changing the bundled helper, update both pins and the link in `THIRD_PARTY.md`.

## Plugin catalog and manual release checklist

Publish plugin ZIPs and `plugins.json` together on the latest release of [WinLook Plugins](https://github.com/Taikutsu-Lyrz/WinLook-Plugins). The manifest uses `schema: 1` and a `plugins` array. Each entry needs `id`, `name`, `description`, and `version`. Downloadable entries also need `asset` (the ZIP filename) and its hex `sha256`. List Desktop Lyrics and Agent Status with `bundled: true` so WinLook can show their details and restore the local components. WinLook verifies the size and SHA-256 of downloads. The LanDrop ZIP includes its executable, Visual C++ DLLs, Quick Share runtime, and a `plugin-version.txt` package version.

List File Converter with the ID `file-converter` and `provider: "imagemagick"`. WinLook verifies the SHA-256 of the pinned Windows portable archive from [ImageMagick’s official releases](https://github.com/ImageMagick/ImageMagick/releases) before installing the command-line engine.

Publish Screen Tools, Peripheral Battery, and Desktop Widgets as separate DLLs with their corresponding source archive. Keep the catalog and the pinned DLL checksums in `packaging/build-release.ps1` in sync. A freshly compiled DLL will generally have a different checksum even when its source is unchanged.

1. Verify the matching LanDrop source and include its archive on the release when it accompanies the Windows helper. Record the source link in [THIRD_PARTY.md](THIRD_PARTY.md).
2. Build the installer from a clean checkout using [the build instructions](README.md#build-from-source). Verify setup and a file transfer on Windows.
3. Tag the WinLook source revision and create a GitHub Release for that tag. For a tag such as `v0.2.1`, build WinLook and Inno Setup with version `0.2.1` and attach `WinLook_0.2.1_x64-setup.exe` and its `.sha256` file. The updater uses GitHub’s asset digest and the filename must match the tag version. Include the [third-party notices](THIRD_PARTY.md) and links to the matching dependency sources in the release notes.

Build release artifacts from the public source commit. Publish the optional `WinLookConverter.exe` as a separate asset so the base installer stays free of conversion engines.

## Plugin versions

The optional catalog field `winlookVersion` is the minimum WinLook version for the download. Use a numeric version such as `0.2.14`. An absent field keeps older catalogs compatible. The app still requires a matching native DLL name and SHA-256 digest.

When changing a pinned native DLL, update its package version beside the corresponding digest in `src/local_plugin.cpp` and the offline expectations in `src/plugin_catalog_check.cpp`. Installed cards use that local metadata so that a catalog refresh cannot relabel a previously installed file.
