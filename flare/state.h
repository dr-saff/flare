/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once
#include <stdint.h>
#include "fastmath.h"
#ifdef PLAT_HOST
#include <string.h>
#else
#define memset __builtin_memset
#define memcpy __builtin_memcpy
#endif

/* 8 free monophonic voice tracks + FX1 (Send A) + FX2 (Send B) + MASTER = 11 black keys */
enum {
    N_TRACKS    = 8,
    BUS_FX1     = 8,
    BUS_FX2     = 9,
    BUS_MASTER  = 10,
    N_BUS       = 11
};

/* 35 Track Machines (IDs 0..17 preserved for flash pattern compatibility; 18..34 append remaining 17 Plaits v1.2 engines) */
enum {
    MCH_DRYAD = 0,
    MCH_LXR_CYM,
    MCH_LXR_DRUM,
    MCH_LXR_FM,
    MCH_LXR_SNARE,
    MCH_PL_BD,
    MCH_PL_FM,
    MCH_PL_HH,
    MCH_PL_MODAL,
    MCH_PL_NOISE,
    MCH_PL_SD,
    MCH_PL_VA,
    MCH_RAINS,
    MCH_RIFTIA,
    MCH_RINGY,
    MCH_SAMPLE,
    MCH_SWARMZ,
    MCH_TRYAD,
    /* Remaining 17 Plaits v1.2 engines (completing all 24 Crescent Plaity engines) */
    MCH_PL_ADDITIVE,
    MCH_PL_CHIPTUNE,
    MCH_PL_CHORD,
    MCH_PL_GRAIN,
    MCH_PL_PARTICLE,
    MCH_PL_PHDIST,
    MCH_PL_SIXOP1,
    MCH_PL_SIXOP2,
    MCH_PL_SIXOP3,
    MCH_PL_SPEECH,
    MCH_PL_STRMCH,
    MCH_PL_STRING,
    MCH_PL_SWARM,
    MCH_PL_TERRAIN,
    MCH_PL_VAVCF,
    MCH_PL_WAVSHP,
    MCH_PL_WAVTBL,
    N_MCH
};

static const char *const MCH_NAMES[N_MCH] = {
    "DRYADS",
    "LXR CYM",
    "LXR DRUM",
    "LXR FM",
    "LXR SNARE",
    "PL BASS DR",
    "PL FM",
    "PL HI-HAT",
    "PL MODAL",
    "PL NOISE",
    "PL SNARE",
    "PL VIRT AN",
    "RAINS",
    "RIFTIA",
    "RINGY",
    "SAMPLE",
    "SWARMZ",
    "TRYADS",
    "PL ADDITIVE",
    "PL CHIPTUNE",
    "PL CHORD",
    "PL GRAIN",
    "PL PARTICLE",
    "PL PH DIST",
    "PL SIX-OP 1",
    "PL SIX-OP 2",
    "PL SIX-OP 3",
    "PL SPEECH",
    "PL STR MCH",
    "PL STRING",
    "PL SWARM",
    "PL TERRAIN",
    "PL VA VCF",
    "PL WAVSHP",
    "PL WAVTBL",
};

/* SAMPLE machine playback / granular modes (Crescent 1161fc9 parity: PLAY / SCAN / CLOUD / HIT) */
enum {
    SMODE_PLAY = 0,
    SMODE_SCAN,
    SMODE_CLOUD,
    SMODE_HIT,
    N_SMODE
};

static const char *const SMODE_NAMES[N_SMODE] = {
    "PLAY", "SCAN", "CLOUD", "HIT"
};

/* Grouped top-level EDIT oscillator families on PRESET (strictly alphabetical, matching Crescent) */
enum {
    OSCFAM_DRYAD = 0,
    OSCFAM_LXR,
    OSCFAM_PLAITY,
    OSCFAM_RAINS,
    OSCFAM_RIFTIA,
    OSCFAM_RINGY,
    OSCFAM_SAMPLE,
    OSCFAM_SWARMZ,
    OSCFAM_TRYAD,
    N_OSCFAM
};

static const char *const OSCFAM_NAMES[N_OSCFAM] = {
    "DRYADS", "LXR", "PLAITY", "RAINS", "RIFTIA", "RINGY", "SAMPLE", "SWARMZ", "TRYADS"
};

/* Secondary menus picked via ALGORITHM when family is LXR or PLAITY (strictly alphabetical, matching Crescent) */
enum { N_LXR_SUB = 4, N_PL_SUB = 24 };
static const uint8_t LXR_SUB_MCH[N_LXR_SUB] = {
    MCH_LXR_CYM, MCH_LXR_DRUM, MCH_LXR_FM, MCH_LXR_SNARE
};
static const char *const LXR_SUB_NAMES[N_LXR_SUB] = {
    "CYMBAL", "DRUM", "FM", "SNARE"
};
static const char *const LXR_SUB_SHORT[N_LXR_SUB] = {
    "CYM", "DRUM", "FM", "SNR"
};

static const uint8_t PL_SUB_MCH[N_PL_SUB] = {
    MCH_PL_ADDITIVE, MCH_PL_BD,       MCH_PL_CHIPTUNE, MCH_PL_CHORD,
    MCH_PL_FM,       MCH_PL_GRAIN,    MCH_PL_HH,       MCH_PL_MODAL,
    MCH_PL_NOISE,    MCH_PL_PARTICLE, MCH_PL_PHDIST,   MCH_PL_SIXOP1,
    MCH_PL_SIXOP2,   MCH_PL_SIXOP3,   MCH_PL_SD,       MCH_PL_SPEECH,
    MCH_PL_STRMCH,   MCH_PL_STRING,   MCH_PL_SWARM,    MCH_PL_TERRAIN,
    MCH_PL_VAVCF,    MCH_PL_VA,       MCH_PL_WAVSHP,   MCH_PL_WAVTBL
};
static const char *const PL_SUB_NAMES[N_PL_SUB] = {
    "ADDITIVE", "BASS DR",  "CHIPTUNE", "CHORD",
    "FM",       "GRAIN",    "HI-HAT",   "MODAL",
    "NOISE",    "PARTICLE", "PH DIST",  "SIX-OP 1",
    "SIX-OP 2", "SIX-OP 3", "SNARE",    "SPEECH",
    "STR MCH",  "STRING",   "SWARM",    "TERRAIN",
    "VA VCF",   "VIRT AN",  "WAVSHP",   "WAVTBL"
};
static const char *const PL_SUB_SHORT[N_PL_SUB] = {
    "ADD",  "BD",   "CHP",  "CHD",
    "FM",   "GRN",  "HH",   "MDL",
    "NOIS", "PRT",  "PHD",  "6OP1",
    "6OP2", "6OP3", "SD",   "SPC",
    "SMCH", "STR",  "SWM",  "TER",
    "VCF",  "VA",   "WSH",  "WTB"
};

static inline int mch_is_plaits(uint8_t mch)
{
    return (mch >= MCH_PL_BD && mch <= MCH_PL_VA) ||
           (mch >= MCH_PL_ADDITIVE && mch <= MCH_PL_WAVTBL);
}

static inline int mch_plaits_sub_idx(uint8_t mch)
{
    int i;
    for (i = 0; i < N_PL_SUB; i++) {
        if (PL_SUB_MCH[i] == mch) return i;
    }
    return 0;
}

/* Map MCH_PL_* to exact PLAITS_* enum (0..23 in lib/plaits_voice.h & Crescent FMT[24][3]) */
static inline int mch_to_plaits_eng(uint8_t mch)
{
    switch (mch) {
    case MCH_PL_VA:       return 0;  /* PLAITS_VIRTUAL_ANALOG */
    case MCH_PL_WAVSHP:   return 1;  /* PLAITS_WAVESHAPING */
    case MCH_PL_FM:       return 2;  /* PLAITS_FM */
    case MCH_PL_GRAIN:    return 3;  /* PLAITS_GRAIN */
    case MCH_PL_WAVTBL:   return 4;  /* PLAITS_WAVETABLE */
    case MCH_PL_STRING:   return 5;  /* PLAITS_STRING */
    case MCH_PL_SWARM:    return 6;  /* PLAITS_SWARM */
    case MCH_PL_MODAL:    return 7;  /* PLAITS_MODAL */
    case MCH_PL_ADDITIVE: return 8;  /* PLAITS_ADDITIVE */
    case MCH_PL_CHORD:    return 9;  /* PLAITS_CHORD */
    case MCH_PL_NOISE:    return 10; /* PLAITS_NOISE */
    case MCH_PL_PARTICLE: return 11; /* PLAITS_PARTICLE */
    case MCH_PL_BD:       return 12; /* PLAITS_BASS_DRUM */
    case MCH_PL_SD:       return 13; /* PLAITS_SNARE_DRUM */
    case MCH_PL_HH:       return 14; /* PLAITS_HI_HAT */
    case MCH_PL_SPEECH:   return 15; /* PLAITS_SPEECH */
    case MCH_PL_VAVCF:    return 16; /* PLAITS_VIRTUAL_ANALOG_VCF */
    case MCH_PL_PHDIST:   return 17; /* PLAITS_PHASE_DISTORTION */
    case MCH_PL_TERRAIN:  return 18; /* PLAITS_WAVE_TERRAIN */
    case MCH_PL_STRMCH:   return 19; /* PLAITS_STRING_MACHINE */
    case MCH_PL_CHIPTUNE: return 20; /* PLAITS_CHIPTUNE */
    case MCH_PL_SIXOP1:   return 21; /* PLAITS_SIX_OP_1 */
    case MCH_PL_SIXOP2:   return 22; /* PLAITS_SIX_OP_2 */
    case MCH_PL_SIXOP3:   return 23; /* PLAITS_SIX_OP_3 */
    default:              return 0;
    }
}

