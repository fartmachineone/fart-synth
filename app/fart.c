/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception
 * Copyright (c) 2026 fartmachineone.
 * FM1 glue for the fart voice. See fart.h. */
#include "fart.h"
#include "instrument.h"
#include <stddef.h>
#include <string.h>

#ifdef FM1_HOST_TEST
#include <stdatomic.h>
#define WORD _Atomic(unsigned)
#else
#define WORD volatile unsigned
#endif
static FM1_AUDIO_CODE void barrier(void)
{
#ifndef FM1_HOST_TEST
    __asm__ volatile("csync" ::: "memory");
#endif
}

/* Factory types; SAVE on the fart page stores edits (see Storage).
 * Parameters: PRESSURE TENSION WET CHEEK | VOLUME SPUTTER ROUGH STRAIN |
 * SIZE BRIGHT PLACE-MIX LEVEL | HOLD CLIMB FADE ECHO |
 * PLOPS PLOP-SIZE SPLASH WATER, 0..127. */
/* Written down with knob pages 1-3; types_reset() fills in the rest. */
enum { FACTORY_PARAMS = 12 };
static const struct { uint8_t param[FACTORY_PARAMS], place; char name[FART_NAME]; } factory[FART_TYPES] = {
    {{ 64,  64,  25,  40,  70,  12,  38,  25,  63,  50, 100, 100}, FART_OPEN_AIR,     "CLASSIC"},
    {{ 84, 118,   6,  10,  62,   4,  14,  10,  27, 105, 100,  92}, FART_BATHROOM,     "SQUEAKER"},
    {{ 78,  12,  22,  70,  86,   6,  45,  30, 117,  30, 100, 104}, FART_OPEN_AIR,     "TUBA"},
    {{ 70,  50, 118,  40,  62,  30,  60,  20,  67,  45, 100, 100}, FART_OPEN_AIR,     "WET ONE"},
    {{ 52,  62,  20,  25,  84, 112,  40,  35,  63,  55, 100, 100}, FART_OPEN_AIR,     "PT-PT-PT"},
    {{  6,  80,  10,  10,  80,   0,  30,  20,  63,  60, 100, 112}, FART_OPEN_AIR,     "SILENT"},
    {{ 88,  44,  30, 124,  60,  14,  95,  20,  77,  60, 100,  96}, FART_OPEN_AIR,     "RASPBERRY"},
    {{ 62,  56,  20,  40, 122,  20,  40,  85,  63,  50, 100,  96}, FART_OPEN_AIR,     "LONG HAUL"},
    {{ 96,  72,  10,  30,  14,   0,  22,   0,  57,  60, 100, 100}, FART_OPEN_AIR,     "QUICKIE"},
    {{ 74,  52,  25,  50,  72,  16,  45,  25,  72,  50, 120, 110}, FART_JEANS,        "JEANS"},
    {{ 70,  40,  35,  50,  95,  10,  40,  40,  82,  40, 120, 118}, FART_UNDER_COVERS, "DUTCH OVEN"},
    {{ 86,  48,  25, 110,  64,  12,  70,  20,  72,  55, 110, 100}, FART_HARD_CHAIR,   "CHAIR RIP"},
    {{ 76, 104,  15,  20,  70,   8,  25,  20,  37,  90, 100,  92}, FART_BATHROOM,     "SHOWER"},
    {{ 72,  58,  20,  40,  75,  20,  45,  25,  67,  55, 110,  96}, FART_STAIRWELL,    "STAIRWELL"},
    {{ 58,  66,  15,  30,  90,  30,  35,  30,  63,  45, 115,  96}, FART_CHURCH_PEW,   "CHURCH PEW"},
    {{ 90,  40,  30,  60,  80,  10,  55,  30,  87,  60, 110,  92}, FART_STADIUM_PA,   "STADIUM"},
#ifdef FART_TRAIL
    /* Long; climbs in pitch and fades as the gas runs out.
     * SPUTTER stays 0: it rolls per opening, so any more stutters here. */
    {{ 64,  44,  12,   8, 122,   0,  16,  20,  55,  60, 100,  98}, FART_OPEN_AIR, "TRAIL OFF"},
#endif
};
static void types_reset(struct fart_type *t)
{
    for (unsigned i = 0; i < FART_TYPES; ++i, ++t) {
        memcpy(t->param, factory[i].param, FACTORY_PARAMS);
        memcpy(&t->place, &factory[i].place, 1 + FART_NAME);
#ifdef FART_TRAIL
        /* HOLD CLIMB FADE ECHO: no tail, the place's own echo.
         * PLOPS PLOP-SIZE SPLASH WATER: no water until PLOPS comes up. */
        static const uint8_t rest[FART_PARAMS - FACTORY_PARAMS] = {0, 0, 0, 64, 0, 64, 64, 64};
        memcpy(t->param + FACTORY_PARAMS, rest, sizeof rest);
    }
    t[-1].param[FART_CLIMB] = 68; t[-1].param[FART_FADE] = 64; /* TRAIL OFF */
#else
    }
