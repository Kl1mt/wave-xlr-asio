// Platform-independent core of the driver: sample conversion, device-name matching and the
// input/output buffering. No Windows headers here, so it can be unit-tested on any machine
// (see tests/engine_test.cpp).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <cwctype>
#include <numeric>
#include <string>
#include <vector>

// ---------------------------------------------------------------------------
// Device names
// ---------------------------------------------------------------------------
// Lower-case letters and digits only, so "Elgato Wave:XLR" and "Wave XLR" compare equal.
inline std::wstring NormalizeName(const std::wstring& s) {
    std::wstring o;
    for (wchar_t ch : s) if (std::iswalnum((wint_t)ch)) o += (wchar_t)std::towlower((wint_t)ch);
    return o;
}
// Wave Link's virtual channels ("... (Elgato Virtual Audio)") can be given any name by the user,
// so they are skipped unless the pattern explicitly asks for a virtual device.
inline bool NameMatches(const std::wstring& device, const std::wstring& pattern) {
    const std::wstring d = NormalizeName(device), p = NormalizeName(pattern);
    if (p.empty() || d.find(p) == std::wstring::npos) return false;
    for (const wchar_t* v : {L"virtualaudio", L"wavelink"})
        if (d.find(v) != std::wstring::npos && p.find(v) == std::wstring::npos) return false;
    return true;
}

// ---------------------------------------------------------------------------
// Sample conversion (device format <-> float32)
// ---------------------------------------------------------------------------
inline void DevToFloat(const uint8_t* src, float* dst, size_t n, int container, bool isFloat) {
    if (isFloat) { std::memcpy(dst, src, n * sizeof(float)); return; }
    switch (container) {
    case 32: { const int32_t* p = (const int32_t*)src; for (size_t i = 0; i < n; ++i) dst[i] = (float)(p[i] * (1.0 / 2147483648.0)); break; }
    case 24: for (size_t i = 0; i < n; ++i, src += 3) {
                 int32_t v = (int32_t)(((uint32_t)src[0] << 8) | ((uint32_t)src[1] << 16) | ((uint32_t)src[2] << 24));
                 dst[i] = (float)(v * (1.0 / 2147483648.0));
             } break;
    case 16: { const int16_t* p = (const int16_t*)src; for (size_t i = 0; i < n; ++i) dst[i] = p[i] * (1.f / 32768.f); break; }
    }
}

// Anything that is not a number becomes silence (never full scale); the rest is clamped to +-1.
inline float SafeSample(float x) {
    if (x != x) return 0.f;
    return x < -1.f ? -1.f : x > 1.f ? 1.f : x;
}

inline void FloatToDev(const float* src, uint8_t* dst, size_t n, int container, bool isFloat) {
    for (size_t i = 0; i < n; ++i) {
        const float s = SafeSample(src[i]);
        const double x = s;
        if (isFloat) { ((float*)dst)[i] = s; continue; }
        switch (container) {
        case 32: ((int32_t*)dst)[i] = (int32_t)std::llrint(x * 2147483647.0); break;
        case 24: { int32_t v = (int32_t)std::lrint(x * 8388607.0); uint8_t* p = dst + i * 3; p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); break; }
        case 16: ((int16_t*)dst)[i] = (int16_t)std::lrint(x * 32767.0); break;
        }
    }
}

// ---------------------------------------------------------------------------
// Interleaved float queue. Memory is reserved up front for the real-time thread.
// ---------------------------------------------------------------------------
struct Fifo {
    int ch = 1;
    std::vector<float> buf;
    size_t rd = 0; // in samples
    void init(int channels, size_t reserveFrames) { ch = std::max(1, channels); buf.clear(); buf.reserve(reserveFrames * ch); rd = 0; }
    size_t frames() const { return (buf.size() - rd) / ch; }
    float* append(size_t n) { compact(); size_t old = buf.size(); buf.resize(old + n * ch); return buf.data() + old; }
    void pushZero(size_t n) { float* p = append(n); std::fill(p, p + n * ch, 0.f); }
    void insertZeroFront(size_t n) { buf.insert(buf.begin() + (std::ptrdiff_t)rd, n * ch, 0.f); }
    const float* front() const { return buf.data() + rd; }
    float* front() { return buf.data() + rd; }
    void consume(size_t n) { rd += std::min(n, frames()) * ch; if (rd == buf.size()) { buf.clear(); rd = 0; } }
    void clear() { buf.clear(); rd = 0; }
private:
    void compact() { if (rd > 4096 && rd * 2 > buf.size()) { buf.erase(buf.begin(), buf.begin() + (std::ptrdiff_t)rd); rd = 0; } }
};

// ---------------------------------------------------------------------------
// Buffering between the device (period P) and the ASIO host (buffer B).
//
// After each period, the frames still queued (input + output) are a constant when all is well.
// That constant is latency. A hiccup changes it: a stalled thread leaves extra audio queued, a
// lost packet leaves too little. The engine measures it, sets it to a known target at start-up,
// and puts it back after a hiccup, so the delay always matches what the host was told.
//
// If the input is late again and again, the target is one period too tight for this machine. Then
// the engine keeps the extra period instead (at most kMaxRaises times) and reports the change.
// ---------------------------------------------------------------------------
class Engine {
public:
    static const int kCalSkip = 4, kCalPeriods = 12; // start-up periods: ignored / total
    static const int kWindow = 8;                    // periods a change must last before it is corrected
    static const int kMaxRaises = 2;
    static const int kFade = 64;                     // crossfade when dropping surplus audio

    struct Stats { long underruns = 0, dropped = 0, padded = 0, raises = 0; };

