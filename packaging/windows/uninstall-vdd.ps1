# SPDX-License-Identifier: GPL-3.0-or-later
# Cleanly removes the Virtual Display Driver device node installed by WUP Desktop.
param(
    [Parameter(Mandatory = $true)]
    [string]$DriverDir
)

$ErrorActionPreference = "Continue"
if (-not (Test-Path $DriverDir)) { exit 0 }

$DisplayClassGuid = "4d36e968-e325-11ce-bfc1-08002be10318"
$VddHardwareId = "Root\MttVDD"

$nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconc.exe -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $nefcon) {
    $nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconw.exe -ErrorAction SilentlyContinue | Select-Object -First 1
}

if ($nefcon) {
    & $nefcon.FullName --remove-device-node --hardware-id $VddHardwareId --class-guid $DisplayClassGuid | Out-Null
} else {
    Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains $VddHardwareId) -or ($_.FriendlyName -like "*Virtual Display Driver*")
    } | ForEach-Object {
        & pnputil /remove-device $_.InstanceId | Out-Null
    }
}

exit 0