#endif
}

/* Control-owned state, read by the audio ISR. Byte stores are atomic on
 * both targets; edit_revision tells the ISR to reload the sounding type. */
static struct fart_type types[FART_TYPES];
static volatile uint8_t track_id = FART_NO_TRACK, pitched_type, track_muted;
static uint8_t saved_volume; /* the stock source's level before it was silenced */
static volatile uint8_t kit_map[FART_KIT_PADS]; /* the current slot's map, read by the ISR */
static uint8_t kit_maps[GROOVE_PROJECT_SLOTS][FART_KIT_PADS];
static uint8_t kit_slot = 0xffU, store_loaded;
static uint32_t store_sequence;
static WORD edit_revision;
static void store_load(void);

/* One ring per producer context. Event: note | velocity << 8 | kind << 16. */
enum { QUEUE = 32, EV_NOTE = 0, EV_ALL_OFF = 1 };
struct ring { WORD read, write; uint32_t data[QUEUE]; };
static struct ring rings[3]; /* 0 control, 1 routing, 2 audio */

/* Audio-owned state. */
static fart_t voice;
static float block[FM1_BLOCK_WORDS];
static unsigned sounding_type = 0xffU, sounding_note = 0xffU, seen_revision;
static float mute_gain;
#if defined(FM1_HOST_TEST) && defined(__wasm__)
/* Harness probe (browser build only): note-ons as the voice received them. */
static uint32_t test_blocks, test_count, test_log[256][2];
__attribute__((export_name("fart_test_events"))) const uint32_t *fart_test_events(void) { return &test_log[0][0]; }
__attribute__((export_name("fart_test_count"))) uint32_t fart_test_count(void) { return test_count; }
/* Valve openings so far: the true pulse count, whatever the waveform. */
__attribute__((export_name("fart_test_cycles"))) uint32_t fart_test_cycles(void) { return voice.cycles; }
/* Plops | splashes << 16 so far. */
__attribute__((export_name("fart_test_water"))) uint32_t fart_test_water(void) { return voice.water.plops | voice.water.splashes << 16; }
__attribute__((export_name("fart_test_reset"))) void fart_test_reset(void) { test_count = 0; }
#define TEST_LOG(note, velocity, type) do { if (test_count < 256) { \
    test_log[test_count][0] = test_blocks; \
    test_log[test_count][1] = (note) | ((velocity) << 8) | ((type) << 16); ++test_count; } } while (0)
#define TEST_BLOCK() (++test_blocks)
#else
#define TEST_LOG(note, velocity, type) ((void)0)
#define TEST_BLOCK() ((void)0)
#endif

static FM1_AUDIO_CODE void push(struct ring *r, uint32_t event)
{
    unsigned w = r->write;
    if (w - r->read >= QUEUE) return; /* full: drop, like a lost key */
    r->data[w & (QUEUE - 1)] = event;
    barrier();
    r->write = w + 1U;
}

/* Called once, at start-up; the statics above hold their first values. */
void fart_app_init(void)
{
    types_reset(types);
    for (unsigned p = 0; p < GROOVE_PROJECT_SLOTS; ++p)
        for (unsigned i = 0; i < FART_KIT_PADS; ++i) kit_maps[p][i] = (uint8_t)i;
    kit_slot = 0xffU; /* the first fart_poll copies the slot's map out */
    fart_init(&voice, 0x1234567u);
}

