# Builds libthepuk.so into port\build\out\<abi>\, for each ABI asked for: thepuk's shared code (-Core: the core
# submodule, core\, by default; or another checkout, such as a working copy of the core, or a project that embeds it
# with its own cmake\thepuk_core.cmake) with this folder's Android layers.
#
#   pwsh port\build.ps1                                  # armeabi-v7a and arm64-v8a (tablets, TVs, photo frames)
#   pwsh port\build.ps1 -Abi x86_64                      # an emulator
#   pwsh port\build.ps1 -Core D:\src\thepuk              # from a working copy of the core
#   pwsh port\build.ps1 -DeviceNoun frame                # what the settings page calls the device
#   pwsh port\build.ps1 -WakeWord "a.json;b.json"        # other wake words than "Hey Jarvis" ("off": none)
#   pwsh port\build.ps1 -CMake C:\tools\cmake\bin\cmake.exe  # this CMake, not the newest one found
#   pwsh port\build.ps1 -Clean                           # rebuild everything, dependencies too
#
# Needs the Android SDK with an NDK (Android Studio installs both; ANDROID_HOME, or local.properties' sdk.dir), git,
# and CMake 3.22+ with Ninja (the SDK's CMake package has both; a -Core whose cmake/thepuk_core.cmake downloads with
# DOWNLOAD_EXTRACT_TIMESTAMP needs 3.24+). Of the SDK's CMakes, ESP-IDF's (IDF_TOOLS_PATH, the core's
# .tools/espressif, ~/.espressif) and the PATH's, the newest is used, unless -CMake names one. The first run fetches and builds BoringSSL and curl
# into build\deps\<abi>\ (a few minutes); later runs only rebuild thepuk.
param(
    [Alias("Grokpuk")]
    [string]$Core = $(Join-Path $PSScriptRoot "..\core"),
    [string[]]$Abi = @("armeabi-v7a", "arm64-v8a"),
    [int]$Api = 29,  # Android 10
    [string]$Sdk = "",
    [string]$BuildType = "Release",
    [string]$DeviceNoun = "device",
    # The wake words: microWakeWord manifests (JSON), each next to its .tflite, separated by ; (or a PowerShell array).
    # Any of them starts a conversation. Default: "Hey Jarvis" (ESPHome's model, Apache 2.0); your own words come from
    # wakeword\train. "off" or empty: no wake word. A manifest that isn't there is an error.
    [string[]]$WakeWord = @((Join-Path $PSScriptRoot "wakeword\hey_jarvis.json")),
    [string]$CMake = "",  # a cmake executable; default: the newest one found (see above)
    [switch]$Clean
)
$ErrorActionPreference = "Stop"
$Abi = @($Abi | ForEach-Object { $_ -split "," } | ForEach-Object Trim | Where-Object { $_ })  # -Abi a,b from a shell too

# Pinned dependency versions (TLS and HTTP on Android; the puk uses ESP-IDF's mbedTLS and HTTP client).
$BORINGSSL_TAG = "0.20261020.0"
$CURL_TAG = "curl-8_22_0"

$Core = (Resolve-Path $Core).Path
$manifests = @($WakeWord | ForEach-Object { "$_" -split ";" } | ForEach-Object { $_.Trim() } | Where-Object { $_ -and $_ -ne "off" })
$manifests = @($manifests | ForEach-Object {
    if (-not (Test-Path -LiteralPath $_ -PathType Leaf)) { throw "wake word manifest not found: $_ (-WakeWord)" }
    (Resolve-Path -LiteralPath $_).Path
})
$WakeWordList = if ($manifests.Count) { $manifests -join ";" } else { "off" }
if (-not (Test-Path (Join-Path $Core "main/ext.h")) -and -not (Test-Path (Join-Path $Core "cmake/thepuk_core.cmake"))) {
    throw "$Core is not a thepuk checkout (main/ext.h) nor a project with cmake/thepuk_core.cmake (git submodule update --init core?)"
}

# The Android SDK: -Sdk, ANDROID_HOME, ANDROID_SDK_ROOT, the repository's local.properties (sdk.dir), the default place.
if (-not $Sdk) {
    $props = Join-Path $PSScriptRoot "../local.properties"
    $fromProps = if (Test-Path $props) {
        (Get-Content $props | Where-Object { $_ -match '^\s*sdk\.dir\s*=' } | Select-Object -First 1) -replace '^\s*sdk\.dir\s*=\s*', '' -replace '\\:', ':' -replace '\\\\', '\'
    }
    $Sdk = @($env:ANDROID_HOME, $env:ANDROID_SDK_ROOT, $fromProps, "$env:LOCALAPPDATA/Android/Sdk", "$HOME/Android/Sdk") |
        Where-Object { $_ -and (Test-Path $_) } | Select-Object -First 1
    if (-not $Sdk) { throw "No Android SDK: set ANDROID_HOME, or sdk.dir in local.properties" }
}

