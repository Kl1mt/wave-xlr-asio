// latency_test.exe - measures the real round trip of the installed Wave XLR ASIO driver.
// Plays chirps on the headphones, records them with the microphone and compares the positions.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shlobj.h>
#include <atomic>
#include <cstdio>
#include <string>
#include <vector>
#include "asio_abi.h"
#include "latency.h"

static const CLSID kDriver = {0xf80a5c59, 0x659e, 0x4a5a, {0x89, 0xd5, 0x02, 0x1f, 0x0d, 0x23, 0x5e, 0x48}};
static const int kRounds = 3, kChirps = 6;
static const float kLevel = 0.2f; // about -14 dBFS

static std::vector<float> g_play, g_rec;
static float* g_in[2]; static float* g_out[2][2];
static long g_B = 0;
static std::atomic<size_t> g_pos{0};
static std::atomic<bool> g_reset{false};

static void bufferSwitch(long i, ASIOBool) {
    const size_t p = g_pos;
    for (long f = 0; f < g_B; ++f) {
        const size_t s = p + (size_t)f;
        const float v = s < g_play.size() ? g_play[s] : 0.f;
        g_out[0][i][f] = g_out[1][i][f] = v;
        if (s < g_rec.size()) g_rec[s] = g_in[i][f];
    }
    g_pos = p + (size_t)g_B;
}
static void rateChanged(ASIOSampleRate) {}
static long message(long sel, long value, void*, double*) {
    if (sel == kAsioSelectorSupported) return value == kAsioResetRequest || value == kAsioLatenciesChanged;
    if (sel == kAsioResetRequest) { g_reset = true; return 1; }
    return sel == kAsioLatenciesChanged ? 1 : 0;
}

static std::wstring AppFile(const wchar_t* name) {
    wchar_t p[MAX_PATH] = L"";
    SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, p);
    return std::wstring(p) + L"\\WaveXLR-ASIO\\" + name;
}
static int finish(int code) { printf("\nPress Enter to close."); getchar(); return code; }
static int fail(IASIO* d, const char* what) {
    char e[128] = ""; if (d) d->getErrorMessage(e);
    printf("\n%s\n%s\n", what, e);
    if (d) d->Release();
    return finish(1);
}

