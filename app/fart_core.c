/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 fartmachineone.
 * Fart voice and place engine. See fart_core.h for the model. */
#ifndef FM1_HOST_TEST
/* Everything the audio interrupt calls lives in internal RAM (fm1.h rules). */
#pragma code_seg(".volatile_ram_code")
#pragma const_seg(".volatile_ram.fm1")
#endif
#include "fart_core.h"
#include <string.h>

#define PI_F 3.14159265358979f
#define FDN_RATE (FART_RATE / 4.0f)
#define ECHO_RATE (FART_RATE / 8.0f)
#define LINE_SCALE 8192.0f
/* Model constants. The flap's own frequency (FLAP_HZ) and the drain rate are
 * fixed by the "tissue", so the pulse shape, and with it the spectral
 * envelope, does not move with the key: only the closed (charging) time
 * does. CHARGE is ln((p - th_close) / (p - th_open)) at the default
 * pressure, so the closed time lands on the keyed period there; pressure
 * and gas still bend it. Calibrated with tests/fart-harness.mjs. FLOW_NOM is
 * the mean valve flow, so Volume reads roughly as seconds. */
#ifndef CHARGE
#define CHARGE 0.76f
#endif
#ifndef DRAIN
#define DRAIN 1500.0f
#endif
#ifndef OPEN_K
#define OPEN_K 1.6f
#endif
#ifndef CAP
#define CAP 0.5f
#endif
#ifndef FLAP_HZ
#define FLAP_HZ 550.0f
#endif
#ifndef FLOW_NOM
#define FLOW_NOM 0.05f
#endif
#define IDLE 1000U

/* ---- small float helpers, no libm ---- */
static inline float clampf(float x, float a, float b) { return x < a ? a : x > b ? b : x; }
static inline float absf(float x) { return x < 0 ? -x : x; }
static float exp2f_(float x)
{
    x = clampf(x, -60.0f, 60.0f);
    int n = (int)(x + (x < 0 ? -0.5f : 0.5f));
    float a = (x - (float)n) * 0.69314718f;
    float p = 1.0f + a * (1.0f + a * (0.5f + a * (0.16666667f + a * (0.041666667f + a * 0.0083333333f))));
    union { uint32_t u; float f; } s = { (uint32_t)(n + 127) << 23 };
    return p * s.f;
}
static inline float expf_(float x) { return exp2f_(x * 1.44269504f); }
/* sin/cos on [-pi/2, pi/2] only; callers stay in range. */
static float sin_(float a)
{
    float q = a * a;
    return a * (1.0f + q * (-0.16666667f + q * (0.0083333333f + q * (-0.00019841270f + q * 2.7557319e-6f))));
}
static float cos_(float a)
{
    float q = a * a;
    return 1.0f + q * (-0.5f + q * (0.041666667f + q * (-0.0013888889f + q * (2.4801587e-5f - q * 2.7557319e-7f))));
}
static float tan_pi_f(float hz, float rate)
{
    float a = PI_F * clampf(hz, 1.0f, rate * 0.42f) / rate;
    return sin_(a) / cos_(a);
}
/* sqrt without division: rsqrt bit trick + two Newton steps. */
static inline float sqrtf_(float x)
{
    if (x <= 1e-12f) return 0;
    union { float f; uint32_t u; } v = { x };
    v.u = 0x5f3759dfu - (v.u >> 1);
    float y = v.f;
    y = y * (1.5f - 0.5f * x * y * y);
    y = y * (1.5f - 0.5f * x * y * y);
    return x * y;
}
static inline float noise(uint32_t *s)
{
    uint32_t n = *s; n ^= n << 13; n ^= n >> 17; n ^= n << 5; *s = n;
    return (float)(int32_t)n * (1.0f / 2147483648.0f);
}
static inline float rand01(uint32_t *s) { return 0.5f + 0.5f * noise(s); }
static float onepole(float hz, float rate) { return 1.0f - expf_(-2.0f * PI_F * hz / rate); }

/* Trapezoidal state-variable filter; returns unity-peak band-pass. */
static void svf_set(fart_svf_t *s, float hz, float q, float rate)
{
    s->g = tan_pi_f(hz, rate); s->r = 1.0f / (q < 0.1f ? 0.1f : q);
    s->h = 1.0f / (1.0f + s->r * s->g + s->g * s->g);
}
static inline float svf_bp(fart_svf_t *s, float x)
{
    float hp = (x - (s->r + s->g) * s->bp - s->lp) * s->h;
    float v1 = s->g * hp, bp = s->bp + v1; s->bp = bp + v1;
    float v2 = s->g * bp, lp = s->lp + v2; s->lp = lp + v2;
    return bp * s->r;
}
static void lp2_set(fart_lp2_t *s, float hz, float q)
{
    float g = tan_pi_f(hz, FART_RATE), r = 1.0f / q, h = 1.0f / (1.0f + r * g + g * g);
    s->b0 = g * g * h; s->a1 = 2.0f * (g * g - 1.0f) * h; s->a2 = (1.0f - r * g + g * g) * h;
}
static inline float lp2(fart_lp2_t *s, float x)
{
    float v = s->b0 * x, y = v + s->z1;
    s->z1 = 2.0f * v - s->a1 * y + s->z2; s->z2 = v - s->a2 * y;
    return y;
}
/* Asymmetric soft clip: the positive side saturates sooner, like a flap
 * that opens freely but slaps shut. Bounded, smooth, no division by 0. */
static inline float softclip(float x)
{
    x = clampf(x, -3.0f, 3.0f);
    float y = x * (27.0f + x * x) / (27.0f + 9.0f * x * x);
    return x > 0 ? y * (1.0f - 0.12f * y) : y;
}
static inline int16_t to_line(float x)
{
    x *= LINE_SCALE;
    return (int16_t)(x > 32767.0f ? 32767 : x < -32768.0f ? -32768 : (int)x);
}
static inline float from_line(int16_t v) { return (float)v * (1.0f / LINE_SCALE); }

