#include "master/pdc_remote_client.h"
#include "core/pdc_hub.h"
#include "core/pdc_ids.h"
#include "core/pdc_version.h"

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cstdio>
#include <pwd.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

#include <chrono>
#include <cstdlib>
#include <fstream>
#include <sstream>

namespace PdcFixer {

namespace {

int64_t currentEpochMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

#ifdef _WIN32
std::wstring utf8ToWide(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
    if (n <= 0) return L"";
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

void ensureDirTreeWin(const std::wstring& path) {
    size_t pos = 0;
    while ((pos = path.find_first_of(L"\\/", pos + 1)) != std::wstring::npos) {
        std::wstring sub = path.substr(0, pos);
        if (!sub.empty() && sub.back() != L':') {
            CreateDirectoryW(sub.c_str(), nullptr);
        }
    }
    CreateDirectoryW(path.c_str(), nullptr);
}
#else
void ensureDirTreePosix(const std::string& path, mode_t mode) {
    size_t pos = 0;
    while ((pos = path.find('/', pos + 1)) != std::string::npos) {
        std::string sub = path.substr(0, pos);
        if (!sub.empty()) ::mkdir(sub.c_str(), 0755);
    }
    ::mkdir(path.c_str(), mode);
    ::chmod(path.c_str(), mode);
}
#endif

std::string resolveIpcDir() {
    if (const char* env = std::getenv("PDCFIXER_IPC_DIR")) {
        if (env[0] != '\0') return std::string(env);
    }
#ifdef _WIN32
    const char* local = std::getenv("LOCALAPPDATA");
    std::string base = (local && local[0]) ? std::string(local) : "";
    if (base.empty()) {
        const char* prof = std::getenv("USERPROFILE");
        base = (prof && prof[0]) ? (std::string(prof) + "\\AppData\\Local") : "C:\\Temp";
    }
    return base + "\\PDCFixer\\ipc";
#else
    const char* home = std::getenv("HOME");
    std::string h = (home && home[0]) ? std::string(home) : "";
    if (h.empty()) {
        if (struct passwd* pw = ::getpwuid(::getuid())) {
            if (pw->pw_dir) h = pw->pw_dir;
        }
    }
#ifdef __APPLE__
    if (!h.empty()) return h + "/Library/Caches/PDCFixer/ipc";
#else
    if (!h.empty()) return h + "/.cache/pdcfixer/ipc";
#endif
    return "/tmp/pdcfixer_" + std::to_string(static_cast<unsigned long>(::getuid()));
#endif
}

std::atomic<unsigned long> gTmpCounter{0};

bool atomicWriteText(const std::string& targetPath, const std::string& content) {
#ifdef _WIN32
    // Unique per process AND per write: several Control instances share one host process.
    const std::string tmpPath = targetPath + ".tmp." + std::to_string(GetCurrentProcessId()) + "." +
                                std::to_string(gTmpCounter.fetch_add(1, std::memory_order_relaxed));
    const std::wstring wTmp = utf8ToWide(tmpPath);
    {
        std::ofstream ofs(wTmp.c_str(), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            DeleteFileW(wTmp.c_str());
            return false;
        }
    }
    // The Remote Script may hold the target open for a moment (sharing violation): retry briefly.
    const std::wstring wTarget = utf8ToWide(targetPath);
    for (int attempt = 0; attempt < 10; ++attempt) {
        if (MoveFileExW(wTmp.c_str(), wTarget.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0)
            return true;
        Sleep(5);
    }
    DeleteFileW(wTmp.c_str());
    return false;
#else
    const std::string tmpPath = targetPath + ".tmp." + std::to_string(static_cast<unsigned long>(::getpid())) + "." +
                                std::to_string(gTmpCounter.fetch_add(1, std::memory_order_relaxed));
    {
        std::ofstream ofs(tmpPath.c_str(), std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return false;
        ofs.write(content.data(), static_cast<std::streamsize>(content.size()));
        ofs.flush();
        if (!ofs.good()) {
            ofs.close();
            std::remove(tmpPath.c_str());
            return false;
        }
    }
    ::chmod(tmpPath.c_str(), 0600);
    if (std::rename(tmpPath.c_str(), targetPath.c_str()) == 0) return true;
    std::remove(tmpPath.c_str());
    return false;
#endif
}

// Minimal, safe JSON helpers tailored to Remote Script flat/rows responses
void skipWs(const std::string& s, size_t& i) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t' || s[i] == '\r' || s[i] == '\n')) ++i;
}

bool parseHex4(const std::string& s, size_t& i, unsigned long& cp) {
    if (i + 4 > s.size()) return false;
    cp = 0;
    for (size_t k = 0; k < 4; ++k) {
        const char h = s[i + k];
        cp <<= 4;
        if (h >= '0' && h <= '9') cp |= static_cast<unsigned long>(h - '0');
        else if (h >= 'a' && h <= 'f') cp |= static_cast<unsigned long>(h - 'a' + 10);
        else if (h >= 'A' && h <= 'F') cp |= static_cast<unsigned long>(h - 'A' + 10);
        else return false;
    }
    i += 4;
    return true;
}

void appendUtf8(std::string& out, unsigned long cp) {
    if (cp < 0x80) {
        out.push_back(static_cast<char>(cp));
    } else if (cp < 0x800) {
        out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    } else {
        out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
    }
}

bool parseJsonString(const std::string& s, size_t& i, std::string& out) {
    skipWs(s, i);
    if (i >= s.size() || s[i] != '"') return false;
    ++i;
    out.clear();
    while (i < s.size()) {
        char c = s[i++];
        if (c == '"') return true;
        if (c == '\\' && i < s.size()) {
            char e = s[i++];
            switch (e) {
                case '"': out.push_back('"'); break;
                case '\\': out.push_back('\\'); break;
                case '/': out.push_back('/'); break;
                case 'n': out.push_back('\n'); break;
                case 'r': out.push_back('\r'); break;
                case 't': out.push_back('\t'); break;
                case 'b': out.push_back('\b'); break;
                case 'f': out.push_back('\f'); break;
                case 'u': {
                    unsigned long cp = 0;
                    if (!parseHex4(s, i, cp)) break;
                    // UTF-16 surrogate pair (Python's json.dump escapes emoji this way)
                    if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() && s[i] == '\\' && s[i + 1] == 'u') {
                        size_t j = i + 2;
                        unsigned long lo = 0;
                        if (parseHex4(s, j, lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                            cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                            i = j;
                        }
                    }
                    if (cp >= 0xD800 && cp <= 0xDFFF) cp = 0xFFFD; // lone surrogate
                    appendUtf8(out, cp);
                    break;
                }
                default: out.push_back(e); break;
            }
        } else {
            out.push_back(c);
        }
    }
    return false;
}

bool skipJsonValue(const std::string& s, size_t& i);
bool parseJsonBool(const std::string& s, size_t& i, bool& out);

bool parseJsonInt(const std::string& s, size_t& i, int64_t& out) {
    skipWs(s, i);
    const size_t start = i;
    size_t j = i;
    if (j < s.size() && s[j] == '-') ++j;
    const size_t digits = j;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == digits) return false; // not a number (or a bare '-'): leave i for skipJsonValue
    out = std::strtoll(s.substr(start, j - start).c_str(), nullptr, 10);
    // Tolerate floats / exponents by truncating: consume the rest of the number token
    if (j < s.size() && s[j] == '.') {
        ++j;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    }
    if (j < s.size() && (s[j] == 'e' || s[j] == 'E')) {
        const double d = std::strtod(s.substr(start).c_str(), nullptr);
        out = (d >= 9.2e18) ? INT64_MAX : (d <= -9.2e18) ? INT64_MIN : static_cast<int64_t>(d);
        ++j;
        if (j < s.size() && (s[j] == '+' || s[j] == '-')) ++j;
        while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    }
    i = j;
    return true;
}

// Parse an int field; on a type mismatch skip the value so the object parser stays in sync.
bool parseIntOrSkip(const std::string& s, size_t& i, int64_t& out) {
    if (parseJsonInt(s, i, out)) return true;
    skipJsonValue(s, i);
    return false;
}

bool parseStringOrSkip(const std::string& s, size_t& i, std::string& out) {
    const size_t save = i;
    if (parseJsonString(s, i, out)) return true;
    i = save;
    skipJsonValue(s, i);
    return false;
}

bool parseBoolOrSkip(const std::string& s, size_t& i, bool& out) {
    if (parseJsonBool(s, i, out)) return true;
    skipJsonValue(s, i);
    return false;
}

bool parseJsonBool(const std::string& s, size_t& i, bool& out) {
    skipWs(s, i);
    if (s.compare(i, 4, "true") == 0) {
        out = true;
        i += 4;
        return true;
    }
    if (s.compare(i, 5, "false") == 0) {
        out = false;
        i += 5;
        return true;
    }
    return false;
}

bool skipJsonValue(const std::string& s, size_t& i) {
    skipWs(s, i);
    if (i >= s.size()) return false;
    if (s[i] == '"') {
        std::string tmp;
        return parseJsonString(s, i, tmp);
    }
    if (s[i] == '{') {
        int depth = 0;
        bool inStr = false;
        while (i < s.size()) {
            char c = s[i++];
            if (inStr) {
                if (c == '\\' && i < s.size()) ++i;
                else if (c == '"') inStr = false;
            } else {
                if (c == '"') inStr = true;
                else if (c == '{') ++depth;
                else if (c == '}' && --depth == 0) return true;
            }
        }
        return false;
    }
    if (s[i] == '[') {
        int depth = 0;
        bool inStr = false;
        while (i < s.size()) {
            char c = s[i++];
            if (inStr) {
                if (c == '\\' && i < s.size()) ++i;
                else if (c == '"') inStr = false;
            } else {
                if (c == '"') inStr = true;
                else if (c == '[') ++depth;
                else if (c == ']' && --depth == 0) return true;
            }
        }
        return false;
    }
    while (i < s.size() && s[i] != ',' && s[i] != '}' && s[i] != ']') ++i;
    return true;
}

bool parseRowObject(const std::string& s, size_t& i, TrackLatencyRow& row) {
    skipWs(s, i);
    if (i >= s.size() || s[i] != '{') return false;
    ++i;
    bool hasStereoGain = false;
    while (i < s.size()) {
        skipWs(s, i);
        if (i < s.size() && s[i] == '}') {
            ++i;
            return true;
        }
        std::string key;
        if (!parseJsonString(s, i, key)) return false;
        skipWs(s, i);
        if (i >= s.size() || s[i] != ':') return false;
        ++i;
        if (key == "trackId") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.trackId = v;
        } else if (key == "name") {
            parseStringOrSkip(s, i, row.name);
        } else if (key == "type") {
            parseStringOrSkip(s, i, row.type);
        } else if (key == "samples") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.samples = static_cast<int>(v);
        } else if (key == "ch") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.channel = static_cast<int>(v);
        } else if (key == "lv") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.listenerVersion = static_cast<int>(std::clamp<int64_t>(v, -1, kMaxVersionCode));
        } else if (key == "nullDelay") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.nullDelay = static_cast<int>(std::clamp<int64_t>(v, 0, PdcHub::kMaxNullDelay));
        } else if (key == "gainQ") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) {
                const float g = std::clamp(static_cast<float>(v) * 0.0001f, 0.0f, 2.0f);
                if (!hasStereoGain) {
                    row.mixGainL = g;
                    row.mixGainR = g;
                }
            }
        } else if (key == "gainLQ") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) {
                row.mixGainL = std::clamp(static_cast<float>(v) * 0.0001f, 0.0f, 2.0f);
                hasStereoGain = true;
            }
        } else if (key == "gainRQ") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) {
                row.mixGainR = std::clamp(static_cast<float>(v) * 0.0001f, 0.0f, 2.0f);
                hasStereoGain = true;
            }
        } else if (key == "gainLRQ") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.mixCrossLR = std::clamp(static_cast<float>(v) * 0.0001f, 0.0f, 2.0f);
        } else if (key == "gainRLQ") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.mixCrossRL = std::clamp(static_cast<float>(v) * 0.0001f, 0.0f, 2.0f);
        } else if (key == "approx") {
            bool b = false;
            if (parseBoolOrSkip(s, i, b)) row.approxNull = b;
        } else if (key == "long") {
            int64_t v = 0;
            if (parseIntOrSkip(s, i, v)) row.longLat = static_cast<int>(std::clamp<int64_t>(v, 0, kMaxLongUnreported));
        } else if (key == "longOn") {
            bool b = false;
            if (parseBoolOrSkip(s, i, b)) row.longOn = b;
        } else if (key == "phaseFix") {
            bool b = false;
            if (parseBoolOrSkip(s, i, b)) row.phaseFix = b;
        } else if (key == "sends") {
            skipWs(s, i);
            if (i < s.size() && s[i] == '[') {
                ++i;
                while (i < s.size()) {
                    skipWs(s, i);
                    if (i < s.size() && s[i] == ']') {
                        ++i;
                        break;
                    }
                    if (i < s.size() && s[i] == '[') {
                        ++i;
                        int64_t vals[5] = {0, 0, 0, 0, 0};
                        int count = 0;
                        while (i < s.size()) {
                            skipWs(s, i);
                            if (i < s.size() && s[i] == ']') {
                                ++i;
                                break;
                            }
                            int64_t v = 0;
                            if (!parseIntOrSkip(s, i, v)) break;
                            if (count < 5) vals[count++] = v;
                            skipWs(s, i);
                            if (i < s.size() && s[i] == ',') ++i;
                        }
                        if (count >= 3) {
                            TrackLatencyRow::SendRoute sr;
                            sr.nullDelay = static_cast<int>(std::clamp<int64_t>(vals[0], 0, PdcHub::kMaxNullDelay));
                            sr.gainL = std::clamp(static_cast<float>(vals[1]) * 0.0001f, 0.0f, 2.0f);
                            sr.gainR = std::clamp(static_cast<float>(vals[2]) * 0.0001f, 0.0f, 2.0f);
                            sr.crossLR = (count >= 4) ? std::clamp(static_cast<float>(vals[3]) * 0.0001f, 0.0f, 2.0f) : 0.0f;
                            sr.crossRL = (count >= 5) ? std::clamp(static_cast<float>(vals[4]) * 0.0001f, 0.0f, 2.0f) : 0.0f;
                            row.sendRoutes.push_back(sr);
                        }
                    } else {
                        skipJsonValue(s, i);
                    }
                    skipWs(s, i);
                    if (i < s.size() && s[i] == ',') ++i;
                }
            } else {
                skipJsonValue(s, i);
            }
        } else {
            skipJsonValue(s, i);
        }
        skipWs(s, i);
        if (i < s.size() && s[i] == ',') ++i;
    }
    return false;
}

