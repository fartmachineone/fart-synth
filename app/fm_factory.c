/* SPDX-License-Identifier: GPL-3.0-only WITH GPL-3.0-linking-exception */
#include "fm_patch.h"

#ifdef FM1_HOST_TEST
/* Browser simulator: the original V15 factory bank stays built in. */
#include "fm_factory.inc"

/* Expand once during startup, before the audio owners are running. MIDI
 * program changes then read SRAM without decompression or heap allocation. */
static uint8_t factory_raw[FM1_FM_PROGRAMS*128];
static unsigned factory_ready;
static FM1_DSP_CODE void factory_init(void)
{
    if (factory_ready) return;
    uint8_t *out=factory_raw;
    for (unsigned at=0;at<sizeof factory_packed;) {
        unsigned token=factory_packed[at++];
        if (token<128) *out++=(uint8_t)token;
        else {
            unsigned low=factory_packed[at++],distance=low&127U;
            if (low&128U) distance|=(unsigned)factory_packed[at++]<<7;
            for (unsigned n=token-128+3;n;--n) { *out=out[-(int)distance]; ++out; }
        }
    }
    factory_ready=1;
}
FM1_DSP_CODE const uint8_t *groove_fm_factory_raw(unsigned program)
{
    factory_init();
    return factory_raw+(program%FM1_FM_PROGRAMS)*128;
}
#else
/* Device (fart synth): the 10.5 KB V15 bank is left out so the fart voice
 * fits M-VAVE's flash layout. A library group that was never written plays
 * this sine init voice, named so the screen says what is going on; write the
 * group from .syx (workbench, voice library) to get the voices back. Projects
 * keep their own patches either way. VMEM layout: OP6..OP1, 17 bytes each,
 * then the global block and the 10-character name. */
#define FM1_INIT_OP(level) 99,99,99,99, 99,99,99,0, 39,0,0, 0, 7<<3, 0, level, 1<<1, 0
static FM1_DSP_DATA const uint8_t init_voice[128] = {
    FM1_INIT_OP(0), FM1_INIT_OP(0), FM1_INIT_OP(0), FM1_INIT_OP(0), FM1_INIT_OP(0), FM1_INIT_OP(99),
    99,99,99,99, 50,50,50,50,      /* pitch EG */
    0, 1<<3,                       /* algorithm 1, key sync on, feedback 0 */
    35,0,0,0, 1|(3<<4),            /* LFO speed, delay, PMD, AMD; sync, triangle, PMS 3 */
    24,                            /* transpose: C3 */
    'E','M','P','T','Y',' ','B','A','N','K'
};
_Static_assert(sizeof init_voice == 128, "one VMEM voice");
FM1_DSP_CODE const uint8_t *groove_fm_factory_raw(unsigned program)
{
    (void)program;
    return init_voice;
}
#endif
FM1_DSP_CODE void groove_fm_factory(uint8_t p[156], unsigned program)
{
    groove_fm_unpack(p,groove_fm_factory_raw(program));
}
