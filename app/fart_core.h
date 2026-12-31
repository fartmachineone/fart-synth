/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 fartmachineone.
 * Fart voice and place engine. Plain C11, single-precision float, no FM1
 * headers, so the harness and other hosts can build it alone.
 *
 * Model (see docs/MVP-STATUS.md and the design review):
 *   reservoir (gas volume -> pressure, strain wobble)
 *   -> valve: relaxation oscillator (cavity charges to an opening threshold,
 *      a sprung flap opens, flow ~ aperture * sqrt(cavity), the flap shuts
 *      at a lower threshold). Keys set the charge rate, so the pulse rate;
 *      pressure and gas move it; near threshold it sputters by itself.
 *   -> radiated sound = d(flow)/dt, plus turbulence noise * flow
 *   -> wet film bursts fired at valve openings
 *   -> body: two fixed resonances (Size), brightness, asymmetric soft clip
 *   -> place: tone, drive, 2 modes, 4 early taps, comb, 4-line FDN at 1/4
 *      rate, echo at 1/8 rate; int16 delay lines (about 20 KB).
 *
 * Threading: every function here belongs to the audio context except
 * fart_size/fart_place_name/fart_param_name, which are pure. */
#ifndef FART_CORE_H
#define FART_CORE_H
#include <stdint.h>

#define FART_RATE 44100.0f
/* Knob page 4: the note's tail (HOLD, CLIMB, FADE as the gas runs out) and
 * the place's ECHO length. Also the TOILET BOWL place, and knob page 5 for
 * the water in it: PLOPS (how often things land, 0 none), PLOP SIZE, SPLASH
 * (how many of them splash, 0 none) and WATER (its level). Browser build
 * only for now, the device image has no flash to spare. */
#ifdef FM1_OPEN_WEB
#define FART_TRAIL 1
#endif

enum fart_param {
    FART_PRESSURE, FART_TENSION, FART_WET, FART_CHEEK,      /* page 1 */
    FART_VOLUME, FART_SPUTTER, FART_ROUGH, FART_STRAIN,     /* page 2 */
    FART_SIZE, FART_BRIGHT, FART_PLACE_MIX, FART_LEVEL,     /* page 3 */
#ifdef FART_TRAIL
    FART_HOLD, FART_CLIMB, FART_FADE, FART_ECHO,            /* page 4 */
    FART_PLOPS, FART_PLOP_SIZE, FART_SPLASH, FART_WATER,    /* page 5 */
#endif
    FART_PARAMS
};
enum fart_place {
    FART_OPEN_AIR, FART_JEANS, FART_UNDER_COVERS, FART_HARD_CHAIR,
    FART_BATHROOM, FART_STAIRWELL, FART_CHURCH_PEW, FART_STADIUM_PA,
#ifdef FART_TRAIL
    FART_TOILET_BOWL,
#endif
    FART_PLACES
};

enum { FART_ER_LEN = 1024, FART_COMB_LEN = 1024, FART_FDN_LEN = 1024, FART_ECHO_LEN = 4096 };

typedef struct { float lp, bp, g, r, h; } fart_svf_t;
typedef struct { float z1, z2, b0, a1, a2; } fart_lp2_t;

#ifdef FART_TRAIL
/* Water in the toilet bowl, matched to recordings of real plops: a click of
 * impact, 12..45 ms while the crater closes, then a low bubble (a dying sine
 * whose pitch barely climbs) and smaller ones after it. A splash adds a
 * noise burst and a scatter of droplets.
 * Its own random seed, so the voice is the same with and without it. */
enum { FART_BUBBLES = 10, FART_BOWL_FILTERS = 6 };
typedef struct { float phase, inc, grow, env, decay, amp, attack; unsigned wait; } fart_bubble_t;
typedef struct {
    fart_bubble_t bubble[FART_BUBBLES];
    float splash, splash_env, splash_decay, spray; /* spray: the faint airy tail */
    fart_svf_t tone;
    unsigned next, last, drops, drop_wait, slot; /* waits in samples; 0 = none */
    unsigned plops, splashes;                    /* counted for the harness */
    uint32_t seed;
} fart_water_t;
#endif

