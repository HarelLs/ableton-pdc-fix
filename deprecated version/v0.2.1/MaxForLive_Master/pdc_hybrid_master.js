// PDC_Master_Companion.amxd Coordinator (v2: Scrollable Table + Async Big-Project Scanner + Handshake Auto-Insert)
// - Non-blocking chunked LOM scan (4 tracks per 25ms tick) -> never freezes big Live Sets.
// - Cached VST3 parameter IDs -> 100x fewer LOM queries.
// - Native scrollable jit.cellblock log/table (click any row to jump to that track).
// - Handshake-driven zero-reload Auto-Insert (focus -> 120ms -> Cmd/Ctrl+C/V -> key_done -> 140ms)
//   with Stop button and 2.5s watchdog so it never hangs.

autowatch = 1;
inlets = 1;
outlets = 8;
// outlet 0: "set <line1>" -> status line
// outlet 1: "set <line2>" -> stats line
// outlet 2: messages      -> [jit.cellblock] scrollable per-channel table
// outlet 3: "send_key copy|paste <stepId>" -> [node.script pdc_runner.js @autostart 1]

var sampleRate = 48000.0;
var currentMode = 0;       // 0 = Grid Sync, 1 = Align Tracks
var currentCycle = 2;      // 0=1/4, 1=1/2, 2=1 Bar, 3=2 Bars, 4=4 Bars
var includeStartFlag = 0;  // 0 = End only, 1 = Start + End
var includeReturnsFlag = 1; // 0 = tracks only, 1 = include return/send tracks
var includeMasterFlag = 1;  // 1 = include Master track latency & optional Grid Sync fix
var skipGroupsFlag = 0;     // 0 = include group tracks, 1 = skip group tracks
var abBypass = 0;           // 0 = Fix ON (A), 1 = Bypassed / Raw Live (B)
var latencyUnit = "smp";    // "smp" or "ms" (toggled by clicking Latency column)
var lastOrderedRows = [];   // cached rows for instant unit toggle
var trackedPdcDevices = []; // [{ devId, isStart }] for instant A/B toggle

var MAX_CHANNELS = 128;
var MAX_MANUAL_LAT = 240000;
var MAX_DELAY_SAMPLES = 262143;
var SCAN_BATCH_SIZE = 4;

// Cached VST3 parameter IDs keyed by Live device id
var paramCache = {};

// Table row -> trackId map for click-to-select
var rowTrackIds = [];
var missingTrackIds = [];
var missingCursor = 0;

// Async scan state
var isScanning = 0;
var scanTrackIds = [];
var scanIdx = 0;
var scanRows = [];
var scanMaxLat = 0;
var scanCountOn = 0;
var scanCountPing = 0;
var scanTask = null;

// Ping queue state
var pingDevices = [];
var pingTask = null;

// Zero-reload handshake auto-insert state
var isAutoInserting = 0;
var liveSteps = [];
var liveStepSeq = 0;
var activeStep = null;
var awaitingKeyId = -1;
var liveTimer = null;
var watchdogTimer = null;
var statusText = "Ready. Enable PDCFixer Remote Script or drop on Track 1, then Auto Add.";
var runnerReady = 0;
var remoteBridgeReady = 0;
var lastRunnerTrace = "no reply from node.script";

// Transport hold ("do not play until synced")
var transportObserver = null;
var resumePlaybackAfterSync = 0;
var isSettlingSync = 0;
var syncSettleTask = null;

function isSyncBusy() {
    return (isAutoInserting || pingDevices.length > 0) ? 1 : 0;
}

function holdPlaybackForSync() {
    try {
        var liveSet = new LiveAPI("live_set");
        var playing = parseInt(liveSet.get("is_playing"), 10);
        if (playing === 1) {
            resumePlaybackAfterSync = 1;
            liveSet.call("stop_playing");
            setStatus("Holding playback until synced to closest bar...");
        }
    } catch (e) {}
}

function onTransportChanged(args) {
    if (!args || args.length < 2) return;
    if (args[0] === "is_playing" && parseInt(args[1], 10) === 1 && isSyncBusy()) {
        resumePlaybackAfterSync = 1;
        try {
            var liveSet = new LiveAPI("live_set");
            liveSet.call("stop_playing");
        } catch (e) {}
        setStatus("Waiting for sync to finish before playing...");
    }
}

function finishSyncAndResume() {
    syncSettleTask = null;
    isSettlingSync = 0;
    if (isSyncBusy()) return;
    if (resumePlaybackAfterSync) {
        resumePlaybackAfterSync = 0;
        try {
            var liveSet = new LiveAPI("live_set");
            liveSet.call("start_playing");
            setStatus(currentMode ? "Synced (Grid Auto Bar) — playing!" : "Synced to playhead — playing!");
        } catch (e) {}
    } else {
        setStatus(currentMode ? "Synced (Grid Auto Bar). Ready." : "Synced to playhead (0 extra delay).");
    }
}

