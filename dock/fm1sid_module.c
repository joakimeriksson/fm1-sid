/* SPDX-License-Identifier: GPL-3.0-only */
/* dock/fm1sid_module.c - FM-1 SID (firmware/fm1sid.c, all of it: the C64 tune player, the
 * GoatTracker player and editor, the synth and its sequencer, the effects; reSID and the own model)
 * as an fm1-dock module: fm1-dock keeps USB, the installer and its rescue, and the module is
 * deployed over USB-MIDI (fm1-dock's tools/dock.py deploy). The app's main loop body runs from
 * draw(), its audio interrupt from render(); its platform is dock_platform.h. */
#define PLATFORM_DOCK 1
#include "../firmware/fm1sid.c"

static void render(int32_t *out, uint32_t n) { app_audio(out, n); }

/* the MIDI note the key F3 plays now: the synth's octave (the player's synth too), or the editor's
 * (firmware/tracker.c tk_gt2note: GoatTracker's note + 12 is MIDI's) */
static int32_t key0_note(void)
{
    if (trk)
        return 53 + 12 * ((int32_t)tk_oct - 4);
    return 53 + 12 * octave;
}

static void draw_step(uint32_t full)        /* the host's main loop, often: the app's loop body once */
{
    if (full) {                             /* (the host drew over the screen: the picker) */
        shown_ok = 0;
        hbp_leds_reset();
    }
    app_step();
    hbp_leds();
    /* an SMK-37's outer keys go on from the module's own octave (OCTAVE- / OCTAVE+ are FM-1 SID's: the synth's
     * and the editor's octave, the player's tune); 0: the host's own */
    if (HB_HOST_HAS(H, key_base)) {
        int32_t n = key0_note();
        H->key_base(n > 0 && n < 128 ? (uint32_t)n : 0u);
    }
}

/* the keys go out as MIDI notes as well, as every fm1-dock synth's do (CS-1, Scintilla, OberVave): F3 = 53
 * and the synth's octave, the note a key started ending it; the FM-1 plays the FM-1 on FM-1 SID's page, or
 * a DAW */
static uint8_t key_out[27];
static void ui(uint32_t ev, int32_t arg)
{
    uint32_t k = HB_EV_ID(ev);
    if (HB_EV_KIND(ev) == HB_EV_KEY_DOWN && k < 27u) {
        int32_t n = key0_note() + (int32_t)k;
        key_out[k] = (uint8_t)(n < 0 ? 0 : n > 127 ? 127 : n);
        H->midi_send(0x90u, key_out[k], arg > 0 ? (uint32_t)arg : 100u);
    } else if (HB_EV_KIND(ev) == HB_EV_KEY_UP && k < 27u) {
        H->midi_send(0x80u, key_out[k], 0);
    }
    hbf_event(ev, arg);
}
/* MIDI is played now, not in the main loop's next pass: a whole screen may be drawn before that (HB_F_DRAW_MIDI: the host
 * hands it over while it sends to the screen too). midi_in draws,
 * loads and saves nothing but for a program change (a tune), which the host never hands over within a draw */
static void midi_now(uint32_t st, uint32_t d1, uint32_t d2)
{
    static uint8_t in;
    hbf_midi(st, d1, d2);
    if (in) return;
    in = 1;
    midi_in();
    in = 0;
}
static void midi(uint32_t st, uint32_t d1, uint32_t d2) { midi_now(st, d1, d2); }
static void note(uint32_t ch, uint32_t key, uint32_t vel) { midi(0x90u | (ch & 15u), key, vel); }
static void cc(uint32_t ch, uint32_t num, uint32_t val) { midi(0xB0u | (ch & 15u), num, val); }

static int init(const hb_host_t *h)
{
    H = h;
    hbp_leds_reset();
    app_init();
    H->log("fm1sid: FM-1 SID, reSID 0.16 and the own model");
    return 0;
}

static void release(void)
{
    running = 0;                            /* (the host stops calling render: nothing more to do) */
}

#ifndef HB_F_DRAW_MIDI
#define HB_F_DRAW_MIDI 0u                   /* (an older fm1-dock's header) */
#endif
#ifdef HB_F_DATA                            /* (an fm1-dock with MODULE frames: a tune from the computer) */
static int data(const uint8_t *p, uint32_t n) { return usb_file(p, n); }
/* HB_F_XBTN: an SMK-37's KNOB BANK, FADER BANK, < and > come as buttons 14..17 (tracks, steps; firmware/tracker.c) */
#ifndef HB_F_XBTN
#define HB_F_XBTN 0u
#endif
HB_DESC = {HB_ABI, "FM-1 SID", init, release, note, cc, render, ui, draw_step, 0, 0,
           HB_F_SCREEN | HB_F_PANEL | HB_F_DATA | HB_F_XBTN | HB_F_DRAW_MIDI, midi, data};
#else
HB_DESC = {HB_ABI, "FM-1 SID", init, release, note, cc, render, ui, draw_step, 0, 0, HB_F_SCREEN | HB_F_PANEL | HB_F_DRAW_MIDI, midi};
#endif
