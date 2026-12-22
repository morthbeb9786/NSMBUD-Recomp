// nn::audio - a software audio renderer.
// The game builds its mixer graph (voices, sub-mixes, a final mix, device sinks) through these calls and asks the renderer to
// update once per audio frame (5 ms).  Everything is mixed here on the CPU, in step with the wall clock, and handed to the sound card
// by audio_out.cpp:  PCM and DSP-ADPCM voices -> linear-interpolated resampling (sample rate x pitch) -> voice volume x per-channel
// mix volumes -> sub-mixes -> final mix -> device sink (6 channels are folded down to stereo).  Effects (reverb, delay, aux) are
// not applied: the dry signal is played.  The audio-frame event still ticks every 5 ms as on the console.
// Set NSMBUD_NOAUDIO=1 to switch the sound card off (the mixer still runs so the game behaves the same).
#include "host.h"
#include <unordered_map>
#include <deque>
#include <vector>
#include <map>
#include <chrono>
#include <cmath>
#include <algorithm>

uint32_t os_make_periodic_event(uint32_t addr, int64_t period_ns);
void audio_out_open();
void audio_out_push(const int16_t* stereo, uint32_t frames);

#define AUD_NOOP(sig)  IMPORT(sig) { }
#define AUD_ZERO(sig)  IMPORT(sig) { RET(c, 0); }
#define AUD_TRUE(sig)  IMPORT(sig) { RET(c, 1); }
#define AUD_THIS(sig)  IMPORT(sig) { /* constructors and destructors return `this` */ }
#define AUD_SIZE(sig, n) IMPORT(sig) { RET(c, (n)); }

// ---- the mixer ----------------------------------------------------------------------------------------
namespace {
constexpr int BLK = 240;          // longest block rendered at once (one audio frame)
constexpr int MAXBUF = 24;        // mix buffers per mix
constexpr int MAXCH = 6;          // channels per voice

struct WaveBuf {
    uint32_t token = 0, buf = 0, size = 0; int32_t start = 0, end = 0; bool loop = false;
    uint32_t ctx = 0, ctxsize = 0;
    bool decoded = false; std::vector<int16_t> pcm;      // DSP-ADPCM is decoded to 16-bit PCM when the buffer first plays
};
struct Voice {
    int rate = 48000, channels = 1, format = 2; float volume = 1.f, pitch = 1.f;
    int play = 1; bool started = false, released = false;
    int16_t coef[16] = {};
    std::deque<WaveBuf> q; std::deque<uint32_t> rel;     // queued buffers / finished buffers waiting to be handed back
    double pos = 0; double played = 0;                   // position inside the front buffer (source samples) / total source samples played
    uint32_t dest = 0; float mv[MAXCH * MAXBUF] = {};
};
struct Mix {
    bool is_final = false; int nbuf = 6; float vol = 1.f; uint32_t dest = 0;
    float mv[MAXBUF * MAXBUF] = {}; std::vector<float> buf;   // mv: [src*MAXBUF + dst] volumes when this sub-mix feeds `dest`
};
struct Sink { uint32_t final_mix = 0; int count = 0; int8_t in[MAXCH] = {}; };

std::unordered_map<uint32_t, Voice> g_voices;
std::unordered_map<uint32_t, Mix> g_mixes;
std::map<uint32_t, Sink> g_sinks;
float g_master = 1.f;
int g_aud_trace = 0;
int64_t g_t0 = 0, g_done = 0; bool g_clock = false;
float g_peak = 0; uint64_t g_pushed = 0; int g_stat_logged = 0; int64_t g_stat_next = 0;

int64_t aud_now_ns() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }

void aud_trace(const char* what, Ctx* c) {
    if (g_aud_trace >= 120) return;
    g_aud_trace++;
    host_log("[audio] %s r0=%08x r1=%08x r2=%08x r3=%08x lr=%08x", what, c->r[0], c->r[1], c->r[2], c->r[3], c->r[14]);
}