function setStatus(msg) {
    statusText = String(msg);
    outlet(0, "set", statusText);
}

function setStats(msg) {
    outlet(1, "set", String(msg));
}

function initTable() {
    outlet(2, "clear", "all");
    outlet(2, "cols", 3);
    outlet(2, "rows", 2);
    outlet(2, "col", 0, "width", 98);
    outlet(2, "col", 1, "width", 38);
    outlet(2, "col", 2, "width", 60);
    outlet(2, "set", 0, 0, "Track");
    outlet(2, "set", 1, 0, "Type");
    outlet(2, "set", 2, 0, "Lat");
    outlet(2, "row", 0, "brgb", 36, 39, 49);
    outlet(2, "row", 0, "frgb", 160, 170, 188);
    outlet(2, "set", 0, 1, "Click Scan");
}

function init() {
    paramCache = {};
    initTable();
    try {
        transportObserver = new LiveAPI(onTransportChanged, "live_set");
        transportObserver.property = "is_playing";
    } catch (e) {}
    outlet(3, "script", "start");
    startScan();
}

function bang() {
    if (!isAutoInserting) startScan();
}

function sr(val) {
    if (val > 8000) sampleRate = val;
}

function set_mode(m) {
    currentMode = parseInt(m, 10) ? 1 : 0;
    outlet(6, "set", currentMode === 0 ? 1 : 0);
    outlet(7, "set", currentMode === 1 ? 1 : 0);
    if (!isAutoInserting) startScan();
}

function set_cycle(c) {
    currentCycle = Math.max(0, Math.min(4, parseInt(c, 10)));
    if (!isAutoInserting) startScan();
}

function set_with_start(v) {
    includeStartFlag = parseInt(v, 10) ? 1 : 0;
}

function set_with_returns(v) {
    includeReturnsFlag = parseInt(v, 10) ? 1 : 0;
    if (!isAutoInserting) startScan();
}

function set_with_master(v) {
    includeMasterFlag = parseInt(v, 10) ? 1 : 0;
    if (!isAutoInserting) startScan();
}

function set_skip_groups(v) {
    skipGroupsFlag = parseInt(v, 10) ? 1 : 0;
    if (!isAutoInserting) startScan();
}

// Instant True A/B Bypass:
// Switching Role -> Master (1.0) puts PDCFixer.vst3 into 0-latency memcpy passthrough
// AND reports 0 PDC to Ableton (unlike Live's own bypass button, which keeps PDC active!).
function set_ab_bypass(v) {
    abBypass = parseInt(v, 10) ? 1 : 0;
    if (trackedPdcDevices.length === 0) {
        startScan();
        return;
    }
    for (var i = 0; i < trackedPdcDevices.length; i++) {
        var item = trackedPdcDevices[i];
        var ep = getCachedParams(item.devId);
        if (abBypass) {
            setParamById(ep.role, 1.0); // True 0-latency passthrough + 0 reported PDC
        } else {
            setParamById(ep.role, item.isStart ? 0.5 : 0.0); // Restore Start / End
        }
    }
    outlet(5, abBypass ? 0 : Math.min(24000, Math.max(0, Math.round(scanMaxLat))));
    setStatus(abBypass ? "BYPASS ON (0-latency passthrough)" : "BYPASS OFF (PDCFIX active)");
}

function getTargetTrackList() {
    var liveSet = new LiveAPI("live_set");
    var list = [];
    var tIds = getIdList(liveSet, "tracks");
    for (var i = 0; i < tIds.length; i++) {
        var tid = tIds[i];
        var isGrp = 0;
        try {
            var ta = new LiveAPI("id " + tid);
            isGrp = parseInt(ta.get("is_foldable"), 10) ? 1 : 0;
        } catch (e) {}
        if (skipGroupsFlag && isGrp) continue;
        list.push({ id: tid, isGroup: isGrp, isReturn: 0, isMaster: 0 });
    }
    if (includeReturnsFlag) {
        var rIds = getIdList(liveSet, "return_tracks");
        for (var r = 0; r < rIds.length; r++) {
            list.push({ id: rIds[r], isGroup: 0, isReturn: 1, isMaster: 0 });
        }
    }
    if (includeMasterFlag) {
        try {
            var mApi = new LiveAPI("live_set master_track");
            var mId = parseInt(mApi.id, 10);
            if (!isNaN(mId) && mId > 0) {
                list.push({ id: mId, isGroup: 0, isReturn: 0, isMaster: 1 });
            }
        } catch (e) {}
    }
    return list;
}

function formatLat(samples) {
    var s = Math.max(0, Math.round(samples || 0));
    if (latencyUnit === "ms") {
        var srVal = (sampleRate > 0) ? sampleRate : 48000;
        return ((s / srVal) * 1000.0).toFixed(1) + " ms";
    }
    return s + " smp";
}

