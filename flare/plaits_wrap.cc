// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 the Flare project
// Full 24-engine Mutable Instruments Plaits v1.2 wrapper (MIT) matching Crescent verbatim.
#include "plaits_voice.h"
#include "fastmath.h"

#include <new>
#include <cstring>

#include "stmlib/utils/buffer_allocator.h"
#include "plaits/dsp/engine/engine.h"
#include "plaits/dsp/engine/virtual_analog_engine.h"
#include "plaits/dsp/engine/waveshaping_engine.h"
#include "plaits/dsp/engine/fm_engine.h"
#include "plaits/dsp/engine/grain_engine.h"
#include "plaits/dsp/engine/wavetable_engine.h"
#include "plaits/dsp/engine/string_engine.h"
#include "plaits/dsp/engine/swarm_engine.h"
#include "plaits/dsp/engine/modal_engine.h"
#include "plaits/dsp/engine/additive_engine.h"
#include "plaits/dsp/engine/chord_engine.h"
#include "plaits/dsp/engine/noise_engine.h"
#include "plaits/dsp/engine/particle_engine.h"
#include "plaits/dsp/engine/bass_drum_engine.h"
#include "plaits/dsp/engine/snare_drum_engine.h"
#include "plaits/dsp/engine/hi_hat_engine.h"
#include "plaits/dsp/engine/speech_engine.h"
#include "plaits/dsp/engine2/virtual_analog_vcf_engine.h"
#include "plaits/dsp/engine2/phase_distortion_engine.h"
#include "plaits/dsp/engine2/wave_terrain_engine.h"
#include "plaits/dsp/engine2/string_machine_engine.h"
#include "plaits/dsp/engine2/chiptune_engine.h"
#include "plaits/dsp/engine2/six_op_engine.h"
#include "plaits/resources.h"

using namespace plaits;
using namespace stmlib;