$Out = Join-Path $PSScriptRoot "build"
$Src = Join-Path $Out "src"
$exe = if ($IsWindows) { ".exe" } else { "" }

function Find-Tool([string]$name, [string[]]$dirs) {
    foreach ($d in $dirs) {
        $p = Join-Path $d "$name$exe"
        if (Test-Path $p) { return $p }
    }
    $c = Get-Command $name -ErrorAction SilentlyContinue
    if ($c) { return $c.Source }
    throw "$name not found (install the Android SDK's CMake package, or CMake and Ninja)"
}

$ndk = Get-ChildItem (Join-Path $Sdk "ndk") -Directory -ErrorAction SilentlyContinue | Sort-Object { [version]$_.Name } | Select-Object -Last 1
if (-not $ndk) { throw "No NDK in $Sdk/ndk (Android Studio: SDK Manager > SDK Tools > NDK)" }
$toolchain = Join-Path $ndk.FullName "build/cmake/android.toolchain.cmake"
# CMake and Ninja: the SDK's CMake packages, ESP-IDF's tools and the PATH; of the CMakes, the newest.
$idfTools = @($env:IDF_TOOLS_PATH, (Join-Path $Core ".tools/espressif"), (Join-Path $HOME ".espressif")) |
    Where-Object { $_ -and (Test-Path (Join-Path $_ "tools")) } | ForEach-Object { Join-Path $_ "tools" }
$sdkBins = @(Get-ChildItem (Join-Path $Sdk "cmake") -Directory -ErrorAction SilentlyContinue | ForEach-Object { Join-Path $_.FullName "bin" })
$idfCmake = @($idfTools | ForEach-Object { Get-ChildItem (Join-Path $_ "cmake") -Directory -ErrorAction SilentlyContinue } |
    ForEach-Object { Join-Path $_.FullName "bin" })
$idfNinja = @($idfTools | ForEach-Object { Get-ChildItem (Join-Path $_ "ninja") -Directory -ErrorAction SilentlyContinue } |
    ForEach-Object FullName)
function Get-CMakeVersion([string]$path) {
    $line = & $path --version 2>$null | Select-Object -First 1
    if ($line -match '(\d+\.\d+\.\d+)') { [version]$Matches[1] } else { [version]"0.0.0" }
}
if ($CMake) {
    if (-not (Test-Path -LiteralPath $CMake -PathType Leaf)) { throw "-CMake $CMake doesn't exist" }
    $cmake = (Resolve-Path -LiteralPath $CMake).Path
} else {
    $found = @(@($sdkBins + $idfCmake) | ForEach-Object { Join-Path $_ "cmake$exe" } | Where-Object { Test-Path $_ })
    $onPath = Get-Command cmake -ErrorAction SilentlyContinue
    if ($onPath) { $found += $onPath.Source }
    if (-not $found) { throw "cmake not found (install the Android SDK's CMake package, or CMake and Ninja)" }
    $cmake = $found | Sort-Object { Get-CMakeVersion $_ } -Descending | Select-Object -First 1
}
$cmakeVersion = Get-CMakeVersion $cmake
$ninja = Find-Tool "ninja" (@(Split-Path $cmake) + $sdkBins + $idfNinja)
Write-Host "NDK $($ndk.Name), CMake $cmakeVersion ($cmake), thepuk from $Core"

if ($Clean -and (Test-Path $Out)) { Remove-Item -Recurse -Force $Out }
New-Item -ItemType Directory -Force $Src | Out-Null

function Invoke-Checked([string]$what, [scriptblock]$cmd) {
    & $cmd
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit $LASTEXITCODE)" }
}

function Get-Source([string]$name, [string]$url, [string]$tag) {
    $dir = Join-Path $Src $name
    $stamp = Join-Path $dir ".thepuk-tag"
    if ((Test-Path $stamp) -and (Get-Content $stamp) -eq $tag) { return $dir }
    if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
    Write-Host "fetching $name $tag"
    Invoke-Checked "git clone $name" { git -c advice.detachedHead=false clone --quiet --depth 1 --branch $tag $url $dir }
    Set-Content $stamp $tag
    return $dir
}

$boring = Get-Source "boringssl" "https://boringssl.googlesource.com/boringssl" $BORINGSSL_TAG
$curl = Get-Source "curl" "https://github.com/curl/curl" $CURL_TAG

# The core's FetchContent sources (LVGL, cJSON, Mbed TLS) are downloaded, unless a copy is in build\fetch\<name> (the
# same version): then nothing is. For when GitHub stalls, or to build offline.
$fetch = @()
foreach ($name in "lvgl", "cjson", "mbedtls", "libdatachannel", "opus") {
    $dir = Join-Path $Out "fetch/$name"
    if (Test-Path (Join-Path $dir "CMakeLists.txt")) { $fetch += "-DFETCHCONTENT_SOURCE_DIR_$($name.ToUpper())=$dir" }
}

