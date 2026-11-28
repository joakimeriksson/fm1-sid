/* player/gt2edtest.c - player/gt2edit.c on the host, per song:
 *   - saved as loaded, it is the file again (GoatTracker's own songs: byte for byte);
 *   - moved into the pool, it saves the same and plays the same registers;
 *   - random edits while it plays (rows, lengths, order lists, tables, instruments, new
 *     subtunes): the saved song loads back to the same song (saved again: the same bytes) and
 *     plays the same registers as the edited one.
 *   build/gt2edtest [--seed N] [--edits N] SONG.sng ...   (and once with no song: a new one)
 * SPDX-License-Identifier: GPL-2.0-or-later */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gt2.h"

#define POOL 61296u                        /* as the firmware's: psid_mem less GT2_SIZE_MAX and a pattern */
static uint8_t regs[2][25];
static int which;
static void wr(void *user, uint32_t cycle, uint32_t reg, uint32_t val) { (void)user; (void)cycle; regs[which][reg] = (uint8_t)val; }

static uint32_t rnd_s = 1;
static uint32_t rnd(uint32_t n) { rnd_s = rnd_s * 1103515245u + 12345u; return (rnd_s >> 8) % n; }

/* the same registers for frames frames from song (1-based) */
static int same_play(gt2_t *a, gt2_t *b, uint32_t song, uint32_t frames)
{
    uint32_t f;
    gt2_init(a, song);
    gt2_init(b, song);
    for (f = 0; f < frames; f++) {
        which = 0; gt2_play(a);
        which = 1; gt2_play(b);
        if (memcmp(regs[0], regs[1], 25)) {
            printf("    registers differ at frame %u\n", f);
            return 0;
        }
        if (!gt2_playing(a) && !gt2_playing(b))
            break;
    }
    return 1;
}

static void edit_once(gt2_t *g)
{
    uint32_t p = rnd(GT2_MAX_PATT), s = rnd(g->nsongs + 1u), c = rnd(3), op = rnd(19), r;
    uint8_t *b;
    if (rnd(3)) p = rnd(8);                /* (mostly the patterns songs use) */
    if (s >= GT2_MAX_SONGS) s = 0;
    switch (op) {
    case 0: case 1: case 2:                /* a row: note, instrument, command, data */
        if ((b = gt2_patt_w(g, p))) {
            r = rnd(g->pattlen[p]);
            b[r * 4] = (uint8_t)(rnd(4) ? GT2_FIRSTNOTE + rnd(GT2_LASTNOTE - GT2_FIRSTNOTE + 1) :
                                 rnd(2) ? GT2_REST : GT2_KEYOFF);
            b[r * 4 + 1] = (uint8_t)rnd(8);
            b[r * 4 + 2] = (uint8_t)rnd(16);
            b[r * 4 + 3] = (uint8_t)rnd(256);
        }
        break;
    case 3: gt2_patt_len(g, p, 1 + rnd(GT2_MAX_ROWS)); break;
    case 4: gt2_patt_ins(g, p, rnd(g->pattlen[p] + 1u)); break;
    case 5: gt2_patt_del(g, p, rnd(g->pattlen[p] + 1u)); break;
    case 6: gt2_ord_set(g, s, c, rnd(g->songlen[s][c] + 1u), (uint8_t)(rnd(5) ? rnd(12) : 0xd0 + rnd(0x2f))); break;
    case 7: gt2_ord_ins(g, s, c, rnd(g->songlen[s][c] + 1u), (uint8_t)rnd(12)); break;
    case 8: gt2_ord_del(g, s, c, rnd(g->songlen[s][c] + 1u)); break;
    case 9: gt2_ord_restart(g, s, c, (uint8_t)rnd(g->songlen[s][c] + 1u)); break;
    case 10: gt2_tbl_ins(g, (int)rnd(4), (int)rnd(40)); break;
    case 11: gt2_tbl_del(g, (int)rnd(40) ? (int)rnd(4) : 0, (int)rnd(40)); break;
    case 12: {                             /* a table entry */
        int t = (int)rnd(4), i = (int)rnd(40);
        g->ltable[t][i] = (uint8_t)rnd(256);
        g->rtable[t][i] = (uint8_t)rnd(256);
        break;
    }
    case 13: {                             /* an instrument (something set: it is saved) */
        gt2_ins_t *n = &g->instr[1 + rnd(GT2_MAX_INSTR - 1)];
        n->ad = (uint8_t)rnd(256); n->sr = (uint8_t)(rnd(256) | 1);
        n->ptr[rnd(4)] = (uint8_t)rnd(40);
        n->gatetimer = (uint8_t)rnd(256); n->firstwave = (uint8_t)rnd(256); n->vibdelay = (uint8_t)rnd(8);
        n->name[rnd(16)] = (char)('A' + rnd(26));
        break;
    }
    case 14: g->songname[rnd(32)] = (char)('a' + rnd(26)); break;
    case 15: g->chn[c].mute ^= rnd(2); break;
    case 16: gt2_patt_dup(g, rnd(3) ? rnd(8) : p, rnd(8)); break;
    case 17: {                             /* a pattern from a copy of rows */
        static uint8_t rows[GT2_MAX_ROWS * 4];
        uint32_t n = 1 + rnd(GT2_MAX_ROWS), i;
        for (i = 0; i < n * 4; i++)
            rows[i] = (uint8_t)(i % 4 ? rnd(4) : rnd(2) ? GT2_REST : GT2_FIRSTNOTE + rnd(40));
        gt2_patt_put(g, p, rows, n);
        break;
    }
    case 18: gt2_sound(g, 1 + rnd(GT2_MAX_INSTR - 1), rnd(gt2_sounds())); break;
    }
}

