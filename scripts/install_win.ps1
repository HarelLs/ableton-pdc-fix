param(
    [string]$M4lDestDir = $(
        if ($env:M4L_DEST_DIR) {
            $env:M4L_DEST_DIR
        } else {
            $docs = [Environment]::GetFolderPath("MyDocuments")
            if (-not $docs) { $docs = Join-Path $env:USERPROFILE "Documents" }
            Join-Path $docs "Ableton\User Library\Presets\Audio Effects\Max Audio Effect"
        }
    ),
    [string]$RemoteDestDir = $(
        if ($env:REMOTE_DEST_DIR) {
            $env:REMOTE_DEST_DIR
        } else {
            $docs = [Environment]::GetFolderPath("MyDocuments")
            if (-not $docs) { $docs = Join-Path $env:USERPROFILE "Documents" }
            Join-Path $docs "Ableton\User Library\Remote Scripts"
        }
    )
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$M4lSrcDir = Join-Path $RepoRoot "MaxForLive_Master"
$RemoteSrcDir = Join-Path $RepoRoot "Remote_Script\PDCFixer"

# 1. Build and install Windows x64 VST3 (PDCFixer + PDCFixer Master) + UI font
& (Join-Path $RepoRoot "VST3_Plugin\scripts\build_win.ps1")
if ($LASTEXITCODE -and $LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

# 2. Install Ableton Live Python MIDI Remote Script (User Library\Remote Scripts\PDCFixer)
if (Test-Path -LiteralPath $RemoteSrcDir) {
    New-Item -ItemType Directory -Force -Path $RemoteDestDir | Out-Null
    $RemoteDest = Join-Path $RemoteDestDir "PDCFixer"
    if (Test-Path -LiteralPath $RemoteDest) { Remove-Item -LiteralPath $RemoteDest -Recurse -Force }
    New-Item -ItemType Directory -Force -Path $RemoteDest | Out-Null
    Copy-Item -LiteralPath (Join-Path $RemoteSrcDir "__init__.py") -Destination (Join-Path $RemoteDest "__init__.py") -Force
    Write-Host "Installed Ableton Remote Script to: $RemoteDest"
}

# 2. Rebuild PDC_Master_Companion.amxd from .maxpat using native .NET (no Python required)
$MaxpatPath = Join-Path $M4lSrcDir "PDC_Master_Companion.maxpat"
$AmxdPath = Join-Path $M4lSrcDir "PDC_Master_Companion.amxd"
if (Test-Path -LiteralPath $MaxpatPath) {
    $utf8NoBom = New-Object System.Text.UTF8Encoding($false)
    $jsonText = [System.IO.File]::ReadAllText($MaxpatPath, $utf8NoBom)
    $null = $jsonText | ConvertFrom-Json
    $jsonBytes = $utf8NoBom.GetBytes($jsonText)

    $lenBytes = [System.BitConverter]::GetBytes([uint32]$jsonBytes.Length)
    if (-not [System.BitConverter]::IsLittleEndian) { [Array]::Reverse($lenBytes) }

    $prefix = [byte[]](
        0x61, 0x6D, 0x70, 0x66, 0x04, 0x00, 0x00, 0x00, 0x61, 0x61, 0x61, 0x61,
        0x6D, 0x65, 0x74, 0x61, 0x04, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
        0x70, 0x74, 0x63, 0x68
    )
    $outBytes = New-Object byte[] ($prefix.Length + $lenBytes.Length + $jsonBytes.Length)
    [Buffer]::BlockCopy($prefix, 0, $outBytes, 0, $prefix.Length)
    [Buffer]::BlockCopy($lenBytes, 0, $outBytes, $prefix.Length, $lenBytes.Length)
    [Buffer]::BlockCopy($jsonBytes, 0, $outBytes, $prefix.Length + $lenBytes.Length, $jsonBytes.Length)
    [System.IO.File]::WriteAllBytes($AmxdPath, $outBytes)
    Write-Host "Packaged AMXD: $AmxdPath"
}

# 3. Delete old AMXD copies and install the fresh MaxForLive_Master bundle
New-Item -ItemType Directory -Force -Path $M4lDestDir | Out-Null
Get-ChildItem -LiteralPath $M4lDestDir -Filter "PDC_Master_Companion.amxd" -Recurse -Depth 1 -ErrorAction SilentlyContinue | ForEach-Object {
    Write-Host "Removing old AMXD: $($_.FullName)"
    Remove-Item -LiteralPath $_.FullName -Force
}

$DestBundle = Join-Path $M4lDestDir "MaxForLive_Master"
if (Test-Path -LiteralPath $DestBundle) { Remove-Item -LiteralPath $DestBundle -Recurse -Force }
New-Item -ItemType Directory -Force -Path $DestBundle | Out-Null

Copy-Item -LiteralPath (Join-Path $M4lSrcDir "PDC_Master_Companion.amxd") -Destination $DestBundle -Force
Copy-Item -LiteralPath (Join-Path $M4lSrcDir "pdc_hybrid_master.js") -Destination $DestBundle -Force
Copy-Item -LiteralPath (Join-Path $M4lSrcDir "pdc_runner.js") -Destination $DestBundle -Force
Copy-Item -LiteralPath (Join-Path $M4lSrcDir "pdc_diff_ui.js") -Destination $DestBundle -Force
$FontsSrc = Join-Path $M4lSrcDir "fonts"
if (Test-Path -LiteralPath $FontsSrc) {
    Copy-Item -LiteralPath $FontsSrc -Destination (Join-Path $DestBundle "fonts") -Recurse -Force
}

Write-Host "Installed Max for Live device to: $(Join-Path $DestBundle 'PDC_Master_Companion.amxd')"
