# SPDX-License-Identifier: GPL-3.0-or-later
# Installs the bundled signed Virtual Display Driver (VirtualDrivers/Virtual-Display-Driver).
param(
    [Parameter(Mandatory = $true)]
    [string]$DriverDir
)

$ErrorActionPreference = "Continue"
$LogFile = Join-Path $env:TEMP "wup-vdd-install.log"

function Write-Log {
    param([string]$Message)
    $ts = Get-Date -Format "yyyy-MM-dd HH:mm:ss"
    Add-Content -Path $LogFile -Value "[$ts] $Message" -ErrorAction SilentlyContinue
}

Write-Log "=== Starting WUP Desktop VDD installation from '$DriverDir' ==="
if (-not (Test-Path $DriverDir)) {
    Write-Log "DriverDir not found; exiting."
    exit 0
}

$DisplayClassGuid = "4d36e968-e325-11ce-bfc1-08002be10318"
$VddHardwareId = "Root\MttVDD"

# 1. Trust driver certificates (explicit .cer/.crt files and signer cert embedded in .cat)
Get-ChildItem -Path $DriverDir -Recurse -Include *.cer, *.crt -ErrorAction SilentlyContinue | ForEach-Object {
    Write-Log "Importing certificate file: $($_.FullName)"
    & certutil -addstore -f "Root" $_.FullName 2>&1 | ForEach-Object { Write-Log $_ }
    & certutil -addstore -f "TrustedPublisher" $_.FullName 2>&1 | ForEach-Object { Write-Log $_ }
}

Get-ChildItem -Path $DriverDir -Recurse -Filter *.cat -ErrorAction SilentlyContinue | ForEach-Object {
    try {
        $sig = Get-AuthenticodeSignature -FilePath $_.FullName
        if ($sig -and $sig.SignerCertificate) {
            $tmpCer = Join-Path $env:TEMP ("wup-vdd-" + $_.BaseName + ".cer")
            $certBytes = $sig.SignerCertificate.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert)
            [System.IO.File]::WriteAllBytes($tmpCer, $certBytes)
            Write-Log "Importing SignerCertificate ($($sig.SignerCertificate.Subject)) from $($_.Name)"
            & certutil -addstore -f "TrustedPublisher" $tmpCer 2>&1 | ForEach-Object { Write-Log $_ }
            Remove-Item -Force -ErrorAction SilentlyContinue $tmpCer
        }
    } catch {
        Write-Log "WARN: Could not extract signer certificate from $($_.Name): $_"
    }
}

# 2. Deploy C:\VirtualDisplayDriver\vdd_settings.xml BEFORE starting the device node,
#    preserving any existing user configuration and ensuring 854x480@60 is listed.
$vddConfigDir = "C:\VirtualDisplayDriver"
$vddSettingsDst = Join-Path $vddConfigDir "vdd_settings.xml"
$vddSettingsSrc = Get-ChildItem -Path $DriverDir -Recurse -Filter "vdd_settings.xml" -ErrorAction SilentlyContinue | Select-Object -First 1