/* ---- places ---- */
static const char *const place_names[FART_PLACES] = {
    "OPEN AIR", "JEANS", "UNDER COVERS", "HARD CHAIR", "BATHROOM", "STAIRWELL", "CHURCH PEW", "STADIUM PA",
#ifdef FART_TRAIL
    "TOILET BOWL",
#endif
};
static const char *const param_names[FART_PARAMS] = {
    "PRESSURE", "TENSION", "WET", "CHEEK", "VOLUME", "SPUTTER", "ROUGH", "STRAIN",
    "SIZE", "BRIGHT", "PLACE MIX", "LEVEL",
#ifdef FART_TRAIL
    "HOLD", "CLIMB", "FADE", "ECHO",
    "PLOPS", "PLOP SIZE", "SPLASH", "WATER",
#endif
};
const char *fart_place_name(unsigned p) { return p < FART_PLACES ? place_names[p] : "?"; }
const char *fart_param_name(unsigned p) { return p < FART_PARAMS ? param_names[p] : "?"; }

/* Recipes from handoffs/2026/12/30/fart-acoustics-variables.md Table 2,
 * squeezed into one engine. Gains are linear. 0 Hz disables a stage.
 * rt60 values sit about 1.3x over the targets (bathroom 0.7, stairwell 4,
 * church 5.5, stadium 2.5 s): the in-loop damping shortens the broadband
 * decay the harness measures. */
struct place_recipe {
    float hp_hz, ls_hz, ls_gain, lp_hz, hs_hz, hs_gain, pk_hz, pk_q, pk_gain;
    float mode_hz[2], mode_q[2], mode_gain[2], drive, level;
    float er_ms[4], er_gain[4];
    float comb_ms, comb_fb, comb_lp_hz, comb_gain;
    float rt60, size, fdn_damp_hz, fdn_gain;
    float echo_ms, echo_fb, echo_gain, dry;
};
/* Stored as int16 to save flash: H fields in Hz, M in tenths of a ms, G in
 * thousandths. (float)n / 10 or / 1000 rounds to the same float as the
 * decimal literal written here (each has at most 1 or 3 decimals), so the
 * decoded recipe is bit-identical to a float table. */
enum { RECIPE_FIELDS = sizeof(struct place_recipe) / sizeof(float) };
static const char recipe_kind[RECIPE_FIELDS + 1] = "HHGHHGHGGHHGGGGGGMMMMGGGGMGHGGGHGMGGG";
_Static_assert(sizeof recipe_kind == RECIPE_FIELDS + 1 && RECIPE_FIELDS == 37, "one kind per field");
#define H_(x) (int16_t)(x)
#define M_(x) (int16_t)((x) * 10.0f + 0.5f)
#define G_(x) (int16_t)((x) * 1000.0f + 0.5f)
#define RECIPE(hp, ls, lsg, lp, hs, hsg, pk, pkq, pkg, m0, m1, q0, q1, g0, g1, drive, level, \
               e0, e1, e2, e3, eg0, eg1, eg2, eg3, cms, cfb, clp, cg, rt60, size, fdamp, fg, ems, efb, eg, dry) \
    {H_(hp), H_(ls), G_(lsg), H_(lp), H_(hs), G_(hsg), H_(pk), G_(pkq), G_(pkg), H_(m0), H_(m1), \
     G_(q0), G_(q1), G_(g0), G_(g1), G_(drive), G_(level), M_(e0), M_(e1), M_(e2), M_(e3), \
     G_(eg0), G_(eg1), G_(eg2), G_(eg3), M_(cms), G_(cfb), H_(clp), G_(cg), G_(rt60), G_(size), \
     H_(fdamp), G_(fg), M_(ems), G_(efb), G_(eg), G_(dry)}
static const int16_t recipes[FART_PLACES][RECIPE_FIELDS] = {
    /* Open air: dry, one ground reflection at 2.5 ms, -5 dB. */
    RECIPE(0, 0, 1, 16000, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 1,
     2.5f, 0, 0, 0, 0.56f, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1),
    /* Jeans: -10 dB above 1.5 kHz, LP 4 kHz, fabric flap around 500 Hz. */
    RECIPE(0, 0, 1, 4000, 1500, 0.316f, 500, 2, 0.18f, 0, 0, 1, 1, 0, 0, 0, 1,
     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1),
    /* Under covers: LP ~1 kHz with a steep shelf, -6 dB, cavity 200 Hz Q 3. */
    RECIPE(0, 0, 1, 1000, 700, 0.25f, 200, 3, 0.9f, 0, 0, 1, 1, 0, 0, 0, 0.5f,
     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1),
    /* Hard chair: baffle +4 dB < 300 Hz, contact buzz (drive), two seat
     * modes, 1 ms reflection, a small room behind. */
    RECIPE(0, 300, 1.58f, 12000, 0, 1, 0, 1, 0, 160, 285, 12, 10, 0.55f, 0.35f, 2.2f, 0.8f,
     1.0f, 4.0f, 7.0f, 11.0f, 0.6f, 0.25f, 0.18f, 0.12f, 0, 0, 0, 0,
     0.4f, 0.3f, 6000, 0.12f, 0, 0, 0, 1),
    /* Bathroom: tile, early taps 3/5/7/11 ms, mode at 115 Hz, RT 0.7 s, bright. */
    RECIPE(0, 0, 1, 14000, 0, 1, 115, 6, 0.4f, 0, 0, 1, 1, 0, 0, 0, 0.9f,
     3.0f, 5.0f, 7.0f, 11.0f, 0.5f, 0.42f, 0.36f, 0.3f, 0, 0, 0, 0,
     0.9f, 0.33f, 9000, 0.7f, 0, 0, 0, 1),
    /* Stairwell: light flutter comb 11 ms fb 0.3 LP 5 kHz, RT 4 s. */
    RECIPE(0, 0, 1, 12000, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0.8f,
     12.0f, 20.0f, 0, 0, 0.4f, 0.3f, 0, 0, 11.0f, 0.3f, 5000, 0.25f,
     5.0f, 0.85f, 6500, 0.6f, 0, 0, 0, 0.9f),
    /* Church pew: wooden bench modes, RT 5.5 s, moderate damping. */
    RECIPE(0, 0, 1, 10000, 0, 1, 0, 1, 0, 140, 240, 10, 8, 0.45f, 0.3f, 0, 0.8f,
     18.0f, 0, 0, 0, 0.25f, 0, 0, 0, 0, 0, 0, 0,
     7.5f, 1.0f, 2200, 0.8f, 0, 0, 0, 0.85f),
    /* Stadium PA: proximity +6 dB @150, HP 60, LP 8 kHz, drive, RT 2.5 s,
     * a 450 ms slapback from the far stands. */
    RECIPE(60, 150, 2.0f, 8000, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 2.5f, 0.7f,
     0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0,
     2.8f, 0.95f, 5000, 0.45f, 450.0f, 0.3f, 0.32f, 1),
#ifdef FART_TRAIL
    /* Toilet bowl: the cavity itself is bowl_sample() below; this is what is
     * left around it. LP 3.5 kHz for the body and clothes in the way, the
     * floor and the wall behind in the first 10 ms, a small tiled room. */
    RECIPE(0, 0, 1, 3500, 0, 1, 0, 1, 0, 0, 0, 1, 1, 0, 0, 0, 0.7f,
     2.3f, 4.1f, 6.7f, 10.3f, 0.3f, 0.24f, 0.18f, 0.14f, 0, 0, 0, 0,
     0.6f, 0.25f, 5000, 0.4f, 0, 0, 0, 1),
#endif
};
static void recipe_get(struct place_recipe *r, unsigned place)
{
    float *v = (float *)r;
    for (unsigned i = 0; i < RECIPE_FIELDS; ++i)
        v[i] = (float)recipes[place][i] / (recipe_kind[i] == 'H' ? 1.0f : recipe_kind[i] == 'M' ? 10.0f : 1000.0f);
}

