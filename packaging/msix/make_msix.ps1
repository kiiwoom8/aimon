# make_msix.ps1 - packs the Microsoft Store flavour of Aimon into an (unsigned) MSIX (docs/LAUNCH.md 2).
#
#   ./packaging/msix/make_msix.ps1 -Exe Aimon-store.exe -Out aimon-store.msix `
#       -IdentityName 12345Name.Aimon -Publisher "CN=00000000-0000-0000-0000-000000000000" -Version 1.1.57.0
#
# IdentityName, Publisher and PublisherDisplayName are the "Product identity" values of Partner Center. Needs the
# Windows SDK's makeappx.exe (on GitHub's windows runners) and Python with Pillow for the logos. The package stays
# unsigned: Microsoft Store signs it after certification. To try it on a PC, sign it with a test certificate yourself.
param(
    [Parameter(Mandatory)] [string] $Exe,
    [Parameter(Mandatory)] [string] $Out,
    [Parameter(Mandatory)] [string] $IdentityName,
    [Parameter(Mandatory)] [string] $Publisher,
    [string] $PublisherDisplayName = 'Aimon',
    [string] $DisplayName = 'Aimon',
    [Parameter(Mandatory)] [string] $Version
)
$ErrorActionPreference = 'Stop'
if ($Version -notmatch '^\d+\.\d+\.\d+\.0$') { throw "Store versions are a.b.c.0 (the last part must be 0): $Version" }
$here = Split-Path -Parent $MyInvocation.MyCommand.Path
$root = Resolve-Path (Join-Path $here '..\..')
$stage = Join-Path ([IO.Path]::GetTempPath()) ('aimon-msix-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $stage | Out-Null
try {
    Copy-Item $Exe (Join-Path $stage 'Aimon.exe')
    python (Join-Path $here 'make_assets.py') (Join-Path $root 'assets\icon\aimon-icon.png') (Join-Path $stage 'Assets')
    if ($LASTEXITCODE) { throw 'make_assets.py failed' }
    $xml = Get-Content (Join-Path $here 'AppxManifest.xml.in') -Raw -Encoding UTF8
    $esc = { param($s) [Security.SecurityElement]::Escape($s) }
    $xml = $xml.Replace('@IDENTITY_NAME@', (& $esc $IdentityName)).Replace('@PUBLISHER@', (& $esc $Publisher)).
        Replace('@VERSION@', $Version).Replace('@DISPLAY_NAME@', (& $esc $DisplayName)).
        Replace('@PUBLISHER_DISPLAY@', (& $esc $PublisherDisplayName))
    if ($xml -match '@[A-Z_]+@') { throw "an unfilled field in the manifest: $($Matches[0])" }
    [IO.File]::WriteAllText((Join-Path $stage 'AppxManifest.xml'), $xml, (New-Object Text.UTF8Encoding $false))
    $kits = Join-Path ${env:ProgramFiles(x86)} 'Windows Kits\10\bin'
    $makeappx = Get-ChildItem $kits -Recurse -Filter makeappx.exe -ErrorAction SilentlyContinue |
        Where-Object { $_.FullName -match '\\x64\\' } | Sort-Object FullName -Descending | Select-Object -First 1
    if (-not $makeappx) { throw 'makeappx.exe (Windows SDK) not found' }
    if (Test-Path $Out) { Remove-Item $Out }
    & $makeappx.FullName pack /d $stage /p $Out /o
    if ($LASTEXITCODE) { throw "makeappx failed ($LASTEXITCODE)" }
    Get-Item $Out | Format-List Name, Length
} finally {
    Remove-Item -Recurse -Force $stage -ErrorAction SilentlyContinue
}