void fart_poll(void)
{
    /* Flash is read here, on the control task, not at init: boot stays read-
     * free until the platform is up, and the types are idle until a note. */
    if (!store_loaded) store_load();
    unsigned slot = groove_project_slot() % GROOVE_PROJECT_SLOTS;
    if (slot != kit_slot) {
        kit_slot = (uint8_t)slot;
        for (unsigned i = 0; i < FART_KIT_PADS; ++i) kit_map[i] = kit_maps[slot][i];
        ++edit_revision;
    }
    unsigned t = track_id;
    if (t >= GROOVE_TRACKS) return;
    struct groove_view v;
    groove_get_view(t, 0, &v);
    track_muted = (uint8_t)(!v.audible || groove_track_role(t) == GROOVE_TRACK_OFF);
}

unsigned fart_track(void) { return track_id; }
int fart_track_set(unsigned track)
{
    if (track != FART_NO_TRACK && track >= GROOVE_TRACKS) return -1;
    fart_all_off();
    unsigned old = track_id;
    if (old == track) return 0;
    struct groove_view v;
    if (old < GROOVE_TRACKS) {
        groove_get_view(old, 0, &v);
        groove_control_edit(old, 0, (int)saved_volume - (int)v.volume, 0);
    }
    if (track != FART_NO_TRACK) {
        /* Keep the stock source running silently: mute would also drop the
         * sequencer's note-ons before they reach groove_midi_note(). */
        groove_get_view(track, 0, &v);
        saved_volume = v.volume ? v.volume : 100U; /* 0: saved while it was the fart voice */
        groove_control_edit(track, 0, -(int)v.volume, 0);
    }
    track_id = (uint8_t)track;
    fart_poll();
    return 0;
}
unsigned fart_kit_mode(void) { return track_id < GROOVE_TRACKS && groove_pad_count(track_id) != 0; }
unsigned fart_edit_type(unsigned pad)
{
    if (fart_kit_mode()) return kit_map[pad % FART_KIT_PADS];
    return pitched_type;
}
static unsigned wrap(int value) { return (unsigned)((value % FART_TYPES + FART_TYPES) % FART_TYPES); }
void fart_select_type(unsigned pad, int delta)
{
    if (!delta) return;
    if (fart_kit_mode()) {
        unsigned p = pad % FART_KIT_PADS, t = wrap((int)kit_map[p] + delta);
        kit_map[p] = (uint8_t)t;
        if (kit_slot < GROOVE_PROJECT_SLOTS) kit_maps[kit_slot][p] = (uint8_t)t;
    } else pitched_type = (uint8_t)wrap((int)pitched_type + delta);
    ++edit_revision;
}
void fart_place_edit(unsigned type, int delta)
{
    if (type >= FART_TYPES || !delta) return;
    int p = (int)types[type].place + delta;
    types[type].place = (uint8_t)((p % FART_PLACES + FART_PLACES) % FART_PLACES);
    ++edit_revision;
}
void fart_param_edit(unsigned type, unsigned param, int delta)
{
    if (type >= FART_TYPES || param >= FART_PARAMS || !delta) return;
    int v = (int)types[type].param[param] + delta;
    types[type].param[param] = (uint8_t)(v < 0 ? 0 : v > 127 ? 127 : v);
    ++edit_revision;
}
const struct fart_type *fart_type_get(unsigned type) { return type < FART_TYPES ? &types[type] : NULL; }
void fart_all_off(void) { push(&rings[0], (uint32_t)EV_ALL_OFF << 16); }

/* ---- Storage. One 4 KiB sector at GROOVE_FART_OFFSET, carved off the top
 * of the sample bank below the DX7 library. Five 816-byte records are
 * appended in turn (version, sequence, CRC); the valid record with the
 * newest sequence wins, so a torn write falls back to the one before and
 * the sector is erased once per five saves. When it is full, the new record
 * commits in the shared staging sector first (as the DX7 library does),
 * then the sector is erased and rewritten; recover_staging() finishes an
 * interrupted copy. Project files are not touched. */
enum { STORE_MAGIC = 0x31464d46U /* "FMF1" */, STORE_VERSION = 1,
       JOURNAL_MAGIC = 0x4a464d46U /* "FMFJ" */, STAGE = GROOVE_PROJECT_SLOTS * 4096U,
       SAMPLE_BANK_MAGIC = 0x53314d46U };
