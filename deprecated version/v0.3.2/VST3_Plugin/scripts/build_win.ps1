$ErrorActionPreference = "Stop"

$RootDir = Split-Path -Parent (Split-Path -Parent $MyInvocation.MyCommand.Path)
$BuildDir = Join-Path $RootDir "build-win"

cmake -S "$RootDir" -B "$BuildDir" -A x64
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }
cmake --build "$BuildDir" --config Release --target PDCFixer
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$Vst3Bundle = Join-Path $BuildDir "VST3\Release\PDCFixer.vst3"
if (-not (Test-Path -LiteralPath $Vst3Bundle)) {
    $Found = Get-ChildItem -LiteralPath (Join-Path $BuildDir "VST3") -Filter "PDCFixer.vst3" -Directory -Recurse -ErrorAction SilentlyContinue | Select-Object -First 1
    if ($Found) { $Vst3Bundle = $Found.FullName }
}
if (-not (Test-Path -LiteralPath $Vst3Bundle)) {
    throw "PDCFixer.vst3 bundle not found under $BuildDir\VST3"
}
$UserVst3Dir = Join-Path $env:LOCALAPPDATA "Programs\Common\VST3"
New-Item -ItemType Directory -Force -Path $UserVst3Dir | Out-Null

$Dest = Join-Path $UserVst3Dir "PDCFixer.vst3"
if (Test-Path -LiteralPath $Dest) { Remove-Item -LiteralPath $Dest -Recurse -Force }
Copy-Item -LiteralPath $Vst3Bundle -Destination $Dest -Recurse -Force

Write-Host "Installed Windows x64 VST3 to: $Dest"

# Auto-install bundled UI font (per-user, no admin required)
$FontSrc = Join-Path $RootDir "fonts\JetBrainsMono-Medium.ttf"
if (Test-Path -LiteralPath $FontSrc) {
    $UserFonts = Join-Path $env:LOCALAPPDATA "Microsoft\Windows\Fonts"
    New-Item -ItemType Directory -Force -Path $UserFonts | Out-Null
    $FontDest = Join-Path $UserFonts "JetBrainsMono-Medium.ttf"
    Copy-Item -LiteralPath $FontSrc -Destination $FontDest -Force
    # The per-user Fonts key does not exist until a first per-user font is installed.
    $FontsKey = "HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Fonts"
    if (-not (Test-Path -LiteralPath $FontsKey)) { New-Item -Path $FontsKey -Force | Out-Null }
    Set-ItemProperty -LiteralPath $FontsKey -Name "JetBrains Mono Medium (TrueType)" -Value $FontDest
    Write-Host "Installed UI font to: $FontDest"
}
