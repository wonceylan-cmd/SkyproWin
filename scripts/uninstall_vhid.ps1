<#
.SYNOPSIS
    Cleanly removes Root\SkyproVHID device, driver package, and local trusted certificate.
#>
[CmdletBinding()]
param()

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "Please run uninstall_vhid.ps1 as Administrator."
}

Write-Host "[1/3] Removing Root\SkyproVHID PnP device..."
$devs = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.InstanceId -like "ROOT\SKYPROVHID*" -or $_.HardwareID -contains "Root\SkyproVHID" }
foreach ($d in $devs) {
    Write-Host "  Removing $($d.InstanceId)..."
    pnputil /remove-device "$($d.InstanceId)" | Out-Host
}

Write-Host "[2/3] Removing SkyproVHID driver packages from DriverStore..."
$pnpOut = pnputil /enum-drivers
$currentOem = $null
foreach ($line in $pnpOut) {
    if ($line -match 'oem\d+\.inf') {
        $currentOem = $Matches[0]
    } elseif ($line -match 'SkyproVHID\.inf' -and $currentOem) {
        Write-Host "  Deleting $currentOem..."
        pnputil /delete-driver $currentOem /uninstall /force | Out-Host
        $currentOem = $null
    }
}

Write-Host "[3/3] Removing local self-signed certificates..."
$thumb = $null
if (Test-Path "HKLM:\SOFTWARE\SkyproWin") {
    $thumb = (Get-ItemProperty -Path "HKLM:\SOFTWARE\SkyproWin" -Name "InstalledCertThumbprint" -ErrorAction SilentlyContinue).InstalledCertThumbprint
    Remove-Item -Path "HKLM:\SOFTWARE\SkyproWin" -Recurse -Force -ErrorAction SilentlyContinue
}
$CertSubject = "CN=SkyproWin Local Virtual HID Driver"
foreach ($store in @("Cert:\LocalMachine\My", "Cert:\LocalMachine\Root", "Cert:\LocalMachine\TrustedPublisher")) {
    Get-ChildItem $store | Where-Object {
        $_.Subject -eq $CertSubject -or ($thumb -and $_.Thumbprint -eq $thumb)
    } | Remove-Item -Force -ErrorAction SilentlyContinue
}

Write-Host "Uninstall complete."