int main() {
    printf("Wave XLR ASIO latency test\n==========================\n\n"
           "1. Close FL Studio (or any DAW) and quit Wave Link.\n"
           "2. Take the headphones OFF your ears and start with the volume low.\n"
           "3. Turn the Wave XLR's own mic monitoring off (monitor mix fully towards PC),\n"
           "   otherwise it can squeal.\n"
           "4. Hold one side of the headphones right against the microphone.\n\n"
           "Press Enter to start. It chirps for about 15 seconds.");
    getchar();

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    IASIO* d = nullptr;
    HRESULT hr = CoCreateInstance(kDriver, nullptr, CLSCTX_INPROC_SERVER, kDriver, (void**)&d); // ASIO: the CLSID is also the IID
    if (FAILED(hr) || !d) { printf("\nThe driver is not installed (0x%08lX). Run install.bat first.\n", (unsigned long)hr); return finish(1); }
    if (d->init(GetDesktopWindow()) != ASIOTrue) return fail(d, "The driver could not find or open the Wave XLR:");
    if (d->getDriverVersion() < 3) return fail(d, "An older driver version is installed. Run install.bat from this folder first.");

    ASIOSampleRate rate = 0; d->getSampleRate(&rate);
    long mn, mx, gran; if (d->getBufferSize(&mn, &mx, &g_B, &gran) != ASE_OK) return fail(d, "No buffer size available:");
    const std::vector<float> chirp = MakeChirp(rate);
    const size_t lead = (size_t)(rate * 0.6), every = (size_t)(rate * 0.6), maxLag = (size_t)(rate * 0.25);
    g_play.assign(lead + every * kChirps + (size_t)(rate * 0.3), 0.f);
    for (int k = 0; k < kChirps; ++k)
        for (size_t i = 0; i < chirp.size(); ++i) g_play[lead + every * (size_t)k + i] = chirp[i] * kLevel;

    std::vector<Match> all;
    long in = 0, out = 0; float peak = 0;
    printf("\nBuffer %ld samples (%.2f ms) at %.0f Hz\n", g_B, g_B * 1000.0 / rate, rate);
    for (int r = 0; r < kRounds; ++r) { // restart each time: the alignment of input and output can differ
        ASIOBufferInfo b[3] = {{ASIOTrue, 0, {nullptr, nullptr}}, {ASIOFalse, 0, {nullptr, nullptr}}, {ASIOFalse, 1, {nullptr, nullptr}}};
        ASIOCallbacks cb = {bufferSwitch, rateChanged, message, nullptr};
        if (d->createBuffers(b, 3, g_B, &cb) != ASE_OK) return fail(d, "The Wave XLR could not be opened:");
        for (int i = 0; i < 2; ++i) { g_in[i] = (float*)b[0].buffers[i]; g_out[0][i] = (float*)b[1].buffers[i]; g_out[1][i] = (float*)b[2].buffers[i]; }
        g_rec.assign(g_play.size(), 0.f); g_pos = 0; g_reset = false;
        if (d->start() != ASE_OK) return fail(d, "The audio stream could not be started:");
        const DWORD t0 = GetTickCount(), limit = (DWORD)(g_play.size() / rate * 1000 * 2 + 3000);
        while (g_pos < g_play.size() && !g_reset && GetTickCount() - t0 < limit) Sleep(20);
        const bool complete = g_pos >= g_play.size();
        d->getLatencies(&in, &out);
        d->stop(); d->disposeBuffers();
        if (!complete) return fail(d, "The audio stream stopped. Is another program using the Wave XLR?");
        std::vector<Match> m;
        for (int k = 0; k < kChirps; ++k) m.push_back(FindChirp(g_rec, lead + every * (size_t)k, chirp, maxLag));
        for (float v : g_rec) peak = std::max(peak, std::fabs(v));
        const RoundTrip one = Combine(m);
        if (one.found) printf("  round %d: %.2f ms (%ld samples), heard %d of %d\n", r + 1, one.samples * 1000.0 / rate, one.samples, one.found, kChirps);
        else printf("  round %d: chirps not heard\n", r + 1);
        all.insert(all.end(), m.begin(), m.end());
    }
    d->Release();

    const RoundTrip t = Combine(all, 0.3, g_B); // rounds may differ by up to one buffer
    if (!t.ok) {
        printf("\nNo reliable result (heard %d of %d, loudest input %.1f dBFS).\n"
               "Turn the headphones up a little, hold them closer to the mic, and try again.\n",
               t.found, kRounds * kChirps, peak > 0 ? 20 * std::log10(peak) : -120.0);
        return finish(1);
    }

    const std::wstring ini = AppFile(L"config.ini");
    const int oldUs = std::max(0, (int)GetPrivateProfileIntW(L"latency", L"ExtraRoundTripUs", -1, ini.c_str()));
    const double ms = t.samples * 1000.0 / rate, told = (in + out) * 1000.0 / rate;
    const int extraUs = std::max(0, (int)std::lround((ms - (told - oldUs / 1000.0)) * 1000.0));
    printf("\nREAL ROUND TRIP: %.2f ms (%ld samples)\n", ms, t.samples);
    printf("The driver currently tells your DAW: %.2f ms (in %ld + out %ld samples)\n", told, in, out);
    if (FILE* f = _wfopen(AppFile(L"latency_test.txt").c_str(), L"a")) {
        SYSTEMTIME st; GetLocalTime(&st);
        fprintf(f, "%04u-%02u-%02u %02u:%02u  buffer=%ld rate=%.0f measured=%ld samples (%.2f ms) spread=%ld heard=%d/%d score=%.2f reported in=%ld out=%ld extra=%d us\n",
                st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, g_B, rate, t.samples, ms, t.spread, t.found, kRounds * kChirps, t.score, in, out, extraUs);
        fclose(f);
    }
    printf("\nSave the measured value, so that your DAW lines up recordings correctly? [y/n] ");
    const int c = getchar(); for (int x = c; x != '\n' && x != EOF;) x = getchar();
    if (c == 'y' || c == 'Y' || c == 'j' || c == 'J') {
        const bool ok = WritePrivateProfileStringW(L"latency", L"ExtraRoundTripUs", std::to_wstring(extraUs).c_str(), ini.c_str()) != 0;
        printf(ok ? "Saved. Restart your DAW to use it.\n" : "Could not write config.ini.\n");
    } else printf("Not saved.\n");
    CoUninitialize();
    return finish(0);
}