namespace {

// Plaits assumes kCorrectedSampleRate = 47872.34 Hz; compensate for 44100 Hz playback.
const float kTuneOffset = 1.42071f;

// Exact Crescent per-engine makeup gains across all 24 Plaits v1.2 engines.
const float kEngineGain[N_PLAITS_ENGINE] = {
    0.75f,  // PLAITS_VIRTUAL_ANALOG
    0.85f,  // PLAITS_WAVESHAPING
    0.65f,  // PLAITS_FM
    1.12f,  // PLAITS_GRAIN
    0.67f,  // PLAITS_WAVETABLE
    4.50f,  // PLAITS_STRING
    3.00f,  // PLAITS_SWARM
    0.80f,  // PLAITS_MODAL
    0.80f,  // PLAITS_ADDITIVE
    0.80f,  // PLAITS_CHORD
    0.65f,  // PLAITS_NOISE
    1.20f,  // PLAITS_PARTICLE
    3.20f,  // PLAITS_BASS_DRUM
    1.00f,  // PLAITS_SNARE_DRUM
    1.00f,  // PLAITS_HI_HAT
    0.80f,  // PLAITS_SPEECH
    1.80f,  // PLAITS_VIRTUAL_ANALOG_VCF
    0.75f,  // PLAITS_PHASE_DISTORTION
    0.75f,  // PLAITS_WAVE_TERRAIN
    1.35f,  // PLAITS_STRING_MACHINE
    0.65f,  // PLAITS_CHIPTUNE
    1.40f,  // PLAITS_SIX_OP_1
    1.00f,  // PLAITS_SIX_OP_2
    1.00f,  // PLAITS_SIX_OP_3
};

struct Voice {
    BufferAllocator allocator;
    Engine *active;
    int active_type;
    float note, timbre, morph, harmonics;
    int trigger_pending;
    int gate;
    uint32_t arp_samples;
    uint32_t arena_bytes;
};

static const size_t kVoiceHdrBytes = (sizeof(Voice) + 7u) & ~size_t(7u);
static uint32_t g_plaits_arp_step = 2756u; // 44100*60 / (120*8)

static_assert(kVoiceHdrBytes <= 128u, "Voice header unexpectedly large");

static inline uint32_t engine_min_arena(int engine)
{
    if (engine == PLAITS_PARTICLE) return 16640u;
    if (engine == PLAITS_STRING)   return 16000u;
    if (engine == PLAITS_SPEECH)   return 15200u;
    if (engine >= PLAITS_SIX_OP_1 && engine <= PLAITS_SIX_OP_3) return 11520u;
    if (engine == PLAITS_STRING_MACHINE) return 4800u;
    return 1024u;
}

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define PW_MINSIZE __attribute__((minsize))
#else
#define PW_MINSIZE
#endif
#else
#define PW_MINSIZE
#endif

static __attribute__((noinline)) PW_MINSIZE void *alloc_raw(BufferAllocator *alloc, size_t bytes)
{
    size_t words = (bytes + sizeof(uint64_t) - 1u) / sizeof(uint64_t);
    void *mem = alloc->Allocate<uint64_t>(words);
    std::memset(mem, 0, words * sizeof(uint64_t));
    return mem;
}

template <typename T>
static inline Engine *alloc_engine(BufferAllocator *alloc)
{
    return new (alloc_raw(alloc, sizeof(T))) T();
}

static inline float fast_soft_limit(float x)
{
    float ax = x < 0.0f ? -x : x;
    if (ax < 2.5f) return x * (1.0f - ax * (0.32f - 0.032f * ax));
    return (x > 0.0f) ? 1.0f : ((x < 0.0f) ? -1.0f : 0.0f);
}

PW_MINSIZE Engine *construct_engine(Voice *v, int engine)
{
    switch (engine) {
    case PLAITS_WAVESHAPING:        return alloc_engine<WaveshapingEngine>(&v->allocator);
    case PLAITS_FM:                 return alloc_engine<FMEngine>(&v->allocator);
    case PLAITS_GRAIN:              return alloc_engine<GrainEngine>(&v->allocator);
    case PLAITS_WAVETABLE:          return alloc_engine<WavetableEngine>(&v->allocator);
    case PLAITS_STRING:             return alloc_engine<StringEngine>(&v->allocator);
    case PLAITS_SWARM:              return alloc_engine<SwarmEngine>(&v->allocator);
    case PLAITS_MODAL:              return alloc_engine<ModalEngine>(&v->allocator);
    case PLAITS_ADDITIVE:           return alloc_engine<AdditiveEngine>(&v->allocator);
    case PLAITS_CHORD:              return alloc_engine<ChordEngine>(&v->allocator);
    case PLAITS_NOISE:              return alloc_engine<NoiseEngine>(&v->allocator);
    case PLAITS_PARTICLE:           return alloc_engine<ParticleEngine>(&v->allocator);
    case PLAITS_BASS_DRUM:          return alloc_engine<BassDrumEngine>(&v->allocator);
    case PLAITS_SNARE_DRUM:         return alloc_engine<SnareDrumEngine>(&v->allocator);
    case PLAITS_HI_HAT:             return alloc_engine<HiHatEngine>(&v->allocator);
    case PLAITS_SPEECH:             return alloc_engine<SpeechEngine>(&v->allocator);
    case PLAITS_VIRTUAL_ANALOG_VCF: return alloc_engine<VirtualAnalogVCFEngine>(&v->allocator);
    case PLAITS_PHASE_DISTORTION:   return alloc_engine<PhaseDistortionEngine>(&v->allocator);
    case PLAITS_WAVE_TERRAIN:       return alloc_engine<WaveTerrainEngine>(&v->allocator);
    case PLAITS_STRING_MACHINE:     return alloc_engine<StringMachineEngine>(&v->allocator);
    case PLAITS_CHIPTUNE:           return alloc_engine<ChiptuneEngine>(&v->allocator);
    case PLAITS_SIX_OP_1:
    case PLAITS_SIX_OP_2:
    case PLAITS_SIX_OP_3:           return alloc_engine<SixOpEngine>(&v->allocator);
    default:                        return alloc_engine<VirtualAnalogEngine>(&v->allocator);
    }
}

} // namespace

