// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 the Crescent project
// Implements lib/clouds_reverb.h around the vendored, unmodified Clouds reverb (Emilie Gillet, MIT).
#include "clouds_reverb.h"

#include <new>
#include <cstring>

#include "clouds/dsp/frame.h"
#include "clouds/dsp/fx/reverb.h"

static_assert(sizeof(clouds::Reverb) <= CLOUDS_REVERB_OBJ_BYTES, "CLOUDS_REVERB_OBJ_BYTES: too small");

static inline clouds::Reverb *rv(clouds_reverb_t *r) { return reinterpret_cast<clouds::Reverb *>(r->obj.bytes); }

#if defined(__clang__)
#define CR_MINSIZE __attribute__((minsize, noinline))
#else
#define CR_MINSIZE
#endif

extern "C" CR_MINSIZE void clouds_reverb_init(clouds_reverb_t *r)
{
    // Reverb has no vtable, and Reverb::Init leaves lp_decay_1_/2_ uninitialized (relying on static
    // zero-init on Clouds). Zero AFTER placement-new so GCC -O2 cannot dead-store-eliminate it and leave
    // leftover grain_buf int16 bits interpreted as NaN/huge floats in lp_decay_1_/2_.
    clouds::Reverb *v = new (r->obj.bytes) clouds::Reverb();
    std::memset(static_cast<void *>(v), 0, sizeof(clouds::Reverb));
    v->Init(r->buf);
    clouds_reverb_set(r, 0.0f, 0.5f, 0.7f, 0.7f, 0.2f);
}

extern "C" CR_MINSIZE void clouds_reverb_set(clouds_reverb_t *r, float amount, float time, float diffusion, float lp,
                                  float input_gain)
{
    clouds::Reverb *v = rv(r);
    v->set_amount(amount);
    v->set_time(time);
    v->set_diffusion(diffusion);
    v->set_lp(lp);
    v->set_input_gain(input_gain);
}

extern "C" void clouds_reverb_process(clouds_reverb_t *r, float *l, float *rr)
{
    clouds::FloatFrame f = {*l, *rr};
    rv(r)->Process(&f, 1);
    *l = f.l;
    *rr = f.r;
}

extern "C" void clouds_reverb_process_block(clouds_reverb_t *r, float *l, float *rr, uint32_t n)
{
    clouds::Reverb *v = rv(r);
    clouds::FloatFrame tmp[64];
    uint32_t off = 0;
    while (off < n) {
        uint32_t chunk = n - off;
        if (chunk > 64u) chunk = 64u;
        for (uint32_t i = 0; i < chunk; ++i) {
            tmp[i].l = l[off + i];
            tmp[i].r = rr[off + i];
        }
        v->Process(tmp, chunk);
        for (uint32_t i = 0; i < chunk; ++i) {
            l[off + i] = tmp[i].l;
            rr[off + i] = tmp[i].r;
        }
        off += chunk;
    }
}

extern "C" void clouds_reverb_process_mix(clouds_reverb_t *__restrict r, float *__restrict l,
                                          float *__restrict rr, uint32_t n,
                                          float lo_c, float width_scale, float mix, float *__restrict rv_lc)
{
    clouds::Reverb *v = rv(r);
    clouds::FloatFrame tmp[64];
    float lc0 = rv_lc[0], lc1 = rv_lc[1];
    float w_same = 0.5f + 0.5f * width_scale;
    float w_cross = 0.5f - 0.5f * width_scale;
    uint32_t off = 0;
    while (off < n) {
        uint32_t chunk = n - off;
        if (chunk > 64u) chunk = 64u;
        for (uint32_t i = 0; i < chunk; ++i) {
            tmp[i].l = l[off + i];
            tmp[i].r = rr[off + i];
        }
        v->Process(tmp, chunk);
        for (uint32_t i = 0; i < chunk; ++i) {
            float wl = tmp[i].l, wr = tmp[i].r;
            lc0 += lo_c * (wl - lc0); wl -= lc0;
            lc1 += lo_c * (wr - lc1); wr -= lc1;
            float sl = wl * w_same + wr * w_cross;
            float sr = wr * w_same + wl * w_cross;
            l[off + i] += (sl - l[off + i]) * mix;
            rr[off + i] += (sr - rr[off + i]) * mix;
        }
        off += chunk;
    }
    rv_lc[0] = lc0;
    rv_lc[1] = lc1;
}