// DSP-ADPCM: 8-byte frames of 14 samples; header = predictor index (high nibble) and scale (low nibble)
void decode_adpcm(const Voice& v, WaveBuf& w) {
    w.decoded = true; w.pcm.clear();
    if (!w.buf || !w.size) return;
    uint32_t frames = w.size / 8; w.pcm.resize((size_t)frames * 14);
    int32_t h1 = 0, h2 = 0;
    if (w.ctx && w.ctxsize >= 6) { h1 = (int16_t)RD16(w.ctx + 2); h2 = (int16_t)RD16(w.ctx + 4); }
    const uint8_t* p = g_mem + w.buf; size_t o = 0;
    for (uint32_t f = 0; f < frames; f++, p += 8) {
        int idx = (p[0] >> 4) & 7, scale = p[0] & 15; int64_t c1 = v.coef[idx * 2], c2 = v.coef[idx * 2 + 1];
        for (int i = 0; i < 14; i++) {
            int nib = (p[1 + i / 2] >> ((i & 1) ? 0 : 4)) & 15; if (nib >= 8) nib -= 16;
            int64_t s = ((((int64_t)nib * (1 << scale)) << 11) + 1024 + c1 * h1 + c2 * h2) >> 11;
            if (s > 32767) s = 32767; if (s < -32768) s = -32768;
            w.pcm[o++] = (int16_t)s; h2 = h1; h1 = (int32_t)s;
        }
    }
}
// one source sample (-1..1) of channel ch at absolute sample index idx of the buffer
inline float fetch(const Voice& v, const WaveBuf& w, int ch, int64_t idx) {
    if (idx < 0) return 0.f;
    if (v.format == 6) return (size_t)idx < w.pcm.size() ? w.pcm[(size_t)idx] * (1.f / 32768.f) : 0.f;
    int bytes = v.format == 1 ? 1 : v.format == 3 ? 3 : (v.format == 4 || v.format == 5) ? 4 : 2;
    uint64_t off = ((uint64_t)idx * v.channels + ch) * bytes;
    if (!w.buf || off + bytes > w.size) return 0.f;
    const uint8_t* p = g_mem + w.buf + off;
    switch (v.format) {
        case 1: return (int8_t)p[0] * (1.f / 128.f);
        case 3: { int32_t x = (int32_t)((p[0] << 8) | (p[1] << 16) | ((uint32_t)p[2] << 24)); return x * (1.f / 2147483648.f); }
        case 4: { int32_t x; memcpy(&x, p, 4); return x * (1.f / 2147483648.f); }
        case 5: { float x; memcpy(&x, p, 4); return x; }
        default: { int16_t x; memcpy(&x, p, 2); return x * (1.f / 32768.f); }
    }
}

void mix_voice(Voice& v, int n) {
    if (v.play != 0 || v.released || v.q.empty()) return;
    auto dm = g_mixes.find(v.dest); Mix* dst = dm == g_mixes.end() ? nullptr : &dm->second;
    double step = (double)v.rate / 48000.0 * (double)v.pitch; if (step < 0) step = 0;
    for (int i = 0; i < n; i++) {
        // skip over buffers that have finished (or wrap a looping one)
        for (;;) {
            if (v.q.empty()) return;
            WaveBuf& w = v.q.front(); double len = (double)((int64_t)w.end - (int64_t)w.start);
            if (v.pos < len && len > 0) break;
            if (w.loop && len > 0) { v.pos = std::fmod(v.pos, len); break; }
            v.pos -= (len > 0 ? len : 0); if (v.pos < 0) v.pos = 0;
            v.rel.push_back(w.token); v.q.pop_front();
        }
        WaveBuf& w = v.q.front();
        if (!w.decoded && v.format == 6) decode_adpcm(v, w);
        if (dst) {
            int64_t len = (int64_t)w.end - (int64_t)w.start, i0 = (int64_t)v.pos; float fr = (float)(v.pos - (double)i0);
            int64_t i1 = i0 + 1; if (i1 >= len) i1 = w.loop ? 0 : i0;
            for (int ch = 0; ch < v.channels && ch < MAXCH; ch++) {
                float a = fetch(v, w, ch, (int64_t)w.start + i0), b = fetch(v, w, ch, (int64_t)w.start + i1);
                float s = (a + (b - a) * fr) * v.volume;
                for (int d = 0; d < dst->nbuf; d++) { float g = v.mv[ch * MAXBUF + d]; if (g != 0.f) dst->buf[(size_t)d * BLK + i] += s * g; }
            }
        }
        v.pos += step; v.played += step;
    }
}

void route_submix(Mix& s, int n) {
    auto it = g_mixes.find(s.dest); if (it == g_mixes.end()) return; Mix& d = it->second;
    for (int a = 0; a < s.nbuf; a++) for (int b = 0; b < d.nbuf; b++) {
        float g = s.mv[a * MAXBUF + b] * s.vol; if (g == 0.f) continue;
        const float* x = &s.buf[(size_t)a * BLK]; float* y = &d.buf[(size_t)b * BLK];
        for (int i = 0; i < n; i++) y[i] += x[i] * g;
    }
}

