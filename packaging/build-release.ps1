# Run from a fresh checkout on the GitHub-hosted Windows runner.
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$project = Get-Content CMakeLists.txt -Raw
if ($project -notmatch '(?m)^project\(WinLook VERSION (\d+\.\d+\.\d+) ') {
    throw 'Cannot read WinLook version from CMakeLists.txt'
}
$version = $Matches[1]
if ($env:GITHUB_REF_TYPE -eq 'tag' -and $env:GITHUB_REF_NAME -cne "v$version") {
    throw "Tag must match project version v$version"
}

$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$vs = & $vswhere -latest -version '[17,18)' -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (!$vs) { throw 'Visual Studio 2022 C++ tools were not found' }
Import-Module "$vs/Common7/Tools/Microsoft.VisualStudio.DevShell.dll"
Enter-VsDevShell -VsInstallPath $vs -SkipAutomaticLocation -DevCmdArguments '-arch=x64'

$cmakeOptions = @('-G', 'Visual Studio 17 2022', '-A', 'x64', "-DCMAKE_PREFIX_PATH=$env:QT_ROOT_DIR")
cmake -S . -B build/fixture @cmakeOptions -DWINLOOK_TEST_FIXTURE=ON -DWINLOOK_BUILD_CONVERTER=OFF
cmake --build build/fixture --config Release --parallel 2
$env:QT_QPA_PLATFORM = 'offscreen'
foreach ($scale in @('1', '1.5')) {
    $env:QT_SCALE_FACTOR = $scale
    $log = "build/fixture/update-actions-$scale"
    $fixture = Start-Process build/fixture/Release/WinLook.exe -ArgumentList '--update-actions' -PassThru -Wait -RedirectStandardOutput "$log.log" -RedirectStandardError "$log.err"
    Get-Content "$log.log", "$log.err"
    if ($fixture.ExitCode) { throw "Update controls failed at scale $scale" }
}
$env:QT_SCALE_FACTOR = '1'
$log = 'build/fixture/plugin-catalog-metadata'
$fixture = Start-Process build/fixture/Release/WinLook.exe -ArgumentList '--plugin-catalog-metadata' -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput "$log.log" -RedirectStandardError "$log.err"
Get-Content "$log.log", "$log.err"
if ($fixture.ExitCode) { throw 'Plugin version and compatibility verification failed' }
$log = 'build/fixture/agent-status'
$fixture = Start-Process build/fixture/Release/WinLook.exe -ArgumentList '--agent-status' -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput "$log.log" -RedirectStandardError "$log.err"
Get-Content "$log.log", "$log.err"
if ($fixture.ExitCode) { throw 'Agent Status verification failed' }
$downloaderCheck = Start-Process build/fixture/Release/WinLook.exe -ArgumentList '--youtube-downloader' -WindowStyle Hidden -PassThru -Wait
if ($downloaderCheck.ExitCode) { throw 'Downloader verification failed' }
$modulePath = Join-Path $PWD 'build/fixture/optional-plugins/Release'
$log = 'build/fixture/optional-plugins'
$fixture = Start-Process build/fixture/Release/WinLook.exe -ArgumentList @('--optional-plugins', ('"{0}"' -f $modulePath)) -WindowStyle Hidden -PassThru -Wait -RedirectStandardOutput "$log.log" -RedirectStandardError "$log.err"
Get-Content "$log.log", "$log.err"
if ($fixture.ExitCode) { throw 'Optional plugin verification failed' }
Remove-Item Env:QT_QPA_PLATFORM, Env:QT_SCALE_FACTOR

# Keep the helper binary and corresponding source pinned together.
New-Item -ItemType Directory -Path build/deps, release -Force | Out-Null
$base = 'https://github.com/Taikutsu-Lyrz/WinLook-Plugins/releases/download/v0.2.4'
$package = 'build/deps/LanDrop-WinLook-Plugin_x64.zip'
$sourceName = 'LanDrop-0.2.11-source.zip'
$source = "release/$sourceName"
Invoke-WebRequest "$base/LanDrop-WinLook-Plugin_x64.zip" -OutFile $package
Invoke-WebRequest "$base/$sourceName" -OutFile $source
if ((Get-FileHash -LiteralPath $package).Hash -ne 'b45a07b6b7711f26bac625f0fc4f4dbfdcc12d2feb1bbe012482519949632f66' -or
    (Get-FileHash -LiteralPath $source).Hash -ne '0488d1eb7c13f51a0f028a643304a9abffb1042c6bab593739708625dc3bbf1a') {
    throw 'LanDrop package or source checksum mismatch'
}
Expand-Archive -LiteralPath $package -DestinationPath build/deps
$helper = Join-Path $PWD 'build/deps/LanDrop'

