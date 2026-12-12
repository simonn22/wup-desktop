# SPDX-License-Identifier: GPL-3.0-or-later
# Copyright (C) 2026 simonn22
# Stages the Windows x64 application + Qt 6 + UCRT64 DLLs + ViGEmBus + Virtual Display Driver
# and compiles the all-in-one Inno Setup installer.
param(
    [string]$BuildDir = "build-windows",
    [string]$Version = "2.0.0",
    [string]$UcrtBin = "C:\msys64\ucrt64\bin",
    [string]$StageDir = "dist\windows-stage",
    [string]$OutputDir = "dist",
    [switch]$SkipDownloadDrivers
)

$ErrorActionPreference = "Stop"

$AppStage = Join-Path $StageDir "app"
$VigemStage = Join-Path $StageDir "drivers\vigem"
$VddStage = Join-Path $StageDir "drivers\vdd"

Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $StageDir
New-Item -ItemType Directory -Force -Path $AppStage, $VigemStage, $VddStage, (Join-Path $AppStage "config") | Out-Null

# Auto-detect MSYS2 UCRT64 bin directory if default path does not exist (e.g. GitHub Actions D:\a\_temp\msys64)
if (-not (Test-Path $UcrtBin)) {
    $candidates = @(
        $env:WUP_UCRT_BIN,
        "D:\a\_temp\msys64\ucrt64\bin",
        "C:\msys64\ucrt64\bin"
    ) | Where-Object { $_ -and (Test-Path $_) }
    if ($candidates) {
        $UcrtBin = $candidates | Select-Object -First 1
    }
}
Write-Host "Using UCRT64 bin: $UcrtBin"

# 1. Copy compiled binary, ViGEmClient.dll (MinGW builds it as libViGEmClient.dll), and default configuration
Copy-Item (Join-Path $BuildDir "wup-desktop.exe") $AppStage
Copy-Item "config\defaults.json" (Join-Path $AppStage "config\defaults.json")
$vigemDll = Get-ChildItem -Path $BuildDir, ".deps\ViGEmClient\build" -Recurse -Filter "*ViGEmClient.dll" -ErrorAction SilentlyContinue | Select-Object -First 1
if ($vigemDll) {
    Copy-Item -Force $vigemDll.FullName (Join-Path $AppStage "ViGEmClient.dll")
    Write-Host "Bundled ViGEmClient.dll from $($vigemDll.FullName)"
} else {
    throw "ViGEmClient.dll was not found in $BuildDir or .deps\ViGEmClient\build; aborting installer build."
}

# 2. Deploy Qt 6 runtime DLLs and platform plugin
$windeploy = Join-Path $UcrtBin "windeployqt6.exe"
if (-not (Test-Path $windeploy)) { $windeploy = Join-Path $UcrtBin "windeployqt-qt6.exe" }
if (Test-Path $windeploy) {
    & $windeploy --release --no-translations --no-opengl-sw --no-system-d3d-compiler (Join-Path $AppStage "wup-desktop.exe")
}

# 3. Copy required MinGW UCRT64 runtime DLLs
$env:PATH = "$UcrtBin;$env:PATH"
foreach ($coreDll in @("libgcc_s_seh-1.dll", "libstdc++-6.dll", "libwinpthread-1.dll")) {
    $src = Join-Path $UcrtBin $coreDll
    if (Test-Path $src) { Copy-Item -Force $src $AppStage }
}
$lddExe = Join-Path $UcrtBin "..\..\usr\bin\ldd.exe"
if (Test-Path $lddExe) {
    $bins = @((Join-Path $AppStage "wup-desktop.exe"))
    if (Test-Path (Join-Path $AppStage "ViGEmClient.dll")) {
        $bins += (Join-Path $AppStage "ViGEmClient.dll")
    }
    foreach ($bin in $bins) {
        $lddOut = & $lddExe $bin 2>$null
        if ($lddOut) {
            foreach ($line in $lddOut) {
                if ($line -match "=>\s+(/ucrt64/bin/\S+\.dll)") {
                    $rel = $Matches[1] -replace "^/ucrt64/bin/", ""
                    $src = Join-Path $UcrtBin $rel
                    if (Test-Path $src) {
                        Copy-Item -Force $src $AppStage
                    }
                }
            }
        }
    }
}

