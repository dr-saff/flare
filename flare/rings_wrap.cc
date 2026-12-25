// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 the Crescent project
// Implements lib/rings_dsp.h around vendored, unmodified Mutable Instruments Rings DSP
// (Emilie Gillet, MIT license, third_party/vendor/mutable-instruments/rings/).
#include "rings_dsp.h"
#include "plaits_voice.h"
#include "fastmath.h"

#include <new>
#include <cstring>

#include "stmlib/dsp/cosine_oscillator.h"
#include "stmlib/dsp/filter.h"
#include "stmlib/dsp/units.h"
#include "rings/dsp/dsp.h"
#include "rings/dsp/resonator.h"
#include "rings/dsp/string.h"
#include "rings/dsp/fm_voice.h"
#include "rings/dsp/plucker.h"

using namespace rings;
using namespace stmlib;

namespace {

// Compensate Rings' hardcoded kSampleRate = 48000 Hz to Crescent's 44100 Hz:
// 12 * log2(48000 / 44100) = +1.46665 semitones.
const float kRingsTuneOffset = 1.46665f;
const uint32_t kVoiceMagic = 0x524E4756u; // "RNGV"
const uint32_t kFxMagic = 0x524E4746u;    // "RNGF"
const int kFxSympathStrings = 6;
const uint32_t kFxChunk = 64u;

static inline float clamp01(float x)
{
    return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x);
}

// Division-free C1 cubic soft-clipper: unity slope at 0, saturates smoothly at +-1.0 for |x| >= 1.5
static inline float fast_soft_limit(float x)
{
    if (x <= -1.5f) return -1.0f;
    if (x >= 1.5f) return 1.0f;
    return x * (1.0f - (4.0f / 27.0f) * x * x);
}

static inline float note_to_rings_freq(float midi_note)
{
    float f = SemitonesToRatio(midi_note + kRingsTuneOffset - 69.0f) * rings::a3;
    if (f < 0.0005f) f = 0.0005f;
    if (f > 0.45f) f = 0.45f;
    return f;
}

static inline float rings_dispersion(float structure)
{
    if (structure < 0.24f) return (structure - 0.24f) * 4.166f;
    if (structure > 0.26f) return (structure - 0.26f) * 1.35135f;
    return 0.0f;
}

// Rings' 6-string sympathetic chord table (adapted from Rings' Bryan Noll chords).
static const float kSympathChords[11][kFxSympathStrings] = {
    { -12.0f,  0.0f,  0.01f, 11.98f, 12.0f, 19.0f }, // OCT
    { -12.0f, -5.0f,  0.0f,   7.0f,  12.0f, 19.0f }, // 5th
    { -12.0f, -5.0f,  0.0f,   5.0f,   7.0f, 17.0f }, // sus4
    { -12.0f, -5.0f,  0.0f,   3.0f,   7.0f, 12.0f }, // min
    { -12.0f, -5.0f,  0.0f,   3.0f,   7.0f, 10.0f }, // m7
    { -12.0f,  0.0f,  3.0f,   7.0f,  10.0f, 14.0f }, // m9
    { -12.0f,  0.0f,  3.0f,   7.0f,  10.0f, 17.0f }, // m11
    { -12.0f,  0.0f,  2.0f,   7.0f,   9.0f, 16.0f }, // 69
    { -12.0f,  0.0f,  4.0f,   7.0f,  11.0f, 14.0f }, // M9
    { -12.0f,  0.0f,  4.0f,   7.0f,  11.0f, 19.0f }, // M7
    { -12.0f,  0.0f,  4.0f,   7.0f,  12.0f, 19.0f }, // Maj
};

static inline float squash_frac(float x)
{
    if (x < 0.5f) {
        x *= 2.0f; x *= x; x *= x; x *= x;
        return x * 0.5f;
    }
    x = 2.0f - 2.0f * x; x *= x; x *= x; x *= x;
    return 1.0f - 0.5f * x;
}

#if defined(__clang__) && defined(__has_attribute)
#if __has_attribute(minsize)
#define RW_MINSIZE __attribute__((minsize))
#else
#define RW_MINSIZE
#endif
#else
#define RW_MINSIZE
#endif

