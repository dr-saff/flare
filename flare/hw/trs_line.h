/* Crescent's one register read outside felucca-bsp: the TRS jack's line (PH8, the MIDI input's optocoupler output)
 * as a level, for the jack as an analog clock input (device/midi_uart.c trs_clock_sample). PORTH's IN register,
 * felucca-bsp fm1_gpio.h's FM1_PR(FM1_PH, FM1_IN). Vendored (fm1.toml): to become a felucca-bsp helper beside
 * fm1_uart.h's if the clock input stays. */
#pragma once
#include <stdint.h>
static inline uint32_t trs_line_low(void) { return !((*(volatile uint32_t *)0x501C4u >> 8) & 1u); }