static int new_kit;                        /* check() without a file: the kit's new song */

/* the kit (player/gt2edit.c gt2_sound): the user guide's first chiptune row for row, the same
 * rows found again when a sound is loaded twice, room checked; pattern copies */
static int kit_checks(void)
{
    static uint8_t pool[POOL];
    static gt2_t g;
    static const uint8_t WAVE[21][2] = {{0x41, 0x00}, {0x0f, 0x80}, {0xff, 0x02}, {0x41, 0x00}, {0x41, 0x03},
        {0x41, 0x07}, {0x41, 0x0c}, {0xff, 0x04}, {0x81, 0xa8}, {0x11, 0x9f}, {0x11, 0x9a}, {0x11, 0x96},
        {0xff, 0x00}, {0x81, 0xbe}, {0x81, 0xba}, {0x81, 0xb6}, {0x81, 0xb2}, {0xff, 0x00}, {0x81, 0xd4},
        {0x81, 0xd0}, {0xff, 0x00}};
    static const uint8_t PULSE[4][2] = {{0x87, 0x40}, {0x30, 0x08}, {0x30, 0xf8}, {0xff, 0x02}};
    static const uint8_t INS[7][7] = {{0}, {0x08, 0x48, 0x01, 0x01, 0, 0, 0}, {0x09, 0xa8, 0x01, 0x01, 0, 0x01, 8},
        {0x09, 0xa8, 0x04, 0x01, 0, 0, 0}, {0x00, 0x88, 0x09, 0, 0, 0, 0}, {0x00, 0x9a, 0x0e, 0, 0, 0, 0},
        {0x00, 0x56, 0x13, 0, 0, 0, 0}};
    uint32_t i, ok = 1, used;
    uint8_t rows[8];
    gt2_new_kit(&g, pool, POOL, wr, 0);
    for (i = 0; i < 21; i++)
        if (g.ltable[GT2_WTBL][i] != WAVE[i][0] || g.rtable[GT2_WTBL][i] != WAVE[i][1]) ok = 0;
    for (i = 0; i < 4; i++)
        if (g.ltable[GT2_PTBL][i] != PULSE[i][0] || g.rtable[GT2_PTBL][i] != PULSE[i][1]) ok = 0;
    if (g.ltable[GT2_STBL][0] != 0x08 || g.rtable[GT2_STBL][0] != 0x18) ok = 0;
    for (i = 1; i < 7; i++) {
        const gt2_ins_t *n = &g.instr[i];
        if (n->ad != INS[i][0] || n->sr != INS[i][1] || n->ptr[0] != INS[i][2] || n->ptr[1] != INS[i][3] ||
            n->ptr[2] != INS[i][4] || n->ptr[3] != INS[i][5] || n->vibdelay != INS[i][6] ||
            n->gatetimer != 2 || n->firstwave != 9)
            ok = 0;
    }
    printf("the kit: the first chiptune's instruments and tables %s\n", ok ? "ok" : "FAIL");
    /* again: no new rows */
    for (used = 0; used < GT2_TABLELEN && (g.ltable[GT2_WTBL][used] | g.rtable[GT2_WTBL][used]); used++) ;
    for (i = 0; i < gt2_sounds(); i++)
        if (gt2_sound(&g, 40u + i, i) || g.instr[40u + i].ptr[0] != g.instr[1u + i].ptr[0] ||
            g.instr[40u + i].ptr[2] != g.instr[1u + i].ptr[2]) ok = 0;
    for (i = 0; i < GT2_TABLELEN && (g.ltable[GT2_WTBL][i] | g.rtable[GT2_WTBL][i]); i++) ;
    if (i != used) ok = 0;
    /* a full table: nothing changes */
    for (i = 0; i < GT2_TABLELEN; i++) { g.ltable[GT2_FTBL][i] = 0x01; g.rtable[GT2_FTBL][i] = 0x01; }
    {
        gt2_ins_t before = g.instr[30];
        if (!gt2_sound(&g, 30, 7) || memcmp(&before, &g.instr[30], sizeof before)) ok = 0;
    }
    printf("    loaded again: the same rows; a full table: nothing changed %s\n", ok ? "ok" : "FAIL");
    /* copies */
    gt2_new_kit(&g, pool, POOL, wr, 0);
    gt2_patt_w(&g, 0)[0] = GT2_FIRSTNOTE + 30;
    gt2_patt_len(&g, 0, 16);
    if (gt2_patt_unused(&g, 0) != 3) ok = 0;   /* (0..2: subtune 0 plays them) */
    if (gt2_patt_dup(&g, 3, 0) || g.pattlen[3] != 16 || gt2_pat(&g, 3, 0) != GT2_FIRSTNOTE + 30 ||
        gt2_pat(&g, 3, 16 * 4) != GT2_ENDPATT) ok = 0;
    if (gt2_patt_unused(&g, 0) != 4) ok = 0;   /* (3 is written now) */
    rows[0] = GT2_FIRSTNOTE + 12; rows[1] = 2; rows[2] = 0xf; rows[3] = 6;
    rows[4] = GT2_KEYOFF; rows[5] = rows[6] = rows[7] = 0;
    if (gt2_patt_put(&g, 1, rows, 2) || g.pattlen[1] != 2 || gt2_pat(&g, 1, 3) != 6 || gt2_pat(&g, 1, 4) != GT2_KEYOFF ||
        gt2_pat(&g, 3, 0) != GT2_FIRSTNOTE + 30 || gt2_pat(&g, 0, 0) != GT2_FIRSTNOTE + 30) ok = 0;
    printf("    pattern copies %s\n", ok ? "ok" : "FAIL");
    return ok;
}

