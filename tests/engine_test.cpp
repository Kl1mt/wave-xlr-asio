// Tests for src/engine.h against a simulated device. Builds with any C++17 compiler:
//   g++ -std=c++17 -O1 -g -fsanitize=address,undefined tests/engine_test.cpp -o engine_test && ./engine_test
#include "../src/engine.h"
#include <cstdio>
#include <deque>
#include <random>
static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

// Two-buffer ("ping-pong") device in lockstep. Captured samples carry their own index, so the
// loopback delay of every played sample can be read back exactly.
struct Sim {
    size_t B, P; Engine e; std::deque<std::vector<float>> late, held, ren; long long idx = 1; long period = 0; int lost = 0;
    bool firstEventLate; std::vector<float> now; int hostCalls = 0; bool alwaysAfter = false;
    size_t capacityIn = 0, capacityOut = 0;
    Sim(size_t b, size_t p, int safety, bool fel = false) : B(b), P(p), firstEventLate(fel) {
        e.configure(1, 1, B, P, P, safety, 48000); ren.push_back(std::vector<float>(P, 0.f));
        capacityIn = e.in().buf.capacity(); capacityOut = e.out().buf.capacity();
    }
    enum { Late = 1, Stall = 2, Lose = 4, Slight = 8 }; // Slight: just after the event, the driver can wait for it
    void step(int f = 0) {
        std::vector<float> fresh;
        if (period > 0) { std::vector<float> v(P); for (auto& x : v) x = (float)idx++; fresh = v; }
        if (alwaysAfter) { for (auto& k : late) held.push_back(k); late.clear(); if (!fresh.empty()) late.push_back(fresh); }
        else { if (!fresh.empty()) { if (f & Lose) lost++; else late.push_back(fresh); }
               if (!(f & (Late | Slight))) { for (auto& k : late) held.push_back(k); late.clear(); } }
        while (held.size() > 2) { held.pop_front(); lost++; }
        if (ren.empty()) now.assign(P, -1.f); else { now = ren.front(); ren.pop_front(); }
        ++period;
        if ((f & Stall) || (firstEventLate && period == 1)) return;
        for (auto& k : held) std::copy(k.begin(), k.end(), e.in().append(P));
        held.clear();
        std::vector<float> o(P, 0.f);
        if (e.calibrating()) e.calibrate();
        else {
            while (e.needsCycle()) {
                if ((f & Slight) && e.inputShort()) { for (auto& k : late) std::copy(k.begin(), k.end(), e.in().append(P)); late.clear(); }
                const float* s = e.beginCycle(); std::copy(s, s + B, e.out().append(B)); e.consumeInput(); ++hostCalls;
            }
            std::copy(e.out().front(), e.out().front() + P, o.begin()); e.out().consume(P); e.endPeriod();
        }
        ren.push_back(o);
    }
    void run(int n) { for (int i = 0; i < n; ++i) step(); }
    // delay in samples of the block now playing; -1 if silent, -2 if not a clean continuous block
    long delay() const {
        if (now[0] <= 0) return -1;
        for (size_t i = 1; i < P; ++i) if (now[i] != now[0] + (float)i) return -2;
        return (long)((period - 1) * (long)P + 1 - (long)now[0]);
    }
};