static inline uint8_t osc_family_of(uint8_t mch)
{
    if (mch == MCH_DRYAD) return OSCFAM_DRYAD;
    if (mch >= MCH_LXR_CYM && mch <= MCH_LXR_SNARE) return OSCFAM_LXR;
    if (mch_is_plaits(mch)) return OSCFAM_PLAITY;
    if (mch == MCH_RAINS) return OSCFAM_RAINS;
    if (mch == MCH_RIFTIA) return OSCFAM_RIFTIA;
    if (mch == MCH_RINGY) return OSCFAM_RINGY;
    if (mch == MCH_SAMPLE) return OSCFAM_SAMPLE;
    if (mch == MCH_SWARMZ) return OSCFAM_SWARMZ;
    return OSCFAM_TRYAD;
}

static const char *const MCH_SHORT[N_MCH] = {
    "DR", "CY", "BD", "FM", "SD",
    "PB", "PF", "PH", "PM", "NS", "PS", "VA",
    "RN", "RF", "RG", "SM", "SW", "TR",
    "AD", "CP", "CH", "GR", "PT", "PD", "61", "62", "63",
    "SP", "SM", "ST", "SW", "TR", "VC", "WS", "WT"
};

static const char *const MCH_K_LABELS[N_MCH][4] = {
    /* DRYAD       */ { "COUPLE", "DRIVE",  "RATIO",  "FILTER" },
    /* LXR CYM     */ { "RATIO1", "RATIO2", "METAL",  "SHIM"   },
    /* LXR DRUM    */ { "SWEEP",  "FM AMT", "FM RAT", "CLICK"  },
    /* LXR FM      */ { "RATIO",  "INDEX",  "SWEEP",  "SNAP"   },
    /* LXR SNARE   */ { "SNAP",   "TONE",   "BODY",   "WIRE"   },
    /* PL BD       */ { "BRIGHT", "DECAY",  "ATTACK", "SYNTH"  },
    /* PL FM       */ { "INDEX",  "FDBK",   "RATIO",  "SUB"    },
    /* PL HH       */ { "HPF",    "DECAY",  "NOISE",  "RING"   },
    /* PL MODAL    */ { "BRIGHT", "DECAY",  "MATRL",  "MALLET" },
    /* PL NOISE    */ { "CLOCK",  "RESO",   "FILTER", "BANDS"  },
    /* PL SD       */ { "TONE",   "DECAY",  "SNAP",   "SYNTH"  },
    /* PL VA       */ { "WAVE 1", "WAVE 2", "DETUNE", "RAW"    },
    /* RAINS       */ { "TONE",   "PITCH",  "SCATR",  "FLOW"   },
    /* RIFTIA      */ { "CENTR",  "SHAPE",  "TUNING", "DETUNE" },
    /* RINGY       */ { "STRUCT", "BRIGHT", "DAMP",   "POS"    },
    /* SAMPLE      */ { "TUNE",   "START",  "DECAY",  "SHIM"   },
    /* SWARMZ      */ { "SHAPE",  "SPREAD", "TUNING", "XMOD"   },
    /* TRYAD       */ { "COUPLE", "DRIVE",  "RATIO",  "FILTER" },
    /* PL ADDITIVE */ { "CENTR",  "TILT",   "BUMPS",  "ORGAN"  },
    /* PL CHIPTUNE */ { "ARP",    "WAVE",   "CHORD",  "BASS"   },
    /* PL CHORD    */ { "INVERT", "VOICE",  "CHORD",  "BASS"   },
    /* PL GRAIN    */ { "FORMNT", "WIDTH",  "RATIO",  "VOSIM"  },
    /* PL PARTICLE */ { "DENS",   "FILTER", "SPREAD", "DRY"    },
    /* PL PH DIST  */ { "DEPTH",  "ASYM",   "RATIO",  "SINE"   },
    /* PL SIX-OP 1 */ { "BRIGHT", "ENV",    "PATCH",  "DRIVE"  },
    /* PL SIX-OP 2 */ { "BRIGHT", "ENV",    "PATCH",  "DRIVE"  },
    /* PL SIX-OP 3 */ { "BRIGHT", "ENV",    "PATCH",  "DRIVE"  },
    /* PL SPEECH   */ { "VOICE",  "WORD",   "BANK",   "RAW"    },
    /* PL STR MCH  */ { "FILTER", "REGIST", "CHORD",  "CHORUS" },
    /* PL STRING   */ { "BRIGHT", "DECAY",  "INHARM", "PLUCK"  },
    /* PL SWARM    */ { "RATE",   "SHAPE",  "SPREAD", "GRAINS" },
    /* PL TERRAIN  */ { "PATH",   "OFFSET", "MAP",    "FOLD"   },
    /* PL VA VCF   */ { "CUTOFF", "WAVE",   "RESO",   "HPF"    },
    /* PL WAVSHP   */ { "FOLD",   "ASYM",   "SHAPE",  "SINE"   },
    /* PL WAVTBL   */ { "ROW",    "COL",    "BANK",   "LO-FI"  },
};

/* 18 Riftia / Swarmz tuning world short names (matches Crescent 1:1) */
static const char *const RIFTIA_TUNING_NAMES[18] = {
    "12-TET", "JUST",   "PYTHAG", "MEANTN", "MINOR",  "FIFTHS",
    "WHOLE",  "DIMIN",  "CHROM",  "J.CHRM", "GOURD",  "PELOG",
    "SLENDRO", "OASIS",  "BOHLEN", "CHLADNI", "PRIME",  "GOLDEN"
};

/* Per-track / per-step Note Length values (TRIG = one-shot drum, 1/8..64 = steps, INF = latched) */
enum { NLEN_TRIG = 0, N_NLEN = 17 };
static const char *const NLEN_NAMES[N_NLEN] = {
    "TRIG", "1/8", "1/4", "1/2", "3/4", "1", "1.5", "2",
    "3",    "4",   "6",   "8",   "12",  "16","32",  "64", "INF"
};
static const float NLEN_STEPS[N_NLEN] = {
    0.0f, 0.125f, 0.25f, 0.5f, 0.75f, 1.0f, 1.5f, 2.0f,
    3.0f, 4.0f,   6.0f,  8.0f, 12.0f, 16.0f,32.0f,64.0f,-1.0f
};

/* Per-track Amp Envelope modes (alphabetical) */
enum { EMODE_AD = 0, EMODE_AHD, EMODE_GATE, N_EMODE };
static const char *const EMODE_NAMES[N_EMODE] = { "AD", "AHD", "GATE" };

/* Per-track filter types (alphabetical, exact Crescent lib/filter_multi.h 6 modes!) */
enum { FLT_BP12 = 0, FLT_COMB, FLT_HP12, FLT_LP12, FLT_LP24, FLT_NOTCH, N_FLT };
static const char *const FLT_NAMES[N_FLT] = { "BP 12", "COMB", "HP 12", "LP 12", "LP 24", "NOTCH" };
static inline int flt_is_bipolar_reso(uint8_t ft) { return ft == FLT_COMB || ft == FLT_NOTCH; }

/* Per-track Insert FX (Crescent BARK: 7 distortion/shaper modes + BYPASS, alphabetical) */
enum {
    BARK_BYPASS = 0,
    BARK_CRUSH,
    BARK_DRYAD,
    BARK_FOLD,
    BARK_FUZZ,
    BARK_HARD,
    BARK_SCURVE,
    BARK_SHRED,
    BARK_TRI,
    BARK_TUBE,
    N_BARK
};
static const char *const BARK_NAMES[N_BARK] = {
    "BYPASS", "CRUSH", "DRYAD", "FOLD", "FUZZ", "HARD", "S-CURVE", "SHRED", "TRI", "TUBE"
};

/* LFO shapes (exact Crescent 5-shape alphabetical menu: ASR, SQUARE, STEPS, TRIANGLE, WARBLY) */
enum { LW_ASR = 0, LW_SQR, LW_STEPS, LW_TRI, LW_WARBLY, N_LW };
static const char *const LW_NAMES[N_LW] = { "ASR", "SQUARE", "STEPS", "TRIANGLE", "WARBLY" };