void render_block(int n) {
    for (auto& m : g_mixes) std::fill(m.second.buf.begin(), m.second.buf.end(), 0.f);
    for (auto& v : g_voices) mix_voice(v.second, n);
    // sub-mixes: the ones furthest from the final mix go first so each is complete before it feeds the next
    std::vector<std::pair<int, Mix*>> subs;
    for (auto& m : g_mixes) if (!m.second.is_final) {
        int depth = 0; const Mix* p = &m.second;
        while (p && !p->is_final && depth < 8) { auto it = g_mixes.find(p->dest); p = it == g_mixes.end() ? nullptr : &it->second; depth++; }
        subs.push_back({depth, &m.second});
    }
    std::sort(subs.begin(), subs.end(), [](const std::pair<int, Mix*>& a, const std::pair<int, Mix*>& b) { return a.first > b.first; });
    for (auto& s : subs) route_submix(*s.second, n);
    // device sinks -> stereo
    float L[BLK] = {}, R[BLK] = {};
    auto add = [&](const Mix* fm, int idx, float* out, float g) {
        if (!fm || idx < 0 || idx >= fm->nbuf) return; const float* x = &fm->buf[(size_t)idx * BLK]; for (int i = 0; i < n; i++) out[i] += x[i] * g;
    };
    bool any = false;
    for (auto& sk : g_sinks) {
        auto fi = g_mixes.find(sk.second.final_mix); if (fi == g_mixes.end()) continue; const Mix* fm = &fi->second; const Sink& s = sk.second; any = true;
        if (s.count >= 6) {   // front left, front right, centre, LFE, rear left, rear right
            add(fm, s.in[0], L, 1.f); add(fm, s.in[1], R, 1.f); add(fm, s.in[2], L, 0.707f); add(fm, s.in[2], R, 0.707f);
            add(fm, s.in[4], L, 0.5f); add(fm, s.in[5], R, 0.5f);
        } else if (s.count >= 2) { add(fm, s.in[0], L, 1.f); add(fm, s.in[1], R, 1.f); }
        else if (s.count == 1) { add(fm, s.in[0], L, 1.f); add(fm, s.in[0], R, 1.f); }
    }
    if (!any) for (auto& m : g_mixes) if (m.second.is_final) { add(&m.second, 0, L, 1.f); add(&m.second, 1, R, 1.f); break; }
    int16_t out[BLK * 2];
    for (int i = 0; i < n; i++) {
        float l = L[i] * g_master, r = R[i] * g_master;
        g_peak = std::max(g_peak, std::max(std::fabs(l), std::fabs(r)));
        l = std::max(-1.f, std::min(1.f, l)); r = std::max(-1.f, std::min(1.f, r));
        out[2 * i] = (int16_t)(l * 32767.f); out[2 * i + 1] = (int16_t)(r * 32767.f);
    }
    audio_out_push(out, (uint32_t)n); g_pushed += n;
}

// bring the mixer up to date with the wall clock: 48000 samples per second, in blocks of up to one audio frame
void render_due() {
    int64_t now = aud_now_ns();
    if (!g_clock) { g_clock = true; g_t0 = now; g_done = 0; audio_out_open(); g_stat_next = now + 5000000000ll; return; }
    int64_t want = (now - g_t0) * 48000 / 1000000000ll, due = want - g_done;
    if (due < 120) return;                                      // under 2.5 ms: wait for more
    if (due > 4800) { g_done += due - 960; due = 960; }         // fell far behind (paused, debugger): do not play a burst
    while (due > 0) { int n = (int)std::min<int64_t>(due, BLK); render_block(n); due -= n; g_done += n; }
    if (now >= g_stat_next && g_stat_logged < 24) {
        g_stat_next = now + 5000000000ll; g_stat_logged++;
        int playing = 0; for (auto& v : g_voices) if (v.second.play == 0 && !v.second.q.empty() && !v.second.released) playing++;
        host_log("[audio] %d voices playing of %u, %u mixes, peak level %.3f over the last 5 s, %llu frames mixed", playing, (unsigned)g_voices.size(), (unsigned)g_mixes.size(), g_peak, (unsigned long long)g_pushed);
        g_peak = 0;
    }
}
}  // namespace

