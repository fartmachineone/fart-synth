/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 fartmachineone.
 * FM1 glue for the fart voice (app/fart_core.c): one app-side mono voice,
 * mixed into the final output in fm1_output_mix(), played by one ordinary
 * track whose stock source is kept at volume 0.
 *
 * Notes reach the voice through three taps, each with its own
 * single-producer ring:
 *   fart_tap_local      panel keys, from groove_midi_local()  (control task)
 *   fart_tap_routed     external MIDI, fm1_app_midi_received() (routing task)
 *   fart_tap_sequenced  steps and arp, groove_midi_note()       (audio ISR)
 * Over a melodic source the keys play the selected type pitched. Over a
 * drum source (808, sampler) each pad plays its own type, one-shot: the
 * pad grid and drum steps are the kit editor. */
#ifndef FM1_FART_H
#define FM1_FART_H
#include "fm1.h"
#include "fart_core.h"

#ifdef FART_TRAIL
enum { FART_TYPES = 17 }; /* the browser build has one more */
#else
enum { FART_TYPES = 16 };
#endif
enum { FART_NAME = 11, FART_KIT_PADS = 16, FART_NO_TRACK = 0xff };
/* 24 bytes (32 with knob pages 4 and 5): the unit the fart sector (GROOVE_FART_OFFSET) stores. */
struct fart_type {
    uint8_t param[FART_PARAMS]; /* 0..127 */
    uint8_t place;
    char name[FART_NAME];
};
_Static_assert(sizeof(struct fart_type) == 12 + FART_PARAMS, "fart type layout");

/* Control task. */
void fart_app_init(void);                 /* before audio starts */
void fart_poll(void);                     /* once per control iteration */
unsigned fart_track(void);                /* FART_NO_TRACK when off */
int fart_track_set(unsigned track);       /* FART_NO_TRACK turns it off */
unsigned fart_kit_mode(void);             /* the fart track has drum pads */
unsigned fart_edit_type(unsigned pad);    /* type the knobs edit */
void fart_select_type(unsigned pad, int delta); /* PRESETS: pitched type or pad's type */
void fart_place_edit(unsigned type, int delta);
void fart_param_edit(unsigned type, unsigned param, int delta);
const struct fart_type *fart_type_get(unsigned type);
void fart_all_off(void);

/* Storage: all the types and one kit map (pad -> type) per project slot live
 * in RAM and are written to the fart sector by SAVE on the fart page. The
 * kit map follows the current project slot. */
enum { FART_SAVE_BLOCKED = 1 };  /* a legacy sample bank covers the sector */
int fart_save(void);             /* 0, FART_SAVE_BLOCKED or a negative flash error */
int fart_store_recover(void);    /* finish an interrupted compaction; shared staging owner */

/* Taps. */
void fart_tap_local(const uint8_t *message, size_t bytes);
void fart_tap_routed(const uint8_t *message, size_t bytes);
FM1_AUDIO_CODE void fart_tap_sequenced(unsigned track, unsigned note, unsigned velocity);

/* Audio ISR: add the voice to one Q23 stereo block before master gain. */
FM1_AUDIO_CODE void fart_mix(int32_t *output);

#endif