foreach ($a in $Abi) {
    $Deps = Join-Path $Out "deps/$a"
    New-Item -ItemType Directory -Force $Deps | Out-Null
    $common = @(
        "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=$ninja",
        "-DCMAKE_TOOLCHAIN_FILE=$toolchain", "-DANDROID_ABI=$a", "-DANDROID_PLATFORM=android-$Api",
        "-DANDROID_STL=c++_static", "-DCMAKE_BUILD_TYPE=$BuildType", "-DCMAKE_POSITION_INDEPENDENT_CODE=ON"
    )
    # CMake 4 refuses projects that ask for a CMake older than 3.5 (some fetched dependencies still do).
    if ($cmakeVersion -ge [version]"4.0") { $common += "-DCMAKE_POLICY_VERSION_MINIMUM=3.5" }

    # The NDK's toolchain file confines CMake's searches to the Android sysroot, so dependencies are passed by path.
    $ssl = @("-DOPENSSL_INCLUDE_DIR=$Deps/include", "-DOPENSSL_CRYPTO_LIBRARY=$Deps/lib/libcrypto.a",
        "-DOPENSSL_SSL_LIBRARY=$Deps/lib/libssl.a", "-DOPENSSL_USE_STATIC_LIBS=ON")

    # BoringSSL and curl: built and installed into $Deps once per version (stamp file).
    $libs = [ordered]@{
        boringssl = @($boring, $BORINGSSL_TAG, @("-DBUILD_SHARED_LIBS=OFF", "-DBUILD_TESTING=OFF"))
        curl      = @($curl, $CURL_TAG, (@(
            "-DBUILD_SHARED_LIBS=OFF", "-DBUILD_STATIC_LIBS=ON", "-DBUILD_CURL_EXE=OFF", "-DBUILD_TESTING=OFF",
            "-DBUILD_EXAMPLES=OFF", "-DBUILD_LIBCURL_DOCS=OFF", "-DBUILD_MISC_DOCS=OFF", "-DENABLE_CURL_MANUAL=OFF",
            "-DCURL_USE_OPENSSL=ON",
            "-DHTTP_ONLY=ON", "-DCURL_USE_LIBPSL=OFF", "-DUSE_LIBIDN2=OFF", "-DCURL_USE_LIBSSH2=OFF", "-DUSE_NGHTTP2=OFF",
            "-DCURL_ZLIB=OFF", "-DCURL_BROTLI=OFF", "-DCURL_ZSTD=OFF", "-DENABLE_ARES=OFF"
        ) + $ssl))
    }
    foreach ($name in $libs.Keys) {
        $dir, $tag, $opts = $libs[$name]
        $stamp = Join-Path $Deps ".$name-tag"
        if ((Test-Path $stamp) -and (Get-Content $stamp) -eq $tag) { continue }
        $b = Join-Path $Out "dep-build/$a/$name"
        if (Test-Path $b) { Remove-Item -Recurse -Force $b }
        Write-Host "building $name for $a"
        Invoke-Checked "configure $name" { & $cmake -S $dir -B $b @common "-DCMAKE_INSTALL_PREFIX=$Deps" "-DCMAKE_PREFIX_PATH=$Deps" @opts *> (Join-Path $Out "$name-$a-configure.log") }
        Invoke-Checked "build $name" { & $cmake --build $b --target install *> (Join-Path $Out "$name-$a-build.log") }
        Set-Content $stamp $tag
    }

    # thepuk itself.
    $b = Join-Path $Out "build-$a"
    $cjson = if ($env:IDF_PATH -and (Test-Path "$env:IDF_PATH/components/json/cJSON/cJSON.c")) { @("-DCJSON_DIR=$env:IDF_PATH/components/json/cJSON") } else { @() }
    Invoke-Checked "configure thepuk" { & $cmake -S $PSScriptRoot -B $b @common @ssl @fetch @cjson "-DWAKEWORD_MANIFEST:STRING=$WakeWordList" "-DCURL_DIR=$Deps/lib/cmake/CURL" "-DTHEPUK_CORE=$Core" "-DTHEPUK_DEVICE_NOUN=$DeviceNoun" | Out-Null }
    & $cmake --build $b
    if ($LASTEXITCODE -ne 0) { throw "build thepuk for $a failed (exit $LASTEXITCODE)" }

    $dest = Join-Path $Out "out/$a"
    New-Item -ItemType Directory -Force $dest | Out-Null
    Copy-Item (Join-Path $b "libthepuk.so") $dest -Force
    $so = Get-Item (Join-Path $dest "libthepuk.so")
    Write-Host ("built {0} ({1:N1} MB)" -f $so.FullName, ($so.Length / 1MB))
}
