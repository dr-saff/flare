// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 the Flare project
// Curated 7-engine Mutable Instruments Plaits wrapper (MIT) for Flare:
// VA, 2-Op FM, Modal, Noise, Bass Drum, Snare Drum, Hi-Hat.
#include "plaits_voice.h"
#include "fastmath.h"

#include <new>
#include <cstring>

#include "stmlib/utils/buffer_allocator.h"
#include "plaits/dsp/engine/engine.h"
#include "plaits/dsp/engine/virtual_analog_engine.h"
#include "plaits/dsp/engine/fm_engine.h"
#include "plaits/dsp/engine/modal_engine.h"
#include "plaits/dsp/engine/noise_engine.h"
#include "plaits/dsp/engine/bass_drum_engine.h"
#include "plaits/dsp/engine/snare_drum_engine.h"
#include "plaits/dsp/engine/hi_hat_engine.h"
#include "plaits/resources.h"

using namespace plaits;
using namespace stmlib;

namespace {

const float kTuneOffset = 1.42071f;

static inline float engine_gain(int e)
{
    switch (e) {
    case PLAITS_FM:         return 0.65f;
    case PLAITS_MODAL:      return 0.80f;
    case PLAITS_NOISE:      return 0.65f;
    case PLAITS_BASS_DRUM:  return 3.20f;
    case PLAITS_SNARE_DRUM: return 1.00f;
    case PLAITS_HI_HAT:     return 1.00f;
    default:                return 0.75f;
    }
}

struct Voice {
    BufferAllocator allocator;
    Engine *active;
    int active_type;
    float note, timbre, morph, harmonics;
    int trigger_pending;
    int gate;
    uint32_t arena_bytes;
};

static const size_t kVoiceHdrBytes = (sizeof(Voice) + 7u) & ~size_t(7u);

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

static_assert(kVoiceHdrBytes + sizeof(VirtualAnalogEngine) + 512u <= 3072u, "VA engine size");
static_assert(kVoiceHdrBytes + sizeof(FMEngine) + 512u <= 3072u, "FM engine size");
static_assert(kVoiceHdrBytes + sizeof(ModalEngine) + 512u <= 3072u, "Modal engine size");
static_assert(kVoiceHdrBytes + sizeof(NoiseEngine) + 512u <= 3072u, "Noise engine size");
static_assert(kVoiceHdrBytes + sizeof(BassDrumEngine) + 512u <= 3072u, "BD engine size");
static_assert(kVoiceHdrBytes + sizeof(SnareDrumEngine) + 512u <= 3072u, "SD engine size");
static_assert(kVoiceHdrBytes + sizeof(HiHatEngine) + 512u <= 3072u, "HH engine size");

PW_MINSIZE Engine *construct_engine(Voice *v, int engine)
{
    switch (engine) {
    case PLAITS_FM:         return alloc_engine<FMEngine>(&v->allocator);
    case PLAITS_MODAL:      return alloc_engine<ModalEngine>(&v->allocator);
    case PLAITS_NOISE:      return alloc_engine<NoiseEngine>(&v->allocator);
    case PLAITS_BASS_DRUM:  return alloc_engine<BassDrumEngine>(&v->allocator);
    case PLAITS_SNARE_DRUM: return alloc_engine<SnareDrumEngine>(&v->allocator);
    case PLAITS_HI_HAT:     return alloc_engine<HiHatEngine>(&v->allocator);
    default:                return alloc_engine<VirtualAnalogEngine>(&v->allocator);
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
    (void)engine;
    if (!storage) return 0;
    return static_cast<const Voice *>(storage)->arena_bytes >= 1024u;
}

extern "C" PW_MINSIZE void plaits_voice_set_engine(void *storage, int engine)
{
    Voice *v = static_cast<Voice *>(storage);
    v->allocator.Free();
    v->active = construct_engine(v, engine);
    v->active_type = engine;
    v->active->Init(&v->allocator);
    v->active->Reset();
    v->active->LoadUserData(0);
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

extern "C" PW_MINSIZE void plaits_voice_set_tempo(float bpm) { (void)bpm; }

extern "C" void plaits_voice_render(void *__restrict storage, float *__restrict out, uint32_t n, float aux_mix01)
{
    Voice *__restrict v = static_cast<Voice *>(storage);
    float aux[PLAITS_RENDER_BLOCK];
    bool enveloped = false;
    EngineParameters p;
    if (n > PLAITS_RENDER_BLOCK) n = PLAITS_RENDER_BLOCK;
    p.trigger = (v->trigger_pending ? TRIGGER_RISING_EDGE : TRIGGER_LOW) |
                (v->gate ? TRIGGER_HIGH : TRIGGER_LOW);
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
    v->active->Render(p, out, aux, (size_t)n, &enveloped);
    float gain = engine_gain(v->active_type);
    if (aux_mix01 <= 0.0f) {
        for (uint32_t i = 0; i < n; i++)
            out[i] = fast_soft_limit(out[i] * gain);
    } else {
        float ag = (v->active_type == PLAITS_MODAL) ? (aux_mix01 * 3.5f) : aux_mix01;
        for (uint32_t i = 0; i < n; i++)
            out[i] = fast_soft_limit((out[i] + aux[i] * ag) * gain);
    }
}

extern "C" PW_MINSIZE float plaits_fm_ratio(float harmonics01)
{
    float k = harmonics01 < 0.0f ? 0.0f : (harmonics01 > 1.0f ? 1.0f : harmonics01);
    float st = stmlib::Interpolate(lut_fm_frequency_quantizer, k, 128.0f);
    return fm_exp2f(st * (1.0f / 12.0f));
}