// ---- renderer parameter and sizes ---------------------------------------------------------------
// AudioRendererParameter starts with { int sampleRate; int sampleCount; ... }
IMPORT("nn::audio::InitializeAudioRendererParameter(nn::audio::AudioRendererParameter*)") {
    uint32_t p = c->r[0]; memset(HP(p), 0, 0x34);  // struct is 0x34 bytes; the game puts it 8 bytes from its saved registers, so 0x40 trashed r4/r5
    WR32(p + 0, 48000); WR32(p + 4, 240);
}
AUD_TRUE("nn::audio::IsValidAudioRendererParameter(nn::audio::AudioRendererParameter const&)")
AUD_SIZE("nn::audio::GetAudioRendererWorkBufferSize(nn::audio::AudioRendererParameter const&)", 0x400000)
AUD_SIZE("nn::audio::GetAudioRendererConfigWorkBufferSize(nn::audio::AudioRendererParameter const&)", 0x100000)
AUD_SIZE("nn::audio::GetRequiredBufferSizeForPerformanceFrames(nn::audio::AudioRendererParameter const&)", 0x20000)
AUD_SIZE("nn::audio::GetRequiredBufferSizeForAuxSendReturnBuffer(nn::audio::AudioRendererParameter const*, int, int)", 0x20000)
AUD_SIZE("nn::audio::GetRequiredBufferSizeForCircularBufferSink(nn::audio::AudioRendererParameter const*, int, int, nn::audio::SampleFormat)", 0x20000)
AUD_SIZE("nn::audio::GetRequiredBufferSizeForDelay(nn::TimeSpan, int, int)", 0x20000)
AUD_SIZE("nn::audio::GetRequiredBufferSizeForReverb(int, int)", 0x20000)
AUD_NOOP("nn::audio::InitializeAudioRendererConfig(nn::audio::AudioRendererConfig*, nn::audio::AudioRendererParameter const&, void*, unsigned int)")
AUD_NOOP("nn::audio::SetPerformanceFrameBuffer(nn::audio::AudioRendererConfig*, void*, unsigned int)")

// ---- renderer life cycle --------------------------------------------------------------------------
// OpenAudioRenderer(AudioRendererHandle*, SystemEvent*, param const&, workBuffer, size)
IMPORT("nn::audio::OpenAudioRenderer(nn::audio::AudioRendererHandle*, nn::os::SystemEvent*, nn::audio::AudioRendererParameter const&, void*, unsigned int)") {
    uint32_t handle = c->r[0], event = c->r[1], param = c->r[2];
    uint32_t rate = RD32(param), count = RD32(param + 4);
    int64_t period = (rate && count) ? (int64_t)count * 1000000000ll / rate : 5000000ll;
    if (handle) WR32(handle, 0x1);
    if (event) os_make_periodic_event(event, period);
    RET(c, 0);
}
AUD_NOOP("nn::audio::CloseAudioRenderer(nn::audio::AudioRendererHandle)")
AUD_ZERO("nn::audio::StartAudioRenderer(nn::audio::AudioRendererHandle)")
AUD_NOOP("nn::audio::StopAudioRenderer(nn::audio::AudioRendererHandle)")
IMPORT("nn::audio::RequestUpdateAudioRenderer(nn::audio::AudioRendererHandle, nn::audio::AudioRendererConfig const*)") { render_due(); RET(c, 0); }
IMPORT("nn::audio::ExecuteAudioRendererRendering(nn::audio::AudioRendererHandle)") { render_due(); }
IMPORT("nn::audio::SetAudioDeviceOutputVolume(nn::audio::AudioDeviceName const*, float)") { Args a(c); a.u32(); float v = a.f32(); g_master = v < 0 ? 0 : v; }

// ---- memory pools: attach and detach complete at once ---------------------------------------------
static std::unordered_map<uint32_t, int> g_pool_state;   // MemoryPoolType* -> state; 0 = Invalid, 1 = Attached, 2 = Detached (the game waits for 1 after RequestAttach)
AUD_TRUE("nn::audio::AcquireMemoryPool(nn::audio::AudioRendererConfig*, nn::audio::MemoryPoolType*, void*, unsigned int)")
IMPORT("nn::audio::RequestAttachMemoryPool(nn::audio::MemoryPoolType*)") { g_pool_state[c->r[0]] = 1; }
IMPORT("nn::audio::RequestDetachMemoryPool(nn::audio::MemoryPoolType*)") { g_pool_state[c->r[0]] = 2; }
IMPORT("nn::audio::GetMemoryPoolState(nn::audio::MemoryPoolType const*)") { auto it = g_pool_state.find(c->r[0]); RET(c, it == g_pool_state.end() ? 2 : it->second); }
IMPORT("nn::audio::ReleaseMemoryPool(nn::audio::AudioRendererConfig*, nn::audio::MemoryPoolType*)") { g_pool_state.erase(c->r[1]); }

