// Round-trip measurement: a short chirp and a detector that finds it in a recording.
// Platform-independent, tested in tests/latency_test_unit.cpp.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <vector>

// Rising tone, 800 Hz to 6 kHz, faded in and out so that it does not click.
inline std::vector<float> MakeChirp(double rate, double seconds = 0.08) {
    const double pi = 3.14159265358979323846, f0 = 800, f1 = 6000;
    std::vector<float> c((size_t)(rate * seconds));
    for (size_t i = 0; i < c.size(); ++i) {
        const double t = (double)i / rate, x = (double)i / (double)(c.size() - 1);
        c[i] = (float)(std::sin(2 * pi * (f0 * t + (f1 - f0) * t * t / (2 * seconds))) * 0.5 * (1 - std::cos(2 * pi * x)));
    }
    return c;
}

struct Match { long lag = -1; double score = 0; }; // score: 0 = nothing alike, 1 = identical shape

// Looks for the chirp in rec, 0..maxLag samples after position start. Works for any level and polarity.
inline Match FindChirp(const std::vector<float>& rec, size_t start, const std::vector<float>& chirp, size_t maxLag) {
    Match best;
    const size_t n = chirp.size();
    double e = 0, ce = 0;
    for (float v : chirp) ce += (double)v * v;
    if (start + n > rec.size()) return best;
    for (size_t i = 0; i < n; ++i) e += (double)rec[start + i] * rec[start + i];
    for (size_t lag = 0; lag <= maxLag && start + lag + n <= rec.size(); ++lag) {
        const float* r = rec.data() + start + lag;
        double dot = 0;
        for (size_t i = 0; i < n; ++i) dot += (double)r[i] * chirp[i];
        const double s = e > 1e-12 ? std::fabs(dot) / std::sqrt(e * ce) : 0;
        if (s > best.score) { best.score = s; best.lag = (long)lag; }
        if (start + lag + n < rec.size()) e = std::max(0.0, e + (double)r[n] * r[n] - (double)r[0] * r[0]);
    }
    return best;
}

struct RoundTrip { bool ok = false; long samples = 0, spread = 0; int found = 0; double score = 0; };

// Combines several chirps: the median delay, accepted only if most were heard and they agree.
inline RoundTrip Combine(std::vector<Match> m, double minScore = 0.3, long maxSpread = 48) {
    RoundTrip r;
    const size_t total = m.size();
    m.erase(std::remove_if(m.begin(), m.end(), [&](const Match& x) { return x.lag < 0 || x.score < minScore; }), m.end());
    r.found = (int)m.size();
    if (m.empty()) return r;
    std::sort(m.begin(), m.end(), [](const Match& a, const Match& b) { return a.lag < b.lag; });
    r.samples = m[m.size() / 2].lag;
    std::vector<long> d;
    for (auto& x : m) { d.push_back(std::labs(x.lag - r.samples)); r.score += x.score / (double)m.size(); }
    std::sort(d.begin(), d.end());
    r.spread = d[d.size() * 3 / 4 < d.size() ? d.size() * 3 / 4 : d.size() - 1];
    r.ok = m.size() * 3 >= total * 2 && r.spread <= maxSpread;
    return r;
}