function renderLatencyTable() {
    var ordered = lastOrderedRows;
    rowTrackIds = [];
    outlet(2, "clear", "all");
    outlet(2, "cols", 3);
    outlet(2, "rows", Math.max(2, ordered.length + 1));
    outlet(2, "col", 0, "width", 92);
    outlet(2, "col", 1, "width", 46);
    outlet(2, "col", 2, "width", 68);

    outlet(2, "set", 0, 0, "Track");
    outlet(2, "set", 1, 0, "Type");
    outlet(2, "set", 2, 0, "Latency");
    outlet(2, "row", 0, "brgb", 24, 26, 31);
    outlet(2, "row", 0, "frgb", 142, 148, 160);

    if (ordered.length === 0) {
        outlet(2, "set", 0, 1, "No tracks");
    } else {
        for (var r = 0; r < ordered.length; r++) {
            var item = ordered[r];
            var rowNum = r + 1;
            rowTrackIds.push(item.trackId);

            var fullType = (item.status === "PING") ? "PING" : ((item.status === "LOM") ? "LOM" : "NONE");
            outlet(2, "set", 0, rowNum, item.name);
            outlet(2, "set", 1, rowNum, fullType);
            outlet(2, "set", 2, rowNum, formatLat(item.samples));

            if (item.status === "PING") {
                outlet(2, "row", rowNum, "brgb", 15, 32, 61);
                outlet(2, "row", rowNum, "frgb", 236, 239, 244);
            } else if (item.status === "LOM") {
                outlet(2, "row", rowNum, "brgb", 18, 20, 24);
                outlet(2, "row", rowNum, "frgb", 215, 220, 228);
            } else {
                outlet(2, "row", rowNum, "brgb", 12, 13, 15);
                outlet(2, "row", rowNum, "frgb", 138, 144, 155);
            }
        }
    }
}

// Clicking col 2 (Latency) toggles ms <-> samples; clicking Track/Type jumps to that track
function select_cell(col, row) {
    var c = parseInt(col, 10);
    if (c === 2) {
        latencyUnit = (latencyUnit === "smp") ? "ms" : "smp";
        renderLatencyTable();
        setStatus("Latency units: " + (latencyUnit === "ms" ? "ms" : "samples"));
        return;
    }
    var r = parseInt(row, 10);
    if (isNaN(r) || r < 1 || r > rowTrackIds.length) return;
    var tid = rowTrackIds[r - 1];
    if (!tid) return;
    try {
        var songView = new LiveAPI("live_set view");
        songView.set("selected_track", "id", tid);
    } catch (e) {}
}

function stop_all() {
    if (scanTask) { scanTask.cancel(); scanTask = null; }
    if (pingTask) { pingTask.cancel(); pingTask = null; }
    if (liveTimer) { liveTimer.cancel(); liveTimer = null; }
    if (watchdogTimer) { watchdogTimer.cancel(); watchdogTimer = null; }
    if (syncSettleTask) { syncSettleTask.cancel(); syncSettleTask = null; }
    isSettlingSync = 0;
    resumePlaybackAfterSync = 0;
    isScanning = 0;
    isAutoInserting = 0;
    awaitingKeyId = -1;
    liveSteps = [];
    activeStep = null;
    setStatus("Stopped.");
}

function getIdList(api, prop) {
    try {
        var raw = api.get(prop);
        var ids = [];
        if (!raw) return ids;
        for (var i = 0; i < raw.length; i++) {
            if (raw[i] === "id" && i + 1 < raw.length) {
                ids.push(parseInt(raw[i + 1], 10));
                i++;
            }
        }
        return ids;
    } catch (e) {
        return [];
    }
}

function isPdcFixerDevice(devApi) {
    try {
        var nm = String(devApi.get("name"));
        return (nm.indexOf("PDCFixer") !== -1 || nm.indexOf("PDC Fixer") !== -1);
    } catch (e) {
        return false;
    }
}

// Ableton LOM Device.type: 0=undefined, 1=instrument, 2=audio_effect, 3/4=midi_effect
function isInstrumentDevice(dev) {
    try {
        var raw = dev.get("type");
        var t = Array.isArray(raw) ? raw[0] : raw;
        if (parseInt(t, 10) === 1 || String(t).toLowerCase() === "instrument") return true;
        var cls = String(dev.get("class_name"));
        if (cls === "InstrumentGroupDevice" || cls === "DrumGroupDevice") return true;
    } catch (e) {}
    return false;
}

function findInstrumentIndex(devIds) {
    for (var i = 0; i < devIds.length; i++) {
        try {
            var dev = new LiveAPI("id " + devIds[i]);
            if (isInstrumentDevice(dev)) return i;
        } catch (e) {}
    }
    return -1;
}

