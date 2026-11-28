// SPDX-License-Identifier: GPL-2.0-or-later
// (the same file as sid-tracker's fm1-link.js, github.com/joakimeriksson/sid-tracker: change both)
// fm1-link.js - an FM-1 or SMK-37 running fm1-dock, over WebMIDI (SysEx)
//
// fm1-dock (github.com/joakimeriksson/fm1-dock) is a firmware for the M-VAVE FM-1 and SMK-37 that
// holds synths as modules; FM-1 SID is one of them, and plays GoatTracker 2 songs. This speaks the
// few of fm1-dock's commands the tracker needs, as its own page (docs/dock.js) and tools/hbdeploy.py
// do: who is there (HELLO, INFO), the modules' flash banks (BANKS, BANK_READ, BANK_WRITE,
// BANK_ERASE), and a file to the module playing (MODULE).
//
//   frame    F0 7D 48 42 cmd seq pack7(payload + CRC-32 of the payload, little endian) F7
//   replies  cmd | 0x40 (0x3F: refused), the same seq; the payload starts with a status byte
//
// Pure byte helpers are exported for tests (tests/fm1-songs.test.mjs).

export const CMD = { HELLO: 0x01, INFO: 0x03, MODULE: 0x23, BANKS: 0x24, BANK_READ: 0x25, BANK_WRITE: 0x26,
    BANK_ERASE: 0x27 };
export const STATUS = ['done', 'bad CRC', 'bad header', 'too big', 'no space', 'flash error', 'verify failed',
    'data missing', 'not started', 'not found', 'bad message', 'refused'];
export const BANK_MAX = 8176;              // bytes in one bank (fm1-dock's HB_BANK_MAX)
const MAN = [0x7d, 0x48, 0x42];
const CHUNK = 256;
// the USB-MIDI names fm1-dock goes by (Felucca's USB driver is fm1-dock's, on the FM-1 and the SMK-37)
const NAMES = ['felucca', 'fm1-dock', 'harbor', 'fm-1', 'smk'];
export const isDockPort = (name) => NAMES.some((n) => (name || '').toLowerCase().includes(n));

const CRC_TAB = (() => {
    const t = new Uint32Array(256);
    for (let n = 0; n < 256; n++) {
        let c = n;
        for (let k = 0; k < 8; k++) c = c & 1 ? 0xedb88320 ^ (c >>> 1) : c >>> 1;
        t[n] = c >>> 0;
    }
    return t;
})();

export function crc32(b) {
    let c = 0xffffffff;
    for (let i = 0; i < b.length; i++) c = CRC_TAB[(c ^ b[i]) & 0xff] ^ (c >>> 8);
    return (c ^ 0xffffffff) >>> 0;
}

export function pack7(b) {                 // 8-to-7 bits, LSB first
    const out = [];
    let acc = 0, nb = 0;
    for (const x of b) {
        acc |= x << nb;
        nb += 8;
        while (nb >= 7) { out.push(acc & 0x7f); acc >>>= 7; nb -= 7; }
    }
    if (nb) out.push(acc & 0x7f);
    return out;
}

export function unpack7(b) {
    const out = [];
    let acc = 0, nb = 0;
    for (const x of b) {
        acc |= (x & 0x7f) << nb;
        nb += 7;
        if (nb >= 8) { out.push(acc & 0xff); acc >>>= 8; nb -= 8; }
    }
    return Uint8Array.from(out);
}

export const u32 = (v) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
export const rd32 = (d, o) => (d[o] | d[o + 1] << 8 | d[o + 2] << 16 | d[o + 3] << 24) >>> 0;
const cat = (...parts) => { const a = []; for (const p of parts) a.push(...p); return Uint8Array.from(a); };
const cstr = (d, from, to) => {
    let s = '';
    for (let i = from; i < to && d[i]; i++) s += String.fromCharCode(d[i]);
    return s;
};

export function name24(s) {
    const b = new Uint8Array(24);
    for (let i = 0; i < Math.min(23, s.length); i++) b[i] = s.charCodeAt(i) & 0xff;
    return b;
}

export function frame(cmd, seq, payload = new Uint8Array(0)) {
    const body = cat(payload, u32(crc32(payload)));
    return Uint8Array.from([0xf0, ...MAN, cmd, seq & 0x7f, ...pack7(body), 0xf7]);
}

export function parse(msg) {               // a reply: { cmd, seq, d }, or null (not fm1-dock's, or damaged)
    if (msg.length < 7 || msg[0] !== 0xf0 || msg[msg.length - 1] !== 0xf7) return null;
    if (msg[1] !== MAN[0] || msg[2] !== MAN[1] || msg[3] !== MAN[2]) return null;
    const d = unpack7(msg.subarray(6, msg.length - 1));
    if (d.length < 4 || crc32(d.subarray(0, d.length - 4)) !== rd32(d, d.length - 4)) return null;
    return { cmd: msg[4] & ~0x40, seq: msg[5], d: d.subarray(0, d.length - 4) };
}

export const status = (d) => { const s = d && d.length ? d[0] : 10; return STATUS[s] || `status ${s}`; };

export class DockLink {
    // attach(fn): hands every message of the input to fn, fn = null stops (a page with other listeners on the
    // same input passes its own); without it the link takes the input's onmidimessage (setting it is what
    // opens the port for messages in Chrome: a listener alone got none)
    constructor(input, output, attach = null) {
        this.input = input;
        this.output = output;
        this.seq = 0;
        this.waiters = new Set();
        this.attach = attach || ((fn) => { input.onmidimessage = fn; });
        this.attach((e) => {
            const r = parse(e.data);
            if (r) for (const w of this.waiters) w(r);
        });
    }

