// Tests for src/latency.h: simulated headphone-to-mic recordings with a known delay.
//   g++ -std=c++17 -O2 tests/latency_test_unit.cpp -o latency_unit && ./latency_unit
#include "../src/latency.h"
#include <cstdio>
#include <random>
static int fails = 0, checks = 0;
#define CHECK(c, ...) do { ++checks; if (!(c)) { ++fails; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

struct Room { long delay; double gain, noise, echo; bool coloured; };
static std::vector<Match> record(const Room& r, unsigned seed, double rate = 48000, int n = 6) {
    const auto c = MakeChirp(rate); const size_t every = (size_t)(rate * .6), maxLag = (size_t)(rate * .25);
    std::vector<float> rec(every * (size_t)(n + 1) + maxLag, 0.f);
    std::mt19937 g(seed); std::normal_distribution<double> nd(0, 1);
    for (int k = 0; k < n; ++k) for (size_t i = 0; i < c.size(); ++i) {
        const size_t p = every * (size_t)k + (size_t)r.delay + i;
        rec[p] += (float)(c[i] * r.gain); rec[p + 700] += (float)(c[i] * r.gain * r.echo);
    }
    if (r.coloured) { double lp = 0, hp = 0; for (auto& x : rec) { lp += .5 * (x - lp); hp += .05 * (lp - hp); x = (float)(lp - hp); } } // dull, thin headphone
    for (auto& x : rec) x += (float)(nd(g) * r.noise);
    std::vector<Match> m; for (int k = 0; k < n; ++k) m.push_back(FindChirp(rec, every * (size_t)k, c, maxLag));
    return m;
}
int main() {
    unsigned seed = 1;
    for (long d : {384, 431, 528, 777, 2400}) {
        for (Room r : {Room{d, .1, 0, 0, false}, Room{d, -.05, .002, .4, false}, Room{d, .003, .0015, .3, false}}) {
            const auto t = Combine(record(r, seed++)); CHECK(t.ok && std::labs(t.samples - d) <= 1, "delay %ld -> %ld ok=%d score %.2f", d, t.samples, t.ok, t.score);
        }
        const auto t = Combine(record({d, .02, .001, .3, true}, seed++)); CHECK(t.ok && std::labs(t.samples - d) <= 5, "coloured %ld -> %ld", d, t.samples);
    }
    for (int i = 0; i < 20; ++i) { const auto t = Combine(record({400, 0, .01, 0, false}, seed++)); CHECK(!t.ok, "noise accepted: %ld score %.2f", t.samples, t.score); }
    { const auto t = Combine(record({400, 0, 0, 0, false}, 1)); CHECK(!t.ok && t.found == 0, "silence accepted"); }
    { auto a = record({400, .1, .001, 0, false}, 2), b = record({900, .1, .001, 0, false}, 3); a.insert(a.end(), b.begin(), b.end()); CHECK(!Combine(a, .3, 192).ok, "contradicting rounds accepted"); }
    std::printf("%d checks, %d failed\n", checks, fails); return fails != 0;
}