// Use Ableton LOM Song.move_device to snap PDCFixer instances to exact positions:
// - End   -> very last slot of the track (devs.length - 1)
// - Start -> index 0 on audio/group/return tracks, or immediately AFTER Instrument (instIdx + 1) on MIDI tracks
function repositionPdcOnTrack(trackId) {
    try {
        var liveSet = new LiveAPI("live_set");
        var tApi = new LiveAPI("id " + trackId);
        var devs = getIdList(tApi, "devices");
        if (devs.length <= 1) return;

        var pdcIndices = [];
        for (var i = 0; i < devs.length; i++) {
            if (isPdcFixerDevice(new LiveAPI("id " + devs[i]))) pdcIndices.push(i);
        }
        if (pdcIndices.length === 0) return;

        // 1. Move End (last PDCFixer) to the very end of the chain.
        // Ableton LOM Song.move_device uses pre-removal index, so devs.length places it AFTER the last device.
        var endIdx = pdcIndices[pdcIndices.length - 1];
        var endDevId = devs[endIdx];
        if (endIdx !== devs.length - 1) {
            try {
                liveSet.call("move_device", "id", endDevId, "id", trackId, devs.length);
            } catch (e1) {
                try {
                    liveSet.call("move_device", "id", endDevId, "id", trackId, devs.length - 1);
                } catch (e2) {}
            }
            // Verify it actually reached the last slot; if still at length-2, try devs.length again
            devs = getIdList(tApi, "devices");
            if (devs.length > 1 && devs[devs.length - 1] !== endDevId) {
                try {
                    liveSet.call("move_device", "id", endDevId, "id", trackId, devs.length);
                } catch (e3) {}
            }
        }

        // 2. If 2+ PDCFixers, move Start (first PDCFixer) to index 0 (audio) or right after Instrument (MIDI)
        if (pdcIndices.length >= 2) {
            devs = getIdList(tApi, "devices");
            var startDevId = -1;
            var startIdx = -1;
            for (var j = 0; j < devs.length; j++) {
                if (devs[j] !== endDevId && isPdcFixerDevice(new LiveAPI("id " + devs[j]))) {
                    startDevId = devs[j];
                    startIdx = j;
                    break;
                }
            }
            if (startDevId !== -1) {
                var instIdx = findInstrumentIndex(devs);
                var desiredIdx = (instIdx >= 0) ? (instIdx + 1) : 0;
                if (startIdx !== desiredIdx) {
                    // Ableton LOM move_device uses pre-removal index:
                    // moving left -> desiredIdx; moving right -> desiredIdx + 1
                    var moveTarget = (startIdx < desiredIdx) ? (desiredIdx + 1) : desiredIdx;
                    if (moveTarget < 0) moveTarget = 0;
                    if (moveTarget > devs.length) moveTarget = devs.length;
                    try {
                        liveSet.call("move_device", "id", startDevId, "id", trackId, moveTarget);
                    } catch (e) {}
                }
            }
        }
    } catch (e) {}
}

function isMidiTrackWithoutInstrument(tApi, devIds, isReturn) {
    if (isReturn) return false;
    try {
        var hasMidiIn = parseInt(tApi.get("has_midi_input"), 10) !== 0;
        var hasAudioIn = parseInt(tApi.get("has_audio_input"), 10) !== 0;
        var isFoldable = parseInt(tApi.get("is_foldable"), 10) !== 0;
        if (hasMidiIn && !hasAudioIn && !isFoldable) {
            return findInstrumentIndex(devIds) === -1;
        }
    } catch (e) {}
    return false;
}

function isMidiOrInstrumentTrack(tApi, devIds, isReturn) {
    if (isReturn) return false;
    try {
        var hasMidiIn = parseInt(tApi.get("has_midi_input"), 10) !== 0;
        var isFoldable = parseInt(tApi.get("is_foldable"), 10) !== 0;
        if (hasMidiIn && !isFoldable) return true;
        if (findInstrumentIndex(devIds) >= 0) return true;
    } catch (e) {}
    return false;
}

// Cache all 7 PDCFixer VST3 parameter IDs in a single pass per device
function getCachedParams(devId) {
    if (paramCache[devId]) return paramCache[devId];
    var map = {};
    try {
        var dev = new LiveAPI("id " + devId);
        var pIds = getIdList(dev, "parameters");
        for (var i = 0; i < pIds.length; i++) {
            var pApi = new LiveAPI("id " + pIds[i]);
            var pn = String(pApi.get("name")).toLowerCase();
            if (pn === "role") map.role = pIds[i];
            else if (pn === "channel") map.channel = pIds[i];
            else if (pn === "mode") map.mode = pIds[i];
            else if (pn === "grid") map.grid = pIds[i];
            else if (pn.indexOf("manual") !== -1) map.manualLat = pIds[i];
            else if (pn.indexOf("ping") !== -1) map.ping = pIds[i];
            else if (pn.indexOf("measured") !== -1) map.measuredLat = pIds[i];
            else if (pn.indexOf("pre-start") !== -1 || pn.indexOf("pre_start") !== -1) map.preLat = pIds[i];
            else if (pn.indexOf("align") !== -1) map.alignDelay = pIds[i];
        }
        paramCache[devId] = map;
    } catch (e) {}
    return map;
}

