#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace PdcFixer {

struct TrackLatencyRow {
    struct SendRoute {
        int nullDelay = 0;
        float gainL = 0.0f;
        float gainR = 0.0f;
        float crossLR = 0.0f;
        float crossRL = 0.0f;
    };
    int64_t trackId = 0;
    std::string name;
    std::string type; // "PING", "LOM", "NONE"
    int samples = 0;
    int channel = 0;        // 1..128 listener channel (0 = none)
    float mixGainL = 1.0f;  // L->L linear mixer gain for same-pass live nulling
    float mixGainR = 1.0f;  // R->R linear mixer gain for same-pass live nulling
    float mixCrossLR = 0.0f; // R->L linear gain (Split Stereo Pan)
    float mixCrossRL = 0.0f; // L->R linear gain (Split Stereo Pan)
    int nullDelay = 0;      // samples from this End's input to the Master, relative to the latest track
    int listenerVersion = -1; // lowest Listener Version code on the track (0: a listener too old to have one;
                              // -1: no listener)
    bool approxNull = false;  // P0-2/P0-3: group devices or non-linear return send makes NULL approximate
    bool phaseFix = false;    // P1-4: the track's Phase Fix is switched on (its state is in ChannelSlot::phaseState)
    int longLat = 0;          // P2-1: hidden latency above the normal limit (samples), 0 = none ...
    bool longOn = false;      // ... which the user has confirmed, so it is fixed
    std::vector<SendRoute> sendRoutes; // P0-2: linear return send contributions
};

struct RemoteSnapshot {
    bool connected = false;
    bool busy = false;
    int maxLat = 0;
    int onCount = 0;
    int pingCount = 0;
    int missCount = 0;
    std::string status = "Connecting to PDCFixer Remote Script...";
    std::string scriptVersion;  // the Remote Script's VERSION ("" until it answers)
    int readSet = -1;           // READ .ALS: 1 = the script may read the saved set, 0 = it may not, -1 = it didn't say
    std::vector<TrackLatencyRow> rows;
};

// Cross-platform portless local IPC client (no sockets, no exposed ports, no admin/firewall prompts).
// Exchanges atomic req.json / resp.json messages inside the user's private 0700 cache/LocalAppData folder
// with Ableton's User Library/Remote Scripts/PDCFixer/.
class RemoteBridgeClient {
public:
    RemoteBridgeClient();
    ~RemoteBridgeClient();

    void start();
    void stop();

    void enqueueCommand(const std::string& jsonLine, bool urgent = false);
    void requestScan(int mode, int bypass);
    void requestAutoInsert(int withStart, int mode, int bypass);
    void requestPingAll(int mode, int bypass);
    void requestRemoveAll(int mode, int bypass);
    void requestStop();
    void requestSetBypass(int bypass, int mode);
    void requestSelectTrack(int64_t trackId);
    void requestPhaseFix(int64_t trackId, bool on, int mode, int bypass);
    void requestLongLatency(int64_t trackId, int samples, int mode, int bypass);  // samples = 0: take it back
    void requestReadSet(bool on, int mode, int bypass);

    void setDesiredState(int mode, int bypass);
    // One request without the worker thread and without waiting for the reply (no window open). It carries a
    // timestamp: a script that isn't running now must not act on it when Live is started another day.
    bool postState(int mode, int bypass);
    void setSampleRate(double sr) {
        sampleRate_.store(sr > 8000.0 && sr < 1.0e6 ? static_cast<int>(sr + 0.5) : 0, std::memory_order_relaxed);
    }
    RemoteSnapshot snapshot() const;
    // Reads gains.json (written immediately by Live mixer listeners) and updates PdcHub channels.
    bool pollGainsNow();

private:
    void workerLoop();
    bool sendAndReceive(const std::string& requestJson, std::string& responseLine);
    bool readResponseFile(std::string& outLine) const;
    bool readFile(const std::string& path, std::string& outLine) const;
    void applyJsonResponse(const std::string& line, bool fromFreshReply);

    std::string ipcDir_;
    std::string reqPath_;
    std::string respPath_;
    std::string gainsPath_;
    int64_t lastGainsTs_ = 0;
    uint64_t nextSeq_ = 1;

    mutable std::mutex stateMu_;
    RemoteSnapshot snap_;
    int desiredMode_ = 0;
    int desiredBypass_ = 0;

    std::mutex qMu_;
    std::condition_variable qCv_;
    std::deque<std::string> queue_;
    std::atomic<bool> running_{false};
    std::atomic<int> sampleRate_{0};
    std::thread worker_;
};

} // namespace PdcFixer
