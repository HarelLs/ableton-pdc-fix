#pragma once

// Ping arrival picker for a Chain End (audio thread only: fixed arrays, no allocation).
// Once the ping arms, the End keeps listening for a search window and reports the FIRST sample that reaches
// half of the strongest arrival in that window:
//   - linear-phase EQ pre-ringing (e.g. Pro-Q in linear-phase mode) or a dying pre-ping tail can cross the arm
//     threshold long before the real impulse, but stays below half of it, so it is skipped;
//   - a dry hit followed by an equally loud echo / chorus voice still reports the dry hit (it reaches half);
//   - a broadband chain reports the impulse sample itself, exactly like a first-crossing detector.
// The first sample reaching half the final maximum is always a new running maximum ("record"), so only
// records are kept: records below half the current maximum can never win and are dropped, and a record
// is stored only when it beats the last stored one by 1 %, which bounds the list to ~70 entries.

namespace PdcFixer {

class PingPick {
public:
    static constexpr int kCap = 128;

    void reset() {
        head_ = 0;
        count_ = 0;
        max_ = 0.0f;
    }

    void add(int pos, float v) {
        if (!(v > max_)) return;
        max_ = v;
        while (count_ > 0 && val_[head_] < 0.5f * max_) {
            head_ = (head_ + 1) % kCap;
            --count_;
        }
        if (count_ > 0 && v < 1.01f * val_[(head_ + count_ - 1) % kCap]) return;
        if (count_ == kCap) return;  // cannot happen with the 1 % spacing (ln 2 / ln 1.01 < 70)
        const int idx = (head_ + count_) % kCap;
        pos_[idx] = pos;
        val_[idx] = v;
        ++count_;
    }

    // Position of the first sample reaching half the strongest arrival, or -1 when nothing arrived.
    int pick() const { return count_ > 0 ? pos_[head_] : -1; }
    float peak() const { return max_; }

private:
    int pos_[kCap] = {};
    float val_[kCap] = {};
    int head_ = 0;
    int count_ = 0;
    float max_ = 0.0f;
};

} // namespace PdcFixer