function setParamById(pid, norm01) {
    if (!pid) return;
    try {
        var pApi = new LiveAPI("id " + pid);
        var minV = parseFloat(pApi.get("min"));
        var maxV = parseFloat(pApi.get("max"));
        if (isNaN(minV)) minV = 0.0;
        if (isNaN(maxV)) maxV = 1.0;
        var clamped = Math.max(0.0, Math.min(1.0, norm01));
        var target = minV + clamped * (maxV - minV);
        var cur = parseFloat(pApi.get("value"));
        if (isNaN(cur) || Math.abs(cur - target) > 1e-5) {
            pApi.set("value", target);
        }
    } catch (e) {}
}

function setParamByIdForce(pid, norm01) {
    if (!pid) return;
    try {
        var pApi = new LiveAPI("id " + pid);
        var minV = parseFloat(pApi.get("min"));
        var maxV = parseFloat(pApi.get("max"));
        if (isNaN(minV)) minV = 0.0;
        if (isNaN(maxV)) maxV = 1.0;
        var clamped = Math.max(0.0, Math.min(1.0, norm01));
        var target = minV + clamped * (maxV - minV);
        pApi.set("value", target);
    } catch (e) {}
}

function getParamById(pid) {
    if (!pid) return -1.0;
    try {
        var pApi = new LiveAPI("id " + pid);
        var minV = parseFloat(pApi.get("min"));
        var maxV = parseFloat(pApi.get("max"));
        var val = parseFloat(pApi.get("value"));
        if (isNaN(minV) || isNaN(maxV) || isNaN(val) || maxV <= minV) return -1.0;
        return Math.max(0.0, Math.min(1.0, (val - minV) / (maxV - minV)));
    } catch (e) {
        return -1.0;
    }
}

function sumTrackLatency(deviceIds) {
    var total = 0;
    for (var i = 0; i < deviceIds.length; i++) {
        try {
            var dev = new LiveAPI("id " + deviceIds[i]);
            if (isPdcFixerDevice(dev)) continue;

            var canHaveChains = parseInt(dev.get("can_have_chains"), 10) !== 0;
            if (canHaveChains) {
                var chains = getIdList(dev, "chains");
                var maxC = 0;
                for (var c = 0; c < chains.length; c++) {
                    var cApi = new LiveAPI("id " + chains[c]);
                    var cLat = sumTrackLatency(getIdList(cApi, "devices"));
                    if (cLat > maxC) maxC = cLat;
                }
                var retChains = getIdList(dev, "return_chains");
                for (var rc = 0; rc < retChains.length; rc++) {
                    var rcApi = new LiveAPI("id " + retChains[rc]);
                    var rcLat = sumTrackLatency(getIdList(rcApi, "devices"));
                    if (rcLat > maxC) maxC = rcLat;
                }
                total += maxC;
            } else {
                var lat = parseInt(dev.get("latency_in_samples"), 10);
                if (!isNaN(lat) && lat > 0) total += lat;
            }
        } catch (e) {}
    }
    return total;
}

// -----------------------------------------------------------------------------
// CHUNKED ASYNC SCANNER (never freezes Live on 50-150 track projects)
// -----------------------------------------------------------------------------
function startScan() {
    if (isAutoInserting) return;
    if (scanTask) { scanTask.cancel(); scanTask = null; }
    if (syncSettleTask) { syncSettleTask.cancel(); syncSettleTask = null; }
    isSettlingSync = 0;

    scanTrackIds = getTargetTrackList();
    scanIdx = 0;
    scanRows = [];
    missingTrackIds = [];
    scanMaxLat = 0;
    scanCountOn = 0;
    scanCountPing = 0;
    trackedPdcDevices = [];
    isScanning = 1;

    if (scanTrackIds.length === 0) {
        finishScan();
        return;
    }
    setStats("Scanning 0 / " + scanTrackIds.length + " tracks...");
    runScanBatch();
}