#ifndef PLAT_HOST
extern "C" void *memmove(void *dst, const void *src, size_t n)
{
    unsigned char *d = static_cast<unsigned char *>(dst);
    const unsigned char *s = static_cast<const unsigned char *>(src);
    if (d < s || d >= s + n) {
        while (n--) *d++ = *s++;
    } else if (d > s) {
        d += n;
        s += n;
        while (n--) *--d = *--s;
    }
    return dst;
}
extern "C" PW_MINSIZE float powf(float x, float y) { return fm_powf(x, y); }
#endif

extern "C" PW_MINSIZE void plaits_voice_init(void *storage, uint32_t storage_bytes)
{
    Voice *v = static_cast<Voice *>(storage);
    uint8_t *arena = static_cast<uint8_t *>(storage) + kVoiceHdrBytes;
    uint32_t abytes = storage_bytes > kVoiceHdrBytes ? (storage_bytes - (uint32_t)kVoiceHdrBytes) : 0u;
    std::memset(v, 0, sizeof(Voice));
    v->arena_bytes = abytes;
    v->allocator.Init(arena, abytes);
    v->note = 60.0f;
    v->timbre = v->morph = v->harmonics = 0.5f;
    v->active_type = -1;
    plaits_voice_set_engine(storage, PLAITS_VIRTUAL_ANALOG);
}

extern "C" PW_MINSIZE int plaits_voice_engine_fits(const void *storage, int engine)
{
    if (!storage) return 0;
    const Voice *v = static_cast<const Voice *>(storage);
    return engine_min_arena(engine) <= v->arena_bytes;
}

extern "C" PW_MINSIZE void plaits_voice_set_engine(void *storage, int engine)
{
    Voice *v = static_cast<Voice *>(storage);
    if (engine < 0 || engine >= N_PLAITS_ENGINE)
        engine = PLAITS_VIRTUAL_ANALOG;
    if (engine_min_arena(engine) > v->arena_bytes) {
        if (v->active) return;
        engine = PLAITS_VIRTUAL_ANALOG;
    }
    v->allocator.Free();
    v->active = construct_engine(v, engine);
    v->active_type = engine;
    v->active->Init(&v->allocator);
    v->active->Reset();
    const uint8_t *user_data = 0;
    if (engine >= PLAITS_SIX_OP_1 && engine <= PLAITS_SIX_OP_3)
        user_data = fm_patches_table[engine - PLAITS_SIX_OP_1];
    v->active->LoadUserData(user_data);
}

extern "C" PW_MINSIZE int plaits_voice_get_engine(const void *storage)
{
    return static_cast<const Voice *>(storage)->active_type;
}

extern "C" PW_MINSIZE void plaits_voice_note_on(void *storage, float note)
{
    Voice *v = static_cast<Voice *>(storage);
    v->note = note + kTuneOffset;
    v->gate = 1;
    v->trigger_pending = 1;
    v->arp_samples = 0u;
}

extern "C" PW_MINSIZE void plaits_voice_set_note(void *storage, float note)
{
    static_cast<Voice *>(storage)->note = note + kTuneOffset;
}

extern "C" PW_MINSIZE void plaits_voice_note_off(void *storage)
{
    static_cast<Voice *>(storage)->gate = 0;
}

extern "C" PW_MINSIZE void plaits_voice_set_params(void *storage, float timbre01, float morph01, float harmonics01)
{
    Voice *v = static_cast<Voice *>(storage);
    v->timbre = timbre01;
    v->morph = morph01;
    v->harmonics = harmonics01;
}

extern "C" PW_MINSIZE void plaits_voice_set_tempo(float bpm)
{
    float b = (bpm >= 20.0f && bpm <= 300.0f) ? bpm : 120.0f;
    uint32_t step = (uint32_t)((44100.0f * 60.0f) / (b * 8.0f));
    g_plaits_arp_step = step < 512u ? 512u : step;
}

