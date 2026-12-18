<#
.SYNOPSIS
    Installs SkyproVHID (UMDF2 Virtual HID Driver) using a locally trusted self-signed certificate.
    No EV certificate, no testsigning mode, and no reboot required on x64 Windows.
.PARAMETER DriverDir
    Directory containing SkyproVHID.inf, SkyproVHID.dll, and optionally SkyproVHID.cat.
#>
[CmdletBinding()]
param(
    [string]$DriverDir = "$PSScriptRoot\..\build\driver\Release"
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

# Require Administrator
$identity = [Security.Principal.WindowsIdentity]::GetCurrent()
$principal = New-Object Security.Principal.WindowsPrincipal($identity)
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    Write-Error "Please run install_vhid.ps1 as Administrator."
}

$DriverDir = (Resolve-Path $DriverDir).Path
$InfPath = Join-Path $DriverDir "SkyproVHID.inf"
$DllPath = Join-Path $DriverDir "SkyproVHID.dll"
$CatPath = Join-Path $DriverDir "SkyproVHID.cat"

if (-not (Test-Path $InfPath) -or -not (Test-Path $DllPath)) {
    Write-Error "Missing SkyproVHID.inf or SkyproVHID.dll in: $DriverDir. Build SkyproVHID.vcxproj first with WDK."
}

$CertSubject = "CN=SkyproWin Local Virtual HID Driver"
Write-Host "[1/5] Preparing local code-signing certificate..."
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

$cerTmp = Join-Path $env:TEMP "SkyproVHID_Local.cer"
Export-Certificate -Cert $cert -FilePath $cerTmp -Force | Out-Null
Import-Certificate -FilePath $cerTmp -CertStoreLocation "Cert:\LocalMachine\Root" | Out-Null
Import-Certificate -FilePath $cerTmp -CertStoreLocation "Cert:\LocalMachine\TrustedPublisher" | Out-Null
Remove-Item $cerTmp -Force -ErrorAction SilentlyContinue

Write-Host "[2/5] Locating WDK signtool / inf2cat (if catalog missing or unsigned)..."
$wdkBin = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Directory -ErrorAction SilentlyContinue |
    Sort-Object Name -Descending |
    ForEach-Object { Join-Path $_.FullName "x64" } |
    Where-Object { Test-Path (Join-Path $_ "signtool.exe") } |
    Select-Object -First 1

if (-not (Test-Path $CatPath)) {
    $inf2cat = Get-ChildItem "${env:ProgramFiles(x86)}\Windows Kits\10\bin" -Recurse -Filter "inf2cat.exe" -ErrorAction SilentlyContinue |
        Select-Object -First 1 -ExpandProperty FullName
    if ($inf2cat) {
        & $inf2cat /driver:"$DriverDir" /os:10_X64,Server10_X64 | Out-Null
    } else {
        Write-Warning "SkyproVHID.cat not found and inf2cat.exe not located. Build via Visual Studio WDK so .cat is generated."
    }
}

Write-Host "[3/5] Signing UMDF2 driver payload..."
Set-AuthenticodeSignature -FilePath $DllPath -Certificate $cert -HashAlgorithm SHA256 | Out-Null
if (Test-Path $CatPath) {
    if ($wdkBin) {
        & (Join-Path $wdkBin "signtool.exe") sign /fd SHA256 /sha1 $cert.Thumbprint "$CatPath" | Out-Null
    } else {
        Set-AuthenticodeSignature -FilePath $CatPath -Certificate $cert -HashAlgorithm SHA256 | Out-Null
    }
}

Write-Host "[4/5] Creating Root\SkyproVHID software device node (no devcon.exe needed)..."
$PnpHelperCode = @"
using System;
using System.Runtime.InteropServices;

public static class SkyproPnpHelper {
    private static readonly Guid GUID_DEVCLASS_SYSTEM = new Guid("4d36e97d-e325-11ce-bfc1-08002be10318");
    private const int DIGCF_ALLCLASSES = 0x00000004;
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

            // Create Root\SkyproVHID if not already created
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

# Ensure INF is staged in DriverStore first
pnputil /add-driver "$InfPath" /install | Out-Host

$existing = Get-PnpDevice -ErrorAction SilentlyContinue | Where-Object { $_.HardwareID -contains "Root\SkyproVHID" }
$reboot = $false
if ($existing) {
    Write-Host "  Existing Root\SkyproVHID device found ($($existing.InstanceId)); updating driver..."
    pnputil /scan-devices | Out-Null
} else {
    $ok = [SkyproPnpHelper]::EnsureDeviceAndInstall("Root\SkyproVHID", $InfPath, [ref]$reboot)
    if (-not $ok) {
        $err = [Runtime.InteropServices.Marshal]::GetLastWin32Error()
        Write-Error "UpdateDriverForPlugAndPlayDevices failed with Win32 error $err"
    }
}

Write-Host "[5/5] Done! Root\SkyproVHID installed (rebootRequired=$reboot)."