function runScanBatch() {
    if (!isScanning) return;
    var end = Math.min(scanIdx + SCAN_BATCH_SIZE, scanTrackIds.length);

    for (var i = scanIdx; i < end; i++) {
        var entry = scanTrackIds[i];
        var tid = entry.id;
        var chNum = entry.isMaster ? MAX_CHANNELS : Math.min(i + 1, MAX_CHANNELS - 1);
        var chNorm = (chNum - 1) / (MAX_CHANNELS - 1);

        try {
            var tApi = new LiveAPI("id " + tid);
            var rawName = String(tApi.get("name"));
            var tName = entry.isMaster ? ("[MSTR] " + rawName) :
                        (entry.isReturn ? ("[RET] " + rawName) :
                        (entry.isGroup ? ("[GRP] " + rawName) : rawName));
            var devIds = getIdList(tApi, "devices");

            var pdcIds = [];
            for (var d = 0; d < devIds.length; d++) {
                var dev = new LiveAPI("id " + devIds[d]);
                if (isPdcFixerDevice(dev)) pdcIds.push(devIds[d]);
            }

            var lomLat = sumTrackLatency(devIds);
            var effectiveLat = lomLat;
            var status = "MISSING";
            var rowEndId = 0;
            var parentGroupId = 0;
            if (!entry.isMaster && !entry.isReturn) {
                try {
                    var grpRaw = tApi.get("group_track");
                    if (grpRaw && grpRaw.length >= 2 && grpRaw[0] === "id") {
                        var gid = parseInt(grpRaw[1], 10);
                        if (!isNaN(gid) && gid > 0) parentGroupId = gid;
                    }
                } catch (e) {}
            }

            if (pdcIds.length >= 1) {
                // Only call repositionPdcOnTrack() if End is not already last (or Start is out of place)
                var needsRepo = (devIds[devIds.length - 1] !== pdcIds[pdcIds.length - 1]);
                if (!needsRepo && pdcIds.length >= 2) {
                    var instIdxChk = findInstrumentIndex(devIds);
                    var wantStartIdx = (instIdxChk >= 0) ? (instIdxChk + 1) : 0;
                    if (devIds[wantStartIdx] !== pdcIds[0]) needsRepo = true;
                }
                if (needsRepo) {
                    repositionPdcOnTrack(tid);
                    devIds = getIdList(tApi, "devices");
                    pdcIds = [];
                    for (var d2 = 0; d2 < devIds.length; d2++) {
                        if (isPdcFixerDevice(new LiveAPI("id " + devIds[d2]))) pdcIds.push(devIds[d2]);
                    }
                }
                scanCountOn++;
                var hasStart = (pdcIds.length >= 2);
                if (hasStart) scanCountPing++;
                status = hasStart ? "PING" : "LOM";

                var endId = pdcIds[pdcIds.length - 1];
                rowEndId = endId;
                trackedPdcDevices.push({ devId: endId, isStart: 0 });
                var ep = getCachedParams(endId);
                setParamById(ep.role, abBypass ? 1.0 : 0.0); // End (Fixer) or True Bypass
                setParamById(ep.channel, chNorm);
                // Master bus must stay in Playhead Sync (mode=0) so Snap to Bar never delays Master by 1 bar
                var effModeNorm = (!entry.isMaster && currentMode) ? 1.0 : 0.0;
                var effManual = lomLat;
                setParamById(ep.mode, effModeNorm);
                setParamById(ep.grid, currentCycle / 4.0);
                setParamById(ep.manualLat, Math.min(1.0, effManual / MAX_MANUAL_LAT));

                if (hasStart) {
                    var startDevId = pdcIds[0];
                    trackedPdcDevices.push({ devId: startDevId, isStart: 1 });
                    var sp = getCachedParams(startDevId);
                    setParamById(sp.role, abBypass ? 1.0 : 0.5); // Start (Ping) or True Bypass
                    setParamById(sp.channel, chNorm);

                    // Sum LOM latency of everything BEFORE Start (e.g. MIDI Instrument latency)
                    var preIds = [];
                    for (var k = 0; k < devIds.length; k++) {
                        if (devIds[k] === startDevId) break;
                        preIds.push(devIds[k]);
                    }
                    var preStartLom = sumTrackLatency(preIds);
                    setParamById(ep.preLat, Math.min(1.0, preStartLom / MAX_MANUAL_LAT));

                    var measNorm = getParamById(ep.measuredLat);
                    if (measNorm >= 0.0) {
                        var measSmp = Math.round(measNorm * MAX_MANUAL_LAT);
                        if (measSmp > effectiveLat) effectiveLat = measSmp;
                    }
                } else {
                    setParamById(ep.preLat, 0.0);
                }
                if (!entry.isMaster && effectiveLat > scanMaxLat) scanMaxLat = effectiveLat;
            } else {
                missingTrackIds.push(tid);
            }

            scanRows.push({
                trackId: tid,
                endDevId: rowEndId,
                isGroup: entry.isGroup,
                isReturn: entry.isReturn,
                isMaster: entry.isMaster,
                parentGroupId: parentGroupId,
                name: tName,
                status: status,
                samples: effectiveLat,
                pathSamples: effectiveLat,
                appliedDelay: 0,
                ms: ((effectiveLat / sampleRate) * 1000.0).toFixed(1) + " ms"
            });
        } catch (e) {}
    }

    scanIdx = end;
    if (scanIdx < scanTrackIds.length) {
        setStats("Scanning " + scanIdx + " / " + scanTrackIds.length + " tracks...");
        scanTask = new Task(runScanBatch, this);
        scanTask.schedule(25);
    } else {
        finishScan();
    }
}