#ifdef FART_TRAIL
static void water_clear(fart_water_t *w);
/* ---- the bowl, sat on ----
 * About 8 litres of air between the water and the sitter (water 143 mm under
 * the rim, 27 x 18 cm; rim opening about 34 x 26 cm), hard walls all round,
 * a soft lossy lid, and one way out: the 10..15 mm slot under the seat plus
 * the gap between the thighs. Three things follow, and together they are the
 * sound:
 *  - the air in the slot bounces on the air in the bowl (Helmholtz), at
 *    c/2pi * sqrt(A / (V * L)) = 225 Hz for A = 100 cm2, L = 7.5 cm (the
 *    rim's width plus the end corrections). What gets out is the source
 *    through a resonant low-pass there: a boom of about +11 dB (Q 3.5, the
 *    flesh damps it), then 12 dB per octave down.
 *  - above that only the bowl's own standing waves carry sound to the slot:
 *    along it (560 Hz), across it (770), the second of each (1100, 1420).
 *    Their Q is 7..13, a ring of about 30 ms (Sabine: 0.16 V over the
 *    absorption of skin and slot). Peaks with holes between them: hollow.
 *  - higher up the modes crowd together and the skin soaks them up; a broad
 *    hump near 2 kHz, about 10 dB down, is all that leaks.
 * Residues share a sign, so there is a dip between each pair of peaks. */
enum { BOWL_PORT, BOWL_MODE, BOWL_HISS = BOWL_MODE + 4 };
static const float bowl_hz[FART_BOWL_FILTERS] = {225.0f, 560.0f, 770.0f, 1100.0f, 1420.0f, 2000.0f};
static const float bowl_q[FART_BOWL_FILTERS] = {3.5f, 7.0f, 9.0f, 11.0f, 13.0f, 0.7f};
static const float bowl_gain[FART_BOWL_FILTERS] = {1.0f, 1.2f, 0.9f, 0.6f, 0.45f, 0.28f};
/* Water is a source in the same cavity, but low down: it drives the slot
 * less than the modes. */
#define BOWL_WATER_PORT 0.4f
#define BOWL_WATER 1.75f
static inline float svf_lp(fart_svf_t *s, float x)
{
    float hp = (x - (s->r + s->g) * s->bp - s->lp) * s->h;
    float v1 = s->g * hp, bp = s->bp + v1; s->bp = bp + v1;
    float v2 = s->g * bp, lp = s->lp + v2; s->lp = lp + v2;
    return lp;
}
static inline float bowl_sample(fart_t *f, float v, float water)
{
    fart_svf_t *s = f->bowl;
    float in = v + BOWL_WATER * water;
    float y = svf_lp(&s[BOWL_PORT], v + BOWL_WATER_PORT * water);
    for (unsigned k = BOWL_MODE; k < BOWL_HISS; ++k) y -= bowl_gain[k] * svf_bp(&s[k], in);
    return y + bowl_gain[BOWL_HISS] * svf_bp(&s[BOWL_HISS], in);
}
#endif
void fart_place_set(fart_t *f, unsigned place)
{
    if (place >= FART_PLACES) place = 0;
    struct place_recipe recipe, *r = &recipe;
    recipe_get(r, place);
#ifdef FART_TRAIL
    /* ECHO: x1/4..x4 on the reverb time and the slapback's repeats; 64 leaves
     * the recipe alone. Places without a room gain one above 64. */
    f->echo_v = (unsigned)(f->param[FART_ECHO] * 127.0f + 0.5f);
    if (f->echo_v != 64U) {
        float scale = exp2f_(((float)f->echo_v - 64.0f) / 32.0f);
        if (r->rt60 > 0) r->rt60 *= scale;
        else if (f->echo_v > 64U) {
            float k = ((float)f->echo_v - 64.0f) / 63.0f;
            r->rt60 = 0.4f + 2.6f * k; r->size = 0.5f; r->fdn_damp_hz = 6000.0f; r->fdn_gain = 0.6f * k;
        }
        if (r->echo_fb > 0) r->echo_fb = exp2f_(-1.7369656f / scale); /* log2(0.3), the one recipe with an echo */
    }
#endif
    fart_place_cfg_t *c = &f->pc;
#ifdef FART_TRAIL
    if (place != FART_TOILET_BOWL) water_clear(&f->water);
    else if (f->place != place) {
        f->water.next = 1U + (unsigned)(0.2f * FART_RATE);
        memset(f->bowl, 0, sizeof f->bowl);
        for (unsigned k = 0; k < FART_BOWL_FILTERS; ++k) svf_set(&f->bowl[k], bowl_hz[k], bowl_q[k], FART_RATE);
    }
#endif
    f->place = place;
    c->er_count = 0;
    c->hp_a = r->hp_hz > 0 ? expf_(-2.0f * PI_F * r->hp_hz / FART_RATE) : 0;
    c->ls_a = r->ls_hz > 0 ? onepole(r->ls_hz, FART_RATE) : 0;
    c->ls_gain = r->ls_gain;
    lp2_set(&c->lp, r->lp_hz, 0.707f);
    c->lp_on = r->lp_hz < 15000.0f;
    c->hs_a = r->hs_hz > 0 ? onepole(r->hs_hz, FART_RATE) : 0;
    c->hs_gain = r->hs_gain;
    c->pk_gain = r->pk_hz > 0 ? r->pk_gain : 0;
    if (r->pk_hz > 0) svf_set(&c->pk, r->pk_hz, r->pk_q, FART_RATE);
    for (unsigned i = 0; i < 2; ++i) {
        c->mode_gain[i] = r->mode_hz[i] > 0 ? r->mode_gain[i] : 0;
        if (r->mode_hz[i] > 0) svf_set(&c->mode[i], r->mode_hz[i], r->mode_q[i], FART_RATE);
    }
    c->drive = r->drive; c->level = r->level; c->dry = r->dry;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned d = (unsigned)(r->er_ms[i] * FART_RATE / 1000.0f);
        c->er_delay[i] = d < 1 ? 1 : d > FART_ER_LEN - 1 ? FART_ER_LEN - 1 : d;
        c->er_gain[i] = r->er_ms[i] > 0 ? r->er_gain[i] : 0;
        if (c->er_gain[i] > 0) c->er_count = i + 1;
    }
    unsigned cd = (unsigned)(r->comb_ms * FART_RATE / 1000.0f);
    c->comb_delay = cd < 1 ? 1 : cd > FART_COMB_LEN - 1 ? FART_COMB_LEN - 1 : cd;
    c->comb_fb = r->comb_fb; c->comb_gain = r->comb_ms > 0 ? r->comb_gain : 0;
    c->comb_damp = r->comb_lp_hz > 0 ? onepole(r->comb_lp_hz, FART_RATE) : 1;
    static const unsigned base[4] = {1009, 919, 823, 719};
    c->fdn_gain = r->rt60 > 0 ? r->fdn_gain : 0;
    for (unsigned i = 0; i < 4; ++i) {
        unsigned d = (unsigned)((float)base[i] * clampf(r->size, 0.05f, 1.0f));
        c->fdn_delay[i] = d < 23 ? 23 : d > FART_FDN_LEN - 1 ? FART_FDN_LEN - 1 : d;
        /* RT60: -60 dB after rt60 seconds -> gain per pass. */
        c->fdn_fb[i] = r->rt60 > 0 ? exp2f_(-3.0f * 3.32192809f * (float)c->fdn_delay[i] / (FDN_RATE * r->rt60)) : 0;
    }
    c->fdn_damp = r->fdn_damp_hz > 0 ? onepole(r->fdn_damp_hz, FDN_RATE) : 1;
    unsigned ed = (unsigned)(r->echo_ms * ECHO_RATE / 1000.0f);
    c->echo_delay = ed < 1 ? 1 : ed > FART_ECHO_LEN - 1 ? FART_ECHO_LEN - 1 : ed;
    c->echo_fb = r->echo_fb; c->echo_gain = r->echo_ms > 0 ? r->echo_gain : 0;
    f->idle_blocks = 0;
}