struct store {
    uint32_t magic;
    uint16_t version, bytes;
    uint32_t sequence;
    struct fart_type types[FART_TYPES];
    uint8_t kit[GROOVE_PROJECT_SLOTS][FART_KIT_PADS];
    uint32_t crc;
};
struct journal { uint32_t magic, crc, commit; };
enum { STORE_SLOTS = FM1_FLASH_SECTOR_BYTES / sizeof(struct store) };
_Static_assert(sizeof(struct store) == 272 + sizeof(struct fart_type) * FART_TYPES, "fart store record layout");
#ifdef FART_TRAIL
_Static_assert(FART_KIT_PADS <= FART_TYPES, "a type for every pad");
_Static_assert(STORE_SLOTS == 5, "five records per sector");
#else
_Static_assert(STORE_SLOTS == 6, "six records per sector");
#endif
_Static_assert(sizeof(struct journal) + sizeof(struct store) <= FM1_FLASH_SECTOR_BYTES, "journal fits staging");
_Static_assert(GROOVE_FART_OFFSET % FM1_FLASH_SECTOR_BYTES == 0 &&
               GROOVE_FART_OFFSET + FM1_FLASH_SECTOR_BYTES == GROOVE_LIBRARY_OFFSET, "fart sector placement");
static struct store record; /* control-task scratch */

static uint32_t store_crc(const struct store *r) { return ~groove_crc32(~0U, r, offsetof(struct store, crc)); }
static int store_valid(const struct store *r)
{
    return r->magic == STORE_MAGIC && r->version == STORE_VERSION && r->bytes == sizeof *r && r->crc == store_crc(r);
}
/* Positive if a legacy sample bank reaches into the fart sector: it stays
 * readable, and the sector is left alone until the bank is reduced. */
static int store_blocked(void)
{
    uint32_t header[3];
    if (fm1_flash_size() < GROOVE_FLASH_BYTES) return FM1_FLASH_UNAVAILABLE;
    int r = fm1_flash_read(GROOVE_SAMPLE_OFFSET, header, sizeof header);
    if (r) return r;
    return header[0] == SAMPLE_BANK_MAGIC && header[2] > GROOVE_SAMPLE_LIMIT ? FART_SAVE_BLOCKED : 0;
}
static int journal_read(void)
{
    struct journal j;
    int r = fm1_flash_read(STAGE, &j, sizeof j);
    if (!r) r = fm1_flash_read(STAGE + sizeof j, &record, sizeof record);
    if (r) return r;
    return j.magic == JOURNAL_MAGIC && !j.commit && j.crc == record.crc && store_valid(&record);
}
static int newer(uint32_t a, uint32_t b) { return (int32_t)(a - b) > 0; }
/* Newest valid record into `record`; returns its slot, -1 if none, or the
 * index of the first erased slot through *empty (STORE_SLOTS if full). */
static int store_scan(unsigned *empty)
{
    int best = -1; uint32_t sequence = 0;
    *empty = STORE_SLOTS;
    for (unsigned i = 0; i < STORE_SLOTS; ++i) {
        uint32_t at = GROOVE_FART_OFFSET + i * (uint32_t)sizeof record;
        if (fm1_flash_read(at, &record, sizeof record)) return -2;
        const uint8_t *b = (const uint8_t *)&record;
        unsigned erased = 1;
        for (unsigned k = 0; k < sizeof record && erased; ++k) erased = b[k] == 0xffU;
        if (erased) { if (*empty == STORE_SLOTS) *empty = i; continue; }
        if (store_valid(&record) && (best < 0 || newer(record.sequence, sequence))) { best = (int)i; sequence = record.sequence; }
    }
    if (best >= 0) (void)fm1_flash_read(GROOVE_FART_OFFSET + (uint32_t)best * sizeof record, &record, sizeof record);
    return best;
}
static void store_apply(void)
{
    /* The CRC vouches for the bytes. Out of range they still do no harm:
     * params are clamped by fart_set, places by fart_place_set. */
    memcpy(types, record.types, sizeof types);
    for (unsigned p = 0; p < GROOVE_PROJECT_SLOTS; ++p)
        for (unsigned i = 0; i < FART_KIT_PADS; ++i)
            kit_maps[p][i] = (uint8_t)(record.kit[p][i] % FART_TYPES);
    store_sequence = record.sequence;
}
#ifdef FM1_OPEN_WEB
/* Browser saves from before knob page 5: 16 or 17 types with knob pages
 * 1-3 (24-byte types), then 17 with page 4 as well (28 bytes), each layout
 * on its own stride. Only read when no current record exists; the next SAVE
 * writes the new layout. What they lack stays factory. */