function finishScan() {
    isScanning = 0;
    scanTask = null;

    // Pass 2: compute exact group-aware path latency for every track and push exact Align Delay
    var ownLatById = {};
    var parentById = {};
    for (var g = 0; g < scanRows.length; g++) {
        ownLatById[scanRows[g].trackId] = scanRows[g].samples;
        parentById[scanRows[g].trackId] = scanRows[g].parentGroupId || 0;
    }

    scanMaxLat = 0;
    for (var p = 0; p < scanRows.length; p++) {
        var row = scanRows[p];
        var totalPath = row.samples;
        if (!row.isMaster && !row.isReturn) {
            var curParent = row.parentGroupId || 0;
            var guard = 0;
            while (curParent > 0 && guard < 16) {
                totalPath += (ownLatById[curParent] || 0);
                curParent = parentById[curParent] || 0;
                guard++;
            }
        }
        row.pathSamples = totalPath;
        if (!row.isMaster && !row.isGroup && totalPath > scanMaxLat) {
            scanMaxLat = totalPath;
        }
    }

    for (var q = 0; q < scanRows.length; q++) {
        var rItem = scanRows[q];
        var delayToPush = 0;
        if (currentMode === 1 && !rItem.isMaster && !rItem.isGroup) {
            delayToPush = Math.max(0, scanMaxLat - rItem.pathSamples);
        }
        rItem.appliedDelay = delayToPush;
        if (rItem.endDevId > 0) {
            var ep2 = getCachedParams(rItem.endDevId);
            var normDelay = Math.min(1.0, delayToPush / MAX_DELAY_SAMPLES);
            if (!ep2._alignSynced) {
                setParamByIdForce(ep2.alignDelay, normDelay);
                ep2._alignSynced = 1;
            } else {
                setParamById(ep2.alignDelay, normDelay);
            }
        }
    }

    // Sort: protected first (PING, then LOM), then MISSING
    var ordered = [];
    for (var a = 0; a < scanRows.length; a++) if (scanRows[a].status !== "MISSING") ordered.push(scanRows[a]);
    for (var b = 0; b < scanRows.length; b++) if (scanRows[b].status === "MISSING") ordered.push(scanRows[b]);

    // Enable AUTO ADD LISTENERS when Track 1 (or any scanned track) has at least 1 PDCFixer instance
    var track1HasPdc = 0;
    try {
        var ls = new LiveAPI("live_set");
        var tIds = getIdList(ls, "tracks");
        if (tIds.length > 0 && countPdcOnTrack(tIds[0]) > 0) {
            track1HasPdc = 1;
        }
    } catch (e) {}
    var canAutoInsert = (remoteBridgeReady || track1HasPdc || scanCountOn > 0) ? 1 : 0;
    outlet(4, "active", canAutoInsert);
    if (!canAutoInsert) {
        setStatus("To start PDCFIX, place a listener on Track 1 or enable Remote Script.");
    }

    // Update live waveform scope reference delay (visual only, never affects audio output)
    var scopeDelta = abBypass ? 0 : Math.min(24000, Math.max(0, Math.round(scanMaxLat)));
    outlet(5, scopeDelta);

    lastOrderedRows = ordered;
    renderLatencyTable();

    setStats("On: " + scanCountOn + " (" + scanCountPing + "P)  Miss: " +
             missingTrackIds.length + "  Max: " + formatLat(scanMaxLat));

    if (!isAutoInserting && pingDevices.length === 0) {
        isSettlingSync = 1;
        if (syncSettleTask) syncSettleTask.cancel();
        syncSettleTask = new Task(finishSyncAndResume, this);
        syncSettleTask.schedule(180);
    }
}

function next_missing() {
    if (missingTrackIds.length === 0) {
        setStatus("All tracks have PDCFixer VST3!");
        return;
    }
    if (missingCursor >= missingTrackIds.length) missingCursor = 0;
    var tid = missingTrackIds[missingCursor];
    missingCursor = (missingCursor + 1) % missingTrackIds.length;
    try {
        var songView = new LiveAPI("live_set view");
        songView.set("selected_track", "id", tid);
    } catch (e) {}
}

// -----------------------------------------------------------------------------
// PING ALL (Start + End pairs)
// -----------------------------------------------------------------------------
function ping_all() {
    if (isAutoInserting) return;
    if (abBypass) {
        setStatus("Turn Fix: ON before running Ping.");
        return;
    }
    if (scanTask) { scanTask.cancel(); scanTask = null; isScanning = 0; }
    var trackEntries = getTargetTrackList();
    pingDevices = [];

    for (var i = 0; i < trackEntries.length; i++) {
        try {
            var tApi = new LiveAPI("id " + trackEntries[i].id);
            if (!trackEntries[i].isMaster) {
                try {
                    if (parseInt(tApi.get("mute"), 10) === 1) continue;
                } catch (em) {}
            }
            var devIds = getIdList(tApi, "devices");
            var pdcIds = [];
            for (var d = 0; d < devIds.length; d++) {
                var dev = new LiveAPI("id " + devIds[d]);
                if (isPdcFixerDevice(dev)) pdcIds.push(devIds[d]);
            }
            if (pdcIds.length >= 2) {
                pingDevices.push(pdcIds[pdcIds.length - 1]);
            }
        } catch (e) {}
    }

    if (pingTask) { pingTask.cancel(); pingTask = null; }
    if (pingDevices.length === 0) {
        setStatus("No Start+End pairs yet. Toggle +Start & Auto-Insert, or use LOM.");
        return;
    }
    holdPlaybackForSync();
    setStatus("Pinging " + pingDevices.length + " channel(s) (playback held until synced)...");
    runNextPingHigh();
}