#ifdef FART_TRAIL
/* ---- water ---- */
static void bubble_start(fart_water_t *w, float hz, float seconds, float amp, float wait)
{
    fart_bubble_t *b = &w->bubble[w->slot++ % FART_BUBBLES];
    b->phase = 0; b->inc = hz / FART_RATE; b->env = 1.0f; b->attack = 0; b->amp = amp;
    b->wait = (unsigned)(wait * FART_RATE);
    b->decay = expf_(-1.0f / (seconds * FART_RATE));
    b->grow = 0.16f * b->inc / (seconds * FART_RATE); /* climbs about 16% in all */
}
/* One thing hits the water: always a plop, bigger ones more often splash
 * too. PLOP SIZE centres the size, SPLASH sets the odds (0: never). */
static __attribute__((noinline)) void water_hit(fart_t *f)
{
    fart_water_t *w = &f->water;
    float size = clampf(f->plop_size + 0.6f * rand01(&w->seed) - 0.3f, 0.05f, 1.0f);
    float hz = 185.0f * exp2f_(1.2f * (1.0f - size) + 0.15f * noise(&w->seed));
    float close = 0.012f + 0.02f * size + 0.013f * rand01(&w->seed), amp = 0.28f + 0.27f * size;
    bubble_start(w, hz, 0.017f + 0.014f * size, amp, close);
    /* One to three smaller bubbles straggle up behind it. */
    for (unsigned n = 1U + (unsigned)(3.0f * rand01(&w->seed)); n; --n) {
        close += 0.018f + 0.06f * rand01(&w->seed); amp *= 0.25f + 0.35f * rand01(&w->seed);
        bubble_start(w, hz * (1.15f + 1.3f * rand01(&w->seed)), 0.01f + 0.012f * rand01(&w->seed), amp, close);
    }
    ++w->plops;
    unsigned splash = rand01(&w->seed) < f->splash_amt * (0.2f + 0.8f * size);
    svf_set(&w->tone, splash ? 1800.0f + 1200.0f * rand01(&w->seed) : 4500.0f, splash ? 0.6f : 0.5f, FART_RATE);
    w->splash = splash ? 0.16f + 0.2f * size : 0.12f + 0.06f * size;
    w->splash_env = 0;
    w->splash_decay = expf_(-1.0f / (FART_RATE * (splash ? 0.035f + 0.045f * size : 0.0035f)));
    w->spray = splash ? 0.09f : 0.035f + 0.03f * size;
    w->drops = 2U + (unsigned)(3.0f * rand01(&w->seed));
    w->drop_wait = (unsigned)((0.04f + 0.05f * rand01(&w->seed)) * FART_RATE);
    if (splash) {
        ++w->splashes;
        w->drops = 5U + (unsigned)(10.0f * size * rand01(&w->seed));
    }
}
/* PLOPS sets how often things land while the note sounds; 0 is a dry bowl. */
static float water_sample(fart_t *f)
{
    fart_water_t *w = &f->water;
    float rate = f->plop_rate, y = 0;
    if (rate > 0 && f->active) {
        unsigned due = w->next && !--w->next;
        if (due) water_hit(f);
        /* Also when PLOPS comes up from 0 in the middle of a note. */
        if (!w->next) w->next = 1U + (unsigned)((0.3f + 1.4f * rand01(&w->seed)) * FART_RATE / rate);
    }
    if (w->last && !--w->last && rate > 0) water_hit(f); /* the parting plop */
    if (w->drops && !--w->drop_wait) {
        --w->drops;
        float r = rand01(&w->seed); /* mostly faint, now and then a clear one */
        bubble_start(w, 1000.0f * exp2f_(1.8f * rand01(&w->seed)), 0.003f + 0.005f * rand01(&w->seed), 0.02f + 0.09f * r * r * r, 0);
        w->drop_wait = 1U + (unsigned)((0.004f + 0.07f * r * rand01(&w->seed)) * FART_RATE);
    }
    for (unsigned k = 0; k < FART_BUBBLES; ++k) {
        fart_bubble_t *b = &w->bubble[k];
        if (b->env < 1e-4f) { b->env = 0; continue; }
        if (b->wait) { --b->wait; continue; }
        b->phase += b->inc; if (b->phase >= 1.0f) b->phase -= 1.0f;
        b->inc += b->grow; b->grow *= b->decay;
        b->attack += 0.015f * (1.0f - b->attack);
        float u = 4.0f * b->phase;
        u = u < 1.0f ? u : u < 3.0f ? 2.0f - u : u - 4.0f;
        y += b->amp * b->env * b->attack * sin_(0.5f * PI_F * u);
        b->env *= b->decay;
    }
    if (w->splash > 1e-4f) {
        w->splash_env += 0.03f * (1.0f - w->splash_env);
        w->splash *= w->splash_decay;
    } else w->splash = 0;
    if (w->spray > 1e-4f) {
        y += svf_bp(&w->tone, noise(&w->seed)) * (w->splash + w->spray) * w->splash_env;
        w->spray *= 0.99965f; /* about 65 ms */
    } else w->spray = 0;
    return y * f->water_gain;
}
static unsigned water_busy(const fart_water_t *w)
{
    unsigned busy = w->last || w->drops || w->splash > 0 || w->spray > 0;
    for (unsigned k = 0; k < FART_BUBBLES; ++k) busy |= w->bubble[k].env > 0;
    return busy;
}
static void water_clear(fart_water_t *w)
{
    memset(w->bubble, 0, sizeof w->bubble);
    w->splash = w->spray = 0; w->next = w->last = w->drops = 0;
}
#endif

