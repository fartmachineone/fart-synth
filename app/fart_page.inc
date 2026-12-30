/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 fartmachineone.
 * Fart page, included by screen.c so it shares the LCD helpers and cache.
 * EDIT on the fart track opens it. PRESETS picks the type (in kit mode, the
 * selected pad's type), ALGORITHM the type's place, SELECT the knob page
 * (1-3, the browser build 1-4), K1-K4 edit the type. Keys play; in kit mode a key also selects
 * its pad for editing. SAVE here stores all the types and every project
 * slot's kit map in the fart flash sector (fart_save); the stock project
 * save is one page away. */
static unsigned fart_knob_page, fart_pad;

static unsigned fart_type_now(void) { return fart_edit_type(fart_pad); }

static __attribute__((noinline)) void fart_page_draw(void)
{
    if (paint_rendering && paint_top + PAINT_ROWS <= 32) return;
    unsigned type = fart_type_now(), kit = fart_kit_mode();
    const struct fart_type *t = fart_type_get(type);
    if (!t) return;
    if (!paint_rendering) {
        uint32_t sig = signature(type | (fart_knob_page << 8) | (kit << 10) | (fart_pad << 11) | (track << 16),
                                 t, sizeof *t);
        if (notice) sig = signature(sig, notice, (unsigned)strlen(notice));
        if (cache->middle_cache == sig) return;
        cache->middle_cache = sig;
    }
    paint_fill(0, 32, 240, 208, BACK);
    memset(cache->foot_cache, 0xff, sizeof cache->foot_cache);
    text(8, 38, "FART", 2, AMBER, BACK);
    text(64, 42, kit ? "KIT" : "PITCHED", 1, DIM, BACK);
    number(192, 38, fart_knob_page + 1, 1, 1, TEXT, BACK);
#ifdef FART_TRAIL
    text(198, 38, "/4", 1, DIM, BACK);
#else
    text(198, 38, "/3", 1, DIM, BACK);
#endif
    number(8, 62, type + 1, 2, 1, DIM, BACK);
    text(8, 74, t->name, 2, TEXT, BACK);
    text(8, 100, "PLACE", 1, DIM, BACK);
    text(44, 100, fart_place_name(t->place), 1, ACCENT, BACK);
    if (kit) {
        text(8, 118, "PAD", 1, DIM, BACK);
        text(32, 118, groove_pad_label(track, fart_pad), 1, TEXT, BACK);
    }
    /* One help line: flash is tight (docs/DEVICE-BUILD.md). */
    text(8, 168, "PRESETS TYPE ALGO PLACE", 1, DIM, BACK);
    for (unsigned i = 0; i < 4; ++i) {
        unsigned p = fart_knob_page * 4U + i;
        char value[12];
        decimal(value, t->param[p], 1);
        knob(i, fart_param_name(p), value, colors[i]);
    }
    text(8, 231, notice, 1, DIM, BACK);
}

static void fart_page_input(const struct fm1_controls *controls, uint32_t key_down)
{
    int direction = (controls->encoders[0] > 0) - (controls->encoders[0] < 0);
    fart_knob_page = (unsigned)clamp((int)fart_knob_page + direction, 0, FART_PARAMS / 4 - 1);
    if (fart_kit_mode()) {
        for (unsigned key = 0; key < 27; ++key)
            if (key_down & (1U << key)) {
                int pad = groove_pad_index(track, groove_key_note(track, key, octave));
                if (pad >= 0) fart_pad = (unsigned)pad;
            }
    } else fart_pad = 0;
    fart_select_type(fart_pad, controls->encoders[6]);
    fart_place_edit(fart_type_now(), controls->encoders[1]);
    for (unsigned col = 0; col < 4; ++col)
        if (controls->encoders[2 + col])
            fart_param_edit(fart_type_now(), fart_knob_page * 4U + col,
                            fm_encoder_delta(2 + col, controls->encoders[2 + col]));
}