/* LFO trigger / reset modes (exact Crescent 5 modes, alphabetical & grouped FREE* -> NOTE*) */
enum { LMODE_FREE = 0, LMODE_FREE_LEG, LMODE_FREE_RST, LMODE_NOTE, LMODE_NOTE_LEG, N_LMODE };
static const char *const LMODE_NAMES[N_LMODE] = { "FREE", "FREE LEG", "FREE RST", "NOTE", "NOTE LEG" };

static inline int lfo_is_oneshot(uint8_t m) { return m == LMODE_NOTE || m == LMODE_NOTE_LEG; }
static inline int lfo_is_legato_mode(uint8_t m) { return m == LMODE_NOTE_LEG || m == LMODE_FREE_LEG; }

/* Exact Crescent TRIANGLE / SQUARE 16 tempo-synced divisions (slow -> fast) */
#define N_LFOSYNC 16
static const char *const LFO_SYNC_NAMES[N_LFOSYNC] = {
    "8 BAR", "4 BAR", "2 BAR", "1 BAR", "1/2D", "1/2", "1/4D", "1/4",
    "1/8D", "1/4T", "1/8", "1/16D", "1/8T", "1/16", "1/16T", "1/32"
};
static const float LFO_SYNC_QN[N_LFOSYNC] = {
    32.0f, 16.0f, 8.0f, 4.0f, 3.0f, 2.0f, 1.5f, 1.0f,
    0.75f, 2.0f / 3.0f, 0.5f, 0.375f, 1.0f / 3.0f, 0.25f, 1.0f / 6.0f, 0.125f
};

/* Exact Crescent STEPS 7 tempo-synced divisions */
#define N_LFODIV 7
static const char *const LFODIV_NAMES[N_LFODIV] = { "1/16", "1/8", "1/4", "1/2", "1 BAR", "2 BAR", "4 BAR" };
static const float LFODIV_QN[N_LFODIV] = { 0.25f, 0.5f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f };

/* Exact Crescent WARBLY hybrid K1 RATE knob (<0.495 synced 4 BAR..1/64, >=0.495 free 15ms..8.0s) */
#define MOD_SYNC_N 14
static const char *const MOD_SYNC_NAMES[MOD_SYNC_N] = {
    "1/64", "1/32", "1/16T", "1/16", "1/8T", "1/16D", "1/8",
    "1/4T", "1/8D", "1/4", "1/2", "1 BAR", "2 BAR", "4 BAR"
};
static const float MOD_SYNC_QN[MOD_SYNC_N] = {
    0.0625f, 0.125f, 1.0f / 6.0f, 0.25f, 1.0f / 3.0f, 0.375f, 0.5f,
    2.0f / 3.0f, 0.75f, 1.0f, 2.0f, 4.0f, 8.0f, 16.0f
};
static inline int fl_mod_hybrid_sync_idx(float k01)
{
    float u = k01 * (1.0f / 0.49f);
    if (u < 0.0f) u = 0.0f; else if (u > 1.0f) u = 1.0f;
    int i = (int)((1.0f - u) * (float)(MOD_SYNC_N - 1) + 0.5f);
    return i < 0 ? 0 : (i >= MOD_SYNC_N ? MOD_SYNC_N - 1 : i);
}
static inline float fl_mod_hybrid_period_s(float k01, float bpm)
{
    if (bpm < 20.0f) bpm = 120.0f;
    if (k01 < 0.495f) return MOD_SYNC_QN[fl_mod_hybrid_sync_idx(k01)] * (60.0f / bpm);
    float u = (k01 - 0.50f) * 2.0f;
    if (u < 0.0f) u = 0.0f; else if (u > 1.0f) u = 1.0f;
    return 0.015f * fm_exp2f(u * 9.058894f);
}
static inline float fl_lfo_asr_time_s(uint8_t v, int allow_zero)
{
    if (allow_zero && v == 0u) return 0.0f;
    float u = (float)v * 0.01f;
    if (u < 0.0f) u = 0.0f; else if (u > 1.0f) u = 1.0f;
    return 0.010f * fm_exp2f(u * 8.643856f); /* 10 ms .. 4.00 s */
}
static inline float fl_lfo_fade_time_s(float f_bipolar)
{
    float a = f_bipolar < 0.0f ? -f_bipolar : f_bipolar;
    return 0.010f * fm_exp2f(a * 8.643856f); /* 10 ms .. 4.00 s */
}
static inline float fl_lfo_pitch_depth_st(float d01)
{
    /* Exact Crescent fine cents around 0 (5c, 12c, 25c, 50c, 1st .. 12st .. 24st) */
    static const float K[6] = { 0.0f, 0.05f, 0.12f, 0.25f, 0.50f, 1.00f };
    float d = d01 < 0.0f ? 0.0f : (d01 > 1.0f ? 1.0f : d01);
    if (d <= 0.05f) {
        float u = d * 100.0f; /* 1% clicks 0..5 -> 0..1.00 st */
        int idx = (int)u;
        if (idx >= 5) return 1.0f;
        return K[idx] + (K[idx + 1] - K[idx]) * (u - (float)idx);
    }
    if (d <= 0.50f) return 1.0f + (d - 0.05f) * (11.0f / 0.45f);
    return 12.0f + (d - 0.50f) * 24.0f;
}

/* LFO destinations (strictly alphabetical after NONE, mirroring Crescent's full GROUP PARAM matrix) */
enum {
    LD_NONE = 0,
    LD_BARK_BIAS,
    LD_BARK_DRV,
    LD_BARK_LVL,
    LD_BARK_RM,
    LD_BARK_TONE,
    LD_ENV_ATK,
    LD_ENV_CRV,
    LD_ENV_DEC,
    LD_ENV_HOLD,
    LD_FLT_CUT,
    LD_FLT_DEC,
    LD_FLT_ENV,
    LD_FLT_GLD,
    LD_FLT_KEY,
    LD_FLT_RES,
    LD_FX1_K1,
    LD_FX1_K2,
    LD_FX1_K3,
    LD_FX1_K4,
    LD_FX1_KA,
    LD_FX1_RET,
    LD_FX2_DEC,
    LD_FX2_DIF,
    LD_FX2_HI,
    LD_FX2_LO,
    LD_FX2_RET,
    LD_FX2_WID,
    LD_MIX_LVL,
    LD_MIX_PAN,
    LD_MIX_SA,
    LD_MIX_SB,
    LD_MST_DRV,
    LD_MST_MIX,
    LD_MST_THR,
    LD_OSC_K1,
    LD_OSC_K2,
    LD_OSC_K3,
    LD_OSC_K4,
    LD_OSC_KA,
    LD_OSC_PITCH,
    N_LDEST
};
static const char *const LDEST_NAMES[N_LDEST] = {
    "NONE",
    "BARK BIAS", "BARK DRV", "BARK LVL", "BARK RM", "BARK TONE",
    "ENV ATK", "ENV CRV", "ENV DEC", "ENV HOLD",
    "FLT CUT", "FLT DEC", "FLT ENV", "FLT GLD", "FLT KEY", "FLT RES",
    "FX1 K1", "FX1 K2", "FX1 K3", "FX1 K4", "FX1 KA", "FX1 RET",
    "FX2 DEC", "FX2 DIF", "FX2 HI", "FX2 LO", "FX2 RET", "FX2 WID",
    "MIX LVL", "MIX PAN", "MIX SA", "MIX SB",
    "MST DRV", "MST MIX", "MST THR",
    "OSC K1", "OSC K2", "OSC K3", "OSC K4", "OSC KA", "OSC PITCH"
};
static inline int ldest_is_bus(uint8_t d)
{
    return (d >= LD_FX1_K1 && d <= LD_FX2_WID) || (d >= LD_MST_DRV && d <= LD_MST_THR);
}

/* Sequencer modes (strictly alphabetical; foundation for EUCLID / STEP / TURING) */
enum { SEQM_EUCLID = 0, SEQM_STEP, N_SEQM };
static const char *const SEQM_NAMES[N_SEQM] = { "EUCLID", "STEP" };

/* FX1 Send Bus A algorithms (alphabetical) */
enum {
    FXA_BEADY = 0,
    FXA_CLOUDY,
    FXA_PING_PONG,
    FXA_SAP,
    FXA_TAPE_DLY,
    FXA_TRYAD,
    N_FXA
};
static const char *const FXA_NAMES[N_FXA] = {
    "BEADY", "CLOUDY", "PING PONG", "SAP", "TAPE DLY", "TRYAD"
};

/* FX1 sub-modes (strictly alphabetical, exact Crescent sets) */
enum { BEADY_QUAL_COLD = 0, BEADY_QUAL_SCORCH, BEADY_QUAL_SUNNY, BEADY_QUAL_TAPE, N_BEADY_QUAL };
static const char *const BEADY_QUAL_NAMES[N_BEADY_QUAL] = { "COLD", "SCORCH", "SUNNY", "TAPE" };

