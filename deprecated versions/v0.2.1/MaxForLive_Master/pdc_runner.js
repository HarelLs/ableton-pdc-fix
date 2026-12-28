// Node for Max helper for font installation and portless local IPC with the Ableton Remote Script.
// Zero TCP/UDP ports, zero osascript/Accessibility prompts, zero Windows SendKeys, zero admin required.

const { execFile } = require("child_process");
const fs = require("fs");
const os = require("os");
const path = require("path");
let maxApi = null;
try { maxApi = require("max-api"); } catch (e) {}

function getIpcDir() {
    if (process.env.PDCFIXER_IPC_DIR) return process.env.PDCFIXER_IPC_DIR;
    if (process.platform === "win32") {
        const localApp = process.env.LOCALAPPDATA || path.join(os.homedir(), "AppData", "Local");
        return path.join(localApp, "PDCFixer", "ipc");
    }
    if (process.platform === "darwin") {
        return path.join(os.homedir(), "Library", "Caches", "PDCFixer", "ipc");
    }
    return path.join(os.homedir(), ".cache", "pdcfixer", "ipc");
}

function ensureIpcDir() {
    const dir = getIpcDir();
    fs.mkdirSync(dir, { recursive: true, mode: 0o700 });
    return dir;
}

function callRemote(payload, cb) {
    try {
        const dir = ensureIpcDir();
        const reqPath = path.join(dir, "req.json");
        const respPath = path.join(dir, "resp.json");
        const tmpPath = reqPath + ".tmp." + process.pid;
        const seq = Date.now();
        const msg = Object.assign({ seq }, payload);

        fs.writeFileSync(tmpPath, JSON.stringify(msg), { encoding: "utf8", mode: 0o600 });
        fs.renameSync(tmpPath, reqPath);

        const deadline = Date.now() + 1800;
        const poll = () => {
            try {
                if (fs.existsSync(respPath)) {
                    const obj = JSON.parse(fs.readFileSync(respPath, "utf8"));
                    if (obj && Number(obj.seq) === seq) {
                        cb(true, obj);
                        return;
                    }
                }
            } catch (e) {}
            if (Date.now() >= deadline) {
                cb(false, null);
                return;
            }
            setTimeout(poll, 25);
        };
        setTimeout(poll, 25);
    } catch (e) {
        cb(false, null);
    }
}

// Automatically install bundled JetBrainsMono-Medium.ttf into per-user OS Fonts (no admin required)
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

ensureFontInstalled();

if (maxApi) {
    maxApi.addHandler("probe_remote", () => {
        callRemote({ cmd: "ping_bridge" }, (ok) => {
            maxApi.outlet("remote_ready", ok ? 1 : 0);
        });
    });
    maxApi.addHandler("try_remote_insert", (withStart, mode, bypass) => {
        callRemote({
            cmd: "auto_insert",
            with_start: !!parseInt(withStart, 10),
            mode: parseInt(mode, 10) || 0,
            bypass: parseInt(bypass, 10) || 0
        }, (ok, obj) => {
            maxApi.outlet("remote_insert_done", (ok && obj && obj.ok) ? 1 : 0, (obj && obj.status) ? String(obj.status) : "");
        });
    });
    maxApi.outlet("runner_ready", 1);
    callRemote({ cmd: "ping_bridge" }, (ok) => {
        maxApi.outlet("remote_ready", ok ? 1 : 0);
    });
}