static RW_MINSIZE void compute_sympath_notes(float root_note, float structure, float out_notes[kFxSympathStrings])
{
    float idx_f = clamp01(structure) * 10.0f;
    int idx = (int)idx_f;
    if (idx < 0) idx = 0;
    if (idx >= 10) idx = 9;
    float frac = squash_frac(idx_f - (float)idx);
    for (int i = 0; i < kFxSympathStrings; i++) {
        float a = kSympathChords[idx][i];
        float b = kSympathChords[idx + 1][i];
        out_notes[i] = root_note + a + (b - a) * frac;
    }
}

// ------------------------------------------------------------------ Voice state ---
// Fits inside PLAITS_VOICE_BYTES (18,432 B) per voice — 0 B extra SRAM!
struct RingsVoice {
    uint32_t magic;
    int model;
    float note;
    float structure;
    float brightness;
    float damping;
    float position;
    float vel;
    int trigger_pending;
    float last_note, last_brightness, last_structure;
    float cached_freq, cached_cutoff, cached_sym_freq;

    rings::Plucker plucker;
    stmlib::Svf exc_filter;
    stmlib::DCBlocker dc;
    rings::Resonator res;
    union Body {
        rings::String str;
        rings::FMVoice fm;
        Body() {}
        ~Body() {}
    } body;
};

static_assert(sizeof(RingsVoice) <= PLAITS_VOICE_BYTES, "RingsVoice exceeds PLAITS_VOICE_BYTES");

static RW_MINSIZE void voice_init_model(RingsVoice *v, int model)
{
    if (model < 0 || model >= N_RINGS_MODEL) model = RINGS_MODEL_MODAL;
    v->model = model;
    v->last_note = -1000.0f;
    v->last_brightness = -1.0f;
    v->last_structure = -1.0f;
    v->plucker.Init();
    v->exc_filter.Init();
    v->dc.Init(1.0f - 10.0f / rings::kSampleRate);
    v->res.Init();
    if (model == RINGS_MODEL_MODAL) {
        v->res.set_resolution(24);
    } else if (model == RINGS_MODEL_SYMPATHETIC) {
        v->res.set_resolution(12);
        new (&v->body.str) rings::String();
        v->body.str.Init(false);
    } else if (model == RINGS_MODEL_STRING) {
        new (&v->body.str) rings::String();
        v->body.str.Init(true);
    } else {
        new (&v->body.fm) rings::FMVoice();
        v->body.fm.Init();
    }
}

// --------------------------------------------------------------------- FX state ---
// Fits inside fx_slot_t.mem.grain_buf (96,000 B) — 0 B extra SRAM!
struct RingsFx {
    uint32_t magic;
    int model;
    float last_root_note;
    float last_structure;
    float cached_freq;
    float cached_sym_freq[kFxSympathStrings];
    float cached_str_disp;
    float cached_str_fr;
    float cached_fm_fr;
    stmlib::Svf exc_filter;
    stmlib::DCBlocker dc_in;
    stmlib::DCBlocker dc_l;
    stmlib::DCBlocker dc_r;
    union Models {
        struct {
            rings::Resonator res;
        } modal;
        struct {
            rings::String str[kFxSympathStrings];
            stmlib::CosineOscillator lfo[kFxSympathStrings];
        } sympath;
        struct {
            rings::String str[2];
            stmlib::CosineOscillator lfo[2];
        } str2;
        struct {
            rings::FMVoice fm[2];
        } fm2;
        Models() {}
        ~Models() {}
    } u;
};

static_assert(sizeof(RingsFx) <= 96000u, "RingsFx exceeds fx_slot_t.mem (96,000 B)");