/* ---- voice ---- */
static void derive(fart_t *f)
{
    const float *p = f->param;
    f->press_scale = 0.2f + 1.2f * p[FART_PRESSURE]; /* 0 stays under any threshold */
    f->th_base = 0.2f + 0.34f * p[FART_TENSION];
    /* Tension: x0.6..x2.0 on the pulse rate; wet mass loading lowers it. */
    f->f_mult = 0.6f * exp2f_(1.7369656f * p[FART_TENSION]) * (1.0f - 0.3f * p[FART_WET]);
    f->flap_zeta = 0.45f + 0.5f * p[FART_WET];
    /* Tension stiffens the flap (shorter, brighter pulses); wet adds mass. */
    f->flap_hz = FLAP_HZ * (0.75f + 0.7f * p[FART_TENSION]) * (1.0f - 0.3f * p[FART_WET]);
    f->wet_amt = p[FART_WET];
    f->burst_rate = 40.0f * p[FART_WET] / FART_RATE;
    f->cheek_amt = 0.22f * p[FART_CHEEK];
    f->rough_amt = 0.5f * p[FART_ROUGH];
    f->sputter_amt = 0.35f * p[FART_SPUTTER];
    f->strain_amt = 0.5f * p[FART_STRAIN];
    /* Volume: 30 ms .. 4 s of gas at the default type; strain extends it. */
    f->len_s = 0.03f * exp2f_(7.0588f * p[FART_VOLUME]) * (1.0f + p[FART_STRAIN]);
    f->gain = 1.6f * p[FART_LEVEL] * p[FART_LEVEL];
    float size_hz = 150.0f * exp2f_(1.415f * (1.0f - p[FART_SIZE])); /* 150..400 Hz */
    svf_set(&f->body1, size_hz, 2.5f, FART_RATE);
    svf_set(&f->body2, size_hz * 2.8f, 3.0f, FART_RATE);
    f->b1_gain = 1.5f + 2.0f * p[FART_CHEEK];
    f->b2_gain = 0.25f + 0.4f * p[FART_BRIGHT];
    f->direct_gain = 0.03f + 0.25f * p[FART_BRIGHT];
    lp2_set(&f->bright, 1000.0f * exp2f_(3.3f * p[FART_BRIGHT] - 1.2f * p[FART_WET]), 0.707f);
    f->turb_gain = 0.5f * (0.25f + 0.3f * p[FART_BRIGHT]);
    f->leak_gain = 0.02f;
    f->clip_drive = 1.0f + 1.5f * p[FART_PRESSURE];
    svf_set(&f->turb, 1100.0f, 0.8f, FART_RATE);
#ifdef FART_TRAIL
    f->trail = 3.0f * p[FART_CLIMB]; /* octaves */
    f->trail_follow = clampf(4.0f * p[FART_CLIMB], 0.0f, 1.0f);
    f->trail_hold = 0.9f * p[FART_HOLD]; /* share of the gas */
    f->trail_fade = p[FART_FADE];
    if (f->echo_v != (unsigned)(p[FART_ECHO] * 127.0f + 0.5f)) fart_place_set(f, f->place);
    /* PLOPS: one every 2..11 s at 1, every 0.2..1 s at 127. */
    f->plop_rate = p[FART_PLOPS] > 0 ? 0.15f + 1.5f * p[FART_PLOPS] : 0;
    f->plop_size = p[FART_PLOP_SIZE]; f->splash_amt = p[FART_SPLASH];
    f->water_gain = 2.0f * p[FART_WATER]; /* 64 is the level it was recorded at */
#endif
    f->dirty = 0;
}

void fart_set(fart_t *f, unsigned param, float value)
{
    if (param >= FART_PARAMS) return;
    f->param[param] = clampf(value, 0.0f, 1.0f);
    f->dirty = 1;
}

void fart_init(fart_t *f, uint32_t seed)
{
    memset(f, 0, sizeof *f);
    f->seed = seed ? seed : 0x2545f491u;
#ifdef FART_TRAIL
    f->water.seed = f->seed ^ 0x5bd1e995u; if (!f->water.seed) f->water.seed = 1;
#endif
    static const float def[FART_PARAMS] = {0.5f, 0.5f, 0.2f, 0.3f, 0.55f, 0.1f, 0.3f, 0.2f,
                                           0.5f, 0.4f, 0.8f, 0.8f,
#ifdef FART_TRAIL
                                           0, 0, 0, 64.0f / 127.0f,
                                           0, 64.0f / 127.0f, 64.0f / 127.0f, 64.0f / 127.0f,
#endif
    };
    memcpy(f->param, def, sizeof def);
    f->th_open = 0.37f; f->th_close = 0.15f; f->amp = 1.0f; f->jitter = 1.0f;
    derive(f);
    f->open_len = 0.4f * FART_RATE / f->flap_hz;
    fart_place_set(f, FART_OPEN_AIR);
}