static int check(const char *name, const uint8_t *file, uint32_t len, uint32_t edits)
{
    static uint8_t pool[POOL], out1[1 << 17], out2[1 << 17];
    static gt2_t a, b;
    uint32_t n1, n2, i, ok = 1;
    if (file) {
        if (gt2_load(&a, file, len, wr, 0) || gt2_load(&b, file, len, wr, 0)) {
            printf("%s: not loaded\n", name);
            return 0;
        }
        n1 = gt2_save(&a, out1, sizeof out1);
        printf("%s: saved as loaded %s (%u / %u bytes)\n", name,
               n1 == len && !memcmp(out1, file, len) ? "is the file" : "differs from the file", n1, len);
        if (gt2_edit(&b, pool, POOL)) {
            printf("    too big for the pool\n");
            return 0;
        }
        n2 = gt2_save(&b, out2, sizeof out2);
        if (n1 != n2 || memcmp(out1, out2, n1)) { printf("    FAIL: in the pool it saves differently\n"); ok = 0; }
        for (i = 1; i <= a.nsongs; i++)
            if (!same_play(&a, &b, i, 3000)) { printf("    FAIL: in the pool subtune %u plays differently\n", i); ok = 0; }
    } else {
        if ((new_kit ? gt2_new_kit : gt2_new)(&b, pool, POOL, wr, 0)) return 0;
        printf("%s:\n", name);
    }
    /* edits while it plays */
    gt2_init(&b, 1);
    for (i = 0; i < edits; i++) {
        edit_once(&b);
        which = 0;
        gt2_play(&b);
        if (!gt2_playing(&b) && !rnd(8))
            gt2_init(&b, 1 + rnd(b.nsongs));
    }
    for (i = 0; i < 3; i++)
        b.chn[i].mute = 0;
    n1 = gt2_save(&b, out1, sizeof out1);
    if (!n1 || gt2_load(&a, out1, n1, wr, 0)) {
        printf("    FAIL: the edited song (%u bytes, pool %u used) does not load back\n", n1, b.pool_used);
        return 0;
    }
    n2 = gt2_save(&a, out2, sizeof out2);
    if (n1 != n2 || memcmp(out1, out2, n1)) { printf("    FAIL: loaded back it saves differently\n"); ok = 0; }
    for (i = 1; i <= a.nsongs; i++)
        if (b.songlen[i - 1][0] && b.songlen[i - 1][1] && b.songlen[i - 1][2] && !same_play(&b, &a, i, 3000)) {
            printf("    FAIL: loaded back subtune %u plays differently\n", i);
            ok = 0;
        }
    printf("    %u edits: saved %u bytes, %u subtune(s), pool %u of %u used: %s\n", edits, n1, a.nsongs,
           b.pool_used, POOL, ok ? "ok" : "FAIL");
    return ok;
}

int main(int argc, char **argv)
{
    static uint8_t buf[1 << 17];
    uint32_t edits = 2000, fails = 0, songs = 0;
    int i;
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--seed") && i + 1 < argc)
            rnd_s = (uint32_t)atoi(argv[++i]);
        else if (!strcmp(argv[i], "--edits") && i + 1 < argc)
            edits = (uint32_t)atoi(argv[++i]);
        else {
            FILE *f = fopen(argv[i], "rb");
            size_t n;
            if (!f) { perror(argv[i]); return 1; }
            n = fread(buf, 1, sizeof buf, f);
            fclose(f);
            fails += !check(argv[i], buf, (uint32_t)n, edits);
            songs++;
        }
    }
    fails += !check("a new song", 0, 0, edits);
    new_kit = 1;
    fails += !check("a new song with the kit", 0, 0, edits);
    fails += !kit_checks();
    printf("%u of %u ok\n", songs + 3 - fails, songs + 3);
    return fails != 0;
}
