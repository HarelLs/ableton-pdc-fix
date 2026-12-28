# PDCFixer VST3 (`v0.1.4` — Deprecated)

Early standalone MIT C++17 VST3 (no Max for Live companion and no Python Remote Script).

## Build & Install

### macOS
```bash
./VST3_Plugin/scripts/build_mac.sh
```
Installs `PDCFixer.vst3` to `~/Library/Audio/Plug-Ins/VST3/`.

### Windows (PowerShell)
```powershell
.\VST3_Plugin\scripts\build_win.ps1
```
Installs `PDCFixer.vst3` to `%LOCALAPPDATA%\Programs\Common\VST3\`.

## How to Use (`v0.1.4`)
1. Drop `PDCFixer` at the **End** of a track (`Role = End of the chain`) and optionally a second instance at the **Start** (`Role = Start of the chain`) matched by **Channel** (`1..128`), then click **Ping**.
2. Drop an instance with `Role = Master Hub` on your Master track to sync **Mode** (`Playhead Sync` / `Grid Auto Bar`) globally across linked channels.
3. See `VST3_Plugin/README.md` inside this folder for full `v0.1.4` details.