void fart_note(fart_t *f, unsigned note, unsigned velocity, unsigned oneshot)
{
    if (!velocity) { fart_release(f); return; }
    if (note > 127) note = 127;
    if (velocity > 127) velocity = 127;
    f->key_hz = 220.0f * exp2f_(((float)note - 69.0f) / 12.0f); /* one octave under concert */
    f->velocity = (float)velocity / 127.0f;
    f->gas = 1.0f; f->gate = 1; f->oneshot = oneshot; f->active = 1; f->idle_blocks = 0;
    f->clamp = 0; f->rolled = 1; /* the first opening is never a sputter */
    f->hiss_env = 1.0f; f->note_cycles = f->cycles;
#ifdef FART_TRAIL
    /* The first one lands 0.1..0.4 s in from PLOPS 64 up, later below that. */
    f->water.last = 0;
    f->water.next = f->param[FART_PLOPS] > 0 ? 1U + (unsigned)((0.1f + 0.3f * rand01(&f->water.seed)) * FART_RATE /
                                                        clampf(2.0f * f->param[FART_PLOPS], 0.05f, 1.0f)) : 0;
#endif
    /* A new note snaps the valve: the push jumps halfway and the cavity
     * starts at the threshold, so the first pulse lands within a few ms. */
    float target = f->velocity * 0.45f + 0.55f;
    if (f->push < 0.5f * target) f->push = 0.5f * target;
    if (!f->open && f->cavity < f->th_open) f->cavity = f->th_open;
}
void fart_release(fart_t *f) { if (!f->oneshot) f->gate = 0; }
void fart_silence(fart_t *f)
{
    f->gate = f->active = 0; f->push = f->push_target = 0; f->flap = f->flap_v = 0;
    f->cavity = 0; f->burst_env = 0; f->gas = 0;
    memset(f->er, 0, sizeof f->er); memset(f->comb, 0, sizeof f->comb);
    memset(f->fdn, 0, sizeof f->fdn); memset(f->echo, 0, sizeof f->echo);
    f->comb_z = f->fdn_acc = f->echo_acc = f->echo_out = f->echo_prev = 0;
    memset(f->fdn_z, 0, sizeof f->fdn_z);
    f->fdn_out[0] = f->fdn_out[1] = f->fdn_prev[0] = f->fdn_prev[1] = 0;
#ifdef FART_TRAIL
    water_clear(&f->water);
#endif
    f->idle_blocks = IDLE;
}
unsigned fart_busy(const fart_t *f) { return f->active || f->idle_blocks < IDLE; }

static void new_cycle_thresholds(fart_t *f)
{
    f->parity ^= 1U;
    /* Rough: per-cycle jitter of threshold, charge time and pulse height. */
    float th = f->th_base * (1.0f + 0.5f * f->rough_amt * noise(&f->seed));
    th *= f->parity ? 1.0f + f->cheek_amt : 1.0f - f->cheek_amt;
#ifdef FART_TRAIL
    /* Threshold follows the falling pressure: pulses shrink, and the charge
     * time no longer stretches, so the pitch is free to climb. */
    if (f->trail > 0) th *= 1.0f - f->trail_follow * (0.7f - 0.7f * sqrtf_(f->gas > 0 ? f->gas : 0));
#endif
    f->th_open = th; f->th_close = th * 0.4f;
    f->jitter = 1.0f + f->rough_amt * noise(&f->seed);
    f->amp = 1.0f + 1.4f * f->rough_amt * noise(&f->seed);
}

/* A wet burst's resonator: shared by the opening and the film ticks
 * (code size only; the arithmetic is unchanged). */
static __attribute__((noinline)) void burst_tune(fart_t *f, float hz)
{
    svf_set(&f->burst, hz, 6.0f, FART_RATE);
    f->burst_decay = expf_(-1.0f / (FART_RATE * (0.003f + 0.007f * 600.0f / hz)));
}

