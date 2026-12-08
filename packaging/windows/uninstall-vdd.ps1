# SPDX-License-Identifier: GPL-3.0-or-later
# Cleanly removes the Virtual Display Driver device node installed by WUP Desktop.
param(
    [Parameter(Mandatory = $true)]
    [string]$DriverDir
)

$ErrorActionPreference = "Continue"
if (-not (Test-Path $DriverDir)) { exit 0 }

$nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconw.exe | Select-Object -First 1
if ($nefcon) {
    & $nefcon.FullName --remove-device-node --hardware-id Root\MttVDD --class-guid 4d36e968-e325-11ce-bfc1-08002be10318 | Out-Null
}

exit 0
