// Sound card output for the software audio renderer (imports_audio.cpp).
// The renderer mixes on the game's audio thread and pushes 48 kHz, 16-bit stereo frames into a ring buffer here;
// a device thread (Windows: waveOut) drains the ring.  If the ring runs dry the card gets silence, if it grows too long frames are dropped,
// so the game never waits for the sound card.  Set NSMBUD_NOAUDIO=1 to switch the sound off.
#include "host.h"
#include <atomic>
#include <cstring>
#include <cmath>
#include <vector>
#ifdef _WIN32
#include <windows.h>
#include <mmsystem.h>
#endif

namespace {
constexpr uint32_t RING = 1u << 15;                  // frames in the ring (about 680 ms)
constexpr uint32_t PRIME = 1920;                     // after running dry, wait for this many frames (40 ms) before playing again
int16_t g_ring[RING * 2];
std::atomic<uint64_t> g_wr{0}, g_rd{0};
std::atomic<bool> g_opened{false};

// copy `frames` stereo frames out of the ring (silence where it is empty); returns false while re-priming
void ring_read(int16_t* dst, uint32_t frames) {
    static bool primed = false;
    uint64_t wr = g_wr.load(std::memory_order_acquire), rd = g_rd.load(std::memory_order_relaxed);
    uint64_t avail = wr - rd;
    if (!primed) { if (avail >= PRIME) primed = true; }
    uint32_t n = primed ? (uint32_t)(avail < frames ? avail : frames) : 0;
    for (uint32_t i = 0; i < n; i++) { uint32_t k = (uint32_t)((rd + i) & (RING - 1)); dst[2 * i] = g_ring[2 * k]; dst[2 * i + 1] = g_ring[2 * k + 1]; }
    if (n < frames) { memset(dst + 2 * n, 0, (size_t)(frames - n) * 4); if (primed) primed = false; }
    g_rd.store(rd + n, std::memory_order_release);
}
}  // namespace