    // the fm1-dock ports among WebMIDI's (access from requestMIDIAccess({ sysex: true })): [{ name, input, output }]
    static candidates(access) {
        const out = [];
        for (const o of access.outputs.values()) {
            const i = [...access.inputs.values()].find((p) => p.name === o.name);
            if (i) out.push({ name: o.name, input: i, output: o, likely: isDockPort(o.name) });
        }
        return out.sort((a, b) => b.likely - a.likely);
    }

    static async open(port, attach = null) {
        await port.input.open();           // (both open before the first frame: the answers come back on input)
        await port.output.open();
        return new DockLink(port.input, port.output, attach);
    }

    get name() { return this.output.name; }
    close() { this.attach(null); }

    send(cmd, payload) {
        this.seq = (this.seq + 1) & 0x7f;
        this.output.send(frame(cmd, this.seq, payload));
        return this.seq;
    }

    // every reply to seq until `idle` ms pass without one; each goes to fn, which returns true to stop
    collect(seq, idle, fn) {
        return new Promise((resolve) => {
            let timer;
            const done = (ok) => { clearTimeout(timer); this.waiters.delete(w); resolve(ok); };
            const arm = () => { clearTimeout(timer); timer = setTimeout(() => done(false), idle); };
            const w = (r) => { if (r.seq !== seq) return; arm(); if (fn(r)) done(true); };
            this.waiters.add(w);
            arm();
        });
    }

    async ask(cmd, payload = new Uint8Array(0), { timeout = 1000, tries = 3 } = {}) {
        for (let t = 0; t < tries; t++) {
            const seq = this.send(cmd, payload);
            let got = null;
            await this.collect(seq, timeout, (r) => {
                if (r.cmd === cmd || r.cmd === 0x3f) { got = r.d; return true; }
                return false;
            });
            if (got) return got;
        }
        throw new Error('no answer from the device: is fm1-dock running on it?');
    }

    // the board and fm1-dock's version (null from an fm1-dock before 0.9, which still answers HELLO)
    async info() {
        let d;
        try { d = await this.ask(CMD.INFO, new Uint8Array(0), { timeout: 400, tries: 1 }); } catch (_) { return null; }
        if (d.length < 88 || d[0] !== 0 || d[1] < 1) return null;
        return { board: d[2] ? 'SMK-37' : 'FM-1', version: cstr(d, 44, 60) };
    }

    async hello() { return this.ask(CMD.HELLO); }

    // the banks in use: { banks: [{ slot, name, idx, key, size, crc }], slots, free }; null: an fm1-dock without them
    async banks() {
        const seq = this.send(CMD.BANKS);
        const banks = [];
        let end = null;
        await this.collect(seq, 600, (r) => {
            if (r.cmd !== CMD.BANKS) return r.cmd === 0x3f;
            const d = r.d;
            if (d[0] !== 0 || d.length < 4) return true;
            if (d[1] === 0xff) { end = { slots: d[2], free: d[3] }; return true; }
            banks.push({ slot: d[1], name: d[2] === 0xff ? null : cstr(d, 20, 44), idx: rd32(d, 16), key: rd32(d, 4),
                size: rd32(d, 8), crc: rd32(d, 12) });
            return false;
        });
        return end ? { banks, ...end } : null;
    }

    // bank b's bytes (an entry of banks()), checked against its CRC
    async bankRead(b) {
        const out = new Uint8Array(b.size);
        for (let at = 0; at < b.size;) {
            const d = await this.ask(CMD.BANK_READ, cat([b.slot, 0, 0, 0], u32(at)));
            if (d[0] !== 0 || d.length <= 8 || rd32(d, 4) !== at) throw new Error(`bank ${b.slot}: ${status(d)}`);
            out.set(d.subarray(8, 8 + Math.min(d.length - 8, b.size - at)), at);
            at += d.length - 8;
        }
        if (crc32(out) !== b.crc) throw new Error('a bank changed while it was read: try again');
        return out;
    }

    // one bank onto the device, as module `name`'s bank idx (the module is started again if it plays): 'done', or why not
    async bankWrite(name, idx, data) {
        let d = await this.ask(CMD.BANK_WRITE, cat([0x42, 0, idx & 0xff, idx >> 8], u32(data.length), u32(crc32(data)),
            name24(name)));
        if (d[0]) return status(d);
        for (let at = 0; at < data.length; at += CHUNK) {
            d = await this.ask(CMD.BANK_WRITE, cat([0x44, 0, 0, 0], u32(at), data.subarray(at, at + CHUNK)));
            if (d[0]) return status(d);
        }
        d = await this.ask(CMD.BANK_WRITE, Uint8Array.of(0x45), { timeout: 5000, tries: 1 });
        return status(d);
    }

    async bankErase(b) {
        return status(await this.ask(CMD.BANK_ERASE, cat([b.slot, 0, 0, 0], u32(b.key)), { timeout: 3000, tries: 1 }));
    }

    // a file to the module playing (FM-1 SID: a .sid, played at once, not kept): 'B' [size][arg], 'D' [at][bytes], 'E'.
    // The reply's status 11 carries the module's own reason in its second byte
    async moduleFile(bytes, arg = 0, progress = () => {}) {
        const steps = [cat([0x42], u32(bytes.length), u32(arg))];
        for (let at = 0; at < bytes.length; at += CHUNK) steps.push(cat([0x44], u32(at), bytes.subarray(at, at + CHUNK)));
        steps.push(Uint8Array.of(0x45));
        for (let i = 0; i < steps.length; i++) {
            const d = await this.ask(CMD.MODULE, steps[i]);
            if (d[0] !== 0) return d;
            progress((i + 1) / steps.length);
        }
        return null;
    }
}