// ---- mixes ----------------------------------------------------------------------------------------
static void make_mix(uint32_t p, int nbuf, bool fin) {
    Mix m; m.is_final = fin; m.nbuf = nbuf < 1 ? 1 : nbuf > MAXBUF ? MAXBUF : nbuf; m.buf.assign((size_t)m.nbuf * BLK, 0.f);
    g_mixes[p] = std::move(m);
}
IMPORT("nn::audio::AcquireFinalMix(nn::audio::AudioRendererConfig*, nn::audio::FinalMixType*, int)") { aud_trace("AcquireFinalMix", c); make_mix(c->r[1], (int)c->r[2], true); RET(c, 1); }
IMPORT("nn::audio::AcquireSubMix(nn::audio::AudioRendererConfig*, nn::audio::SubMixType*, int, int)") { aud_trace("AcquireSubMix", c); make_mix(c->r[1], (int)c->r[3], false); RET(c, 1); }
IMPORT("nn::audio::ReleaseFinalMix(nn::audio::AudioRendererConfig*, nn::audio::FinalMixType*)") { g_mixes.erase(c->r[1]); }
IMPORT("nn::audio::ReleaseSubMix(nn::audio::AudioRendererConfig*, nn::audio::SubMixType*)") { g_mixes.erase(c->r[1]); }
static void sub_dest(Ctx* c) { auto it = g_mixes.find(c->r[1]); if (it != g_mixes.end()) it->second.dest = c->r[2]; }
IMPORT("nn::audio::SetSubMixDestination(nn::audio::AudioRendererConfig*, nn::audio::SubMixType*, nn::audio::FinalMixType*)") { sub_dest(c); }
IMPORT("nn::audio::SetSubMixDestination(nn::audio::AudioRendererConfig*, nn::audio::SubMixType*, nn::audio::SubMixType*)") { sub_dest(c); }
static void sub_mixvol(Ctx* c) {
    Args a(c); uint32_t sub = a.u32(), dest = a.u32(); float vol = a.f32(); int src = a.i32(), dst = a.i32();
    auto it = g_mixes.find(sub); if (it == g_mixes.end()) return;
    if (!it->second.dest) it->second.dest = dest;
    if (src >= 0 && src < MAXBUF && dst >= 0 && dst < MAXBUF) it->second.mv[src * MAXBUF + dst] = vol;
}
IMPORT("nn::audio::SetSubMixMixVolume(nn::audio::SubMixType*, nn::audio::FinalMixType*, float, int, int)") { sub_mixvol(c); }
IMPORT("nn::audio::SetSubMixMixVolume(nn::audio::SubMixType*, nn::audio::SubMixType*, float, int, int)") { sub_mixvol(c); }
IMPORT("nn::audio::SetSubMixVolume(nn::audio::SubMixType*, float)") { Args a(c); uint32_t sub = a.u32(); float v = a.f32(); auto it = g_mixes.find(sub); if (it != g_mixes.end()) it->second.vol = v; }