int64_t extractIntField(const std::string& s, const std::string& targetKey, int64_t fallback) {
    size_t i = 0;
    skipWs(s, i);
    if (i >= s.size() || s[i] != '{') return fallback;
    ++i;
    while (i < s.size()) {
        skipWs(s, i);
        if (i < s.size() && s[i] == '}') break;
        std::string key;
        if (!parseJsonString(s, i, key)) break;
        skipWs(s, i);
        if (i >= s.size() || s[i] != ':') break;
        ++i;
        if (key == targetKey) {
            int64_t v = fallback;
            return parseJsonInt(s, i, v) ? v : fallback;
        }
        skipJsonValue(s, i);
        skipWs(s, i);
        if (i < s.size() && s[i] == ',') ++i;
    }
    return fallback;
}

} // namespace

RemoteBridgeClient::RemoteBridgeClient() {
    ipcDir_ = resolveIpcDir();
#ifdef _WIN32
    ensureDirTreeWin(utf8ToWide(ipcDir_));
    reqPath_ = ipcDir_ + "\\req.json";
    respPath_ = ipcDir_ + "\\resp.json";
    gainsPath_ = ipcDir_ + "\\gains.json";
#else
    ensureDirTreePosix(ipcDir_, 0700);
    reqPath_ = ipcDir_ + "/req.json";
    respPath_ = ipcDir_ + "/resp.json";
    gainsPath_ = ipcDir_ + "/gains.json";
#endif
    nextSeq_ = static_cast<uint64_t>(currentEpochMs() & 0x7FFFFFFFLL) + 1;
}