enum { CLD_SUB_GRAN = 0, CLD_SUB_LOOP, CLD_SUB_STRETCH, N_CLD_SUB };
static const char *const CLD_SUB_NAMES[N_CLD_SUB] = { "GRANULAR", "LOOP", "STRETCH" };

enum { SAP_SUB_BURL = 0, SAP_SUB_CONE, SAP_SUB_LATEX, SAP_SUB_SLICE, SAP_SUB_WOUND, N_SAP_SUB };
static const char *const SAP_SUB_NAMES[N_SAP_SUB] = { "BURL", "CONE", "LATEX", "SLICE", "WOUND" };
enum { SAP_LATEX = 0, SAP_WOUND, SAP_CONE, SAP_SLICE, SAP_BURL }; /* lib/fx_sap.h DSP mode IDs */

/* FX2 Send Bus B (Reverb) modes (alphabetical) */
enum { FXB_DARK = 0, FXB_HALL, FXB_PLATE, FXB_ROOM, N_FXB };
static const char *const FXB_NAMES[N_FXB] = { "DARK", "HALL", "PLATE", "ROOM" };

/* Master bus drive curves & sidechain sources (alphabetical after OFF) */
enum { MDRV_HARD = 0, MDRV_TAPE, MDRV_TUBE, MDRV_WARM, N_MDRV };
static const char *const MDRV_NAMES[N_MDRV] = { "HARD", "TAPE", "TUBE", "WARM" };

enum { SC_OFF = 0, SC_HPF, SC_T1, SC_T1_T2, SC_T2, N_SC };
static const char *const SC_NAMES[N_SC] = { "OFF", "HPF", "T1", "T1+T2", "T2" };

/* Analog Rytm black-key modes (cycled by tapping HOME while on HOME) */
enum { KMODE_PLAY = 0, KMODE_SEL, KMODE_MUTE, N_KMODE };
static const char *const KMODE_NAMES[N_KMODE] = { "PLAY", "SEL", "MUTE" };

/* P-Lock parameter IDs (stored in sparse plock_t pool) */
enum {
    PL_NONE = 0,
    PL_TUNE,        /* int8_t -24..+24 */
    PL_K1,          /* 0..100 */
    PL_K2,
    PL_K3,
    PL_K4,
    PL_SUB,         /* sample / sub-engine index */
    PL_CUTOFF,      /* 0..100 */
    PL_RESO,        /* 0..100 */
    PL_DECAY,       /* 0..100 */
    PL_DRIVE,       /* 0..100 (Bark K1) */
    PL_LEVEL,       /* 0..100 */
    PL_PAN,         /* -50..+50 */
    PL_SEND_A,      /* 0..100 */
    PL_SEND_B,      /* 0..100 */
    PL_LFO_RATE,    /* 0..100 */
    PL_LFO_DEPTH,   /* -100..+100 */
    PL_FLT_ENV,     /* 0..100 (bipolar around 50) */
    PL_FLT_DEC,     /* 0..100 */
    PL_ATK,         /* 0..100 */
    PL_HOLD,        /* 0..100 */
    PL_BARK_LVL,    /* 0..100 */
    PL_BARK_BIAS,   /* 0..100 */
    PL_BARK_TONE,   /* 0..100 */
    PL_BARK_RM,     /* 0..100 */
    PL_NOTE_LEN,    /* 0..N_NLEN-1 (TRIG, 1/8..64 steps, INF) */
    PL_GLIDE,       /* 0..100 (portamento time, OFF / 5ms..1.50s) */
    PL_FX1_K1,      /* FX1 bus locks (lane BUS_FX1) */
    PL_FX1_K2,
    PL_FX1_K3,
    PL_FX1_K4,
    PL_FX2_K1,      /* FX2 bus locks (lane BUS_FX2) */
    PL_FX2_K2,
    PL_FX2_K3,
    PL_FX2_K4,
    PL_MST_DRIVE,   /* Master bus locks (lane BUS_MASTER) */
    PL_MST_THRESH,
    PL_MST_REL,
    PL_MST_MIX,
    N_PL
};

/* Trig condition codes (6-bit packed across step_t.cond_micro[3:0] + SF_COND_HI0/HI1;
 * IDs 0..13 kept verbatim for 100% backward compatibility with saved flash patterns, while
 * COND_UI_ORDER[] steps cleanly through 100%..10%, 1:2..2:2, 1:3..3:3, ..., 1:8..8:8, FILL, !FILL!) */
enum {
    COND_100 = 0,
    COND_90, COND_75, COND_50, COND_25, COND_10,
    COND_1_2, COND_2_2,
    COND_1_4, COND_2_4, COND_3_4, COND_4_4,
    COND_FILL, COND_NFILL,
    COND_1_3, COND_2_3, COND_3_3,
    COND_1_5, COND_2_5, COND_3_5, COND_4_5, COND_5_5,
    COND_1_6, COND_2_6, COND_3_6, COND_4_6, COND_5_6, COND_6_6,
    COND_1_7, COND_2_7, COND_3_7, COND_4_7, COND_5_7, COND_6_7, COND_7_7,
    COND_1_8, COND_2_8, COND_3_8, COND_4_8, COND_5_8, COND_6_8, COND_7_8, COND_8_8,
    N_COND
};
static const char *const COND_NAMES[N_COND] = {
    "100%", "90%", "75%", "50%", "25%", "10%",
    "1:2", "2:2",
    "1:4", "2:4", "3:4", "4:4",
    "FILL", "!FILL",
    "1:3", "2:3", "3:3",
    "1:5", "2:5", "3:5", "4:5", "5:5",
    "1:6", "2:6", "3:6", "4:6", "5:6", "6:6",
    "1:7", "2:7", "3:7", "4:7", "5:7", "6:7", "7:7",
    "1:8", "2:8", "3:8", "4:8", "5:8", "6:8", "7:8", "8:8"
};
/* Clean musical UI order for the PROB dial on the ARP/TRIG screen */
static const uint8_t COND_UI_ORDER[N_COND] = {
    COND_100, COND_90, COND_75, COND_50, COND_25, COND_10,
    COND_1_2, COND_2_2,
    COND_1_3, COND_2_3, COND_3_3,
    COND_1_4, COND_2_4, COND_3_4, COND_4_4,
    COND_1_5, COND_2_5, COND_3_5, COND_4_5, COND_5_5,
    COND_1_6, COND_2_6, COND_3_6, COND_4_6, COND_5_6, COND_6_6,
    COND_1_7, COND_2_7, COND_3_7, COND_4_7, COND_5_7, COND_6_7, COND_7_7,
    COND_1_8, COND_2_8, COND_3_8, COND_4_8, COND_5_8, COND_6_8, COND_7_8, COND_8_8,
    COND_FILL, COND_NFILL
};
/* A:B lookup tables (B > 0 means trigger when (bar_cnt % B) == (A - 1)) */
static const uint8_t COND_AB_A[N_COND] = {
    0, 0, 0, 0, 0, 0,
    1, 2,
    1, 2, 3, 4,
    0, 0,
    1, 2, 3,
    1, 2, 3, 4, 5,
    1, 2, 3, 4, 5, 6,
    1, 2, 3, 4, 5, 6, 7,
    1, 2, 3, 4, 5, 6, 7, 8
};
static const uint8_t COND_AB_B[N_COND] = {
    0, 0, 0, 0, 0, 0,
    2, 2,
    4, 4, 4, 4,
    0, 0,
    3, 3, 3,
    5, 5, 5, 5, 5,
    6, 6, 6, 6, 6, 6,
    7, 7, 7, 7, 7, 7, 7,
    8, 8, 8, 8, 8, 8, 8, 8
};

/* Musical per-step microtiming offsets (0..14, 7 = on-grid 0): exact 32nd/triplet/64th/humanize step fractions! */
#define N_MICRO 15
static const float MICRO_FRAC[N_MICRO] = {
    -0.5000f, -0.3750f, -(1.0f / 3.0f), -0.2500f, -(1.0f / 6.0f), -0.1250f, -0.0625f,
     0.0000f,
     0.0625f,  0.1250f,  (1.0f / 6.0f),  0.2500f,  (1.0f / 3.0f),  0.3750f,  0.5000f
};
static const char *const MICRO_NAMES[N_MICRO] = {
    "-1/2", "-3/8", "-1/3", "-1/4", "-1/6", "-1/8", "-1/16",
    "0",
    "+1/16", "+1/8", "+1/6", "+1/4", "+1/3", "+3/8", "+1/2"
};

/* Clock divider scale (per track) */
enum { DIV_1_4 = 0, DIV_1_2, DIV_1_1, DIV_2_1, N_DIV };
static const char *const DIV_NAMES[N_DIV] = { "1/4x", "1/2x", "1x", "2x" };