static RW_MINSIZE void fx_init_model(RingsFx *fx, int model)
{
    static const float kLfoHz[kFxSympathStrings] = { 0.5f, 0.4f, 0.35f, 0.23f, 0.211f, 0.171f };
    if (model < 0 || model >= N_RINGS_MODEL) model = RINGS_MODEL_MODAL;
    fx->model = model;
    fx->last_root_note = -1000.0f;
    fx->last_structure = -1.0f;
    fx->exc_filter.Init();
    fx->dc_in.Init(1.0f - 15.0f / rings::kSampleRate);
    fx->dc_l.Init(1.0f - 10.0f / rings::kSampleRate);
    fx->dc_r.Init(1.0f - 10.0f / rings::kSampleRate);

    if (model == RINGS_MODEL_MODAL) {
        new (&fx->u.modal.res) rings::Resonator();
        fx->u.modal.res.Init();
        fx->u.modal.res.set_resolution(24);
    } else if (model == RINGS_MODEL_SYMPATHETIC) {
        for (int i = 0; i < kFxSympathStrings; i++) {
            new (&fx->u.sympath.str[i]) rings::String();
            fx->u.sympath.str[i].Init(false);
            float f_lfo = (float)kFxChunk / rings::kSampleRate * kLfoHz[i];
            fx->u.sympath.lfo[i].Init<COSINE_OSCILLATOR_APPROXIMATE>(f_lfo);
        }
    } else if (model == RINGS_MODEL_STRING) {
        for (int i = 0; i < 2; i++) {
            new (&fx->u.str2.str[i]) rings::String();
            fx->u.str2.str[i].Init(true);
            float f_lfo = (float)kFxChunk / rings::kSampleRate * kLfoHz[i];
            fx->u.str2.lfo[i].Init<COSINE_OSCILLATOR_APPROXIMATE>(f_lfo);
        }
    } else {
        for (int i = 0; i < 2; i++) {
            new (&fx->u.fm2.fm[i]) rings::FMVoice();
            fx->u.fm2.fm[i].Init();
        }
    }
}

}  // namespace

extern "C" void lut_ram_init(void);

extern "C" RW_MINSIZE void rings_voice_init(void *storage, int model)
{
    lut_ram_init();
    RingsVoice *v = static_cast<RingsVoice *>(storage);
    std::memset(v, 0, sizeof(RingsVoice));
    v->magic = kVoiceMagic;
    v->note = 60.0f;
    v->structure = 0.25f;
    v->brightness = 0.60f;
    v->damping = 0.65f;
    v->position = 0.50f;
    v->vel = 1.0f;
    v->trigger_pending = 0;
    voice_init_model(v, model);
}

extern "C" RW_MINSIZE void rings_voice_set_model(void *storage, int model)
{
    RingsVoice *v = static_cast<RingsVoice *>(storage);
    if (model < 0 || model >= N_RINGS_MODEL) model = RINGS_MODEL_MODAL;
    if (v->magic != kVoiceMagic) {
        rings_voice_init(storage, model);
        return;
    }
    if (v->model != model) {
        voice_init_model(v, model);
    }
}

extern "C" RW_MINSIZE void rings_voice_note_on(void *storage, float note, float vel)
{
    RingsVoice *v = static_cast<RingsVoice *>(storage);
    if (v->magic != kVoiceMagic) rings_voice_init(storage, RINGS_MODEL_MODAL);
    v->note = note;
    v->vel = clamp01(vel);
    if (v->vel < 0.1f) v->vel = 0.1f;
    v->trigger_pending = 1;
}

extern "C" RW_MINSIZE void rings_voice_set_note(void *storage, float note)
{
    RingsVoice *v = static_cast<RingsVoice *>(storage);
    if (v->magic == kVoiceMagic) v->note = note;
}

extern "C" RW_MINSIZE void rings_voice_set_params(void *storage, float structure, float brightness,
                                       float damping, float position)
{
    RingsVoice *v = static_cast<RingsVoice *>(storage);
    if (v->magic != kVoiceMagic) return;
    v->structure = clamp01(structure);
    v->brightness = clamp01(brightness);
    v->damping = clamp01(damping);
    v->position = clamp01(position);
}