RemoteBridgeClient::~RemoteBridgeClient() {
    stop();
}

void RemoteBridgeClient::start() {
    if (running_.exchange(true)) return;
    worker_ = std::thread(&RemoteBridgeClient::workerLoop, this);
}

void RemoteBridgeClient::stop() {
    if (!running_.exchange(false)) return;
    qCv_.notify_all();
    if (worker_.joinable()) {
        worker_.join();
    }
}

void RemoteBridgeClient::enqueueCommand(const std::string& jsonLine, bool urgent) {
    {
        std::lock_guard<std::mutex> lock(qMu_);
        if (urgent) {
            queue_.push_front(jsonLine);
        } else {
            queue_.push_back(jsonLine);
        }
    }
    qCv_.notify_one();
}

void RemoteBridgeClient::setDesiredState(int mode, int bypass) {
    std::lock_guard<std::mutex> lock(stateMu_);
    desiredMode_ = mode;
    desiredBypass_ = bypass;
}

bool RemoteBridgeClient::postState(int mode, int bypass) {
    setDesiredState(mode, bypass);
    if (running_.load(std::memory_order_relaxed)) return false;  // the worker owns req.json
    const int sr = sampleRate_.load(std::memory_order_relaxed);
    std::ostringstream os;
    os << "{\"seq\":" << nextSeq_++ << ",\"ts\":" << currentEpochMs() << ",";
    if (sr > 0) os << "\"sr\":" << sr << ",";
    os << "\"cmd\":\"scan\",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    return atomicWriteText(reqPath_, os.str());
}

