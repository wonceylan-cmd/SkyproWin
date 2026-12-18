<#
.SYNOPSIS
    Installs SkyproVHID (UMDF2 Virtual HID Driver) on x64 Windows.
    If the driver package is already catalog-signed (CI build), trusts its embedded certificate
    without altering DLL/CAT hashes. Otherwise signs locally using a self-signed certificate.
#>
[CmdletBinding()]
param(
    [string]$DriverDir = "$PSScriptRoot\..\driver",
    [string]$LogFile = ""
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

function Write-Log([string]$msg) {
    Write-Host $msg
    if ($LogFile) {
        Add-Content -Path $LogFile -Value $msg -Encoding UTF8
    }
}

$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "Please run install_vhid.ps1 as Administrator."
}

$DriverDir = (Resolve-Path $DriverDir).Path
$InfPath = Join-Path $DriverDir "SkyproVHID.inf"
$DllPath = Join-Path $DriverDir "SkyproVHID.dll"
$CatPath = Join-Path $DriverDir "skyprovhid.cat"
if (-not (Test-Path $CatPath)) {
    $CatPath = Join-Path $DriverDir "SkyproVHID.cat"
}

if (-not (Test-Path $InfPath) -or -not (Test-Path $DllPath)) {
    Write-Error "Missing SkyproVHID.inf or SkyproVHID.dll in: $DriverDir."
}

Write-Log "[1/4] Checking driver package signature & trusting certificate..."
$catSig = if (Test-Path $CatPath) { Get-AuthenticodeSignature -FilePath $CatPath } else { $null }
$dllSig = Get-AuthenticodeSignature -FilePath $DllPath
$certToTrust = $null