static int store_load_old(void)
{
    enum { HEAD = offsetof(struct store, types), TAIL = sizeof record.kit + 4, MAX = HEAD + 17 * 28 + TAIL };
    static const uint8_t layout[3][2] = {{16, 12}, {17, 12}, {17, 16}}; /* types, knobs */
    static uint8_t old[MAX];
    int found = 0; uint32_t sequence = 0;
    for (unsigned l = 0; l < 3; ++l) {
        const unsigned count = layout[l][0], OLD_PARAMS = layout[l][1], OLD_TYPE = OLD_PARAMS + 1 + FART_NAME;
        uint32_t bytes = HEAD + count * OLD_TYPE + TAIL;
        for (unsigned i = 0; i < FM1_FLASH_SECTOR_BYTES / bytes; ++i) {
            struct store head; uint32_t crc;
            if (fm1_flash_read(GROOVE_FART_OFFSET + i * bytes, old, bytes)) return 0;
            memcpy(&head, old, HEAD); memcpy(&crc, old + bytes - 4, 4);
            if (head.magic != STORE_MAGIC || head.version != STORE_VERSION || head.bytes != bytes ||
                crc != ~groove_crc32(~0U, old, bytes - 4) || (found && !newer(head.sequence, sequence))) continue;
            found = 1; sequence = record.sequence = head.sequence;
            types_reset(record.types);
            for (unsigned t = 0; t < count; ++t) {
                const uint8_t *from = old + HEAD + t * OLD_TYPE;
                memcpy(record.types[t].param, from, OLD_PARAMS);
                record.types[t].place = from[OLD_PARAMS];
                memcpy(record.types[t].name, from + OLD_PARAMS + 1, FART_NAME);
            }
            memcpy(record.kit, old + HEAD + count * OLD_TYPE, sizeof record.kit);
        }
    }
    return found;
}
#endif
static void store_load(void)
{
    store_loaded = 1;
    if (store_blocked()) return;
    unsigned empty;
    /* A committed journal is authoritative until its copy verifies; boot
     * only reads it, the next storage write finishes the copy. */
    if (journal_read() == 1 || store_scan(&empty) >= 0) store_apply();
#ifdef FM1_OPEN_WEB
    else if (store_load_old()) store_apply();
#endif
    kit_slot = 0xffU; /* fart_poll reloads the current slot's map */
    ++edit_revision;
}
static int store_write(uint32_t at)
{
    int r = fm1_flash_write(at, &record, sizeof record);
    struct store check;
    if (!r) r = fm1_flash_read(at, &check, sizeof check);
    return r ? r : memcmp(&check, &record, sizeof check) ? FM1_FLASH_IO : 0;
}
int fart_store_recover(void)
{
    int r = journal_read();
    if (r <= 0) return r;
    if ((r = store_blocked()) != 0) return r > 0 ? 0 : r; /* leave a legacy bank alone */
    r = fm1_flash_erase(GROOVE_FART_OFFSET);
    if (!r) r = store_write(GROOVE_FART_OFFSET);
    if (!r) r = fm1_flash_erase(STAGE);
    return r;
}
int fart_save(void)
{
    if (!store_loaded) store_load();
    int r = store_blocked();
    if (r) return r;
    /* An interrupted compaction is finished first, or its journal would
     * outrank the record about to be appended. */
    if ((r = fart_store_recover()) != 0) return r;
    unsigned empty;
    if (store_scan(&empty) < -1) return FM1_FLASH_IO;
    /* Full: another owner's committed journal must finish before staging is
     * reused (it also clobbers the scratch record, so do it first). */
    if (empty >= STORE_SLOTS && (r = groove_storage_prepare()) != 0) return r;
    record.magic = STORE_MAGIC; record.version = STORE_VERSION; record.bytes = sizeof record;
    record.sequence = ++store_sequence;
    memcpy(record.types, types, sizeof record.types);
    memcpy(record.kit, kit_maps, sizeof record.kit);
    record.crc = store_crc(&record);
    if (empty < STORE_SLOTS) return store_write(GROOVE_FART_OFFSET + empty * (uint32_t)sizeof record);
    /* Full: commit in staging, then erase and copy. */
    struct journal j = {JOURNAL_MAGIC, record.crc, ~0U};
    r = fm1_flash_erase(STAGE);
    if (!r) r = fm1_flash_write(STAGE, &j, sizeof j);
    if (!r) r = store_write(STAGE + sizeof j);
    if (!r) { j.commit = 0; r = fm1_flash_write(STAGE + offsetof(struct journal, commit), &j.commit, sizeof j.commit); }
    return r ? r : fart_store_recover();
}