void RemoteBridgeClient::requestScan(int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"scan\",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str());
}

void RemoteBridgeClient::requestAutoInsert(int withStart, int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"auto_insert\",\"with_start\":" << (withStart ? "true" : "false")
       << ",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestPingAll(int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"ping_all\",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestRemoveAll(int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"remove_all\",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestStop() {
    enqueueCommand("{\"cmd\":\"stop\"}", true);
}

void RemoteBridgeClient::requestSetBypass(int bypass, int mode) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"set_bypass\",\"bypass\":" << bypass << ",\"mode\":" << mode << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestSelectTrack(int64_t trackId) {
    std::ostringstream os;
    os << "{\"cmd\":\"select_track\",\"track_id\":" << trackId << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestPhaseFix(int64_t trackId, bool on, int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"set_phase_fix\",\"track_id\":" << trackId << ",\"on\":" << (on ? "true" : "false")
       << ",\"mode\":" << mode << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestLongLatency(int64_t trackId, int samples, int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"set_long_latency\",\"track_id\":" << trackId << ",\"samples\":" << samples << ",\"mode\":" << mode
       << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

void RemoteBridgeClient::requestReadSet(bool on, int mode, int bypass) {
    setDesiredState(mode, bypass);
    std::ostringstream os;
    os << "{\"cmd\":\"set_read_set\",\"on\":" << (on ? "true" : "false") << ",\"mode\":" << mode
       << ",\"bypass\":" << bypass << "}";
    enqueueCommand(os.str(), true);
}

RemoteSnapshot RemoteBridgeClient::snapshot() const {
    std::lock_guard<std::mutex> lock(stateMu_);
    return snap_;
}

bool RemoteBridgeClient::readFile(const std::string& path, std::string& outLine) const {
    outLine.clear();
#ifdef _WIN32
    std::ifstream ifs(utf8ToWide(path).c_str(), std::ios::binary);
#else
    std::ifstream ifs(path.c_str(), std::ios::binary);
#endif
    if (!ifs.is_open()) return false;
    std::ostringstream ss;
    ss << ifs.rdbuf();
    outLine = ss.str();
    return !outLine.empty();
}

bool RemoteBridgeClient::readResponseFile(std::string& outLine) const {
    return readFile(respPath_, outLine);
}

bool RemoteBridgeClient::pollGainsNow() {
    std::string line;
    if (!readFile(gainsPath_, line)) return false;
    const int64_t ts = extractIntField(line, "ts", 0);
    if (ts <= 0 || ts == lastGainsTs_) return false;
    size_t i = 0;
    skipWs(line, i);
    if (i >= line.size() || line[i] != '{') return false;
    ++i;
    auto& hub = PdcHub::instance();
    bool applied = false;
    while (i < line.size()) {
        skipWs(line, i);
        if (i < line.size() && line[i] == '}') break;
        std::string key;
        if (!parseJsonString(line, i, key)) break;
        skipWs(line, i);
        if (i >= line.size() || line[i] != ':') break;
        ++i;
        if (key == "g") {
            skipWs(line, i);
            if (i < line.size() && line[i] == '[') {
                ++i;
                while (i < line.size()) {
                    skipWs(line, i);
                    if (i < line.size() && line[i] == ']') {
                        ++i;
                        break;
                    }
                    if (i < line.size() && line[i] == '[') {
                        ++i;
                        int64_t vals[5] = {0, 10000, 10000, 0, 0};
                        int count = 0;
                        while (i < line.size()) {
                            skipWs(line, i);
                            if (i < line.size() && line[i] == ']') {
                                ++i;
                                break;
                            }
                            int64_t v = 0;
                            if (!parseIntOrSkip(line, i, v)) break;
                            if (count < 5) vals[count++] = v;
                            skipWs(line, i);
                            if (i < line.size() && line[i] == ',') ++i;
                        }
                        if (count >= 3 && vals[0] >= 1 && vals[0] <= PdcHub::kNumChannels) {
                            const float gL = std::clamp(static_cast<float>(vals[1]) * 0.0001f, 0.0f, 2.0f);
                            const float gR = std::clamp(static_cast<float>(vals[2]) * 0.0001f, 0.0f, 2.0f);
                            const float gLR = (count >= 4) ? std::clamp(static_cast<float>(vals[3]) * 0.0001f, 0.0f, 2.0f) : 0.0f;
                            const float gRL = (count >= 5) ? std::clamp(static_cast<float>(vals[4]) * 0.0001f, 0.0f, 2.0f) : 0.0f;
                            hub.channel(static_cast<int>(vals[0])).setMixMatrix(gL, gLR, gRL, gR);
                            applied = true;
                        }
                    } else {
                        skipJsonValue(line, i);
                    }
                    skipWs(line, i);
                    if (i < line.size() && line[i] == ',') ++i;
                }
            } else {
                skipJsonValue(line, i);
            }
        } else {
            skipJsonValue(line, i);
        }
        skipWs(line, i);
        if (i < line.size() && line[i] == ',') ++i;
    }
    if (applied) lastGainsTs_ = ts;
    return applied;
}

bool RemoteBridgeClient::sendAndReceive(const std::string& requestJson, std::string& responseLine) {
    responseLine.clear();
    if (requestJson.size() < 2 || requestJson.front() != '{') return false;

    const uint64_t seq = nextSeq_++;
    // The host sample rate lets the Remote Script compute exact bar lengths for MAX LATENCY
    // (LOM exposes no sample rate). Omitted until the host reported one.
    const int sr = sampleRate_.load(std::memory_order_relaxed);
    std::string taggedReq = "{\"seq\":" + std::to_string(seq) + ",";
    if (sr > 0) taggedReq += "\"sr\":" + std::to_string(sr) + ",";
    taggedReq += requestJson.substr(1);
    if (!atomicWriteText(reqPath_, taggedReq)) {
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(1800);
    while (running_.load(std::memory_order_relaxed)) {
        std::string candidate;
        if (readResponseFile(candidate)) {
            const int64_t rSeq = extractIntField(candidate, "seq", -1);
            if (rSeq == static_cast<int64_t>(seq)) {
                responseLine = std::move(candidate);
                return true;
            }
        }
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    return false;
}

void RemoteBridgeClient::applyJsonResponse(const std::string& line, bool fromFreshReply) {
    size_t i = 0;
    skipWs(line, i);
    if (i >= line.size() || line[i] != '{') return;
    ++i;

    bool hasRows = false;
    bool okVal = false;
    bool hasBusy = false;
    bool busyVal = false;
    bool hasMax = false;
    int maxLat = 0;
    bool hasOn = false;
    int onCnt = 0;
    bool hasPing = false;
    int pingCnt = 0;
    bool hasMiss = false;
    int missCnt = 0;
    bool hasStatus = false;
    std::string statusVal;
    bool hasVersion = false;
    std::string versionVal;
    int readSet = -1;
    int64_t tsMs = 0;
    std::vector<TrackLatencyRow> rows;

    while (i < line.size()) {
        skipWs(line, i);
        if (i < line.size() && line[i] == '}') break;
        std::string key;
        if (!parseJsonString(line, i, key)) break;
        skipWs(line, i);
        if (i >= line.size() || line[i] != ':') break;
        ++i;

        if (key == "ok") {
            parseBoolOrSkip(line, i, okVal);
        } else if (key == "ts") {
            parseIntOrSkip(line, i, tsMs);
        } else if (key == "busy") {
            hasBusy = parseBoolOrSkip(line, i, busyVal);
        } else if (key == "maxLat") {
            int64_t v = 0;
            if (parseIntOrSkip(line, i, v)) {
                hasMax = true;
                maxLat = static_cast<int>(v);
            }
        } else if (key == "onCount") {
            int64_t v = 0;
            if (parseIntOrSkip(line, i, v)) {
                hasOn = true;
                onCnt = static_cast<int>(v);
            }
        } else if (key == "pingCount") {
            int64_t v = 0;
            if (parseIntOrSkip(line, i, v)) {
                hasPing = true;
                pingCnt = static_cast<int>(v);
            }
        } else if (key == "missCount") {
            int64_t v = 0;
            if (parseIntOrSkip(line, i, v)) {
                hasMiss = true;
                missCnt = static_cast<int>(v);
            }
        } else if (key == "status") {
            hasStatus = parseStringOrSkip(line, i, statusVal);
        } else if (key == "readSet") {
            bool b = false;
            if (parseBoolOrSkip(line, i, b)) readSet = b ? 1 : 0;
        } else if (key == "version") {
            hasVersion = parseStringOrSkip(line, i, versionVal);
        } else if (key == "rows") {
            skipWs(line, i);
            if (i < line.size() && line[i] == '[') {
                ++i;
                hasRows = true;
                while (i < line.size()) {
                    skipWs(line, i);
                    if (i < line.size() && line[i] == ']') {
                        ++i;
                        break;
                    }
                    TrackLatencyRow row;
                    if (!parseRowObject(line, i, row)) break;
                    rows.push_back(std::move(row));
                    skipWs(line, i);
                    if (i < line.size() && line[i] == ',') ++i;
                }
            } else {
                skipJsonValue(line, i);
            }
        } else {
            skipJsonValue(line, i);
        }
        skipWs(line, i);
        if (i < line.size() && line[i] == ',') ++i;
    }

    (void)okVal;
    const bool freshHb = fromFreshReply || (tsMs > 0 && (currentEpochMs() - tsMs) <= 6500);
    std::lock_guard<std::mutex> lock(stateMu_);
    snap_.connected = freshHb;
    if (!freshHb) {
        snap_.busy = false;
        snap_.status = "Enable 'PDCFixer' in Live Settings -> Link/MIDI -> Control Surface.";
        return;
    }
    if (hasBusy) snap_.busy = busyVal;
    if (hasMax) snap_.maxLat = maxLat;
    if (hasOn) snap_.onCount = onCnt;
    if (hasPing) snap_.pingCount = pingCnt;
    if (hasMiss) snap_.missCount = missCnt;
    if (hasStatus) snap_.status = statusVal;
    if (hasVersion) snap_.scriptVersion = versionVal;
    snap_.readSet = readSet;
    if (hasRows) {
        auto& hub = PdcHub::instance();
        std::array<bool, PdcHub::kNumChannels + 1> seen{};
        for (const auto& r : rows) {
            if (r.channel >= 1 && r.channel <= PdcHub::kNumChannels) {
                seen[static_cast<size_t>(r.channel)] = true;
                auto& ch = hub.channel(r.channel);
                // resp.json is older than a fader move already applied from gains.json: keep the newer gains
                if (tsMs <= 0 || tsMs >= lastGainsTs_) {
                    ch.setMixMatrix(r.mixGainL, r.mixCrossLR, r.mixCrossRL, r.mixGainR);
                }
                ch.nullDelay.store(r.nullDelay, std::memory_order_relaxed);
                // Overwrite, then clear the rest: the audio thread must never see the routes empty in between
                const int nSends = std::min(static_cast<int>(r.sendRoutes.size()), ChannelSlot::kMaxSendRoutes);
                for (int si = 0; si < nSends; ++si) {
                    const auto& sr = r.sendRoutes[static_cast<size_t>(si)];
                    ch.setSendRoute(si, sr.nullDelay, sr.gainL, sr.crossLR, sr.crossRL, sr.gainR);
                }
                ch.clearSendRoutes(nSends);
            }
        }
        // Channels not belonging to any track row (deleted tracks, rack-chain pairs) carry no mix gain
        for (int c = 1; c <= PdcHub::kNumChannels; ++c) {
            if (!seen[static_cast<size_t>(c)]) {
                auto& ch = hub.channel(c);
                ch.setMixGain(0.0f);
                ch.nullDelay.store(0, std::memory_order_relaxed);
                ch.clearSendRoutes();
            }
        }
        snap_.rows = std::move(rows);
    }
}

void RemoteBridgeClient::workerLoop() {
    auto lastAutoScan = std::chrono::steady_clock::now() - std::chrono::seconds(5);
    while (running_.load(std::memory_order_relaxed)) {
        std::string cmd;
        {
            std::unique_lock<std::mutex> lock(qMu_);
            qCv_.wait_for(lock, std::chrono::milliseconds(35), [this]() {
                return !running_.load(std::memory_order_relaxed) || !queue_.empty();
            });
            if (!running_.load(std::memory_order_relaxed)) break;
            if (!queue_.empty()) {
                cmd = std::move(queue_.front());
                queue_.pop_front();
            }
        }

        // Fast-path live mixer updates (fader/pan/mute/crossfader pushed directly by Live listeners)
        pollGainsNow();

        if (cmd.empty()) {
            // Pick up asynchronous finish updates from auto_insert / ping_all even between scans
            std::string passiveResp;
            if (readResponseFile(passiveResp)) {
                applyJsonResponse(passiveResp, false);
            }
            const auto now = std::chrono::steady_clock::now();
            if (now - lastAutoScan < std::chrono::milliseconds(650)) continue;
            lastAutoScan = now;
            int m = 0, b = 0;
            {
                std::lock_guard<std::mutex> lock(stateMu_);
                m = desiredMode_;
                b = desiredBypass_;
            }
            std::ostringstream os;
            os << "{\"cmd\":\"scan\",\"mode\":" << m << ",\"bypass\":" << b << "}";
            cmd = os.str();
        }

        std::string resp;
        if (sendAndReceive(cmd, resp)) {
            applyJsonResponse(resp, true);
        } else {
            std::lock_guard<std::mutex> lock(stateMu_);
            snap_.connected = false;
            snap_.busy = false;
            snap_.status = "Enable 'PDCFixer' in Live Settings -> Link/MIDI -> Control Surface.";
        }
    }
}

} // namespace PdcFixer