extern "C" void plaits_voice_render(void *__restrict storage, float *__restrict out, uint32_t n, float aux_mix01)
{
    Voice *__restrict v = static_cast<Voice *>(storage);
    float aux[PLAITS_RENDER_BLOCK];
    bool enveloped = false;
    EngineParameters p;
    if (n > PLAITS_RENDER_BLOCK) n = PLAITS_RENDER_BLOCK;
    p.trigger = (v->trigger_pending ? TRIGGER_RISING_EDGE : TRIGGER_LOW) |
                (v->gate ? TRIGGER_HIGH : TRIGGER_LOW);
    // Auto-clock ChiptuneEngine's arpeggiator on 1/32nd steps locked to master tempo.
    if (v->active_type == PLAITS_CHIPTUNE && !v->trigger_pending) {
        uint32_t step = g_plaits_arp_step;
        v->arp_samples += n;
        if (v->arp_samples >= step) {
            v->arp_samples -= step;
            p.trigger |= TRIGGER_RISING_EDGE;
        }
    }
    p.note = v->note;
    p.timbre = v->timbre;
    p.morph = v->morph;
    p.harmonics = v->harmonics;
    p.accent = 0.8f;
    v->trigger_pending = 0;
    if (!v->active) {
        for (uint32_t i = 0; i < n; i++) out[i] = 0.0f;
        return;
    }
    if (v->active_type >= PLAITS_SIX_OP_1 && v->active_type <= PLAITS_SIX_OP_3 && n > 12u) {
        uint32_t off = 0u;
        while (off < n) {
            uint32_t chunk = n - off;
            if (chunk > 12u) chunk = 12u;
            v->active->Render(p, out + off, aux + off, (size_t)chunk, &enveloped);
            p.trigger &= ~TRIGGER_RISING_EDGE;
            off += chunk;
        }
    } else {
        v->active->Render(p, out, aux, (size_t)n, &enveloped);
    }
    {
        float gain = kEngineGain[v->active_type];
        if (aux_mix01 <= 0.0f) {
            for (uint32_t i = 0; i < n; i++)
                out[i] = fast_soft_limit(out[i] * gain);
        } else {
            float ag = (v->active_type == PLAITS_MODAL) ? (aux_mix01 * 3.5f) : aux_mix01;
            for (uint32_t i = 0; i < n; i++)
                out[i] = fast_soft_limit((out[i] + aux[i] * ag) * gain);
        }
    }
}

static inline float wavshp_tame(float f0, float harmonics, float order)
{
    float f = f0 * harmonics;
    float max_f = 0.5f / order;
    float max_amt = 1.0f - (f - max_f) / (0.5f - max_f);
    if (max_amt < 0.0f) max_amt = 0.0f;
    if (max_amt > 1.0f) max_amt = 1.0f;
    return max_amt * max_amt * max_amt;
}

extern "C" PW_MINSIZE float plaits_wavshp_sample(float phase01, float timbre, float morph, float harm, float aux_mix, float note)
{
    float ph = phase01 - fm_floorf(phase01);
    float f0 = NoteToFrequency(note + kTuneOffset);
    float pw = morph * 0.45f + 0.5f;
    float slope_est = 3.0f + fm_fabsf(morph - 0.5f) * 5.0f;
    float shape_amt = fm_fabsf(harm - 0.5f) * 2.0f;
    float shape_att = wavshp_tame(f0, slope_est, 16.0f);
    float wf_att = wavshp_tame(f0, slope_est * (3.0f + shape_amt * shape_att * 5.0f), 12.0f);
    float tamed_harm = 0.5f + (harm - 0.5f) * shape_att;
    float slope = (ph < pw) ? (2.0f * ph / pw - 1.0f) : (1.0f - 2.0f * (ph - pw) / (1.0f - pw));
    float tri = (ph < 0.5f) ? (4.0f * ph - 1.0f) : (3.0f - 4.0f * ph);
    float shape = tamed_harm * 3.9999f;
    int si = (int)shape;
    float sf = shape - (float)si;
    if (si < 0) si = 0;
    if (si > 3) si = 3;
    const int16_t *t1 = lookup_table_i16_table[si];
    const int16_t *t2 = lookup_table_i16_table[si + 1];
    float ws = 127.0f * slope + 128.0f;
    int wi = ((int)ws) & 255;
    float wf = ws - (float)(int)ws;
    float x = ((float)t1[wi] + ((float)t1[wi + 1] - (float)t1[wi]) * wf) * (1.0f / 32768.0f);
    float y = ((float)t2[wi] + ((float)t2[wi + 1] - (float)t2[wi]) * wf) * (1.0f / 32768.0f);
    float mix = x + (y - x) * sf;
    float wf_gain = 0.03f + 0.46f * timbre * wf_att;
    float idx = mix * wf_gain + 0.5f;
    if (idx < 0.0f) idx = 0.0f;
    if (idx > 0.999f) idx = 0.999f;
    float fi_f = idx * 512.0f;
    int fi = (int)fi_f;
    float ff = fi_f - (float)fi;
    float fold = lut_fold[1 + fi] + (lut_fold[2 + fi] - lut_fold[1 + fi]) * ff;
    if (aux_mix <= 0.005f) return fold;
    float fold2 = -(lut_fold_2[1 + fi] + (lut_fold_2[2 + fi] - lut_fold_2[1 + fi]) * ff);
    float sine = fm_sinf((tri * 0.25f + 0.5f) * FM_TWO_PI);
    float ot = timbre * (2.0f - timbre);
    float aux = sine + (fold2 - sine) * ot * (2.0f - ot);
    return fast_soft_limit((fold + aux * aux_mix) * 0.85f);
}

