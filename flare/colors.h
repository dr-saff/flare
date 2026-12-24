/* SPDX-License-Identifier: GPL-3.0-only
 * Copyright (C) 2026 the Flare project */
#pragma once

/* Flare solar-plasma palette on pure black (sibling to Crescent):
 * black -> ember dim (#662A00) -> Flare Orange (#FF6B00) -> Solar Yellow (#FFE048) -> warm white (#F0E8D8) */
#define FL_ORANGE     RGB(255, 107, 0)   /* #FF6B00 primary accent: dials, active trigs, active track */
#define FL_ORANGE_DIM RGB(102, 42, 0)    /* #662A00 ~38% brightness: secondary curves, bar tracks */
#define FL_YELLOW     RGB(255, 224, 72)  /* #FFE048 Solar Yellow: playhead, P-lock active, sidechain GR, MUTE */
#define FL_YELLOW_DIM RGB(112, 96, 26)   /* #70601A dim yellow secondary accent */
#define FL_WHITE      RGB(240, 232, 216) /* #F0E8D8 warm off-white: needles, values, held step frame */
#define FL_GRAY       RGB(192, 188, 182) /* #C0BCB6 lighter warm-neutral grey: crisp knob labels */
#define FL_RED        RGB(255, 72, 64)   /* #FF4840 alarms only: CPU > 90%, late audio blocks, low batt */