    void configure(int inCh, int outCh, size_t B, size_t P, size_t captureP, int safetyPeriods, double rate) {
        B_ = B; P_ = P;
        // Input packets of another size make the queue level swing by itself; tolerate that much.
        slack_ = captureP == P ? 0 : (long)(captureP + P);
        baseMargin_ = (long)safetyPeriods * (long)P;
        split_ = (long)(B - std::gcd(B, P)); // queue needed when B and P differ
        recentPeriods_ = std::max(1L, (long)(10.0 * rate / (double)P));
        const size_t reserve = std::max(B, P) * 40 + 8192;
        in_.init(inCh, reserve); out_.init(outCh, reserve);
        begin();
    }
    void begin() {
        in_.clear(); out_.clear(); stats_ = Stats();
        margin_ = baseMargin_; calibrating_ = true; period_ = 0; calMin_ = 0;
        pendingDrop_ = pendingPad_ = 0; lastIncident_ = overloadUntil_ = -1; incidents_ = 0; marginChanged_ = false;
        resetWindow();
    }

    Fifo& in() { return in_; }
    Fifo& out() { return out_; }
    bool calibrating() const { return calibrating_; }
    long marginFrames() const { return margin_ + split_; } // input latency on top of one ASIO buffer
    const Stats& stats() const { return stats_; }
    // The DAW was too slow, or the device lost data: dropouts right after that say nothing about the
    // input margin, and more margin would only add latency.
    void noteOverload() { overloadUntil_ = period_ + kWindow; }
    bool takeMarginChanged() { bool c = marginChanged_; marginChanged_ = false; return c; }

    // Start-up: call once per device period while calibrating() (the device plays silence).
    // Learns how captured packets line up with playback, then sets the queue to the target.
    void calibrate() {
        ++period_;
        const long level = (long)in_.frames() - (long)period_ * (long)P_;
        if (period_ == kCalSkip + 1) calMin_ = level;
        else if (period_ > kCalSkip) calMin_ = std::min(calMin_, level);
        if (period_ < kCalPeriods) return;
        const size_t keep = (size_t)(target() + (level - calMin_)), have = in_.frames();
        if (have > keep) in_.consume(have - keep);
        else if (have < keep) in_.insertZeroFront(keep - have);
        calibrating_ = false; period_ = 0;
        resetWindow();
    }

    bool needsCycle() const { return out_.frames() < P_; }
    // The next cycle would drop out: worth waiting a moment for input that is only just late.
    bool inputShort() const { return in_.frames() + (size_t)pendingPad_ < B_; }

    // Returns B input frames for the host. Call consumeInput() when done with them.
    const float* beginCycle() {
        if (pendingPad_) { in_.insertZeroFront((size_t)pendingPad_); stats_.padded += pendingPad_; pendingPad_ = 0; }
        if (pendingDrop_ && in_.frames() >= (size_t)pendingDrop_ + B_) {
            const int ch = in_.ch; float* a = in_.front(); float* b = a + pendingDrop_ * ch;
            const size_t n = std::min<size_t>(kFade, B_);
            // back to front: b[i] may overlap a[j] for j > i, never for j <= i
            for (size_t i = n; i-- > 0;) {
                const float w = (float)(i + 1) / (float)(n + 1);
                for (int c = 0; c < ch; ++c) b[i * ch + c] = a[i * ch + c] * (1.f - w) + b[i * ch + c] * w;
            }
            in_.consume((size_t)pendingDrop_); stats_.dropped += pendingDrop_; pendingDrop_ = 0;
        }
        if (in_.frames() < B_) {
            in_.pushZero(B_ - in_.frames());
            noteUnderrun();
        }
        return in_.front();
    }
    void consumeInput() { in_.consume(B_); }

    // Call once per device period, after P frames were taken from out().
    void endPeriod() {
        ++period_;
        const long level = (long)in_.frames() + (long)out_.frames();
        winMin_ = std::min(winMin_, level); winMax_ = std::max(winMax_, level);
        if (++winN_ < kWindow) return;
        const long surplus = winMin_ - target(), shortfall = target() - winMax_;
        if (surplus > slack_) {
            long accept = 0;
            if (incidents_ >= 3 && stats_.raises < kMaxRaises) {
                accept = std::min(surplus, (long)P_);
                margin_ += accept; stats_.raises++; marginChanged_ = true; incidents_ = 0;
            }
            pendingDrop_ = surplus - accept;
        } else if (shortfall > slack_) pendingPad_ = shortfall;
        resetWindow();
    }

private:
    long target() const { return margin_ + split_; }
    void resetWindow() { winN_ = 0; winMin_ = 1L << 30; winMax_ = -(1L << 30); }
    void noteUnderrun() {
        stats_.underruns++;
        pendingDrop_ = 0;
        // Underruns within one window of the first count as one incident; three incidents, each
        // within 10 s of the one before, mean the margin is too small rather than bad luck.
        if (period_ > overloadUntil_ && (lastIncident_ < 0 || period_ - lastIncident_ > kWindow)) {
            incidents_ = lastIncident_ >= 0 && period_ - lastIncident_ <= recentPeriods_ ? incidents_ + 1 : 1;
            lastIncident_ = period_;
        }
        resetWindow();
    }

    size_t B_ = 0, P_ = 1;
    long baseMargin_ = 0, margin_ = 0, split_ = 0, slack_ = 0, calMin_ = 0;
    long long period_ = 0, lastIncident_ = -1, overloadUntil_ = -1;
    long recentPeriods_ = 1, pendingDrop_ = 0, pendingPad_ = 0, winMin_ = 0, winMax_ = 0;
    int winN_ = 0, incidents_ = 0;
    bool calibrating_ = true, marginChanged_ = false;
    Fifo in_, out_;
    Stats stats_;
};