static inline float voice_sample(fart_t *f)
{
    /* Reservoir. */
    float target = f->gate && f->gas > 0 ? f->velocity * 0.45f + 0.55f : 0.0f;
    f->push += (target - f->push) * (target > f->push ? 0.0028f : 0.0004f); /* ~8 ms / ~55 ms */
    if (!f->strain_count--) {
        f->strain_count = 5300U + (unsigned)(rand01(&f->seed) * 12300.0f); /* a new push every 0.12..0.4 s */
        f->strain_target = noise(&f->seed);
    }
    f->strain += (f->strain_target - f->strain) * 0.0004f;
    float gas = f->gas > 0 ? f->gas : 0;
    float pr = f->push * f->press_scale * (1.0f + f->strain_amt * f->strain) * (0.3f + 0.7f * sqrtf_(gas));
    /* Cavity charges from the reservoir. */
    f->cavity += f->charge_k * f->jitter * (pr - f->cavity);
    /* Valve state machine. */
    if (!f->open) {
        if (f->clamp) --f->clamp; /* sputter: held shut while the cavity fills */
        else if (f->cavity > f->th_open) {
            if (!f->rolled && rand01(&f->seed) < f->sputter_amt) {
                f->rolled = 1;
                f->clamp = (unsigned)((0.01f + 0.14f * rand01(&f->seed)) * FART_RATE);
            } else {
                f->open = 1; f->rolled = 0; ++f->cycles;
                if (rand01(&f->seed) < f->wet_amt * 0.9f) f->burst_env = 0.5f + 0.5f * rand01(&f->seed);
                if (f->burst_env > 0.4f) {
                    float hz = 600.0f * exp2f_(2.32f * rand01(&f->seed));
                    burst_tune(f, hz);
                }
            }
        }
    } else if (f->cavity < f->th_close) {
        f->open = 0;
        new_cycle_thresholds(f);
    }
    /* Sprung flap, heavily damped when shut; it strikes the seat at 0. */
    float accel = f->flap_w2 * ((f->open ? 1.0f : 0.0f) - f->flap) - (f->open ? f->flap_d : f->flap_d_shut) * f->flap_v;
    f->flap_v += accel; f->flap += f->flap_v;
    if (f->flap < 0) { f->flap = 0; f->flap_v = 0; }
    if (f->flap > 1.4f) { f->flap = 1.4f; f->flap_v = 0; }
    /* The open time (the cavity charges again as soon as the valve starts to
     * shut) steers the charge rate, so the period follows the key whatever
     * the pulse shape. */
    if (f->open) ++f->pulse_count;
    else if (f->pulse_count) { f->open_len += 0.3f * ((float)f->pulse_count - f->open_len); f->pulse_count = 0; }
    float valve = f->flap > 0 ? f->flap * f->amp * sqrtf_(f->cavity > 0 ? f->cavity : 0) : 0.0f;
    f->cavity -= f->drain_k * valve;
    /* The leak follows the slow reservoir: refresh its square root every 16 samples. */
    if (!(f->tick++ & 15U)) f->leak = f->leak_gain * sqrtf_(pr);
    float leak = f->leak;
    float flow = valve + leak;
    f->gas -= flow * f->gas_k;
    /* Radiated sound is the rate of change of flow; turbulence rides on it. */
    float rad = (valve - f->flow_prev) * f->rad_gain; f->flow_prev = valve;
    /* Leak hiss fades about 40 ms after the last opening, so it doesn't hang
     * over the end; a note that never opens (SILENT) keeps it. */
    if (valve > 0 || f->cycles == f->note_cycles) f->hiss_env = 1.0f;
    else f->hiss_env *= 0.99943f;
    float hiss = svf_bp(&f->turb, noise(&f->seed) * (valve * f->turb_gain + leak * 3.0f * f->hiss_env));
    /* Wet film bursts: noise ticks through a randomly tuned resonator. */
    if ((f->tick & 15U) == 1U && f->flap > 0.05f && rand01(&f->seed) < 16.0f * f->burst_rate) {
        f->burst_env = 0.3f + 0.4f * rand01(&f->seed);
        float hz = 600.0f * exp2f_(2.32f * rand01(&f->seed));
        burst_tune(f, hz);
    }
    float wet = 0;
    if (f->burst_env > 1e-4f) {
        wet = svf_bp(&f->burst, noise(&f->seed) * f->burst_env) * 2.5f * f->wet_amt;
        f->burst_env *= f->burst_decay;
    }
    /* Body: fixed resonances, so pitch moves the pulse rate, not the formant. */
    float y = svf_bp(&f->body1, rad) * f->b1_gain + svf_bp(&f->body2, rad) * f->b2_gain + rad * f->direct_gain;
    y = lp2(&f->bright, y + hiss) + wet;
    y = softclip(y * f->clip_drive) * (1.0f / f->clip_drive);
    /* DC blocker (the clip is asymmetric). */
    float out = y - f->dc_x + 0.995f * f->dc_y; f->dc_x = y; f->dc_y = out;
#ifdef FART_TRAIL
    out *= f->trail_gain;
#endif
    return out;
}

static void voice_block(fart_t *f)
{
    if (f->dirty) derive(f);
    float rate = f->key_hz * f->f_mult;
#ifdef FART_TRAIL
    f->trail_gain = 1.0f;
    if (f->trail > 0 || f->trail_fade > 0) {
        /* x runs 0..1 over the gas left after HOLD. */
        float x = clampf((1.0f - f->gas - f->trail_hold) / (1.0f - f->trail_hold), 0.0f, 1.0f), bend = x * x;
        rate *= exp2f_(f->trail * bend); /* slow at first, steepest at the end */
        /* FADE: 0 none, half fades to nothing at the very end, full sooner. */
        float fade = 2.0f * f->trail_fade;
        f->trail_gain = fade <= 1.0f ? 1.0f - fade * bend : (1.0f - bend) * (1.0f - (fade - 1.0f) * x);
    }
#endif
    float hz = clampf(rate, 12.0f, 900.0f);
    float period = FART_RATE / hz, closed = period - OPEN_K * f->open_len;
    if (closed < 0.3f * period) closed = 0.3f * period;
    f->drain_k = DRAIN * (f->flap_hz / FLAP_HZ) / FART_RATE;
    /* The drain must always beat the inflow or the valve blows open and
     * stays open; past that the pulse rate saturates instead. */
    f->charge_k = clampf(CHARGE / closed, 0.0f, CAP * f->drain_k);
    float w = clampf(2.0f * PI_F * f->flap_hz / FART_RATE, 0.0f, 0.9f);
    f->flap_w2 = w * w;
    f->flap_d = 2.0f * f->flap_zeta * w;
    f->flap_d_shut = 1.6f * f->flap_d;
    f->gas_k = 1.0f / (f->len_s * FART_RATE * FLOW_NOM);
#ifdef FART_TRAIL
    f->gas_k *= 1.0f / (1.0f + 0.5f * f->trail); /* the climb burns gas faster; make room for it */
#endif
    /* Faster pulses mean more slope per pulse; keep loudness roughly even. */
    f->rad_gain = 22.0f * sqrtf_(130.0f / hz);
}

static inline float rd(const int16_t *line, unsigned mask, unsigned pos, unsigned delay)
{ return from_line(line[(pos - delay) & mask]); }