/* Step flags */
#define SF_TRIG         0x01u
#define SF_TRIGLESS     0x02u
#define SF_ACCENT       0x04u
#define SF_COND_HI0     0x08u  /* bit 4 of 6-bit COND_* */
#define SF_RETRIG_SHIFT 4u
#define SF_RETRIG_MASK  0x30u  /* 0=1x, 1=2x, 2=3x, 3=4x */
#define SF_PLOCK        0x40u  /* O(1) hint: step has >= 1 active P-lock in pat->locks[] */
#define SF_COND_HI1     0x80u  /* bit 5 of 6-bit COND_* */
#define SF_COND_HI_MASK (SF_COND_HI0 | SF_COND_HI1)

typedef struct {
    uint8_t flags;       /* SF_* (includes high 2 bits of COND_* in SF_COND_HI0/HI1) */
    int8_t  note;        /* MIDI note 0..127 (0 = use track default note) */
    uint8_t vel;         /* 1..127 */
    uint8_t cond_micro;  /* low 4b = COND_*[3:0], high 4b = signed microtiming (-7..+7, biased +7) */
} step_t;

static inline uint8_t step_get_cond(const step_t *st)
{
    uint8_t c = (uint8_t)((st->cond_micro & 0x0Fu) |
                          ((st->flags & SF_COND_HI0) ? 0x10u : 0u) |
                          ((st->flags & SF_COND_HI1) ? 0x20u : 0u));
    return c < (uint8_t)N_COND ? c : (uint8_t)COND_100;
}

static inline void step_set_cond(step_t *st, uint8_t cond)
{
    if (cond >= (uint8_t)N_COND) cond = (uint8_t)COND_100;
    st->cond_micro = (uint8_t)((st->cond_micro & 0xF0u) | (cond & 0x0Fu));
    st->flags = (uint8_t)((st->flags & ~SF_COND_HI_MASK) |
                          ((cond & 0x10u) ? SF_COND_HI0 : 0u) |
                          ((cond & 0x20u) ? SF_COND_HI1 : 0u));
}

static inline int cond_to_ui_pos(uint8_t cond)
{
    int i;
    for (i = 0; i < N_COND; i++) if (COND_UI_ORDER[i] == cond) return i;
    return 0;
}

#define MAX_STEPS   128u
#define MAX_PLOCKS  1024u
#define PL_EMPTY    0xFFFFu

typedef struct {
    uint16_t key;        /* (lane << 7) | step, or PL_EMPTY */
    uint8_t  param;      /* PL_* */
    int8_t   val;        /* locked value */
} plock_t;

typedef struct {
    uint8_t machine;     /* MCH_* */
    uint8_t sub;         /* sample index / sub-model (0..15) */
    int8_t  tune;        /* -24..+24 semitones */
    uint8_t base_note;   /* default MIDI note (e.g. 36 for kick, 60 for ride) */
    uint8_t k[4];        /* 0..100 machine params */
    /* Per-track AMP Envelope (ENV screen) */
    uint8_t env_mode;    /* EMODE_* */
    uint8_t atk;         /* 0..100 */
    uint8_t hold;        /* 0..100 */
    uint8_t decay;       /* 0..100 */
    uint8_t env_curve;   /* 0..100 (0=EXP, 50=LIN, 100=LOG) */
    uint8_t choke;       /* 0=OFF, 1=G1, 2=G2 */
    /* Per-track Filter (SEL screen) */
    uint8_t flt_type;    /* FLT_* */
    uint8_t cutoff;      /* 0..100 */
    uint8_t reso;        /* 0..100 */
    uint8_t flt_env;     /* 0..100 (bipolar around 50) */
    uint8_t flt_dec;     /* 0..100 */
    uint8_t flt_keytrk;  /* 0..100 */
    /* Per-track Insert FX: Crescent BARK (FX screen) */
    uint8_t bark_mode;   /* BARK_* */
    uint8_t drive;       /* 0..100 (Bark K1 DRIVE / RATE) */
    uint8_t bark_level;  /* 0..100 (Bark K2 LEVEL) */
    uint8_t bark_bias;   /* 0..100 (Bark K3 BIAS / FOLD / BITS) */
    uint8_t bark_tone;   /* 0..100 (Bark K4 TONE, 50=flat) */
    uint8_t bark_rm_mix; /* 0..100 (ALGO Ring Mod mix) */
    uint8_t bark_rm_freq;/* 0..100 (Bark P2 RM frequency) */
    uint8_t bark_rm_wave;/* 0..100 (Bark P2 RM wave) */
    uint8_t bark_flags;  /* bit0: Pre-Filter, bit1: RM Post-Dist */
    /* Per-track Crescent LFO (ASR, SQUARE, STEPS, TRIANGLE, WARBLY) */
    uint8_t lfo_wave;       /* LW_* */
    uint8_t lfo_dest;       /* LD_* */
    uint8_t lfo_rate;       /* 0..100 (TRI/SQR Hz or sync div, WARBLY hybrid, STEPS div) */
    int8_t  lfo_depth;      /* -100..+100 (WARBLY: 0..100 SPREAD) */
    uint8_t lfo_mode;       /* LMODE_* (5 Crescent modes) */
    uint8_t lfo_sync;       /* 0=HZ, 1=SYNC (TRI/SQR) */
    int8_t  lfo_fade;       /* -100..+100 (0=OFF, +=FADE IN, -=FADE OUT) */
    uint8_t lfo_asr_a;      /* 0..100 -> 10ms..4.0s */
    uint8_t lfo_asr_s;      /* 0..100 -> 0ms..4.0s */
    uint8_t lfo_asr_r;      /* 0..100 -> 10ms..4.0s */
    uint8_t lfo_mb_len;     /* WARBLY length 1..64 */
    uint8_t lfo_mb_dv;      /* WARBLY Deja Vu 0..100 (46..54 = LOCK) */
    uint8_t lfo_mb_bias;    /* WARBLY bias 0..100 (50 = center) */
    uint8_t lfo_st_len;     /* STEPS length 1..16 */
    int8_t  lfo_st_val[16]; /* STEPS per-step value -100..+100 */
    /* Mixer & Sequencer */
    uint8_t level;       /* 0..100 */
    int8_t  pan;         /* -50..+50 */
    uint8_t send_a;      /* 0..100 */
    uint8_t send_b;      /* 0..100 */
    uint8_t muted;       /* 0/1 */
    uint8_t seq_mode;    /* SEQM_* (EUCLID / STEP) */
    uint8_t seq_len;     /* 1..128 */
    uint8_t clk_div;     /* DIV_* */
    uint8_t note_len;    /* 0..N_NLEN-1 (0=TRIG, 1..15=steps, 16=INF) */
    uint8_t glide;       /* 0..100 (portamento time, OFF / 5ms..1.50s) */
    uint8_t euc_pulses;  /* 0..128 Euclidean hits */
    uint8_t euc_rot;     /* 0..127 Euclidean rotation offset (clockwise) */
    uint8_t euc_accent;  /* 0..128 nested Euclidean accented hits */
    uint8_t euc_prob;    /* 0..100 Euclidean trig probability (%) */
    uint8_t smpl_mode;   /* SMODE_* (0=PLAY, 1=SCAN, 2=CLOUD, 3=HIT) */
} track_cfg_t;

typedef struct {
    /* FX1 Send Bus A */
    uint8_t fx1_algo;    /* FXA_* */
    uint8_t fx1_sub;     /* quality / mode / morph (0..100 for TRYAD) */
    uint8_t fx1_k[4];    /* 0..100 */
    uint8_t fx1_p2[4];   /* Page 2 (Tape: speed/width/freeze/tone; Beady: pitch/fb/rnd/freeze; Cloudy: pitch/smear/stereo/freeze; Tryad: cycle/...) */
    uint8_t fx1_tone;    /* Tape Delay KA TONE (0..100, default 62) */
    uint8_t fx1_ret;     /* 0..100 return level */
    uint8_t fx1_muted;
    /* FX2 Send Bus B (Reverb) */
    uint8_t fx2_algo;    /* FXB_* */
    uint8_t fx2_k[4];    /* decay, lo_damp, hi_damp, diffuse */
    uint8_t fx2_width;   /* 0..100 -> 0..200% stereo width (default 50 = 100%) */
    uint8_t fx2_ret;     /* 0..100 return level */
    uint8_t fx2_muted;
    /* Master Bus (Analog Drive + Sidechain Comp) */
    uint8_t mst_drv_type;/* MDRV_* */
    uint8_t mst_drive;   /* 0..100 */
    uint8_t mst_sc_src;  /* SC_* */
    uint8_t mst_thresh;  /* 0..100 (0 = 0 dB, 100 = -36 dB) */
    uint8_t mst_rel;     /* 0..100 (20 ms .. 500 ms + ratio) */
    uint8_t mst_mix;     /* 0..100 parallel mix */
    uint8_t mst_bypass;
} fx_cfg_t;