if ($catSig -and $catSig.SignerCertificate -and $dllSig -and $dllSig.SignerCertificate) {
    Write-Log "  Using existing pre-signed catalog certificate: $($catSig.SignerCertificate.Subject) ($($catSig.SignerCertificate.Thumbprint))"
    $certToTrust = $catSig.SignerCertificate
} else {
    $CertSubject = "CN=SkyproWin Local Virtual HID Driver"
    $cert = Get-ChildItem Cert:\LocalMachine\My | Where-Object { $_.Subject -eq $CertSubject } | Select-Object -First 1
    if (-not $cert) {
        $cert = New-SelfSignedCertificate `
            -Type CodeSigningCert `
            -Subject $CertSubject `
            -KeyAlgorithm RSA `
            -KeyLength 2048 `
            -HashAlgorithm SHA256 `
            -CertStoreLocation "Cert:\LocalMachine\My" `
            -NotAfter (Get-Date).AddYears(10)
    }
    Set-AuthenticodeSignature -FilePath $DllPath -Certificate $cert -HashAlgorithm SHA256 | Out-Null
    $wdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
        Sort-Object Name -Descending |
        ForEach-Object { Join-Path $_.FullName "x64" } |
        Where-Object { Test-Path (Join-Path $_ "signtool.exe") } |
        Select-Object -First 1
    if ((Test-Path $CatPath) -and $wdkBin) {
        & (Join-Path $wdkBin "signtool.exe") sign /fd SHA256 /sha1 $cert.Thumbprint "$CatPath" | Out-Null
    }
    $certToTrust = $cert
}

$cerTmp = Join-Path $env:TEMP "SkyproVHID_Trust.cer"
[System.IO.File]::WriteAllBytes($cerTmp, $certToTrust.Export([System.Security.Cryptography.X509Certificates.X509ContentType]::Cert))
Import-Certificate -FilePath $cerTmp -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
Import-Certificate -FilePath $cerTmp -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
Remove-Item $cerTmp -Force -ErrorAction SilentlyContinue

# Record thumbprint so uninstall_vhid.ps1 can cleanly remove the exact certificate
New-Item -Path "HKLM:\SOFTWARE\SkyproWin" -Force | Out-Null
Set-ItemProperty -Path "HKLM:\SOFTWARE\SkyproWin" -Name "InstalledCertThumbprint" -Value $certToTrust.Thumbprint

$verifyCat = if (Test-Path $CatPath) { (Get-AuthenticodeSignature -FilePath $CatPath).Status } else { "Missing" }
$verifyDll = (Get-AuthenticodeSignature -FilePath $DllPath).Status
Write-Log "  Signature status -> DLL: $verifyDll | CAT: $verifyCat"

Write-Log "[2/4] Staging INF into Windows DriverStore..."
$pnpStage = pnputil /add-driver "$InfPath" /install 2>&1 | Out-String
Write-Log $pnpStage.Trim()

Write-Log "[3/4] Ensuring Root\SkyproVHID software device node..."
$PnpHelperCode = @"
using System;
using System.Runtime.InteropServices;

public static class SkyproPnpHelper {
    private static readonly Guid GUID_DEVCLASS_SYSTEM = new Guid("4d36e97d-e325-11ce-bfc1-08002be10318");
    private const uint DICD_GENERATE_ID = 0x00000001;
    private const uint SPDRP_HARDWAREID = 0x00000001;
    private const uint DIF_REGISTERDEVICE = 0x00000019;
    private const uint INSTALLFLAG_FORCE = 0x00000001;

    [StructLayout(LayoutKind.Sequential)]
    private struct SP_DEVINFO_DATA {
        public uint cbSize;
        public Guid ClassGuid;
        public uint DevInst;
        public IntPtr Reserved;
    }

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr SetupDiCreateDeviceInfoList(ref Guid ClassGuid, IntPtr hwndParent);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiCreateDeviceInfo(
        IntPtr DeviceInfoSet, string DeviceName, ref Guid ClassGuid,
        string DeviceDescription, IntPtr hwndParent, uint CreationFlags,
        ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool SetupDiSetDeviceRegistryProperty(
        IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData,
        uint Property, byte[] PropertyBuffer, uint PropertyBufferSize);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiCallClassInstaller(
        uint InstallFunction, IntPtr DeviceInfoSet, ref SP_DEVINFO_DATA DeviceInfoData);

    [DllImport("setupapi.dll", SetLastError = true)]
    private static extern bool SetupDiDestroyDeviceInfoList(IntPtr DeviceInfoSet);

    [DllImport("newdev.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern bool UpdateDriverForPlugAndPlayDevices(
        IntPtr hwndParent, string HardwareId, string FullInfPath,
        uint InstallFlags, out bool bRebootRequired);

    public static bool EnsureDeviceAndInstall(string hwId, string infPath, out bool rebootRequired) {
        Guid cls = GUID_DEVCLASS_SYSTEM;
        IntPtr devInfo = SetupDiCreateDeviceInfoList(ref cls, IntPtr.Zero);
        if (devInfo == new IntPtr(-1)) throw new System.ComponentModel.Win32Exception();

        try {
            SP_DEVINFO_DATA devData = new SP_DEVINFO_DATA();
            devData.cbSize = (uint)Marshal.SizeOf(typeof(SP_DEVINFO_DATA));

            if (SetupDiCreateDeviceInfo(devInfo, "SkyproVHID", ref cls, "SkyproWin Virtual HID Controller", IntPtr.Zero, DICD_GENERATE_ID, ref devData)) {
                byte[] hwIdBytes = System.Text.Encoding.Unicode.GetBytes(hwId + "\0\0");
                if (!SetupDiSetDeviceRegistryProperty(devInfo, ref devData, SPDRP_HARDWAREID, hwIdBytes, (uint)hwIdBytes.Length))
                    throw new System.ComponentModel.Win32Exception();
                if (!SetupDiCallClassInstaller(DIF_REGISTERDEVICE, devInfo, ref devData))
                    throw new System.ComponentModel.Win32Exception();
            }
        } finally {
            SetupDiDestroyDeviceInfoList(devInfo);
        }

        return UpdateDriverForPlugAndPlayDevices(IntPtr.Zero, hwId, infPath, INSTALLFLAG_FORCE, out rebootRequired);
    }
}
"@

Add-Type -TypeDefinition $PnpHelperCode -Language CSharp

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains "Root\SkyproVHID" }
$reboot = $false
if ($existing) {
    Write-Log "  Existing Root\SkyproVHID device found ($($existing.InstanceId)); rescanning..."
    pnputil /scan-devices | Out-Null
} else {
    $ok = [SkyproPnpHelper]::EnsureDeviceAndInstall("Root\SkyproVHID", $InfPath, [ref]$reboot)
    if (-not $ok) {
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Write-Log "ERROR: UpdateDriverForPlugAndPlayDevices failed with Win32 error $err"
        Write-Error "UpdateDriverForPlugAndPlayDevices failed with Win32 error $err"
    }
}

Write-Log "[4/4] Verifying PnP device state..."
$devAfter = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains "Root\SkyproVHID" } | Select-Object Status,Class,FriendlyName,InstanceId
$devAfter | Format-Table -AutoSize | Out-String | Write-Log
Write-Log "Done! rebootRequired=$reboot"