// ---- voices ---------------------------------------------------------------------------------------
// The game keeps its own list of wave buffers per voice and relies on the renderer to (a) accept each appended buffer (the call
// returns true) and (b) hand it back through GetReleasedWaveBuffer once it has finished playing (or the voice was stopped).
IMPORT("nn::audio::AcquireVoiceSlot(nn::audio::AudioRendererConfig*, nn::audio::VoiceType*, int, int, nn::audio::SampleFormat, int, void const*, unsigned int)") {
    Args a(c); a.u32(); uint32_t voice = a.u32(); int rate = a.i32(), ch = a.i32(); uint32_t fmt = a.u32(); a.i32(); uint32_t param = a.u32(), psize = a.u32();
    Voice v; if (rate > 0) v.rate = rate; v.channels = ch < 1 ? 1 : ch > MAXCH ? MAXCH : ch; v.format = (int)fmt;
    if (fmt == 6 && param && psize >= 32) for (int i = 0; i < 16; i++) v.coef[i] = (int16_t)RD16(param + i * 2);
    if (g_aud_trace < 120) { g_aud_trace++; host_log("[audio] AcquireVoiceSlot voice=%08x rate=%d channels=%d format=%u param=%08x/%u lr=%08x", voice, rate, ch, fmt, param, psize, c->r[14]); }
    g_voices[voice] = std::move(v); RET(c, 1);
}
IMPORT("nn::audio::ReleaseVoiceSlot(nn::audio::AudioRendererConfig*, nn::audio::VoiceType*)") {
    auto it = g_voices.find(c->r[1]); if (it != g_voices.end()) { it->second.released = true; it->second.q.clear(); it->second.rel.clear(); }
}
static void voice_dest(Ctx* c) { auto it = g_voices.find(c->r[1]); if (it != g_voices.end()) it->second.dest = c->r[2]; }
IMPORT("nn::audio::SetVoiceDestination(nn::audio::AudioRendererConfig*, nn::audio::VoiceType*, nn::audio::FinalMixType*)") { voice_dest(c); }
IMPORT("nn::audio::SetVoiceDestination(nn::audio::AudioRendererConfig*, nn::audio::VoiceType*, nn::audio::SubMixType*)") { voice_dest(c); }
static void voice_mixvol(Ctx* c) {
    Args a(c); uint32_t voice = a.u32(), mix = a.u32(); float vol = a.f32(); int src = a.i32(), dst = a.i32();
    auto it = g_voices.find(voice); if (it == g_voices.end()) return;
    if (!it->second.dest) it->second.dest = mix;
    if (src >= 0 && src < MAXCH && dst >= 0 && dst < MAXBUF) it->second.mv[src * MAXBUF + dst] = vol;
}
IMPORT("nn::audio::SetVoiceMixVolume(nn::audio::VoiceType*, nn::audio::FinalMixType*, float, int, int)") { voice_mixvol(c); }
IMPORT("nn::audio::SetVoiceMixVolume(nn::audio::VoiceType*, nn::audio::SubMixType*, float, int, int)") { voice_mixvol(c); }
AUD_NOOP("nn::audio::SetVoiceBiquadFilterParameter(nn::audio::VoiceType*, int, nn::audio::BiquadFilterParameter const&)")
IMPORT("nn::audio::SetVoicePitch(nn::audio::VoiceType*, float)") { Args a(c); uint32_t v = a.u32(); float p = a.f32(); auto it = g_voices.find(v); if (it != g_voices.end()) it->second.pitch = p; }
AUD_NOOP("nn::audio::SetVoicePriority(nn::audio::VoiceType*, int)")
IMPORT("nn::audio::SetVoiceVolume(nn::audio::VoiceType*, float)") { Args a(c); uint32_t v = a.u32(); float p = a.f32(); auto it = g_voices.find(v); if (it != g_voices.end()) it->second.volume = p; }
// WaveBuffer: +0 data, +4 size, +8 start sample, +0xc end sample, +0x10 loop, +0x14 ADPCM context, +0x18 context size.
// The game builds it on its stack, so it is copied here; the pointer itself stays the token handed back by GetReleasedWaveBuffer.
IMPORT("nn::audio::AppendWaveBuffer(nn::audio::VoiceType*, nn::audio::WaveBuffer const*)") {
    uint32_t wb = c->r[1];
    WaveBuf w; w.token = wb; w.buf = RD32(wb); w.size = RD32(wb + 4); w.start = (int32_t)RD32(wb + 8); w.end = (int32_t)RD32(wb + 0xc);
    w.loop = g_mem[wb + 0x10] != 0; w.ctx = RD32(wb + 0x14); w.ctxsize = RD32(wb + 0x18);
    static int logged = 0;
    if (logged < 40) { logged++; host_log("[audio] AppendWaveBuffer voice=%08x data=%08x size=%u samples %d..%d loop=%d ctx=%08x/%u", c->r[0], w.buf, w.size, w.start, w.end, (int)w.loop, w.ctx, w.ctxsize); }
    g_voices[c->r[0]].q.push_back(std::move(w)); RET(c, 1);
}
IMPORT("nn::audio::GetReleasedWaveBuffer(nn::audio::VoiceType*)") {
    render_due();
    auto it = g_voices.find(c->r[0]);
    // A voice whose slot has been released gives every wave buffer it still holds back at once.  The game keeps its own list
    // (head at voice-0x20+0xb8) and only checks that the answer is non-zero, then drops its head: so answer with that head.
    if (it == g_voices.end() || it->second.released) {
        uint32_t h = RD32(c->r[0] - 0x20 + 0xb8);
        RET(c, h); return;
    }
    Voice& v = it->second;
    if (v.rel.empty()) { RET(c, 0); return; }
    uint32_t t = v.rel.front(); v.rel.pop_front(); RET(c, t);
}
IMPORT("nn::audio::SetVoicePlayState(nn::audio::VoiceType*, nn::audio::VoiceType::PlayState)") {
    Voice& v = g_voices[c->r[0]]; v.play = (int)c->r[1];
    if (v.play == 0) v.started = true;
    else if (v.play == 1 && v.started) {      // stopped after playing: every buffer still queued is given back
        for (auto& w : v.q) v.rel.push_back(w.token);
        v.q.clear(); v.pos = 0; v.started = false;
    }
}
IMPORT("nn::audio::GetVoicePlayState(nn::audio::VoiceType const*)") {   // a voice that was just acquired (or released) is Stopped (1)
    auto it = g_voices.find(c->r[0]); RET(c, (it == g_voices.end() || it->second.released) ? 1 : (uint32_t)it->second.play);
}
AUD_TRUE("nn::audio::IsVoiceValid(nn::audio::VoiceType const*)")
AUD_ZERO("nn::audio::IsVoiceDroppedFlagOn(nn::audio::VoiceType const*)")
IMPORT("nn::audio::GetVoicePlayedSampleCount(nn::audio::VoiceType const*)") {
    auto it = g_voices.find(c->r[0]); uint64_t n = it == g_voices.end() ? 0 : (uint64_t)it->second.played;
    c->r[0] = (uint32_t)n; c->r[1] = (uint32_t)(n >> 32);
}
AUD_ZERO("nn::audio::GetVoiceNodeId(nn::audio::VoiceType const*)")
AUD_ZERO("nn::audio::GetSubMixNodeId(nn::audio::SubMixType const*)")
AUD_ZERO("nn::audio::GetSinkNodeId(nn::audio::CircularBufferSinkType const*)")
AUD_ZERO("nn::audio::GetSinkNodeId(nn::audio::DeviceSinkType const*)")