try {
    if (-not (Test-Path $vddConfigDir)) {
        New-Item -ItemType Directory -Force -Path $vddConfigDir | Out-Null
    }
    if (-not (Test-Path $vddSettingsDst) -and $vddSettingsSrc) {
        Copy-Item -Force $vddSettingsSrc.FullName $vddSettingsDst
        Write-Log "Copied default vdd_settings.xml to $vddSettingsDst"
    }
    if (Test-Path $vddSettingsDst) {
        [xml]$doc = Get-Content -Path $vddSettingsDst -Raw -Encoding UTF8
        $modified = $false

        $countNode = $doc.SelectSingleNode("//vdd_settings/monitors/count")
        if ($countNode -and [int]$countNode.InnerText -le 0) {
            $countNode.InnerText = "1"
            $modified = $true
        }

        $resNode = $doc.SelectSingleNode("//vdd_settings/resolutions")
        if (-not $resNode -and $doc.vdd_settings) {
            $resNode = $doc.CreateElement("resolutions")
            [void]$doc.vdd_settings.AppendChild($resNode)
            $modified = $true
        }
        if ($resNode) {
            $has854 = $false
            foreach ($r in $resNode.SelectNodes("resolution")) {
                if ($r.width -eq "854" -and $r.height -eq "480") {
                    $has854 = $true
                    break
                }
            }
            if (-not $has854) {
                $newRes = $doc.CreateElement("resolution")
                $w = $doc.CreateElement("width"); $w.InnerText = "854"
                $h = $doc.CreateElement("height"); $h.InnerText = "480"
                $rr = $doc.CreateElement("refresh_rate"); $rr.InnerText = "60"
                [void]$newRes.AppendChild($w)
                [void]$newRes.AppendChild($h)
                [void]$newRes.AppendChild($rr)
                [void]$resNode.PrependChild($newRes)
                $modified = $true
            }
        }

        if ($modified) {
            $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
            $writerSettings = New-Object System.Xml.XmlWriterSettings
            $writerSettings.Indent = $true
            $writerSettings.Encoding = $utf8NoBom
            $writer = [System.Xml.XmlWriter]::Create($vddSettingsDst, $writerSettings)
            try {
                $doc.Save($writer)
            } finally {
                $writer.Dispose()
            }
            Write-Log "Updated $vddSettingsDst with 854x480@60 support."
        }
    }
} catch {
    Write-Log "WARN: Failed to update vdd_settings.xml: $_"
}

# 3. Stage INF in Driver Store and create/bind the Root\MttVDD device node
$inf = Get-ChildItem -Path $DriverDir -Recurse -Filter *.inf -ErrorAction SilentlyContinue | Select-Object -First 1
$nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconc.exe -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $nefcon) {
    $nefcon = Get-ChildItem -Path $DriverDir -Recurse -Filter nefconw.exe -ErrorAction SilentlyContinue | Select-Object -First 1
}

if ($nefcon -and $inf) {
    Write-Log "Using nefcon at $($nefcon.FullName) with INF $($inf.FullName)"
    & $nefcon.FullName --remove-device-node --hardware-id $VddHardwareId --class-guid $DisplayClassGuid 2>&1 | ForEach-Object { Write-Log $_ }
    Write-Log "nefcon --remove-device-node exit=$LASTEXITCODE"

    & $nefcon.FullName --create-device-node --class-name Display --class-guid $DisplayClassGuid --hardware-id $VddHardwareId 2>&1 | ForEach-Object { Write-Log $_ }
    Write-Log "nefcon --create-device-node exit=$LASTEXITCODE"

    & $nefcon.FullName --install-driver --inf-path $inf.FullName 2>&1 | ForEach-Object { Write-Log $_ }
    Write-Log "nefcon --install-driver exit=$LASTEXITCODE"
} else {
    Write-Log "WARN: nefcon or INF missing (nefcon='$($nefcon.FullName)', inf='$($inf.FullName)'); falling back to pnputil only."
}

if ($inf) {
    Write-Log "Running pnputil /add-driver $($inf.FullName) /install"
    & pnputil /add-driver $inf.FullName /install 2>&1 | ForEach-Object { Write-Log $_ }
    Write-Log "pnputil exit=$LASTEXITCODE"
}

# 4. Ensure any existing Root\MttVDD PnP device node is enabled
try {
    Get-PnpDevice -Class Display -ErrorAction SilentlyContinue | Where-Object {
        ($_.HardwareID -contains $VddHardwareId) -or ($_.FriendlyName -like "*Virtual Display Driver*")
    } | ForEach-Object {
        Write-Log "Found Display PnP device: $($_.InstanceId) Status=$($_.Status) FriendlyName='$($_.FriendlyName)'"
        if ($_.Status -ne "OK") {
            Write-Log "Enabling $($_.InstanceId)..."
            & pnputil /enable-device $_.InstanceId 2>&1 | ForEach-Object { Write-Log $_ }
            Enable-PnpDevice -InstanceId $_.InstanceId -Confirm:$false -ErrorAction SilentlyContinue
        }
    }
} catch {
    Write-Log "WARN: PnP device enable check failed: $_"
}

Write-Log "=== Finished WUP Desktop VDD installation ==="
exit 0