/* Exact Crescent global microtonal & non-tempered tuning systems (14 scales, strictly alphabetical) */
enum {
    SCALE_12TET = 0, SCALE_19EDO, SCALE_24EDO, SCALE_31EDO,
    SCALE_BOHLEN_P, SCALE_CARLOS_A, SCALE_HARMONIC, SCALE_JUST,
    SCALE_MAQAM, SCALE_MEANTONE, SCALE_PELOG, SCALE_PYTHAG,
    SCALE_SLENDRO, SCALE_WERCK3, N_SCALE
};
static const char *const SCALE_NAMES[N_SCALE] = {
    "12-TET", "19-EDO", "24-EDO", "31-EDO", "BOHLEN-P", "CARLOS A",
    "HARMONIC", "JUST", "MAQAM", "MEANTONE", "PELOG", "PYTHAG",
    "SLENDRO", "WERCK 3"
};
static const char *const SCALE_ROOT_NAMES[12] = {
    "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"
};

typedef struct {
    uint16_t tempo_bpm;  /* 20..300 */
    uint8_t  swing;      /* 50..75 (%) */
    uint8_t  clock_src;  /* 0=INT, 1=MIDI, 2=TRS */
    uint8_t  midi_ch;    /* 0=OMNI, 1..16 */
    uint8_t  visuals;    /* 0=LIVE, 1=STILL */
    uint8_t  large_ui;   /* 0/1 */
    uint8_t  def_slot;   /* 0=INIT, 1..16 default template pattern slot */
    uint8_t  scale;      /* SCALE_* (0 = 12-TET) */
    uint8_t  scale_root; /* 0..11 = C..B */
} glo_cfg_t;

#define N_FACTORY_PATS 4

typedef struct {
    char        name[12];
    track_cfg_t trk[N_TRACKS];
    fx_cfg_t    fx;
    uint8_t     bus_len[3]; /* FX1, FX2, MASTER lane lengths (1..128) */
    step_t      steps[N_BUS][MAX_STEPS];
    plock_t     locks[MAX_PLOCKS];
    uint16_t    lock_hi;    /* 1 + highest occupied index in locks[] (runtime acceleration, rebuilt on load) */
} pattern_t;

/* Sparse P-Lock helpers (O(1) fast exit via SF_PLOCK + tight lock_hi scan bound) */
static inline uint16_t pl_make_key(uint8_t lane, uint8_t step)
{
    return (uint16_t)(((uint16_t)lane << 7) | (step & 127u));
}

static inline void plock_rebuild_index(pattern_t *pat)
{
    uint32_t i, l, s;
    uint16_t hi = 0u;
    for (l = 0; l < N_BUS; l++)
        for (s = 0; s < MAX_STEPS; s++)
            pat->steps[l][s].flags &= (uint8_t)~SF_PLOCK;
    for (i = 0; i < MAX_PLOCKS; i++) {
        uint16_t k = pat->locks[i].key;
        if (k != PL_EMPTY) {
            uint8_t lane = (uint8_t)(k >> 7);
            uint8_t step = (uint8_t)(k & 127u);
            if (lane < N_BUS) pat->steps[lane][step].flags |= SF_PLOCK;
            hi = (uint16_t)(i + 1u);
        }
    }
    pat->lock_hi = hi;
}

static inline void plock_clear_all(pattern_t *pat)
{
    uint32_t i, l, s;
    for (i = 0; i < MAX_PLOCKS; i++) pat->locks[i].key = PL_EMPTY;
    for (l = 0; l < N_BUS; l++)
        for (s = 0; s < MAX_STEPS; s++)
            pat->steps[l][s].flags &= (uint8_t)~SF_PLOCK;
    pat->lock_hi = 0u;
}

static inline int plock_set(pattern_t *pat, uint8_t lane, uint8_t step, uint8_t param, int8_t val)
{
    uint8_t st = (uint8_t)(step & 127u);
    uint16_t k = pl_make_key(lane, st);
    int free_i = -1;
    uint32_t i, lim = pat->lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++) {
        if (pat->locks[i].key == k && pat->locks[i].param == param) {
            pat->locks[i].val = val;
            if (lane < N_BUS) pat->steps[lane][st].flags |= SF_PLOCK;
            return 1;
        }
        if (free_i < 0 && pat->locks[i].key == PL_EMPTY) free_i = (int)i;
    }
    if (free_i < 0 && lim < MAX_PLOCKS) free_i = (int)lim;
    if (free_i >= 0) {
        pat->locks[free_i].key = k;
        pat->locks[free_i].param = param;
        pat->locks[free_i].val = val;
        if ((uint16_t)(free_i + 1) > pat->lock_hi) pat->lock_hi = (uint16_t)(free_i + 1);
        if (lane < N_BUS) pat->steps[lane][st].flags |= SF_PLOCK;
        return 1;
    }
    return 0;
}

static inline int plock_get(const pattern_t *pat, uint8_t lane, uint8_t step, uint8_t param, int8_t *out)
{
    uint8_t st = (uint8_t)(step & 127u);
    if (lane >= N_BUS || !(pat->steps[lane][st].flags & SF_PLOCK)) return 0;
    uint16_t k = pl_make_key(lane, st);
    uint32_t i, lim = pat->lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++) {
        if (pat->locks[i].key == k && pat->locks[i].param == param) {
            if (out) *out = pat->locks[i].val;
            return 1;
        }
    }
    return 0;
}

static inline int plock_step_has(const pattern_t *pat, uint8_t lane, uint8_t step)
{
    return (lane < N_BUS) && ((pat->steps[lane][step & 127u].flags & SF_PLOCK) != 0u);
}

static inline void plock_clear_step(pattern_t *pat, uint8_t lane, uint8_t step)
{
    uint8_t st = (uint8_t)(step & 127u);
    uint16_t k = pl_make_key(lane, st);
    uint32_t i, lim = pat->lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++)
        if (pat->locks[i].key == k) pat->locks[i].key = PL_EMPTY;
    if (lane < N_BUS) pat->steps[lane][st].flags &= (uint8_t)~SF_PLOCK;
    while (pat->lock_hi > 0u && pat->locks[pat->lock_hi - 1u].key == PL_EMPTY) pat->lock_hi--;
}

static inline void plock_clear_lane(pattern_t *pat, uint8_t lane)
{
    uint32_t i, s, lim = pat->lock_hi;
    if (lim > MAX_PLOCKS) lim = MAX_PLOCKS;
    for (i = 0; i < lim; i++)
        if (pat->locks[i].key != PL_EMPTY && (pat->locks[i].key >> 7) == lane)
            pat->locks[i].key = PL_EMPTY;
    if (lane < N_BUS)
        for (s = 0; s < MAX_STEPS; s++) pat->steps[lane][s].flags &= (uint8_t)~SF_PLOCK;
    while (pat->lock_hi > 0u && pat->locks[pat->lock_hi - 1u].key == PL_EMPTY) pat->lock_hi--;
}

static inline void track_set_default(track_cfg_t *t, uint8_t mch, uint8_t sub, uint8_t base_note)
{
    memset(t, 0, sizeof(*t));
    t->machine = mch;
    t->sub = sub;
    t->base_note = base_note;
    t->k[0] = 50; t->k[1] = 50; t->k[2] = 50; t->k[3] = 35;
    t->env_mode = EMODE_AHD;
    t->atk = 0;
    t->hold = 0;
    t->decay = (mch == MCH_SAMPLE) ? 100 : 60;
    if (mch == MCH_SAMPLE) { t->k[0] = 50; t->k[1] = 0; t->k[2] = 100; }
    t->env_curve = 50;
    t->choke = 0;
    t->flt_type = FLT_LP24;
    t->cutoff = 100;
    t->reso = 0;
    t->flt_env = 50;
    t->flt_dec = 45;
    t->flt_keytrk = 0;
    t->bark_mode = BARK_BYPASS;
    t->drive = 0;
    t->bark_level = 85;
    t->bark_bias = 0;
    t->bark_tone = 50;
    t->bark_rm_mix = 0;
    t->bark_rm_freq = 42;
    t->bark_rm_wave = 0;
    t->bark_flags = 0;
    t->lfo_wave = LW_TRI;
    t->lfo_dest = LD_NONE;
    t->lfo_rate = 35;
    t->lfo_depth = 50;
    t->lfo_mode = LMODE_FREE;
    t->lfo_sync = 0;
    t->lfo_fade = 0;
    t->lfo_asr_a = 30;
    t->lfo_asr_s = 25;
    t->lfo_asr_r = 45;
    t->lfo_mb_len = 8;
    t->lfo_mb_dv = 50;
    t->lfo_mb_bias = 50;
    t->lfo_st_len = 8;
    {
        static const int8_t DEF_ST[16] = {
            0, 40, 80, 40, 0, -40, -80, -40, 20, 60, 100, 60, 20, -20, -60, -20
        };
        memcpy(t->lfo_st_val, DEF_ST, 16);
    }
    t->level = 100;
    t->pan = 0;
    t->seq_mode = SEQM_STEP;
    t->seq_len = 16;
    t->clk_div = DIV_1_1;
    t->euc_pulses = 4;
    t->euc_rot = 0;
    t->euc_accent = 0;
    t->euc_prob = 100;
}

