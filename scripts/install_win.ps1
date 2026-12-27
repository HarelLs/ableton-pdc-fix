param(
    [string]$RemoteDestDir = $(
        if ($env:REMOTE_DEST_DIR) {
            $env:REMOTE_DEST_DIR
        } else {
            $docs = [Environment]::GetFolderPath("MyDocuments")
            if (-not $docs) { $docs = Join-Path $env:USERPROFILE "Documents" }
            Join-Path $docs "Ableton\User Library\Remote Scripts"
        }
    ),
    [string]$LegacyM4lDir = $(
        if ($env:M4L_DEST_DIR) {
            $env:M4L_DEST_DIR
        } else {
            $docs = [Environment]::GetFolderPath("MyDocuments")
            if (-not $docs) { $docs = Join-Path $env:USERPROFILE "Documents" }
            Join-Path $docs "Ableton\User Library\Presets\Audio Effects\Max Audio Effect"
        }
    )
)

$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$RemoteSrcDir = Join-Path $RepoRoot "Remote_Script\PDCFixer"

# 1. Build and install Windows x64 VST3 (HL-Plugins: PDCFixer Listener + PDCFixer Control) + UI font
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

# 3. Clean up any legacy M4L device copies from older v0.1.x installs
if (Test-Path -LiteralPath $LegacyM4lDir) {
    Get-ChildItem -LiteralPath $LegacyM4lDir -Filter "PDC_Master_Companion.amxd" -Recurse -Depth 1 -ErrorAction SilentlyContinue | ForEach-Object {
        Write-Host "Removing legacy AMXD: $($_.FullName)"
        Remove-Item -LiteralPath $_.FullName -Force
    }
    $LegacyBundle = Join-Path $LegacyM4lDir "MaxForLive_Master"
    if (Test-Path -LiteralPath $LegacyBundle) { Remove-Item -LiteralPath $LegacyBundle -Recurse -Force }
}