int fart_render(fart_t *f, float *out, unsigned frames)
{
    if (!f->active && f->idle_blocks >= IDLE) {
        memset(out, 0, frames * 2 * sizeof *out);
        return 0;
    }
    if (f->active || f->dirty) voice_block(f);
    fart_place_cfg_t *c = &f->pc;
    float mix = f->param[FART_PLACE_MIX], gain = f->gain, peak = 0;
#ifdef FART_TRAIL
    /* Sat on, the bowl lets little of the open-air sound past: the dry share
     * of PLACE MIX is squared there (the ends of the knob stay put). */
    if (f->place == FART_TOILET_BOWL) mix = 1.0f - (1.0f - mix) * (1.0f - mix);
#endif
    for (unsigned i = 0; i < frames; ++i) {
        float v = f->active ? voice_sample(f) : 0.0f;
        /* Place: tone and drive. */
        float x = v;
#ifdef FART_TRAIL
        if (f->place == FART_TOILET_BOWL) x = bowl_sample(f, v, water_sample(f));
#endif
        if (c->hp_a > 0) { float y = 0.5f * (1.0f + c->hp_a) * (x - f->hp_x) + c->hp_a * f->hp_y; f->hp_x = x; f->hp_y = y; x = y; }
        if (c->ls_a > 0) { f->ls_z += c->ls_a * (x - f->ls_z); x += (c->ls_gain - 1.0f) * f->ls_z; }
        if (c->lp_on) x = lp2(&c->lp, x);
        if (c->hs_a > 0) { f->hs_z += c->hs_a * (x - f->hs_z); x = f->hs_z + c->hs_gain * (x - f->hs_z); }
        if (c->pk_gain > 0) x += c->pk_gain * svf_bp(&c->pk, x);
        for (unsigned m = 0; m < 2; ++m)
            if (c->mode_gain[m] > 0) x += c->mode_gain[m] * svf_bp(&c->mode[m], x);
        if (c->drive > 0) x = softclip(x * (1.0f + c->drive)) * (1.0f / (1.0f + 0.5f * c->drive));
        float d = x * c->level;
        /* Early reflections. */
        f->er[f->er_pos & (FART_ER_LEN - 1)] = to_line(d);
        float el = 0, er = 0;
        for (unsigned k = 0; k < c->er_count; ++k) {
            if (c->er_gain[k] <= 0) continue;
            float t = rd(f->er, FART_ER_LEN - 1, f->er_pos, c->er_delay[k]) * c->er_gain[k];
            if (k & 1U) { er += t; el += 0.4f * t; } else { el += t; er += 0.4f * t; }
        }
        ++f->er_pos;
        /* Flutter comb. */
        float comb = 0;
        if (c->comb_gain > 0) {
            float t = rd(f->comb, FART_COMB_LEN - 1, f->comb_pos, c->comb_delay);
            f->comb_z += c->comb_damp * (t - f->comb_z);
            f->comb[f->comb_pos & (FART_COMB_LEN - 1)] = to_line(d + c->comb_fb * f->comb_z);
            comb = t * c->comb_gain;
        }
        ++f->comb_pos;
        /* FDN at a quarter rate, linearly interpolated back up. */
        float rl = 0, rr = 0;
        if (c->fdn_gain > 0) {
            f->fdn_acc += d + 0.5f * (el + er);
            if (++f->phase4 == 4) {
                f->phase4 = 0;
                float in = f->fdn_acc * 0.25f * 0.35f, o[4];
                /* Input diffusion: four short allpasses smear each pulse
                 * into a dense wash before the loop, so the tail doesn't ring. */
                {
                    static const uint8_t apd[4] = {37, 53, 79, 113};
                    for (unsigned k = 0; k < 4; ++k) {
                        float t = f->ap[k][(f->fdn_pos - apd[k]) & 127U];
                        float w = in + 0.6f * t;
                        f->ap[k][f->fdn_pos & 127U] = w;
                        in = t - 0.6f * w;
                    }
                }
                f->fdn_acc = 0;
                for (unsigned k = 0; k < 4; ++k) {
                    float t = rd(f->fdn[k], FART_FDN_LEN - 1, f->fdn_pos, c->fdn_delay[k]);
                    f->fdn_z[k] += c->fdn_damp * (t - f->fdn_z[k]);
                    o[k] = f->fdn_z[k];
                }
                float h[4] = {o[0] + o[1] + o[2] + o[3], o[0] - o[1] + o[2] - o[3],
                              o[0] + o[1] - o[2] - o[3], o[0] - o[1] - o[2] + o[3]};
                for (unsigned k = 0; k < 4; ++k)
                    f->fdn[k][f->fdn_pos & (FART_FDN_LEN - 1)] = to_line(in + 0.5f * c->fdn_fb[k] * h[k]);
                ++f->fdn_pos;
                f->fdn_prev[0] = f->fdn_out[0]; f->fdn_prev[1] = f->fdn_out[1];
                f->fdn_out[0] = (o[0] - o[3]) * c->fdn_gain; f->fdn_out[1] = (o[1] - o[2]) * c->fdn_gain;
            }
            float a = (float)f->phase4 * 0.25f;
            rl = f->fdn_prev[0] + (f->fdn_out[0] - f->fdn_prev[0]) * a;
            rr = f->fdn_prev[1] + (f->fdn_out[1] - f->fdn_prev[1]) * a;
        }
        /* Long echo at an eighth rate. */
        float echo = 0;
        if (c->echo_gain > 0) {
            f->echo_acc += d;
            if (++f->phase8 == 8) {
                f->phase8 = 0;
                float t = rd(f->echo, FART_ECHO_LEN - 1, f->echo_pos, c->echo_delay);
                f->echo[f->echo_pos & (FART_ECHO_LEN - 1)] = to_line(f->echo_acc * 0.125f + c->echo_fb * t);
                f->echo_acc = 0; ++f->echo_pos;
                f->echo_prev = f->echo_out; f->echo_out = t * c->echo_gain;
            }
            echo = f->echo_prev + (f->echo_out - f->echo_prev) * ((float)f->phase8 * 0.125f);
        }
        float l = c->dry * d + el + comb + rl + echo, r = c->dry * d + er + comb + rr + echo;
        l = ((1.0f - mix) * v + mix * l) * gain;
        r = ((1.0f - mix) * v + mix * r) * gain;
        out[2 * i] = l; out[2 * i + 1] = r;
        float m = absf(l) > absf(r) ? absf(l) : absf(r);
        if (m > peak) peak = m;
    }
    /* The voice ends when the push has gone and the flap has settled. */
    if (f->active && (!f->gate || f->gas <= 0) && f->push < 0.003f && f->flap <= 0 && f->burst_env < 1e-3f) {
        f->active = 0;
#ifdef FART_TRAIL
        /* One more after the end: always from PLOPS 64 up, less often below. */
        if (f->place == FART_TOILET_BOWL && rand01(&f->water.seed) < 2.0f * f->param[FART_PLOPS])
            f->water.last = 1U + (unsigned)((0.12f + 0.4f * rand01(&f->water.seed)) * FART_RATE);
#endif
    }
#ifdef FART_TRAIL
    if (water_busy(&f->water)) { f->idle_blocks = 0; return 1; }
#endif
    if (!f->active) {
        /* Hold the place running through its longest delay before idling. */
        unsigned hold = 8 + (c->echo_gain > 0 ? (unsigned)(c->echo_delay * 8U / frames) + 8 : 0);
        if (peak < 2e-5f) { if (f->idle_blocks < hold) ++f->idle_blocks; if (f->idle_blocks >= hold) f->idle_blocks = IDLE; }
        else f->idle_blocks = 0;
    }
    return 1;
}