/* Exact O(1) Bjorklund / Euclidean rhythm predicate: k evenly distributed pulses over n steps,
 * rotated clockwise (forward) by rot steps; always produces exactly min(k, n) hits with first hit at step rot. */
static inline int euclid_step_on(uint8_t step, uint8_t len, uint8_t pulses, uint8_t rot)
{
    if (len == 0u || pulses == 0u) return 0;
    if (pulses >= len) return 1;
    {
        uint32_t sr = ((uint32_t)step + (uint32_t)len - ((uint32_t)rot % (uint32_t)len)) % (uint32_t)len;
        return ((sr * (uint32_t)pulses) % (uint32_t)len) < (uint32_t)pulses;
    }
}

/* Ordinal index 0..min(pulses,len)-1 of a Euclidean hit (valid when euclid_step_on(...) == 1). */
static inline uint8_t euclid_pulse_index(uint8_t step, uint8_t len, uint8_t pulses, uint8_t rot)
{
    if (len == 0u || pulses == 0u) return 0u;
    {
        uint32_t sr = ((uint32_t)step + (uint32_t)len - ((uint32_t)rot % (uint32_t)len)) % (uint32_t)len;
        if (pulses >= len) return (uint8_t)sr;
        return (uint8_t)((sr * (uint32_t)pulses) / (uint32_t)len);
    }
}

/* Returns 1 if step is an accented Euclidean hit (nested Euclidean accent ring over active pulses). */
static inline int euclid_step_accent(const track_cfg_t *t, uint8_t step)
{
    uint8_t len = t->seq_len > 0u ? t->seq_len : 16u;
    uint8_t pul = t->euc_pulses > len ? len : t->euc_pulses;
    if (t->euc_accent == 0u || !euclid_step_on(step, len, pul, t->euc_rot)) return 0;
    {
        uint8_t pidx = euclid_pulse_index(step, len, pul, t->euc_rot);
        uint8_t acc = t->euc_accent > pul ? pul : t->euc_accent;
        return euclid_step_on(pidx, pul, acc, 0u);
    }
}

/* Unified trig query across STEP and EUCLID modes (used by sequencer, white-key LEDs, and TRIG screen). */
static inline int lane_step_is_trig(const pattern_t *p, uint8_t lane, uint8_t step)
{
    if (lane >= N_BUS || step >= MAX_STEPS) return 0;
    if (lane < N_TRACKS && p->trk[lane].seq_mode == SEQM_EUCLID) {
        uint8_t len = p->trk[lane].seq_len > 0u ? p->trk[lane].seq_len : 16u;
        if (step >= len) return 0;
        return euclid_step_on(step, len, p->trk[lane].euc_pulses, p->trk[lane].euc_rot);
    }
    return (p->steps[lane][step].flags & SF_TRIG) != 0u;
}

static inline void step_put(pattern_t *p, uint8_t lane, uint8_t s, uint8_t vel, int8_t note)
{
    step_t *st = &p->steps[lane][s & 127u];
    st->flags = SF_TRIG;
    st->vel = vel;
    st->note = note;
    st->cond_micro = (7u << 4) | COND_100;
}