static int note_message(const uint8_t *m, size_t n)
{
    return m && n == 3 && (m[0] & 0xe0U) == 0x80U;
}
static int for_fart_track(const uint8_t *m)
{
    unsigned t = track_id;
    return t < GROOVE_TRACKS && groove_track_role(t) != GROOVE_TRACK_OFF &&
           groove_midi_input_channel(t) == (m[0] & 15U);
}
static void tap(struct ring *r, const uint8_t *m, size_t n)
{
    if (m && n == 1 && m[0] == 0xff) { push(r, (uint32_t)EV_ALL_OFF << 16); return; }
    /* With the arpeggiator on, its gates arrive through groove_midi_note. */
    if (!note_message(m, n) || !for_fart_track(m) || groove_arp_enabled(track_id)) return;
    unsigned velocity = (m[0] & 0xf0U) == 0x90U ? m[2] : 0;
    push(r, m[1] | (velocity << 8));
}
void fart_tap_local(const uint8_t *m, size_t n) { tap(&rings[0], m, n); }
void fart_tap_routed(const uint8_t *m, size_t n) { tap(&rings[1], m, n); }
FM1_AUDIO_CODE void fart_tap_sequenced(unsigned track, unsigned note, unsigned velocity)
{
    if (track != track_id || note > 127) return;
    push(&rings[2], note | ((velocity & 127U) << 8));
}

static FM1_AUDIO_CODE void load_type(unsigned type)
{
    const struct fart_type *t = &types[type]; /* kit_map and pitched_type stay in range */
    for (unsigned k = 0; k < FART_PARAMS; ++k) fart_set(&voice, k, (float)t->param[k] * (1.0f / 127.0f));
    if (t->place != voice.place) fart_place_set(&voice, t->place);
    sounding_type = type;
}
static FM1_AUDIO_CODE void handle(uint32_t event, unsigned track)
{
    unsigned note = event & 127U, velocity = (event >> 8) & 127U;
    if ((event >> 16) == EV_ALL_OFF) { voice.oneshot = 0; fart_release(&voice); sounding_note = 0xffU; return; }
    if (track >= GROOVE_TRACKS) return;
    unsigned kit = groove_pad_count(track) != 0;
    if (!velocity) {
        if (!kit && note == sounding_note) { fart_release(&voice); sounding_note = 0xffU; }
        return;
    }
    unsigned type = pitched_type;
    if (kit) {
        int pad = groove_pad_index(track, note);
        if (pad < 0) return;
        type = kit_map[(unsigned)pad % FART_KIT_PADS];
    }
    load_type(type);
    TEST_LOG(note, velocity, type);
    /* Kit hits are one-shot at a fixed key; Tension sets their pitch. */
    fart_note(&voice, kit ? 60U : note, velocity, kit);
    sounding_note = kit ? 0xffU : note;
}

FM1_AUDIO_CODE void fart_mix(int32_t *output)
{
    unsigned track = track_id;
    TEST_BLOCK();
    for (unsigned i = 0; i < 3; ++i) {
        struct ring *r = &rings[i];
        unsigned read = r->read, write = r->write;
        barrier();
        while (read != write) handle(r->data[read++ & (QUEUE - 1)], track);
        r->read = read;
    }
    unsigned revision = edit_revision;
    if (revision != seen_revision) {
        seen_revision = revision;
        if (sounding_type < FART_TYPES) load_type(sounding_type);
    }
    if (track >= GROOVE_TRACKS && !fart_busy(&voice)) return;
    if (!fart_render(&voice, block, FM1_BLOCK_FRAMES)) return;
    /* Follow the track's mute/solo, ramped over one block. */
    float target = track < GROOVE_TRACKS && !track_muted ? 1.0f : 0.0f;
    float g = mute_gain, step = (target - g) * (1.0f / FM1_BLOCK_FRAMES);
    for (unsigned i = 0; i < FM1_BLOCK_FRAMES; ++i, g += step) {
        for (unsigned c = 0; c < 2; ++c) {
            float x = block[2 * i + c] * g;
            x = x > 4.0f ? 4.0f : x < -4.0f ? -4.0f : x; /* NaN-free by construction; bound anyway */
            output[2 * i + c] += (int32_t)(x * 8388607.0f);
        }
    }
    mute_gain = target;
}
