// Node for Max native keystroke helper for ZERO-RELOAD live copy/paste inside Ableton Live.
// Sends a "key_done <stepId>" handshake back to JS AFTER the OS keystroke completes so
// big projects never suffer timing races or paste onto the wrong track.

const { execFile } = require("child_process");
const fs = require("fs");
const os = require("os");
const path = require("path");
let maxApi = null;
try { maxApi = require("max-api"); } catch (e) {}

// Automatically install bundled JetBrainsMono-Medium.ttf into per-user OS Fonts
// (no admin/sudo required on macOS or Windows) so beta testers get the exact UI font.
function ensureFontInstalled() {
    try {
        const fontSrc = path.join(__dirname, "fonts", "JetBrainsMono-Medium.ttf");
        if (!fs.existsSync(fontSrc)) return;
        if (process.platform === "darwin") {
            const destDir = path.join(os.homedir(), "Library", "Fonts");
            const dest = path.join(destDir, "JetBrainsMono-Medium.ttf");
            if (!fs.existsSync(dest)) {
                fs.mkdirSync(destDir, { recursive: true });
                fs.copyFileSync(fontSrc, dest);
                if (maxApi) maxApi.outlet("font_installed", 1);
            }
        } else if (process.platform === "win32") {
            const localAppData = process.env.LOCALAPPDATA || path.join(os.homedir(), "AppData", "Local");
            const destDir = path.join(localAppData, "Microsoft", "Windows", "Fonts");
            const dest = path.join(destDir, "JetBrainsMono-Medium.ttf");
            if (!fs.existsSync(dest)) {
                fs.mkdirSync(destDir, { recursive: true });
                fs.copyFileSync(fontSrc, dest);
                const ps = `Set-ItemProperty -Path 'HKCU:\Software\Microsoft\Windows NT\CurrentVersion\Fonts' -Name 'JetBrains Mono Medium (TrueType)' -Value '${dest.replace(/'/g, "''")}'`;
                execFile("powershell.exe", ["-NoProfile", "-WindowStyle", "Hidden", "-Command", ps], { timeout: 4000 }, () => {});
                if (maxApi) maxApi.outlet("font_installed", 1);
            }
        }
    } catch (e) {}
}

function finish(stepId, errMsg) {
    if (!maxApi) {
        if (errMsg) console.error(errMsg);
        return;
    }
    if (errMsg) maxApi.outlet("runner_error", errMsg);
    maxApi.outlet("key_done", parseInt(stepId, 10) || 0);
}

function sendKey(action, stepId) {
    const key = action === "copy" ? "c" : "v";
    // Physical macOS virtual key codes (8 = C, 9 = V) work regardless of keyboard language (Hebrew/Arabic/etc.)
    const macKeyCode = action === "copy" ? 8 : 9;

    if (process.platform === "darwin") {
        const menuItem = action === "copy" ? "Copy" : "Paste";
        const script = [
            'tell application "System Events"',
            '  set liveProc to first process whose name starts with "Live"',
            '  set frontmost of liveProc to true',
            '  try',
            `    set mi to menu item "${menuItem}" of menu "Edit" of menu bar 1 of liveProc`,
            '    if enabled of mi then',
            '      click mi',
            '      return "MENU_OK"',
            '    else',
            `      key code ${macKeyCode} using command down`,
            '      return "MENU_DISABLED_KEY_SENT"',
            '    end if',
            '  on error errMsg',
            `    key code ${macKeyCode} using command down`,
            '    return "ERR_KEY_SENT:" & errMsg',
            '  end try',
            'end tell'
        ].join("\n");
        execFile("osascript", ["-e", script], { timeout: 4000 }, (err, stdout, stderr) => {
            if (err) {
                const detail = (stderr || err.message || "").trim().slice(0, 90);
                finish(stepId, "macOS Accessibility needed: " + detail);
            } else {
                const out = (stdout || "").trim();
                if (maxApi && out) maxApi.outlet("runner_trace", action, out);
                finish(stepId, null);
            }
        });
    } else if (process.platform === "win32") {
        const ps = `$ws = New-Object -ComObject WScript.Shell; $ws.SendKeys('^${key}')`;
        execFile("powershell.exe", ["-NoProfile", "-WindowStyle", "Hidden", "-Command", ps],
                 { timeout: 4000 }, (err) => {
            if (err) {
                finish(stepId, "Windows SendKeys error: " + err.message);
            } else {
                finish(stepId, null);
            }
        });
    } else {
        finish(stepId, "Live paste supported on macOS & Windows");
    }
}

ensureFontInstalled();

if (maxApi) {
    maxApi.addHandler("send_key", (action, stepId) => {
        sendKey(String(action), stepId);
    });
    maxApi.outlet("runner_ready", 1);
}
