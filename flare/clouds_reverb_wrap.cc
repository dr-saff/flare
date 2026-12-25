// SPDX-License-Identifier: MPL-2.0
// Copyright (C) 2026 the Crescent project
// Implements lib/clouds_reverb.h around the vendored, unmodified Clouds reverb (Emilie Gillet, MIT).
#include "clouds_reverb.h"
#include "plat.h"

#include <new>
#include <cstring>

#include "clouds/dsp/frame.h"
#include "clouds/dsp/fx/reverb.h"

static_assert(sizeof(clouds::Reverb) <= CLOUDS_REVERB_OBJ_BYTES, "CLOUDS_REVERB_OBJ_BYTES: too small");

static inline __attribute__((always_inline)) clouds::Reverb *rv(clouds_reverb_t *r) { return reinterpret_cast<clouds::Reverb *>(r->obj.bytes); }

#if defined(__clang__)
#define CR_MINSIZE __attribute__((minsize, noinline))
#else
#define CR_MINSIZE
#endif

extern "C" void lut_ram_init(void);

extern "C" CR_MINSIZE void clouds_reverb_init(clouds_reverb_t *r)
{
    lut_ram_init();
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

extern "C" PLAT_RAM_CODE __attribute__((noinline, flatten)) void clouds_reverb_process_block(clouds_reverb_t *r, float *l, float *rr, uint32_t n)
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

extern "C" void clouds_reverb_process(clouds_reverb_t *r, float *l, float *rr)
{
    PLAT_FAR(clouds_reverb_process_block)(r, l, rr, 1u);
}