static inline void flare_load_factory(pattern_t *p, int idx)
{
    int i;
    memset(p, 0, sizeof(*p));
    plock_clear_all(p);
    for (i = 0; i < N_BUS; i++) {
        int s;
        for (s = 0; s < (int)MAX_STEPS; s++) {
            p->steps[i][s].vel = 100;
            p->steps[i][s].cond_micro = (7u << 4) | COND_100;
        }
    }
    p->bus_len[0] = 16; p->bus_len[1] = 16; p->bus_len[2] = 16;

    /* Default FX & Master: Crescent Tape Delay Send A + Clouds Reverb Send B + Tube Drive + T1 Sidechain */
    p->fx.fx1_algo = FXA_TAPE_DLY;
    p->fx.fx1_sub = 0;
    p->fx.fx1_k[0] = 34; p->fx.fx1_k[1] = 56; p->fx.fx1_k[2] = 22; p->fx.fx1_k[3] = 35;
    p->fx.fx1_p2[0] = 50; p->fx.fx1_p2[1] = 75; p->fx.fx1_p2[2] = 0; p->fx.fx1_p2[3] = 62;
    p->fx.fx1_tone = 62;
    p->fx.fx1_ret = 72;
    p->fx.fx2_algo = FXB_PLATE;
    p->fx.fx2_k[0] = 58; p->fx.fx2_k[1] = 22; p->fx.fx2_k[2] = 35; p->fx.fx2_k[3] = 65;
    p->fx.fx2_width = 58;
    p->fx.fx2_ret = 60;
    p->fx.mst_drv_type = MDRV_TUBE;
    p->fx.mst_drive = 28;
    p->fx.mst_sc_src = SC_T1;
    p->fx.mst_thresh = 42;
    p->fx.mst_rel = 38;
    p->fx.mst_mix = 75;

    /* Default 8-track kit: BD, SD, FM PERC, CHH, SILKY RIDE, RAINS, DRYAD BASS, SWARMZ/RINGY */
    track_set_default(&p->trk[0], MCH_LXR_DRUM, 0, 36);
    p->trk[0].k[0] = 68; p->trk[0].k[1] = 24; p->trk[0].k[2] = 28; p->trk[0].k[3] = 45;
    p->trk[0].decay = 58; p->trk[0].bark_mode = BARK_DRYAD; p->trk[0].drive = 28; p->trk[0].level = 92;

    track_set_default(&p->trk[1], MCH_LXR_SNARE, 0, 48);
    p->trk[1].k[0] = 62; p->trk[1].k[1] = 58; p->trk[1].k[2] = 48; p->trk[1].k[3] = 44;
    p->trk[1].decay = 46; p->trk[1].send_a = 28; p->trk[1].send_b = 35; p->trk[1].level = 80;

    track_set_default(&p->trk[2], MCH_LXR_FM, 0, 52);
    p->trk[2].k[0] = 42; p->trk[2].k[1] = 64; p->trk[2].k[2] = 55; p->trk[2].k[3] = 40;
    p->trk[2].decay = 38; p->trk[2].pan = -18; p->trk[2].send_a = 42; p->trk[2].send_b = 25; p->trk[2].level = 68;

    track_set_default(&p->trk[3], MCH_SAMPLE, 4, 60); /* AC CHH */
    p->trk[3].k[0] = 50; p->trk[3].k[1] = 0; p->trk[3].k[2] = 42; p->trk[3].k[3] = 55;
    p->trk[3].choke = 1; p->trk[3].pan = 16; p->trk[3].send_b = 18; p->trk[3].level = 66;

    track_set_default(&p->trk[4], MCH_SAMPLE, 0, 60); /* FLAT RIDE (silky jazz flat ride!) */
    p->trk[4].k[0] = 50; p->trk[4].k[1] = 0; p->trk[4].k[2] = 84; p->trk[4].k[3] = 62;
    p->trk[4].choke = 1; p->trk[4].pan = 24; p->trk[4].send_a = 26; p->trk[4].send_b = 38; p->trk[4].level = 70;

    track_set_default(&p->trk[5], MCH_RAINS, 50, 62); /* Crystal Rains (BODY=50%, TONE/PITCH/SCATR/FLOW) */
    p->trk[5].k[0] = 58; p->trk[5].k[1] = 50; p->trk[5].k[2] = 48; p->trk[5].k[3] = 42;
    p->trk[5].pan = -26; p->trk[5].send_a = 50; p->trk[5].send_b = 45; p->trk[5].level = 64;

    track_set_default(&p->trk[6], MCH_DRYAD, 0, 36);
    p->trk[6].k[0] = 35; p->trk[6].k[1] = 52; p->trk[6].k[2] = 45; p->trk[6].k[3] = 48;
    p->trk[6].cutoff = 54; p->trk[6].reso = 38; p->trk[6].flt_env = 74; p->trk[6].flt_dec = 42; p->trk[6].decay = 52;
    p->trk[6].bark_mode = BARK_DRYAD; p->trk[6].drive = 42; p->trk[6].send_b = 14; p->trk[6].level = 78;

    track_set_default(&p->trk[7], MCH_SWARMZ, 25, 57); /* MOD=25% (Chain FM), 12-TET tuning */
    p->trk[7].k[0] = 38; p->trk[7].k[1] = 54; p->trk[7].k[2] = 0; p->trk[7].k[3] = 28;
    p->trk[7].cutoff = 78; p->trk[7].decay = 68; p->trk[7].send_a = 45; p->trk[7].send_b = 52; p->trk[7].level = 62;

    if (idx == 0) {
        memcpy(p->name, "SOLAR DUB", 10);
        /* 32-step Dub Techno / Elektron groove */
        p->trk[0].seq_len = 16;
        step_put(p, 0, 0, 120, 36); step_put(p, 0, 4, 114, 36);
        step_put(p, 0, 8, 120, 36); step_put(p, 0, 12, 112, 36);
        step_put(p, 0, 14, 82, 36); plock_set(p, 0, 14, PL_TUNE, -3);
        step_put(p, 1, 4, 108, 48); step_put(p, 1, 12, 112, 48);
        plock_set(p, 1, 12, PL_SEND_A, 78);
        step_put(p, 2, 2, 90, 55); step_put(p, 2, 11, 95, 50);
        for (i = 0; i < 16; i += 2) step_put(p, 3, (uint8_t)i, (i & 2) ? 95 : 65, 60);
        step_put(p, 4, 2, 86, 60); step_put(p, 4, 6, 72, 60);
        step_put(p, 4, 10, 88, 60); step_put(p, 4, 14, 78, 60);
        plock_set(p, 4, 14, PL_TUNE, 3);
        step_put(p, 5, 3, 88, 64); step_put(p, 5, 9, 80, 69); step_put(p, 5, 15, 76, 62);
        step_put(p, 6, 0, 108, 36); step_put(p, 6, 3, 92, 36);
        step_put(p, 6, 6, 98, 43); step_put(p, 6, 10, 104, 41);
        step_put(p, 6, 14, 96, 39); plock_set(p, 6, 10, PL_CUTOFF, 78);
        step_put(p, 7, 2, 92, 57); step_put(p, 7, 10, 88, 60);
    } else if (idx == 1) {
        memcpy(p->name, "SILKY JAZZ", 11);
        p->fx.fx1_algo = FXA_BEADY;
        p->fx.fx1_sub = BEADY_QUAL_TAPE;
        p->fx.fx1_k[0] = 44; p->fx.fx1_k[1] = 62; p->fx.fx1_k[2] = 68; p->fx.fx1_k[3] = 52;
        p->fx.fx1_p2[0] = 50; p->fx.fx1_p2[1] = 35; p->fx.fx1_p2[2] = 50; p->fx.fx1_p2[3] = 0;
        p->trk[4].sub = 1; /* JAZZ RIDE */
        p->trk[3].sub = 5; /* AC H-OPEN */
        p->trk[2].machine = MCH_SAMPLE; p->trk[2].sub = 6; /* AC RIM */
        p->trk[7].machine = MCH_RINGY; p->trk[7].sub = 0; p->trk[7].base_note = 55;
        step_put(p, 0, 0, 112, 36); step_put(p, 0, 7, 84, 36); step_put(p, 0, 10, 104, 36);
        step_put(p, 1, 4, 96, 48); step_put(p, 1, 13, 88, 48);
        step_put(p, 2, 6, 92, 60); step_put(p, 2, 15, 80, 60);
        step_put(p, 4, 0, 94, 60); step_put(p, 4, 4, 82, 60); step_put(p, 4, 6, 98, 60);
        step_put(p, 4, 8, 92, 60); step_put(p, 4, 12, 84, 60); step_put(p, 4, 14, 96, 60);
        step_put(p, 3, 4, 78, 60); step_put(p, 3, 12, 78, 60);
        step_put(p, 6, 0, 96, 38); step_put(p, 6, 6, 90, 41); step_put(p, 6, 11, 92, 45);
        step_put(p, 7, 0, 90, 57); step_put(p, 7, 8, 86, 62);
    } else if (idx == 2) {
        memcpy(p->name, "LXR ACID", 9);
        p->trk[3].sub = 7; /* 909 CHH */
        p->trk[4].sub = 8; /* 909 OHH */
        p->trk[5].machine = MCH_LXR_CYM; p->trk[5].k[0] = 64; p->trk[5].k[1] = 78; p->trk[5].k[2] = 72;
        p->trk[6].machine = MCH_PL_VA; p->trk[6].k[0] = 55; p->trk[6].k[1] = 45; p->trk[6].k[2] = 18; p->trk[6].k[3] = 20;
        p->trk[6].cutoff = 42; p->trk[6].reso = 68; p->trk[6].bark_mode = BARK_SCURVE; p->trk[6].drive = 72;
        p->trk[7].machine = MCH_TRYAD; p->trk[7].sub = 30; p->trk[7].base_note = 48;
        p->fx.mst_drive = 52; p->fx.mst_thresh = 54;
        for (i = 0; i < 16; i += 4) step_put(p, 0, (uint8_t)i, 124, 34);
        step_put(p, 1, 4, 116, 46); step_put(p, 1, 12, 118, 46);
        for (i = 0; i < 16; i++) if ((i & 3) != 2) step_put(p, 3, (uint8_t)i, 80, 60);
        for (i = 2; i < 16; i += 4) step_put(p, 4, (uint8_t)i, 102, 60);
        step_put(p, 5, 14, 96, 64);
        step_put(p, 6, 0, 110, 33); step_put(p, 6, 2, 95, 33); step_put(p, 6, 3, 115, 45);
        step_put(p, 6, 6, 100, 36); step_put(p, 6, 8, 110, 33); step_put(p, 6, 11, 115, 40);
        step_put(p, 6, 14, 105, 38); plock_set(p, 6, 3, PL_CUTOFF, 82); plock_set(p, 6, 11, PL_CUTOFF, 86);
        step_put(p, 7, 4, 88, 48); step_put(p, 7, 12, 88, 55);
    } else {
        memcpy(p->name, "DRIFT RAIN", 11);
        p->fx.fx1_algo = FXA_CLOUDY;
        p->fx.fx1_sub = CLD_SUB_STRETCH;
        p->fx.fx1_k[0] = 48; p->fx.fx1_k[1] = 62; p->fx.fx1_k[2] = 55; p->fx.fx1_k[3] = 58;
        p->fx.fx1_p2[0] = 50; p->fx.fx1_p2[1] = 45; p->fx.fx1_p2[2] = 75; p->fx.fx1_p2[3] = 0;
        p->fx.fx2_algo = FXB_DARK; p->fx.fx2_k[0] = 76; p->fx.fx2_k[2] = 65;
        p->trk[0].machine = MCH_PL_BD; p->trk[0].k[0] = 45; p->trk[0].k[1] = 65; p->trk[0].k[2] = 35; p->trk[0].k[3] = 25;
        p->trk[1].machine = MCH_PL_NOISE; p->trk[1].k[0] = 60; p->trk[1].k[1] = 42; p->trk[1].k[2] = 65; p->trk[1].k[3] = 30;
        p->trk[1].decay = 35; p->trk[1].send_a = 62;
        p->trk[4].sub = 3; /* SIZZLE CR */
        p->trk[6].machine = MCH_RIFTIA; p->trk[6].sub = 25; p->trk[6].base_note = 45;
        p->trk[7].machine = MCH_PL_MODAL; p->trk[7].k[0] = 52; p->trk[7].k[1] = 58; p->trk[7].k[2] = 35; p->trk[7].k[3] = 18;
        p->trk[7].base_note = 57;
        step_put(p, 0, 0, 110, 36); step_put(p, 0, 9, 98, 36);
        step_put(p, 1, 6, 84, 52); step_put(p, 1, 14, 90, 56);
        step_put(p, 4, 0, 82, 60); step_put(p, 4, 10, 72, 60);
        step_put(p, 5, 2, 92, 60); step_put(p, 5, 5, 86, 65); step_put(p, 5, 11, 90, 67);
        step_put(p, 6, 0, 96, 45); step_put(p, 6, 8, 92, 48);
        step_put(p, 7, 4, 88, 57); step_put(p, 7, 12, 84, 64);
    }
}

static inline void flare_load_init(pattern_t *p)
{
    int i, s;
    flare_load_factory(p, 0);
    memcpy(p->name, "INIT PATCH", 11);
    p->fx.mst_drive = 0;
    p->fx.mst_sc_src = SC_OFF;
    p->fx.mst_mix = 0;
    for (i = 0; i < N_TRACKS; i++) {
        p->trk[i].level = 100;
        p->trk[i].send_a = 0;
        p->trk[i].send_b = 0;
        p->trk[i].bark_mode = BARK_BYPASS;
        p->trk[i].drive = 0;
        p->trk[i].cutoff = 100;
        p->trk[i].reso = 0;
        p->trk[i].flt_env = 50;
        p->trk[i].env_curve = 50;
        if (p->trk[i].machine == MCH_SAMPLE) {
            p->trk[i].k[0] = 50;
            p->trk[i].k[1] = 0;
            p->trk[i].k[2] = 100;
            p->trk[i].decay = 100;
        }
    }
    memset(p->steps, 0, sizeof(p->steps));
    plock_clear_all(p);
    for (i = 0; i < N_BUS; i++) {
        for (s = 0; s < (int)MAX_STEPS; s++) {
            p->steps[i][s].vel = 100;
            p->steps[i][s].cond_micro = (7u << 4) | COND_100;
        }
    }
}