// ---- sinks ------------------------------------------------------------------------------------------
// AddDeviceSink(config, sink, finalMix, int8 const* input channel indices, count, device name)
IMPORT("nn::audio::AddDeviceSink(nn::audio::AudioRendererConfig*, nn::audio::DeviceSinkType*, nn::audio::FinalMixType*, signed char const*, int, char const*)") {
    Args a(c); a.u32(); uint32_t sink = a.u32(), fm = a.u32(), in = a.u32(); int count = a.i32();
    Sink s; s.final_mix = fm; s.count = count < 0 ? 0 : count > MAXCH ? MAXCH : count;
    for (int i = 0; i < s.count && in; i++) s.in[i] = (int8_t)g_mem[in + i];
    host_log("[audio] AddDeviceSink: final mix %08x, %d channels: %d %d %d %d %d %d", fm, count, s.in[0], s.in[1], s.in[2], s.in[3], s.in[4], s.in[5]);
    g_sinks[sink] = s; RET(c, 1);
}
AUD_ZERO("nn::audio::AddCircularBufferSink(nn::audio::AudioRendererConfig*, nn::audio::CircularBufferSinkType*, nn::audio::FinalMixType*, signed char const*, int, void*, unsigned int, nn::audio::SampleFormat)")
AUD_ZERO("nn::audio::ReadCircularBufferSink(nn::audio::CircularBufferSinkType*, void*, unsigned int)")
AUD_NOOP("nn::audio::SetDownMixParameter(nn::audio::DeviceSinkType*, nn::audio::DeviceSinkType::DownMixParameter const*)")
AUD_NOOP("nn::audio::SetDownMixParameterEnabled(nn::audio::DeviceSinkType*, bool)")

