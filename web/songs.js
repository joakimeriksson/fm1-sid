// SPDX-License-Identifier: GPL-2.0-or-later
// (the same file as sid-tracker's fm1-songs.js, github.com/joakimeriksson/sid-tracker: change both)
// fm1-songs.js - GoatTracker songs in FM-1 SID's song slots, on an FM-1 or SMK-37 running fm1-dock
//
// FM-1 SID (github.com/joakimeriksson/fm1-sid) saves the songs made in its editor into fm1-dock's flash
// banks: slot s (0..15) is up to three banks of module "FM-1 SID", idx 1 + 3 s + k, holding a record:
// a 32-byte head, then the song as a GoatTracker 2 .sng (GTS5), as firmware/store.c writes it:
//
//   char magic[8] "GT2SLOT1"; u32 len (the .sng's bytes), crc (CRC-32 of them), slot, seq; char name[8]
//
// seq orders the saves (the newest is the highest). A slot written here is the same as one saved on the
// device: FM-1 SID lists it after its tunes and opens it in its editor; fm1-dock starts the module again
// when one of its banks is written, so it scans the slots anew.
//
// encodeSlot / decodeSlot / slotsOf are pure (tests/fm1-songs.test.mjs); listSlots / fetchSlot / saveSlot /
// eraseSlot take a DockLink (fm1-link.js) or anything with its banks(), bankRead(), bankWrite(), bankErase().

import { BANK_MAX, crc32, u32, rd32 } from './docklink.js';

export const MODULE = 'FM-1 SID';
export const SLOTS = 16;
export const BANKS_PER_SLOT = 3;
export const HEAD = 32;
export const MAX_SONG = BANKS_PER_SLOT * BANK_MAX - HEAD;   // 24,496 bytes of .sng
const MAGIC = 'GT2SLOT1';

export const bankIdx = (slot, k) => 1 + slot * BANKS_PER_SLOT + k;
export const banksFor = (len) => Math.ceil((HEAD + len) / BANK_MAX);

// the song's name as FM-1 SID lists it: the .sng's first 8 characters (offset 4, after "GTS5")
function sngName8(sng) {
    const b = new Uint8Array(8);
    for (let i = 0; i < 8 && sng[4 + i]; i++) b[i] = sng[4 + i];
    return b;
}

// a slot's record split into its banks (Uint8Array each, the head's first)
export function encodeSlot(sng, slot, seq) {
    if (sng.length < 4 || String.fromCharCode(...sng.subarray(0, 3)) !== 'GTS')
        throw new Error('not a GoatTracker song (.sng)');
    if (sng.length > MAX_SONG)
        throw new Error(`the song is ${sng.length} bytes: a slot holds ${MAX_SONG}`);
    const rec = new Uint8Array(HEAD + sng.length);
    for (let i = 0; i < 8; i++) rec[i] = MAGIC.charCodeAt(i);
    rec.set(u32(sng.length), 8);
    rec.set(u32(crc32(sng)), 12);
    rec.set(u32(slot), 16);
    rec.set(u32(seq), 20);
    rec.set(sngName8(sng), 24);
    rec.set(sng, HEAD);
    const out = [];
    for (let at = 0; at < rec.length; at += BANK_MAX) out.push(rec.slice(at, at + BANK_MAX));
    return out;
}

// a slot's head: { name, len, seq, crc, slot }, or null when it is not one
export function decodeHead(b) {
    if (!b || b.length < HEAD) return null;
    for (let i = 0; i < 8; i++) if (b[i] !== MAGIC.charCodeAt(i)) return null;
    let name = '';
    for (let i = 24; i < 32 && b[i]; i++) name += String.fromCharCode(b[i]);
    return { len: rd32(b, 8), crc: rd32(b, 12), slot: rd32(b, 16), seq: rd32(b, 20), name };
}