function runNextPingHigh() {
    if (pingDevices.length === 0) {
        setStatus("Ping All done. Settling measurements...");
        pingTask = new Task(function() { pingTask = null; startScan(); }, this);
        pingTask.schedule(250);
        return;
    }
    var ep = getCachedParams(pingDevices[0]);
    setParamById(ep.ping, 1.0);
    pingTask = new Task(runNextPingLow, this);
    pingTask.schedule(140);
}

function runNextPingLow() {
    var devId = pingDevices.shift();
    var ep = getCachedParams(devId);
    setParamById(ep.ping, 0.0);
    pingTask = new Task(runNextPingHigh, this);
    pingTask.schedule(140);
}

// -----------------------------------------------------------------------------
// INSTANT REMOVE ALL (live via LOM delete_device)
// -----------------------------------------------------------------------------
function remove_all() {
    stop_all();
    var liveSet = new LiveAPI("live_set");
    var trackIds = getIdList(liveSet, "tracks").concat(getIdList(liveSet, "return_tracks"));
    try {
        var mApi = new LiveAPI("live_set master_track");
        var mId = parseInt(mApi.id, 10);
        if (!isNaN(mId) && mId > 0) trackIds.push(mId);
    } catch (e) {}
    var removedCount = 0;

    function deleteFromContainer(containerApi) {
        var devIds = getIdList(containerApi, "devices");
        for (var i = devIds.length - 1; i >= 0; i--) {
            try {
                var dev = new LiveAPI("id " + devIds[i]);
                if (isPdcFixerDevice(dev)) {
                    containerApi.call("delete_device", i);
                    delete paramCache[devIds[i]];
                    removedCount++;
                } else if (parseInt(dev.get("can_have_chains"), 10) !== 0) {
                    var chains = getIdList(dev, "chains");
                    for (var c = 0; c < chains.length; c++) {
                        deleteFromContainer(new LiveAPI("id " + chains[c]));
                    }
                }
            } catch (e) {}
        }
    }

    for (var t = 0; t < trackIds.length; t++) {
        deleteFromContainer(new LiveAPI("id " + trackIds[t]));
    }

    paramCache = {};
    setStatus("Removed " + removedCount + " PDCFixer VST3(s) live.");
    startScan();
}

function countPdcOnTrack(trackId) {
    var cnt = 0;
    try {
        var tApi = new LiveAPI("id " + trackId);
        var devs = getIdList(tApi, "devices");
        for (var i = 0; i < devs.length; i++) {
            if (isPdcFixerDevice(new LiveAPI("id " + devs[i]))) cnt++;
        }
    } catch (e) {}
    return cnt;
}

// -----------------------------------------------------------------------------
// PORTLESS REMOTE SCRIPT AUTO-INSERT (no Accessibility / Cmd+C / Cmd+V)
// -----------------------------------------------------------------------------
function auto_insert() {
    if (isAutoInserting) {
        stop_all();
        return;
    }
    if (scanTask) { scanTask.cancel(); scanTask = null; isScanning = 0; }

    isAutoInserting = 1;
    setStatus("Auto-adding PDCFixer via Ableton Remote Script...");
    outlet(3, "try_remote_insert", includeStartFlag, currentMode, abBypass);
}

function font_installed(v) {
    if (v) setStatus("UI font auto-installed (reopen Live once if needed).");
}

function runner_ready() {
    runnerReady = 1;
    lastRunnerTrace = "node ready";
    outlet(3, "probe_remote");
}

function remote_ready(v) {
    remoteBridgeReady = parseInt(v, 10) ? 1 : 0;
    if (remoteBridgeReady) {
        outlet(4, "active", 1);
    }
}

function remote_insert_done(ok, msg) {
    isAutoInserting = 0;
    if (parseInt(ok, 10)) {
        remoteBridgeReady = 1;
        if (msg) setStatus(String(msg));
        var t = new Task(function() { startScan(); }, this);
        t.schedule(500);
    } else {
        remoteBridgeReady = 0;
        setStatus("Enable 'PDCFixer' in Live Settings -> Link/MIDI -> Control Surface.");
        startScan();
    }
}

function runner_trace(act, msg) {
    lastRunnerTrace = String(act) + ":" + String(msg);
}

function runner_error() {
    var parts = [];
    for (var i = 0; i < arguments.length; i++) parts.push(String(arguments[i]));
    stop_all();
    setStatus(parts.join(" "));
}