// ---- effects: reverb, delay, aux -------------------------------------------------------------------
AUD_ZERO("nn::audio::AddReverb(nn::audio::AudioRendererConfig*, nn::audio::ReverbType*, void*, unsigned int, nn::audio::FinalMixType*, int)")
AUD_ZERO("nn::audio::AddReverb(nn::audio::AudioRendererConfig*, nn::audio::ReverbType*, void*, unsigned int, nn::audio::SubMixType*, int)")
AUD_NOOP("nn::audio::RemoveReverb(nn::audio::AudioRendererConfig*, nn::audio::ReverbType*, nn::audio::FinalMixType*)")
AUD_NOOP("nn::audio::RemoveReverb(nn::audio::AudioRendererConfig*, nn::audio::ReverbType*, nn::audio::SubMixType*)")
AUD_TRUE("nn::audio::IsReverbRemovable(nn::audio::ReverbType const*)")
AUD_NOOP("nn::audio::SetReverbColoration(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbDecayTime(nn::audio::ReverbType*, nn::TimeSpan)")
AUD_NOOP("nn::audio::SetReverbDryGain(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbEarlyGain(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbEarlyMode(nn::audio::ReverbType*, nn::audio::ReverbType::EarlyMode)")
AUD_NOOP("nn::audio::SetReverbEnabled(nn::audio::ReverbType*, bool)")
AUD_NOOP("nn::audio::SetReverbHighFrequencyDecayRatio(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbInputOutput(nn::audio::ReverbType*, signed char const*, signed char const*, int)")
AUD_NOOP("nn::audio::SetReverbLateGain(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbLateMode(nn::audio::ReverbType*, nn::audio::ReverbType::LateMode)")
AUD_NOOP("nn::audio::SetReverbOutGain(nn::audio::ReverbType*, float)")
AUD_NOOP("nn::audio::SetReverbPredelayTime(nn::audio::ReverbType*, nn::TimeSpan)")
AUD_NOOP("nn::audio::SetReverbReverbGain(nn::audio::ReverbType*, float)")
AUD_ZERO("nn::audio::AddDelay(nn::audio::AudioRendererConfig*, nn::audio::DelayType*, void*, unsigned int, nn::audio::FinalMixType*, nn::TimeSpan, int)")
AUD_ZERO("nn::audio::AddDelay(nn::audio::AudioRendererConfig*, nn::audio::DelayType*, void*, unsigned int, nn::audio::SubMixType*, nn::TimeSpan, int)")
AUD_NOOP("nn::audio::RemoveDelay(nn::audio::AudioRendererConfig*, nn::audio::DelayType*, nn::audio::FinalMixType*)")
AUD_NOOP("nn::audio::RemoveDelay(nn::audio::AudioRendererConfig*, nn::audio::DelayType*, nn::audio::SubMixType*)")
AUD_TRUE("nn::audio::IsDelayRemovable(nn::audio::DelayType const*)")
AUD_NOOP("nn::audio::SetDelayChannelSpread(nn::audio::DelayType*, float)")
AUD_NOOP("nn::audio::SetDelayDryGain(nn::audio::DelayType*, float)")
AUD_NOOP("nn::audio::SetDelayEnabled(nn::audio::DelayType*, bool)")
AUD_NOOP("nn::audio::SetDelayFeedbackGain(nn::audio::DelayType*, float)")
AUD_NOOP("nn::audio::SetDelayInGain(nn::audio::DelayType*, float)")
AUD_NOOP("nn::audio::SetDelayInputOutput(nn::audio::DelayType*, signed char const*, signed char const*, int)")
AUD_NOOP("nn::audio::SetDelayLowPassAmount(nn::audio::DelayType*, float)")
AUD_NOOP("nn::audio::SetDelayTime(nn::audio::DelayType*, nn::TimeSpan)")
AUD_ZERO("nn::audio::AddAux(nn::audio::AudioRendererConfig*, nn::audio::AuxType*, nn::audio::FinalMixType*, void*, void*, unsigned int)")
AUD_ZERO("nn::audio::AddAux(nn::audio::AudioRendererConfig*, nn::audio::AuxType*, nn::audio::SubMixType*, void*, void*, unsigned int)")
AUD_NOOP("nn::audio::RemoveAux(nn::audio::AudioRendererConfig*, nn::audio::AuxType*, nn::audio::FinalMixType*)")
AUD_NOOP("nn::audio::RemoveAux(nn::audio::AudioRendererConfig*, nn::audio::AuxType*, nn::audio::SubMixType*)")
AUD_NOOP("nn::audio::SetAuxEnabled(nn::audio::AuxType*, bool)")
AUD_NOOP("nn::audio::SetAuxInputOutput(nn::audio::AuxType*, signed char const*, signed char const*, int)")
AUD_SIZE("nn::audio::GetAuxSampleCount(nn::audio::AuxType const*)", 240)
AUD_SIZE("nn::audio::GetAuxSampleRate(nn::audio::AuxType const*)", 48000)
AUD_ZERO("nn::audio::ReadAuxSendBuffer(nn::audio::AuxType*, int*, int)")
AUD_ZERO("nn::audio::WriteAuxReturnBuffer(nn::audio::AuxType*, int const*, int)")

// ---- performance info: nothing to report -----------------------------------------------------------
AUD_THIS("nn::audio::PerformanceInfo::PerformanceInfo()")
AUD_THIS("nn::audio::PerformanceInfo::~PerformanceInfo()")
AUD_NOOP("nn::audio::PerformanceInfo::SetBuffer(void const*, unsigned int)")
AUD_ZERO("nn::audio::PerformanceInfo::MoveToNextFrame()")
AUD_ZERO("nn::audio::PerformanceInfo::GetTotalProcessingTime()")
IMPORT("nn::audio::PerformanceInfo::GetEntries(int*)") { if (c->r[1]) WR32(c->r[1], 0); RET(c, 0); }