/* Derived place settings (computed by fart_place_set). */
typedef struct {
    float hp_a, ls_a, ls_gain, hs_a, hs_gain, level, drive;
    fart_lp2_t lp;
    float pk_gain, mode_gain[2];
    fart_svf_t pk, mode[2];
    unsigned er_delay[4], er_count, lp_on; float er_gain[4];
    unsigned comb_delay; float comb_fb, comb_damp, comb_gain;
    unsigned fdn_delay[4]; float fdn_fb[4], fdn_damp, fdn_gain;
    unsigned echo_delay; float echo_fb, echo_gain;
    float dry;
} fart_place_cfg_t;

typedef struct fart {
    /* parameters, 0..1 */
    float param[FART_PARAMS];
    unsigned place, dirty;
    /* derived voice settings */
    float press_scale, th_base, f_mult, flap_zeta, wet_amt, burst_rate;
    float cheek_amt, rough_amt, sputter_amt, strain_amt, len_s, gain;
    float turb_gain, leak_gain, rad_gain, b1_gain, b2_gain, direct_gain, clip_drive;
    /* note */
    float key_hz, velocity, push, push_target;
    unsigned gate, oneshot, active, idle_blocks;
    /* reservoir and valve */
    float gas, cavity, flap, flap_v, flow_prev, th_open, th_close, amp, jitter;
    unsigned open, parity, clamp, rolled, cycles;
    float strain, strain_target; unsigned strain_count;
    /* coefficients refreshed per block */
    float charge_k, drain_k, flap_w2, flap_d, flap_d_shut, gas_k, flap_hz, open_len;
    unsigned pulse_count, tick;
    float leak, hiss_env;
#ifdef FART_TRAIL
    float trail, trail_follow, trail_hold, trail_fade; /* from CLIMB, HOLD, FADE */
    float trail_gain;
    unsigned echo_v; /* ECHO (0..127) the place settings were computed for */
    float plop_rate, plop_size, splash_amt, water_gain; /* from page 5; rate 0 = no water */
#endif
    float ap[4][128];
    unsigned note_cycles;
    /* noise and filters */
    uint32_t seed;
    fart_svf_t turb, body1, body2, burst;
    fart_lp2_t bright;
    float burst_env, burst_decay, dc_x, dc_y, out_level;
    /* place engine */
    fart_place_cfg_t pc;
    float hp_x, hp_y, ls_z, hs_z, comb_z, fdn_z[4];
    float fdn_acc, fdn_out[2], fdn_prev[2], echo_acc, echo_out, echo_prev;
    float place_energy;
#ifdef FART_TRAIL
    fart_water_t water;
    fart_svf_t bowl[FART_BOWL_FILTERS]; /* slot resonance, four cavity modes, the leak above them */
#endif
    unsigned er_pos, comb_pos, fdn_pos, echo_pos, phase4, phase8;
    int16_t er[FART_ER_LEN], comb[FART_COMB_LEN];
    int16_t fdn[4][FART_FDN_LEN], echo[FART_ECHO_LEN];
} fart_t;

void fart_init(fart_t *f, uint32_t seed);
/* value 0..1; takes effect at the next render. */
void fart_set(fart_t *f, unsigned param, float value);
void fart_place_set(fart_t *f, unsigned place);
/* note: MIDI note (pitched mode; C4 = 60 gives about 131 Hz before tension).
 * velocity 1..127. oneshot: ignore release, the gas decides the length. */
void fart_note(fart_t *f, unsigned note, unsigned velocity, unsigned oneshot);
void fart_release(fart_t *f);
void fart_silence(fart_t *f); /* hard stop, clears tails */
/* Interleaved stereo, frames <= any. Overwrites out. Returns 0 if the
 * output is silent (voice idle and place tails gone), else 1. */
int fart_render(fart_t *f, float *out, unsigned frames);
unsigned fart_busy(const fart_t *f);
const char *fart_place_name(unsigned place);
const char *fart_param_name(unsigned param);
#endif
