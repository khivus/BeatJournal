param(
    [string] $QpmCache = "$env:APPDATA/QPM-RS/cache",
    [string] $Ndk = "$env:APPDATA/QPM-RS/ndk/29.0.14206865+preview-0",
    [string] $Sdk = "$env:LOCALAPPDATA/Android/Sdk"
)

$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true

$build = Join-Path $PSScriptRoot 'build/quest'
$deps = Join-Path $build 'deps'
$dist = Join-Path $PSScriptRoot 'dist'
New-Item -ItemType Directory -Path $deps, $dist -Force | Out-Null
$cmake = (Get-Command cmake -ErrorAction SilentlyContinue).Source
$ninja = (Get-Command ninja -ErrorAction SilentlyContinue).Source
if (!$cmake) { $cmake = Join-Path $Sdk 'cmake/3.22.1/bin/cmake.exe' }
if (!$ninja) { $ninja = Join-Path $Sdk 'cmake/3.22.1/bin/ninja.exe' }
$toolchain = Join-Path $Ndk 'build/cmake/android.toolchain.cmake'
$strip = Join-Path $Ndk 'toolchains/llvm/prebuilt/windows-x86_64/bin/llvm-strip.exe'

$headers = [ordered]@{
    'beatsaber-hook' = '9.3.0'
    'bsml' = '0.6.5'
    'custom-types' = '0.21.2'
    'paper2_scotland2' = '4.8.0'
    'scotland2' = '0.1.7'
    'flamingo' = '1.2.1'
    'tinyxml2' = '10.0.0'
}
foreach ($entry in $headers.GetEnumerator()) {
    $source = (Resolve-Path -LiteralPath (Join-Path $QpmCache "$($entry.Key)/$($entry.Value)/src")).Path
    $junction = Join-Path $deps $entry.Key
    $existing = Get-Item -LiteralPath $junction -ErrorAction SilentlyContinue
    if (!$existing) {
        New-Item -ItemType Junction -Path $junction -Target $source | Out-Null
    } elseif ($existing.LinkType -ne 'Junction' -or $existing.Target -ne $source) {
        throw "Dependency link points to another location. Use a fresh build directory: $junction"
    }
}

& $cmake -S $PSScriptRoot -B $build -G Ninja "-DCMAKE_MAKE_PROGRAM=$ninja" `
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain" '-DANDROID_ABI=arm64-v8a' '-DANDROID_PLATFORM=android-32' `
    '-DANDROID_STL=c++_static' '-DCMAKE_BUILD_TYPE=Release' "-DBJ_QPM_CACHE=$QpmCache"
if ($LASTEXITCODE) { throw 'Quest CMake configuration failed.' }
& $cmake --build $build --parallel 3
if ($LASTEXITCODE) { throw 'Quest compilation failed.' }

$manifest = Join-Path $PSScriptRoot 'mod.template.json'
$mod = Get-Content -LiteralPath $manifest -Raw | ConvertFrom-Json
$lib = Join-Path $build $mod.lateModFiles[0]
$package = Join-Path $dist "$($mod.id)-$($mod.version).qmod"
$temporary = "$package.$([guid]::NewGuid()).tmp"
$archive = [IO.Compression.ZipFile]::Open($temporary, [IO.Compression.ZipArchiveMode]::Create)
try {
    $stripped = Join-Path $build "stripped-$($mod.lateModFiles[0])"
    & $strip --strip-unneeded -o $stripped $lib
    if ($LASTEXITCODE) { throw 'Could not strip the Quest binary.' }
    [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $manifest, 'mod.json') | Out-Null
    [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, $stripped, $mod.lateModFiles[0]) | Out-Null
    [IO.Compression.ZipFileExtensions]::CreateEntryFromFile($archive, (Join-Path $PSScriptRoot 'LICENSE'), 'LICENSE') | Out-Null
} finally {
    $archive.Dispose()
}
Move-Item -LiteralPath $temporary -Destination $package -Force
Write-Output $package