$publishedPlugins = Join-Path $PWD 'build/deps/published-plugins'
New-Item -ItemType Directory -Path $publishedPlugins -Force | Out-Null
$pluginBase = 'https://github.com/Taikutsu-Lyrz/WinLook-Plugins/releases/download/v0.2.12'
$digests = [ordered]@{
    'WinLookDownloader.dll' = 'e364c7573ed21529de38c4727224845e5f85f33828e465a224f7b7654cf72acf'
    'WinLookVideoBookmarks.dll' = '962a1593c7fce72044e4f04221286f00639e5d2edb397b0570cded5a94c9e6b8'
    'WinLookNetworkMeter.dll' = '3314194c874831bb5c2fcac30272feaf162c79c386a25a84b6a02befff618b15'
    'WinLookScreenTools.dll' = '979ad300c182d9087ced0e8ad23777671f8346fbffad65770f1144a1b4d61d7b'
    'WinLookPeripheralBattery.dll' = 'adbe4d0c1f78abc25283b8da7e6274b2f2ad310978da7a176afead9777d85fd2'
    'WinLookDesktopWidgets.dll' = 'b98f77a2fa643cd51bb1ea3b05b389e2d71855ad1adc44bd368daa2ae6786ced'
}
$optionalModules = @($digests.Keys)
foreach ($module in $optionalModules) {
    $file = Join-Path $publishedPlugins $module
    Invoke-WebRequest "$pluginBase/$module" -OutFile $file
    if ((Get-FileHash -LiteralPath $file).Hash -ne $digests[$module]) { throw "$module checksum mismatch" }
}
$pluginOptions = @("-DWINLOOK_PUBLISHED_PLUGIN_DIR=$publishedPlugins", "-DWINLOOK_ADDON_PLUGIN_DIR=$publishedPlugins", "-DWINLOOK_DOWNLOADER_DLL=$publishedPlugins/WinLookDownloader.dll")

cmake -S . -B build/app @cmakeOptions @pluginOptions "-DLANDROP_EXECUTABLE=$helper/landrop-desktop.exe" "-DQUICK_SHARE_RUNTIME=$helper/quick-share"
cmake --build build/app --config Release --parallel 2
cmake --install build/app --config Release --prefix "$PWD/dist"
Copy-Item "$helper/*.dll" -Destination dist/LanDrop
$runtime = Get-ChildItem "$env:VCToolsRedistDir/x64" -Directory -Filter 'Microsoft.VC*.CRT' | Select-Object -First 1
if (!$runtime) { throw 'Visual C++ app-local runtime was not found' }
Copy-Item "$($runtime.FullName)/*.dll" -Destination dist
Copy-Item build/app/Release/WinLookConverter.exe -Destination release
foreach ($module in $optionalModules) {
    Copy-Item -LiteralPath (Join-Path $publishedPlugins $module) -Destination release
}
Compress-Archive -Path 'dist/chrome-extension/*' -DestinationPath 'release/WinLook-Chrome-Companion.zip'

$inno = Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6/ISCC.exe'
if (!(Test-Path -LiteralPath $inno)) {
    choco install innosetup --yes --no-progress
}
$bootstrapper = Join-Path $PWD 'build/deps/MicrosoftEdgeWebview2Setup.exe'
Invoke-WebRequest 'https://go.microsoft.com/fwlink/p/?LinkId=2124703' -OutFile $bootstrapper
$signature = Get-AuthenticodeSignature -LiteralPath $bootstrapper
if ($signature.Status -ne 'Valid' -or $signature.SignerCertificate.Subject -notmatch 'CN=Microsoft Corporation(,|$)') {
    throw 'Microsoft WebView2 bootstrapper signature verification failed'
}
& $inno "/O$PWD/release" "/DReleaseVersion=$version" "/DPackageDir=$PWD/dist" "/DWebView2Installer=$bootstrapper" packaging/WinLook.iss

$name = "WinLook_${version}_x64-setup.exe"
$setup = "release/$name"
$digest = (Get-FileHash -LiteralPath $setup).Hash.ToLowerInvariant()
"$digest  $name" | Set-Content -Encoding ascii "release/$name.sha256"

$target = Join-Path $env:RUNNER_TEMP 'WinLookSmoke'
$log = Join-Path $env:RUNNER_TEMP 'WinLookSetup.log'
$setupArguments = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', ('/DIR="{0}"' -f $target), ('/LOG="{0}"' -f $log))
$result = Start-Process -FilePath $setup -ArgumentList $setupArguments -PassThru -Wait
if ($result.ExitCode) {
    Get-Content -LiteralPath $log -Tail 50
    throw "Setup failed with exit code $($result.ExitCode)"
}
foreach ($file in @('WinLook.exe', 'Qt6Widgets.dll', 'platforms/qwindows.dll',
                    'chrome-extension/manifest.json', 'agent-status/setup.mjs', 'agent-status/status.cjs',
                    'agent-status/icons/codex-dark.svg', 'agent-status/icons/LICENSE.txt', 'agent-status/hook.cjs', 'agent-status/opencode.mjs', 'agent-status/deepseek.mjs', 'LanDrop/landrop-desktop.exe',
                    'LanDrop/quick-share/python.exe')) {
    if (!(Test-Path -LiteralPath "$target/$file")) { throw "Setup did not install $file" }
}
if ((Get-FileHash -LiteralPath "$target/WinLook.exe").Hash -ne
    (Get-FileHash -LiteralPath 'dist/WinLook.exe').Hash) { throw 'Installed executable mismatch' }
foreach ($module in $optionalModules) {
    if (Test-Path -LiteralPath "$target/$module") { throw "Setup unexpectedly included $module" }
}
$appData = $env:LOCALAPPDATA
try {
    $env:LOCALAPPDATA = Join-Path $env:RUNNER_TEMP 'WinLookOptionalPluginSmoke'
    New-Item -ItemType Directory -Path $env:LOCALAPPDATA -Force | Out-Null
    foreach ($module in $optionalModules) {
        $asset = Join-Path $PWD "release/$module"
        $pluginInstall = Start-Process -FilePath "$target/WinLook.exe" -ArgumentList @('--install-plugin', ('"{0}"' -f $asset)) -PassThru -Wait
        if ($pluginInstall.ExitCode) { throw "Setup build rejected the published $module" }
    }
} finally {
    $env:LOCALAPPDATA = $appData
}
