# SPDX-License-Identifier: GPL-3.0-or-later
# Installs the bundled signed Virtual Display Driver (VirtualDrivers/Virtual-Display-Driver).
param(
    [Parameter(Mandatory = $true)]
    [string]$DriverDir
)

$ErrorActionPreference = "Continue"
if (-not (Test-Path $DriverDir)) { exit 0 }

# 1. Trust the SignPath / driver certificate if provided alongside the INF
Get-ChildItem -Path $DriverDir -Recurse -Include *.cer, *.crt | ForEach-Object {
    certutil -addstore -f "Root" $_.FullName | Out-Null
    certutil -addstore -f "TrustedPublisher" $_.FullName | Out-Null
}

# 2. Add and install the INF driver package into the Windows Driver Store
$inf = Get-ChildItem -Path $DriverDir -Recurse -Filter *.inf | Select-Object -First 1
if ($inf) {
    pnputil /add-driver $inf.FullName /install | Out-Null
}

# 3. Create the root virtual display device node if nefconw is bundled and device is not present
$nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconw.exe | Select-Object -First 1
if ($nefcon -and $inf) {
    & $nefcon.FullName --remove-device-node --hardware-id Root\MttVDD --class-guid 4d36e968-e325-11ce-bfc1-08002be10318 | Out-Null
    & $nefcon.FullName --create-device-node --class-name Display --class-guid 4d36e968-e325-11ce-bfc1-08002be10318 --hardware-id Root\MttVDD | Out-Null
    & $nefcon.FullName --install-driver --inf-path $inf.FullName --hardware-id Root\MttVDD | Out-Null
}

exit 0