extern "C" void rings_voice_render(void *__restrict storage, float *__restrict out, uint32_t n)
{
    RingsVoice *__restrict v = static_cast<RingsVoice *>(storage);
    float exc[RINGS_RENDER_BLOCK];
    float main_buf[RINGS_RENDER_BLOCK];
    float aux_buf[RINGS_RENDER_BLOCK];

    if (n > RINGS_RENDER_BLOCK) n = RINGS_RENDER_BLOCK;
    if (v->magic != kVoiceMagic) {
        for (uint32_t i = 0; i < n; i++) out[i] = 0.0f;
        return;
    }

    if (v->note != v->last_note || v->brightness != v->last_brightness || v->structure != v->last_structure) {
        float freq = note_to_rings_freq(v->note);
        float cutoff = freq * SemitonesToRatio((v->brightness - 0.5f) * 36.0f + 24.0f);
        if (cutoff < 0.002f) cutoff = 0.002f;
        if (cutoff > 0.45f) cutoff = 0.45f;
        v->last_note = v->note;
        v->last_brightness = v->brightness;
        v->last_structure = v->structure;
        v->cached_freq = freq;
        v->cached_cutoff = cutoff;
        if (v->model == RINGS_MODEL_SYMPATHETIC) {
            float cnotes[kFxSympathStrings];
            compute_sympath_notes(v->note, v->structure, cnotes);
            v->cached_sym_freq = note_to_rings_freq(cnotes[3]);
        }
    }
    float freq = v->cached_freq;
    float cutoff = v->cached_cutoff;
    float eff_pos = 0.12f + 0.76f * v->position; /* avoid dead bridge nodes at 0% / 100% */

    int trig = v->trigger_pending;
    v->trigger_pending = 0;

    if (v->model == RINGS_MODEL_MODAL) {
        for (uint32_t i = 0; i < n; i++) exc[i] = 0.0f;
        v->exc_filter.set_f_q<FREQUENCY_DIRTY>(cutoff, 1.0f);
        if (trig) {
            float pulse = 0.85f * v->vel * SemitonesToRatio(cutoff * cutoff * 24.0f) / (cutoff + 0.04f);
            exc[0] = pulse > 10.0f ? 10.0f : pulse;
        }
        v->exc_filter.Process<FILTER_MODE_LOW_PASS>(exc, exc, n);
        v->res.set_frequency(freq);
        v->res.set_structure(v->structure);
        v->res.set_brightness(v->brightness * v->brightness);
        v->res.set_damping(v->damping);
        v->res.set_position(eff_pos);
        v->res.Process(exc, main_buf, aux_buf, n);
        for (uint32_t i = 0; i < n; i++)
            out[i] = fast_soft_limit((main_buf[i] + aux_buf[i]) * 3.8f);
    } else if (v->model == RINGS_MODEL_STRING || v->model == RINGS_MODEL_SYMPATHETIC) {
        for (uint32_t i = 0; i < n; i++) {
            main_buf[i] = 0.0f;
            aux_buf[i] = 0.0f;
        }
        if (trig) {
            float pf = cutoff * 6.0f;
            if (pf > 0.49f) pf = 0.49f;
            v->plucker.Trigger(freq, pf, eff_pos);
        }
        v->plucker.Process(exc, n);
        float eg = v->vel * 2.2f;
        for (uint32_t i = 0; i < n; i++) exc[i] *= eg;
        v->dc.Process(exc, n);

        v->body.str.set_frequency(freq);
        v->body.str.set_dispersion(v->model == RINGS_MODEL_STRING ? rings_dispersion(v->structure) : 0.0f);
        v->body.str.set_brightness(v->brightness);
        v->body.str.set_damping(v->damping);
        v->body.str.set_position(eff_pos);
        v->body.str.Process(exc, main_buf, aux_buf, n);

        if (v->model == RINGS_MODEL_SYMPATHETIC) {
            // Couple primary string into sympathetic harmonic modal resonator tuned by STRUCTURE chord table.
            float sym_in[RINGS_RENDER_BLOCK];
            float sym_o[RINGS_RENDER_BLOCK], sym_a[RINGS_RENDER_BLOCK];
            for (uint32_t i = 0; i < n; i++) sym_in[i] = (main_buf[i] - aux_buf[i]) * 0.75f;
            v->res.set_frequency(v->cached_sym_freq);
            v->res.set_structure(0.18f + 0.22f * v->structure);
            v->res.set_brightness(0.45f + 0.45f * v->brightness);
            v->res.set_damping(0.60f + 0.36f * v->damping);
            v->res.set_position(eff_pos);
            v->res.Process(sym_in, sym_o, sym_a, n);
            for (uint32_t i = 0; i < n; i++)
                out[i] = fast_soft_limit((main_buf[i] + aux_buf[i]) * 3.6f + (sym_o[i] + sym_a[i]) * 2.0f);
        } else {
            for (uint32_t i = 0; i < n; i++)
                out[i] = fast_soft_limit((main_buf[i] + aux_buf[i]) * 4.0f);
        }
    } else {
        // RINGS_MODEL_FM
        for (uint32_t i = 0; i < n; i++) exc[i] = 0.0f;
        if (trig) v->body.fm.TriggerInternalEnvelope();
        v->body.fm.set_frequency(freq);
        v->body.fm.set_ratio(v->structure);
        v->body.fm.set_brightness(v->brightness);
        v->body.fm.set_damping(v->damping);
        v->body.fm.set_feedback_amount(v->position);
        v->body.fm.set_position(0.0f);
        v->body.fm.Process(exc, main_buf, aux_buf, n);
        for (uint32_t i = 0; i < n; i++)
            out[i] = fast_soft_limit((main_buf[i] + 0.5f * aux_buf[i]) * 1.1f);
    }
}