// the .sng from a slot's banks in order (as FM-1 SID checks it: the head, its slot, the length, the CRC)
export function decodeSlot(banks, slot) {
    const n = banks.reduce((s, b) => s + b.length, 0);
    const rec = new Uint8Array(n);
    let at = 0;
    for (const b of banks) { rec.set(b, at); at += b.length; }
    const h = decodeHead(rec);
    if (!h) throw new Error('not a song slot');
    if (h.slot !== slot) throw new Error(`the record says slot ${h.slot}`);
    if (h.len !== n - HEAD) throw new Error('the slot is not whole');
    const sng = rec.slice(HEAD);
    if (crc32(sng) !== h.crc) throw new Error('the slot is damaged (CRC)');
    return sng;
}

// FM-1 SID's banks (from banks().banks) by slot: Map slot -> [bank entry by k]
export function slotsOf(banks) {
    const m = new Map();
    for (const b of banks) {
        if (b.name !== MODULE || b.idx < 1 || b.idx > SLOTS * BANKS_PER_SLOT) continue;
        const slot = Math.floor((b.idx - 1) / BANKS_PER_SLOT), k = (b.idx - 1) % BANKS_PER_SLOT;
        if (!m.has(slot)) m.set(slot, []);
        m.get(slot)[k] = b;
    }
    return m;
}

async function bankList(link) {
    const r = await link.banks();
    if (!r) throw new Error("this fm1-dock cannot hold songs yet (0.9 or older): update it from fm1-dock's page");
    return r;
}

// the 16 slots: [{ slot, name, len, seq } | { slot, empty: true }], and the free banks
export async function listSlots(link) {
    const r = await bankList(link);
    const by = slotsOf(r.banks);
    const out = [];
    for (let s = 0; s < SLOTS; s++) {
        const bs = by.get(s);
        const h = bs && bs[0] ? decodeHead(await link.bankRead(bs[0])) : null;
        out.push(h ? { slot: s, name: h.name, len: h.len, seq: h.seq } : { slot: s, empty: true });
    }
    return { slots: out, free: r.free };
}

export async function fetchSlot(link, slot) {
    const bs = slotsOf((await bankList(link)).banks).get(slot);
    if (!bs || !bs[0]) throw new Error(`slot ${slot} is empty`);
    const h = decodeHead(await link.bankRead(bs[0]));
    if (!h) throw new Error(`slot ${slot} holds no song`);
    const need = banksFor(h.len), got = [];
    for (let k = 0; k < need; k++) {
        if (!bs[k]) throw new Error(`slot ${slot} is not whole`);
        got.push(await link.bankRead(bs[k]));
    }
    return decodeSlot(got, slot);
}

// the song into slot (over what was there); the head's bank last, as FM-1 SID saves
export async function saveSlot(link, slot, sng) {
    const r = await bankList(link);
    const all = slotsOf(r.banks), had = all.get(slot) || [];
    let seq = 0;
    for (const bs of all.values())         // (the newest save's seq + 1, as the device counts)
        if (bs[0]) {
            const h = decodeHead(await link.bankRead(bs[0]));
            if (h && h.seq > seq) seq = h.seq;
        }
    const parts = encodeSlot(sng, slot, seq + 1);
    const fresh = parts.filter((_, k) => !had[k]).length;
    if (fresh > r.free)
        throw new Error(`the song needs ${parts.length} banks, and only ${r.free} more are free on the device`);
    for (let k = parts.length; k-- > 0;) {
        const st = await link.bankWrite(MODULE, bankIdx(slot, k), parts[k]);
        if (st !== 'done')
            throw new Error(st === 'not found' ? 'FM-1 SID is not on this device: add it from fm1-dock\'s page' :
                `bank ${k + 1} of the song: ${st}`);
    }
    for (let k = parts.length; k < BANKS_PER_SLOT; k++)   // the banks a longer song had over
        if (had[k]) await link.bankErase(had[k]);
    return { banks: parts.length, seq: seq + 1 };
}

export async function eraseSlot(link, slot) {
    const bs = slotsOf((await bankList(link)).banks).get(slot) || [];
    for (let k = BANKS_PER_SLOT; k-- > 0;) if (bs[k]) await link.bankErase(bs[k]);
}