static inline float wavtbl_read_one(int x, int y, int bank, float ph)
{
    int i = bank * 64 + y * 8 + x;
    int w = (bank == 3) ? ((i * 101) % 192) : i;
    if (w < 0) w = 0;
    if (w >= 192) w = 191;
    const int16_t *tbl = wav_integrated_waves + (size_t)w * 132u;
    float pos = ph * 128.0f;
    int idx = ((int)pos) & 127;
    float f = pos - (float)(int)pos;
    float s0 = (float)(tbl[idx + 1] - tbl[idx]);
    float s1 = (float)(tbl[idx + 2] - tbl[idx + 1]);
    return (s0 + (s1 - s0) * f) * (1.0f / 2600.0f);
}

extern "C" PW_MINSIZE float plaits_wavtbl_sample(float phase01, float bank_k, float row_k, float col_k)
{
    float ph = phase01 - fm_floorf(phase01);
    float z = bank_k * 3.999f;
    int zi = (int)z;
    if (zi < 0) zi = 0;
    if (zi > 3) zi = 3;
    float x = col_k * 6.999f, y = row_k * 6.999f;
    int xi = (int)x, yi = (int)y;
    float xf = x - (float)xi, yf = y - (float)yi;
    if (xi < 0) { xi = 0; xf = 0.0f; } else if (xi > 6) { xi = 6; xf = 1.0f; }
    if (yi < 0) { yi = 0; yf = 0.0f; } else if (yi > 6) { yi = 6; yf = 1.0f; }
    float a = wavtbl_read_one(xi, yi, zi, ph);
    float b = wavtbl_read_one(xi + 1, yi, zi, ph);
    float c = wavtbl_read_one(xi, yi + 1, zi, ph);
    float d = wavtbl_read_one(xi + 1, yi + 1, zi, ph);
    float top = a + (b - a) * xf;
    float bot = c + (d - c) * xf;
    return fast_soft_limit(top + (bot - top) * yf);
}

extern "C" PW_MINSIZE void plaits_sixop_patch_name(int bank012, float harmonics01, char out[12])
{
    int b = bank012 < 0 ? 0 : (bank012 > 2 ? 2 : bank012);
    int idx = (int)(harmonics01 * 1.02f * 32.0f);
    if (idx < 0) idx = 0;
    if (idx > 31) idx = 31;
    const uint8_t *raw = fm_patches_table[b] + (size_t)idx * 128u + 118u;
    int n = 10;
    for (int i = 0; i < 10; i++) {
        uint8_t c = raw[i] & 0x7Fu;
        out[i] = (c >= 32u && c < 127u) ? (char)c : ' ';
    }
    while (n > 0 && out[n - 1] == ' ') n--;
    out[n] = '\0';
}

extern "C" PW_MINSIZE float plaits_fm_ratio(float harmonics01)
{
    float k = harmonics01 < 0.0f ? 0.0f : (harmonics01 > 1.0f ? 1.0f : harmonics01);
    float st = stmlib::Interpolate(lut_fm_frequency_quantizer, k, 128.0f);
    return fm_exp2f(st * (1.0f / 12.0f));
}