extern "C" RW_MINSIZE void rings_fx_init(void *workspace, size_t workspace_bytes, int model)
{
    lut_ram_init();
    if (!workspace || workspace_bytes < sizeof(RingsFx)) return;
    RingsFx *fx = static_cast<RingsFx *>(workspace);
    std::memset(fx, 0, sizeof(RingsFx));
    fx->magic = kFxMagic;
    fx_init_model(fx, model);
}

extern "C" RW_MINSIZE void rings_fx_process_block(void *__restrict workspace, const rings_fx_params_t *__restrict p,
                                       const float *__restrict in, float *__restrict out_l, float *__restrict out_r, uint32_t n)
{
    RingsFx *fx = static_cast<RingsFx *>(workspace);
    int model = p->model < N_RINGS_MODEL ? (int)p->model : RINGS_MODEL_MODAL;
    if (fx->magic != kFxMagic) {
        rings_fx_init(workspace, 96000u, model);
    } else if (fx->model != model) {
        fx_init_model(fx, model);
    }

    float root_note = p->base_note + p->tune_st;
    if (root_note < 12.0f) root_note = 12.0f;
    if (root_note > 108.0f) root_note = 108.0f;
    float structure = clamp01(p->structure);
    float brightness = clamp01(p->brightness);
    float damping = clamp01(p->damping);
    if (root_note != fx->last_root_note || structure != fx->last_structure) {
        fx->last_root_note = root_note;
        fx->last_structure = structure;
        fx->cached_freq = note_to_rings_freq(root_note);
        if (model == RINGS_MODEL_SYMPATHETIC) {
            float cnotes[kFxSympathStrings];
            compute_sympath_notes(root_note, structure, cnotes);
            for (int s = 0; s < kFxSympathStrings; s++)
                fx->cached_sym_freq[s] = note_to_rings_freq(cnotes[s]);
        } else if (model == RINGS_MODEL_STRING) {
            fx->cached_str_disp = rings_dispersion(structure);
            fx->cached_str_fr = note_to_rings_freq(root_note + 0.07f);
        } else if (model == RINGS_MODEL_FM) {
            fx->cached_fm_fr = note_to_rings_freq(root_note + 0.06f);
        }
    }
    float freq = fx->cached_freq;
    const float *sym_freq = fx->cached_sym_freq;
    float str_disp = fx->cached_str_disp;
    float str_fr = fx->cached_str_fr;
    float fm_fr = fx->cached_fm_fr;

    uint32_t off = 0u;
    while (off < n) {
        uint32_t chunk = n - off;
        if (chunk > kFxChunk) chunk = kFxChunk;

        float exc[kFxChunk];
        float *wl = out_l + off;
        float *wr = out_r + off;
        for (uint32_t i = 0; i < chunk; i++)
            exc[i] = fast_soft_limit(in[off + i] * 0.70f);
        fx->dc_in.Process(exc, chunk);

        if (model == RINGS_MODEL_MODAL) {
            fx->u.modal.res.set_frequency(freq);
            fx->u.modal.res.set_structure(structure);
            fx->u.modal.res.set_brightness(brightness * brightness);
            fx->u.modal.res.set_damping(damping);
            fx->u.modal.res.set_position(0.35f + 0.30f * structure);
            fx->u.modal.res.Process(exc, wl, wr, chunk);
            for (uint32_t i = 0; i < chunk; i++) {
                wl[i] = fast_soft_limit(wl[i] * 1.4f);
                wr[i] = fast_soft_limit(wr[i] * 1.4f);
            }
        } else if (model == RINGS_MODEL_SYMPATHETIC) {
            float aux_e[kFxChunk], aux_o[kFxChunk];
            for (uint32_t i = 0; i < chunk; i++) {
                exc[i] *= 0.38f;
                wl[i] = 0.0f;
                wr[i] = 0.0f;
                aux_e[i] = 0.0f;
                aux_o[i] = 0.0f;
            }
            for (int s = 0; s < kFxSympathStrings; s++) {
                float lfo_v = fx->u.sympath.lfo[s].Next();
                float si = (float)s * (1.0f / (float)kFxSympathStrings);
                fx->u.sympath.str[s].set_frequency(sym_freq[s], 0.25f);
                fx->u.sympath.str[s].set_dispersion(0.0f);
                fx->u.sympath.str[s].set_brightness(brightness);
                fx->u.sympath.str[s].set_damping(damping + si * (0.94f - damping) * 0.35f);
                fx->u.sympath.str[s].set_position(0.25f + 0.50f * si + 0.08f * lfo_v);
                /* String::Process accumulates (+=) directly into out and aux */
                if (s & 1) fx->u.sympath.str[s].Process(exc, wr, aux_o, chunk);
                else       fx->u.sympath.str[s].Process(exc, wl, aux_e, chunk);
            }
            for (uint32_t i = 0; i < chunk; i++) {
                float l = wl[i] + 0.5f * aux_e[i] + 0.35f * aux_o[i];
                float r = wr[i] + 0.5f * aux_o[i] + 0.35f * aux_e[i];
                wl[i] = fast_soft_limit(l * 0.85f);
                wr[i] = fast_soft_limit(r * 0.85f);
            }
        } else if (model == RINGS_MODEL_STRING) {
            float sa[kFxChunk];
            for (uint32_t i = 0; i < chunk; i++) {
                exc[i] *= 0.65f;
                wl[i] = 0.0f;
                wr[i] = 0.0f;
            }
            for (int s = 0; s < 2; s++) {
                float *dst = (s == 0) ? wl : wr;
                for (uint32_t i = 0; i < chunk; i++) sa[i] = 0.0f;
                float lfo_v = fx->u.str2.lfo[s].Next();
                fx->u.str2.str[s].set_frequency(s == 0 ? freq : str_fr, 0.35f);
                fx->u.str2.str[s].set_dispersion(str_disp);
                fx->u.str2.str[s].set_brightness(brightness);
                fx->u.str2.str[s].set_damping(damping);
                fx->u.str2.str[s].set_position(0.35f + 0.25f * (float)s + 0.10f * lfo_v);
                fx->u.str2.str[s].Process(exc, dst, sa, chunk);
                for (uint32_t i = 0; i < chunk; i++)
                    dst[i] = fast_soft_limit((dst[i] + 0.6f * sa[i]) * 1.15f);
            }
        } else {
            // RINGS_MODEL_FM
            float sa[kFxChunk];
            for (int s = 0; s < 2; s++) {
                float *dst = (s == 0) ? wl : wr;
                fx->u.fm2.fm[s].set_frequency(s == 0 ? freq : fm_fr);
                fx->u.fm2.fm[s].set_ratio(structure);
                fx->u.fm2.fm[s].set_brightness(brightness);
                fx->u.fm2.fm[s].set_damping(damping);
                fx->u.fm2.fm[s].set_feedback_amount(0.35f + 0.30f * (float)s);
                fx->u.fm2.fm[s].set_position(0.0f);
                fx->u.fm2.fm[s].Process(exc, dst, sa, chunk);
                for (uint32_t i = 0; i < chunk; i++)
                    dst[i] = fast_soft_limit((dst[i] + 0.4f * sa[i]) * 0.90f);
            }
        }

        fx->dc_l.Process(wl, chunk);
        fx->dc_r.Process(wr, chunk);
        off += chunk;
    }
}

extern "C" RW_MINSIZE const float *rings_sine_lut(void)
{
    return rings::lut_sine;
}