int main() {
    // names
    CHECK(NameMatches(L"Headphones (Elgato Wave:XLR)", L"Wave XLR"), "original");
    CHECK(NameMatches(L"Mikrofon (Elgato Wave:XLR)", L"Wave XLR"), "original, German");
    CHECK(NameMatches(L"Microphone (3- Elgato Wave XLR)", L"Wave:XLR"), "space");
    CHECK(NameMatches(L"Wave XLR MK.2", L"Wave XLR"), "mk2");
    CHECK(!NameMatches(L"My Mic (Elgato Virtual Audio)", L"Wave XLR"), "virtual mic");
    CHECK(!NameMatches(L"Wave XLR (Elgato Virtual Audio)", L"Wave XLR"), "virtual channel named after the device");
    CHECK(NameMatches(L"System (Elgato Virtual Audio)", L"Elgato Virtual Audio"), "explicit virtual");
    CHECK(!NameMatches(L"Speakers (Realtek)", L"Wave XLR") && !NameMatches(L"Speakers", L"  "), "others / empty pattern");

    // conversion
    for (int c : {16, 24, 32}) {
        float in[] = {0.f, 0.5f, -0.5f, 1.f, -1.f, 7.f, -7.f, NAN, INFINITY, -INFINITY}, back[10]; alignas(8) uint8_t raw[40];
        FloatToDev(in, raw, 10, c, false); DevToFloat(raw, back, 10, c, false);
        const float want[] = {0, .5f, -.5f, 1, -1, 1, -1, 0, 1, -1};
        for (int i = 0; i < 10; ++i) CHECK(std::fabs(back[i] - want[i]) < 1e-4, "conv %d-bit #%d: %g", c, i, back[i]);
    }
    { float in[] = {NAN, 3.f, -3.f, .25f}, o[4]; FloatToDev(in, (uint8_t*)o, 4, 32, true); CHECK(o[0] == 0 && o[1] == 1 && o[2] == -1 && o[3] == .25f, "float path"); }

    // the original's failure cases: delay must come back after every hiccup
    const size_t P = 144;
    for (bool fel : {false, true}) for (int safety : {0, 1}) for (int f : {(int)Sim::Late, (int)Sim::Stall, (int)Sim::Lose}) {
        Sim s(P, P, safety, fel); s.run(100); const long d0 = s.delay();
        CHECK(d0 == (long)(P * (2 + safety)), "steady delay %ld (first event late=%d safety=%d)", d0, fel, safety);
        std::printf("safety=%d firstEventLate=%d %-5s delay ms: %.1f", safety, fel, f == Sim::Late ? "late" : f == Sim::Stall ? "stall" : "lost", d0 / 48.0);
        for (int k = 0; k < 5; ++k) { s.step(f); s.run(4000); std::printf(" %.1f", s.delay() / 48.0); CHECK(s.delay() == d0, "delay moved: %ld -> %ld", d0, s.delay()); }
        std::printf("\n"); CHECK(s.e.stats().raises == 0, "spurious raise");
    }

    // Input that is late again and again. By one period: the margin grows, is reported, and the
    // dropouts stop completely. By two: the two-buffer device has already overwritten a packet, so
    // a dropout per lost packet is unavoidable, but there must be no more than that (+-1 at the cut).
    for (int maxLate : {1, 2}) for (unsigned seed = 0; seed < 20; ++seed) {
        Sim s(P, P, 0); s.run(100); std::mt19937 r(seed); int run = 0;
        auto jitter = [&](int n) { for (int i = 0; i < n; ++i) { run = (run < maxLate && r() % 5 == 0) ? run + 1 : 0; s.step(run ? Sim::Late : 0); } };
        jitter(6000); const long u = s.e.stats().underruns; const int l = s.lost; jitter(6000); const long u2 = s.e.stats().underruns; const int l2 = s.lost;
        CHECK(maxLate == 1 ? u2 == u && l2 == 0 : u2 - u <= l2 - l + 1, "maxLate %d seed %u: %ld dropouts for %d lost packets", maxLate, seed, u2 - u, l2 - l);
        CHECK(s.e.stats().raises == 1 && s.e.takeMarginChanged(), "maxLate %d seed %u: %ld raises", maxLate, seed, s.e.stats().raises);
        s.run(100); CHECK(s.delay() == (long)(2 * P) + s.e.marginFrames(), "reported margin %ld, real delay %ld", s.e.marginFrames(), s.delay());
        if (seed == 0) std::printf("input late by up to %d period(s): %ld dropouts at first, %ld later (%d packets lost in the device), margin %ld samples\n", maxLate, u, u2 - u, l2 - l, s.e.marginFrames());
    }
    // dropouts caused by a slow DAW or lost data must not raise the margin, however many there are
    for (unsigned seed = 0; seed < 20; ++seed) {
        Sim s(P, P, 0); s.run(100); const long d0 = s.delay(); std::mt19937 r(seed);
        for (int i = 0; i < 3000; ++i) { const unsigned x = r() % 30; if (x < 3) s.e.noteOverload(); s.step(x == 0 ? Sim::Late : x == 1 ? Sim::Stall : x == 2 ? Sim::Lose : 0); }
        s.run(300); CHECK(s.e.stats().underruns > 50 && s.e.stats().raises == 0 && s.delay() == d0, "seed %u overload: %ld raises, delay %ld -> %ld", seed, s.e.stats().raises, d0, s.delay());
    }
    // Input that is often only just late, from the first period on: waiting for it means no dropouts
    // and no extra buffer, whatever the start-up calibration saw.
    for (size_t B : {144, 192, 96}) for (int share : {2, 5, 50}) for (unsigned seed = 0; seed < 20; ++seed) {
        Sim s(B, P, 0); std::mt19937 r(seed); auto go = [&](int n) { for (int i = 0; i < n; ++i) s.step((int)(r() % (unsigned)share) == 0 ? Sim::Slight : 0); };
        go(3000); s.run(100);
        Sim ref(B, P, 0); ref.run(300);
        CHECK(s.e.stats().underruns == 0 && s.e.stats().raises == 0 && s.delay() == ref.delay(), "B=%zu 1/%d seed %u: %ld dropouts, %ld raises, delay %ld instead of %ld", B, share, seed, s.e.stats().underruns, s.e.stats().raises, s.delay(), ref.delay());
    }
    // one short burst of trouble must not cost latency for good
    { Sim s(P, P, 0); s.run(100); const long d0 = s.delay(); for (int i = 0; i < 3; ++i) { s.step(Sim::Late); s.run(3); } s.run(300); CHECK(s.delay() == d0 && s.e.stats().raises == 0, "burst raised latency"); }
    // capture always lands just after playback asks: no dropouts, no silence
    { Sim s(P, P, 0); s.alwaysAfter = true; s.run(500); CHECK(s.e.stats().underruns == 0 && s.delay() > 0, "phase: %ld underruns, delay %ld", s.e.stats().underruns, s.delay()); }
    // capture never delivers: silence, but the host keeps running
    { Sim s(P, P, 0); for (int i = 0; i < 1000; ++i) s.step(Sim::Lose); CHECK(s.hostCalls > 900 && s.delay() == -1, "dead mic"); s.run(200); CHECK(s.delay() > 0, "mic came back"); }

    // host buffer different from device period
    for (size_t B : {16, 64, 128, 144, 160, 256, 480, 512, 1024}) for (size_t p : {132, 144, 160, 480}) for (int safety : {0, 1}) {
        Sim s(B, p, safety); s.run(300); CHECK(s.e.stats().underruns == 0 && s.e.stats().dropped == 0 && s.e.stats().padded == 0, "B=%zu P=%zu unstable", B, p);
        const long d0 = s.delay(); CHECK(d0 > 0, "B=%zu P=%zu delay %ld", B, p, d0);
        s.step(Sim::Stall); s.run(300); CHECK(s.delay() == d0, "B=%zu P=%zu stall: %ld -> %ld", B, p, d0, s.delay());
        s.step(Sim::Lose); s.run(300); CHECK(s.delay() == d0, "B=%zu P=%zu loss: %ld -> %ld", B, p, d0, s.delay());
    }

    // input packets of a different size than output periods: settles, no endless corrections
    for (size_t cp : {132, 160, 288}) for (size_t B : {144, 256}) {
        Engine e; e.configure(1, 1, B, 144, cp, 0, 48000); size_t due = 0; long long idx = 1;
        auto step = [&] { due += 144; while (due >= cp) { float* a = e.in().append(cp); for (size_t i = 0; i < cp; ++i) a[i] = (float)idx++; due -= cp; }
            if (e.calibrating()) { e.calibrate(); return; }
            while (e.needsCycle()) { const float* s = e.beginCycle(); std::copy(s, s + B, e.out().append(B)); e.consumeInput(); }
            e.out().consume(144); e.endPeriod(); };
        for (int i = 0; i < 1000; ++i) step();
        const auto a = e.stats(); for (int i = 0; i < 5000; ++i) step(); const auto b = e.stats();
        CHECK(a.underruns == b.underruns && a.dropped == b.dropped && a.padded == b.padded, "cp=%zu B=%zu keeps correcting: %ld/%ld/%ld", cp, B, b.underruns - a.underruns, b.dropped - a.dropped, b.padded - a.padded);
    }

    // random faults: always recovers to the reported delay, never reallocates in the audio thread
    for (unsigned seed = 0; seed < 300; ++seed) {
        std::mt19937 r(seed); const size_t Bs[] = {64, 144, 144, 256}; const size_t b = Bs[r() % 4];
        Sim s(b, P, r() % 2); s.run(100); const long base = s.delay() - s.e.marginFrames();
        for (int i = 0; i < 1500; ++i) s.step(r() % 20 == 0 ? (int)(1 + r() % 7) : 0);
        s.run(300);
        CHECK(s.delay() - s.e.marginFrames() == base, "seed %u: delay %ld, reported margin %ld, base %ld", seed, s.delay(), s.e.marginFrames(), base);
        CHECK(s.e.in().buf.capacity() == s.capacityIn && s.e.out().buf.capacity() == s.capacityOut, "seed %u: reallocated", seed);
    }
    std::printf("%d checks, %d failed\n", checks, fails);
    return fails != 0;
}
