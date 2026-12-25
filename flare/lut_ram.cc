/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project
 *
 * Boot-generated SRAM lookup tables for Mutable Instruments Rings and Clouds.
 * Replaces rings/resources.cc (24,072 B Flash) and clouds/resources.cc (5,124 B Flash) with
 * ~520 B of single-precision generator code (+516 B lut_fm_frequency_quantizer), reclaiming
 * ~24.3 KiB of main app Flash while populating identical tables in .bss SRAM once at boot in
 * <1 ms. Leaves all vendored Mutable Instruments DSP sources unmodified and speeds up lookups
 * (1-cycle SRAM vs SPI Flash XIP). */
#include <math.h>
#include <stdint.h>

namespace rings {

/* Defined non-const so they live in .bss (0 B Flash); callers declare extern const float ...[]
 * via rings/resources.h, which resolves to the exact same Itanium C++ symbol names. */
float lut_sine[5121];
float lut_4_decades[257];
float lut_svf_shift[257];
float lut_stiffness[257];

extern const float lut_fm_frequency_quantizer[129] = {
    -1.200000000e+01f, -1.200000000e+01f, -1.200000000e+01f, -1.184000000e+01f,
    -1.184000000e+01f, -1.184000000e+01f, -1.111000000e+01f, -1.038000000e+01f,
    -9.650000000e+00f, -8.920000000e+00f, -8.190000000e+00f, -7.460000000e+00f,
    -6.730000000e+00f, -6.000000000e+00f, -6.000000000e+00f, -6.000000000e+00f,
    -5.545511612e+00f, -5.091023223e+00f, -4.636534835e+00f, -4.182046446e+00f,
    -4.182046446e+00f, -4.182046446e+00f, -3.659290641e+00f, -3.136534835e+00f,
    -2.613779029e+00f, -2.091023223e+00f, -1.568267417e+00f, -1.045511612e+00f,
    -5.227558058e-01f,  0.000000000e+00f,  0.000000000e+00f,  0.000000000e+00f,
     1.600000000e-01f,  1.600000000e-01f,  1.600000000e-01f,  8.900000000e-01f,
     1.620000000e+00f,  2.350000000e+00f,  3.080000000e+00f,  3.810000000e+00f,
     4.540000000e+00f,  5.270000000e+00f,  6.000000000e+00f,  6.000000000e+00f,
     6.000000000e+00f,  6.454488388e+00f,  6.908976777e+00f,  7.363465165e+00f,
     7.817953554e+00f,  7.817953554e+00f,  7.817953554e+00f,  8.285529931e+00f,
     8.753106309e+00f,  9.220682687e+00f,  9.688259065e+00f,  9.688259065e+00f,
     9.688259065e+00f,  1.026619430e+01f,  1.084412953e+01f,  1.142206477e+01f,
     1.200000000e+01f,  1.200000000e+01f,  1.200000000e+01f,  1.216000000e+01f,
     1.216000000e+01f,  1.216000000e+01f,  1.262977500e+01f,  1.309955001e+01f,
     1.356932501e+01f,  1.403910002e+01f,  1.403910002e+01f,  1.403910002e+01f,
     1.490761987e+01f,  1.577613972e+01f,  1.664465957e+01f,  1.751317942e+01f,
     1.751317942e+01f,  1.751317942e+01f,  1.800000000e+01f,  1.800000000e+01f,
     1.800000000e+01f,  1.850977500e+01f,  1.901955001e+01f,  1.901955001e+01f,
     1.901955001e+01f,  1.981795355e+01f,  1.981795355e+01f,  1.981795355e+01f,
     2.066386428e+01f,  2.150977500e+01f,  2.150977500e+01f,  2.150977500e+01f,
     2.213233125e+01f,  2.275488750e+01f,  2.337744375e+01f,  2.400000000e+01f,
     2.400000000e+01f,  2.400000000e+01f,  2.450977500e+01f,  2.501955001e+01f,
     2.501955001e+01f,  2.501955001e+01f,  2.547403840e+01f,  2.592852679e+01f,
     2.638301517e+01f,  2.683750356e+01f,  2.683750356e+01f,  2.683750356e+01f,
     2.735032035e+01f,  2.786313714e+01f,  2.786313714e+01f,  2.786313714e+01f,
     2.839735285e+01f,  2.893156857e+01f,  2.946578428e+01f,  3.000000000e+01f,
     3.000000000e+01f,  3.000000000e+01f,  3.075000000e+01f,  3.150000000e+01f,
     3.225000000e+01f,  3.300000000e+01f,  3.375000000e+01f,  3.450000000e+01f,
     3.525000000e+01f,  3.600000000e+01f,  3.600000000e+01f,  3.600000000e+01f,
     3.600000000e+01f,
};

const float* lookup_table_table[] = {
    lut_sine,
    lut_4_decades,
    lut_svf_shift,
    lut_stiffness,
    lut_fm_frequency_quantizer,
};

}  // namespace rings

namespace clouds {

float lut_sin[1281];

}  // namespace clouds

extern "C" void lut_ram_init(void)
{
    static uint8_t done = 0u;
    if (done) return;
    done = 1u;

    const float kPi = 3.14159265358979323846f;
    const float kTwoPi = 6.28318530717958647692f;
    const float kLog2Of10 = 3.32192809488736234787f;

    /* rings::lut_sine[0..5120] = sin(2*pi*i/4096) and clouds::lut_sin[0..1280] = sin(2*pi*i/1024) */
    for (int i = 0; i <= 5120; i++) {
        rings::lut_sine[i] = sinf(kTwoPi * (float)i * (1.0f / 4096.0f));
    }
    for (int i = 0; i <= 1280; i++) {
        clouds::lut_sin[i] = rings::lut_sine[i << 2];
    }

    /* rings::lut_4_decades[0..256] = 10^(4 * i / 256)
     * rings::lut_svf_shift[0..256] = 2 * atan(2^(-i/12)) / (2*pi) = atan(2^(-i/12)) / pi
     * rings::lut_stiffness[0..256] = exact 4-segment curve from rings/resources/lookup_tables.py */
    for (int i = 0; i <= 256; i++) {
        float x = (float)i * (1.0f / 256.0f);
        rings::lut_4_decades[i] = exp2f(4.0f * kLog2Of10 * x);
        float inv_ratio = exp2f(-(float)i * (1.0f / 12.0f));
        rings::lut_svf_shift[i] = atanf(inv_ratio) * (1.0f / kPi);

        float g = x;
        if (g < 0.25f) {
            rings::lut_stiffness[i] = -(0.25f - g) * 0.25f;
        } else if (g < 0.3f) {
            rings::lut_stiffness[i] = 0.0f;
        } else if (g < 0.9f) {
            g = (g - 0.3f) * (1.0f / 0.6f);
            rings::lut_stiffness[i] = 0.01f * exp2f(g * 2.005f * kLog2Of10) - 0.01f;
        } else {
            g = (g - 0.9f) * 10.0f;
            g *= g;
            rings::lut_stiffness[i] = 1.5f - cosf(g * kPi) * 0.5f;
        }
    }
    rings::lut_stiffness[255] = 2.0f;
    rings::lut_stiffness[256] = 2.0f;
}