#ifdef _WIN32
namespace {
constexpr int NBUF = 4;
constexpr uint32_t BUF_FRAMES = 960;                 // 20 ms per device buffer
HWAVEOUT g_h = nullptr; HANDLE g_ev = nullptr; WAVEHDR g_hdr[NBUF]; int16_t g_buf[NBUF][BUF_FRAMES * 2];
DWORD WINAPI device_thread(LPVOID) {
    WAVEFORMATEX f = {}; f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = 2; f.nSamplesPerSec = 48000; f.wBitsPerSample = 16; f.nBlockAlign = 4; f.nAvgBytesPerSec = 48000 * 4;
    g_ev = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    MMRESULT r = waveOutOpen(&g_h, WAVE_MAPPER, &f, (DWORD_PTR)g_ev, 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) { host_log("audio: the sound card could not be opened (waveOut error %u): the game will run without sound", (unsigned)r); return 0; }
    for (int i = 0; i < NBUF; i++) {
        memset(&g_hdr[i], 0, sizeof g_hdr[i]); g_hdr[i].lpData = (LPSTR)g_buf[i]; g_hdr[i].dwBufferLength = BUF_FRAMES * 4;
        waveOutPrepareHeader(g_h, &g_hdr[i], sizeof g_hdr[i]); ring_read(g_buf[i], BUF_FRAMES); waveOutWrite(g_h, &g_hdr[i], sizeof g_hdr[i]);
    }
    host_log("audio: sound card open (48 kHz, 16-bit stereo, %d x %u ms buffers)", NBUF, (unsigned)(BUF_FRAMES * 1000 / 48000));
    for (;;) {
        WaitForSingleObject(g_ev, 50);
        for (int i = 0; i < NBUF; i++) if (g_hdr[i].dwFlags & WHDR_DONE) { ring_read(g_buf[i], BUF_FRAMES); waveOutWrite(g_h, &g_hdr[i], sizeof g_hdr[i]); }
    }
}
}  // namespace
void audio_out_open() {
    if (g_opened.exchange(true)) return;
    const char* off = getenv("NSMBUD_NOAUDIO"); if (off && *off && *off != '0') { host_log("audio: switched off by NSMBUD_NOAUDIO"); return; }
    HANDLE t = CreateThread(nullptr, 0, device_thread, nullptr, 0, nullptr); if (t) { SetThreadPriority(t, THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(t); }
}
#else
void audio_out_open() { g_opened = true; }   // no sound card output on other systems: frames are dropped
#endif

// patch 279: the volume from the Esc menu, 0 to 100 percent.  It follows a curve (percent squared) because the ear hears loudness that way.
static std::atomic<int> g_gain{32768};
void audio_out_set_volume(int percent) {
    if (percent < 0) percent = 0; if (percent > 100) percent = 100;
    g_gain.store((int)((long long)percent * percent * 32768 / 10000));
}

// patch 281: a short camera-shutter click for the F12 screenshot, so people know the picture was taken.  It is made here (no sound file),
// plays on Windows' own sound output (separate from the game's mixing) and follows the volume set in the Esc menu.
#ifdef _WIN32
void audio_screenshot_click() {
    const int gain = g_gain.load(std::memory_order_relaxed);
    if (gain <= 0) return;
    static std::vector<uint8_t> wav; static int made_for = -1;       // the sound is rebuilt only when the volume changed (it must not change while it plays)
    if (made_for != gain || wav.empty()) {
        const uint32_t rate = 44100, n = rate * 120 / 1000;          // 120 ms
        std::vector<int16_t> pcm(n, 0); uint32_t seed = 12345;
        auto burst = [&](uint32_t start_ms, uint32_t len_ms, double tone, double decay, double amp) {
            uint32_t s0 = rate * start_ms / 1000, len = rate * len_ms / 1000;
            for (uint32_t i = 0; i < len && s0 + i < n; i++) {
                seed = seed * 1664525u + 1013904223u; double noise = ((int32_t)(seed >> 8) / 8388608.0) - 1.0;
                double t = (double)i / rate, env = std::exp(-t * decay);
                double v = (0.55 * noise + 0.45 * std::sin(6.283185307 * tone * t)) * env * amp * (gain / 32768.0);
                int s = (int)(v * 20000.0); if (s > 32767) s = 32767; if (s < -32767) s = -32767;
                pcm[s0 + i] = (int16_t)(pcm[s0 + i] + s);
            }
        };
        burst(0, 30, 2100.0, 140.0, 1.0);      // "ka"
        burst(55, 60, 1250.0, 70.0, 0.85);     // "chik"
        uint32_t bytes = n * 2; wav.assign(44 + bytes, 0);
        auto w32 = [&](size_t o, uint32_t v) { memcpy(&wav[o], &v, 4); }; auto w16 = [&](size_t o, uint16_t v) { memcpy(&wav[o], &v, 2); };
        memcpy(&wav[0], "RIFF", 4); w32(4, 36 + bytes); memcpy(&wav[8], "WAVEfmt ", 8); w32(16, 16); w16(20, 1); w16(22, 1); w32(24, rate); w32(28, rate * 2); w16(32, 2); w16(34, 16);
        memcpy(&wav[36], "data", 4); w32(40, bytes); memcpy(&wav[44], pcm.data(), bytes);
        made_for = gain;
    }
    PlaySoundA((LPCSTR)wav.data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
}
#else
void audio_screenshot_click() {}
#endif

// `frames` stereo frames (interleaved L, R) from the mixer
void audio_out_push(const int16_t* stereo, uint32_t frames) {
    if (!g_opened.load()) return;
    uint64_t wr = g_wr.load(std::memory_order_relaxed), rd = g_rd.load(std::memory_order_acquire);
    if (wr - rd + frames > 9600) return;               // more than 200 ms waiting: drop, so the sound never lags behind the picture
    const int gain = g_gain.load(std::memory_order_relaxed);
    for (uint32_t i = 0; i < frames; i++) {
        uint32_t k = (uint32_t)((wr + i) & (RING - 1));
        if (gain == 32768) { g_ring[2 * k] = stereo[2 * i]; g_ring[2 * k + 1] = stereo[2 * i + 1]; }
        else { g_ring[2 * k] = (int16_t)(((int)stereo[2 * i] * gain) >> 15); g_ring[2 * k + 1] = (int16_t)(((int)stereo[2 * i + 1] * gain) >> 15); }
    }
    g_wr.store(wr + frames, std::memory_order_release);
}