# 4. Stage ViGEmBus official WHQL setup + ViGEmClient.dll + signed Virtual Display Driver
if (-not $SkipDownloadDrivers) {
    # ViGEmBus v1.22.0 (official WHQL-signed driver)
    $vigemUrl = "https://github.com/nefarius/ViGEmBus/releases/download/v1.22.0/ViGEmBus_1.22.0_x64_x86_arm64.exe"
    Invoke-WebRequest -Uri $vigemUrl -OutFile (Join-Path $VigemStage "ViGEmBus_Setup.exe")

    # VirtualDrivers/Virtual-Display-Driver (MIT, SignPath-signed driver-only x64 zip)
    $headers = @{ "User-Agent" = "wup-desktop-ci" }
    if ($env:GH_TOKEN) { $headers["Authorization"] = "Bearer $env:GH_TOKEN" }
    $vddRelease = Invoke-RestMethod -Uri "https://api.github.com/repos/VirtualDrivers/Virtual-Display-Driver/releases/latest" -Headers $headers
    $asset = $vddRelease.assets | Where-Object { $_.name -match "Driver.*x64.*\.zip$" -or $_.name -match "x64.*\.zip$" } | Select-Object -First 1
    if (-not $asset) {
        throw "Could not locate x64 driver zip asset in Virtual-Display-Driver latest release."
    }
    Write-Host "Downloading Virtual Display Driver: $($asset.name)"
    $vddZip = Join-Path $env:TEMP "vdd-x64.zip"
    Invoke-WebRequest -Uri $asset.browser_download_url -OutFile $vddZip
    Expand-Archive -Path $vddZip -DestinationPath $VddStage -Force

    # nefarius/nefcon (MIT) — required to create/remove the Root\MttVDD virtual display device node
    $nefconRelease = Invoke-RestMethod -Uri "https://api.github.com/repos/nefarius/nefcon/releases/latest" -Headers $headers
    $nefconAsset = $nefconRelease.assets | Where-Object { $_.name -match "\.zip$" } | Select-Object -First 1
    if (-not $nefconAsset) {
        throw "Could not locate zip asset in nefarius/nefcon latest release."
    }
    Write-Host "Downloading nefcon: $($nefconAsset.name)"
    $nefconZip = Join-Path $env:TEMP "nefcon.zip"
    $nefconTmp = Join-Path $env:TEMP "nefcon-extract"
    Invoke-WebRequest -Uri $nefconAsset.browser_download_url -OutFile $nefconZip
    Remove-Item -Recurse -Force -ErrorAction SilentlyContinue $nefconTmp
    Expand-Archive -Path $nefconZip -DestinationPath $nefconTmp -Force
    $nefconBins = Get-ChildItem -Path $nefconTmp -Recurse -File | Where-Object {
        ($_.Name -eq "nefconc.exe" -or $_.Name -eq "nefconw.exe") -and $_.FullName -match "(?i)[\\/]x64[\\/]"
    }
    if (-not $nefconBins) {
        throw "Could not locate x64 nefconc.exe/nefconw.exe inside $($nefconAsset.name)."
    }
    foreach ($bin in $nefconBins) {
        Copy-Item -Force $bin.FullName (Join-Path $VddStage $bin.Name)
        Write-Host "Bundled $($bin.Name) from $($bin.FullName)"
    }
}

# 5. Build Inno Setup installer if ISCC.exe is installed
New-Item -ItemType Directory -Force -Path $OutputDir | Out-Null
$iscc = Get-Command ISCC.exe -ErrorAction SilentlyContinue
if (-not $iscc -and (Test-Path "C:\Program Files (x86)\Inno Setup 6\ISCC.exe")) {
    $iscc = "C:\Program Files (x86)\Inno Setup 6\ISCC.exe"
}
if ($iscc) {
    & $iscc "/DAppVersion=$Version" "/DStageDir=$((Resolve-Path $StageDir).Path)" "/DOutputDir=$((Resolve-Path $OutputDir).Path)" "packaging\windows\wup-desktop.iss"
    if ($LASTEXITCODE -ne 0) { throw "ISCC.exe failed with exit code $LASTEXITCODE" }
} else {
    throw "ISCC.exe (Inno Setup 6) not found."
}
