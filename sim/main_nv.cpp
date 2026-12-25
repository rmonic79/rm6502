// This file is part of rm6502, a MOS 6502 family core in SystemVerilog.
// Copyright (c) 2026 Umberto Parisi (rmonic79)
//
// rm6502 is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
// implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
// more details: LICENSE in the root of the repository, or <https://www.gnu.org/licenses/>.
//
// A commercial license, for use without the obligations of the GPL (for example in closed-source products), is
// available from the author, who can also be contacted for other licensing needs.

// Bench of the NMOS modules: rm6510 (PORT_BITS 6, 7, 8), rm6508, rm6509 (docs/01-nmos.md §8,
// docs/06-integration.md §6).
//
// The module and an NMOS reference rm6502 run in lockstep with the same inputs. The program holds the
// external memory and, written from the documents, the model of what the chip has inside:
//   6510: 0000 direction (1 = output), 0001 output; read of 0001 bit by bit: output register if output,
//         pin if input, 1 if input without a pin (bit >= PORT_BITS); reset 00, 00.
//   6508: the same 8-line port at xx00/xx01 of pages 0 and 1; the rest of the two pages is the same
//         256-byte RAM; reset does not touch the RAM.
//   6509: 0000 execution bank, 0001 indirect bank, 4 bits, F after reset, upper 4 bits read as 0;
//         P0-P3 = indirect bank only in the data cycle of B1 and 91, otherwise execution bank.
// In the cycles that the chip serves internally, the external bus carries a random byte: if the module
// used it, the reference (which receives the data of the model) would diverge.
// In every cycle: module bus = reference bus, module CPU chain = reference state, p_out and p_dir =
// model registers, addr_en = aec. At the end of an instruction: ind = 1 only in the last bus cycle of
// B1 and 91 (repeats with RDY low included), p_bank of every cycle. Clock without cen with random
// inputs: nothing must change. Savestate: every bit is read back; module fields equal to the model;
// random load, restore, and the lockstep continues; rst wins over ss_load (registers at reset, RAM
// intact). Reset mid-run: the RAM stays; the RES sequence (including its cycle with SYNC) is not an
// instruction: ind 0 until the read of FFFD. New program at every RES (at most every 5000 cycles).
// Minimum coverage required, otherwise FAIL. IRQ and NMI held idle: they do not touch the modules.
// Usage: Vrm6502_nv_tb <cycles> <seed>   (NV_VAR, NV_PB from the build command). Exit 0 = PASS.

#include "Vrm6502_nv_tb.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

#if !defined(NV_VAR) || !defined(NV_PB)
#error "NV_VAR and NV_PB must be given with -D"
#endif

double sc_time_stamp() { return 0; }

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

static std::mt19937 rng;
static u32 rnd() { return rng(); }
static u8 rnd8() { return u8(rng()); }

static const int VAR = NV_VAR, PB = NV_PB;
static int fail = 0;
static const int MAXMSG = 40;
static long cyc = 0;
static void bad(const char* m) { if (++fail < MAXMSG) std::printf("FAIL cycle %ld: %s\n", cyc, m); }

// ---------------------------------------------------------------------------- savestate
static const int NW = 72;   // 2304 bits
struct SS { u32 w[NW]; };
static bool eq(const SS& a, const SS& b) { return !std::memcmp(&a, &b, sizeof a); }
static int bit(const SS& s, int b) { return int((s.w[b / 32] >> (b % 32)) & 1u); }
static void setb(SS& s, int b, int v) {
    if (v) s.w[b / 32] |= 1u << (b % 32);
    else   s.w[b / 32] &= ~(1u << (b % 32));
}
static u32 field(const SS& s, int lo, int n) { u32 v = 0; for (int i = 0; i < n; ++i) v |= u32(bit(s, lo + i)) << i; return v; }

static VerilatedContext* ctx;
static Vrm6502_nv_tb* t;
static int W, CW;

static void tick() { t->eval(); t->clk = 1; t->eval(); t->clk = 0; t->eval(); }
static SS get() { SS s; for (int i = 0; i < NW; ++i) s.w[i] = t->ss_dout[i]; return s; }
static SS masked(SS s) { for (int b = W; b < NW * 32; ++b) setb(s, b, 0); return s; }
static SS rand_ss() { SS s; for (int i = 0; i < NW; ++i) s.w[i] = rnd(); return masked(s); }
static void load(const SS& s) {
    for (int i = 0; i < NW; ++i) t->ss_din[i] = s.w[i];
    t->ss_load = 1; t->cen = 0;
    tick();
    t->ss_load = 0;
    for (int i = 0; i < NW; ++i) t->ss_din[i] = rnd();   // after the load it must not count
    t->eval();
}

// -------------------------------------------------------------------------- model (docs/01-nmos.md §8)
struct Model { u8 dir = 0, out = 0, exe = 0xF, indb = 0xF; u8 ram[256]; };
static Model m;
static std::vector<u8> mem(65536);

static bool inside(u16 a) { return VAR == 1 ? a < 0x200 : a < 2; }
// 0 = direction / execution bank, 1 = output / indirect bank, -1 = other
static int preg(u16 a) {
    if (VAR == 1) return (a < 0x200 && (a & 0xFF) < 2) ? (a & 1) : -1;
    return a < 2 ? int(a) : -1;
}
static u8 port_read(u8 pin) {
    u8 v = 0;
    for (int b = 0; b < 8; ++b) {
        const int x = ((m.dir >> b) & 1) ? ((m.out >> b) & 1) : (b < PB ? ((pin >> b) & 1) : 1);
        v = u8(v | (x << b));
    }
    return v;
}
static u8 mread(u16 a, u8 pin) {
    const int r = preg(a);
    if (VAR == 2) return r == 0 ? m.exe : m.indb;
    if (r == 0) return m.dir;
    if (r == 1) return port_read(pin);
    return m.ram[a & 0xFF];
}
static void mwrite(u16 a, u8 d) {
    const int r = preg(a);
    if (VAR == 2) {
        if (r == 0) m.exe = d & 15;
        else if (r == 1) m.indb = d & 15;
        return;
    }
    if (r == 0) m.dir = d;
    else if (r == 1) m.out = d;
    else if (VAR == 1 && a < 0x200) m.ram[a & 0xFF] = d;
}
static void mreset() { m.dir = 0; m.out = 0; m.exe = 0xF; m.indb = 0xF; }

// module fields in the chain: above the CPU, in the order of the package types
static void check_fields(const SS& s, const char* what) {
    bool ok;
    if (VAR == 2) ok = field(s, CW, 4) == m.exe && field(s, CW + 4, 4) == m.indb;
    else {
        ok = field(s, CW, 8) == m.out && field(s, CW + 8, 8) == m.dir;
        if (VAR == 1) for (int i = 0; i < 256 && ok; ++i) ok = field(s, CW + 16 + 8 * i, 8) == m.ram[i];
    }
    if (!ok) bad(what);
}
static void model_from(const SS& s) {
    if (VAR == 2) { m.exe = u8(field(s, CW, 4)); m.indb = u8(field(s, CW + 4, 4)); return; }
    m.out = u8(field(s, CW, 8));
    m.dir = u8(field(s, CW + 8, 8));
    if (VAR == 1) for (int i = 0; i < 256; ++i) m.ram[i] = u8(field(s, CW + 16 + 8 * i, 8));
}
static void check_cpu() {
    const SS s = get();
    for (int i = 0; i < CW; ++i)
        if (bit(s, i) != int((t->r_ss[i / 32] >> (i % 32)) & 1u)) { bad("CPU chain differs from the reference"); return; }
}

// ---------------------------------------------------------------------------- random program
static bool is_jam(u8 v) { return (v & 0x0F) == 0x02 && v != 0x82 && v != 0xA2 && v != 0xC2 && v != 0xE2; }
// random bytes, biased toward 00/01 (register addresses), B1/91 and zero-page writes
static u8 gen() {
    const u32 r = rnd() % 100;
    if (r < 9)  return 0x00;
    if (r < 18) return 0x01;
    if (r < 25) return 0xB1;
    if (r < 32) return 0x91;
    if (r < 37) return 0x85;   // STA zp
    if (r < 40) return 0x86;   // STX zp
    if (r < 42) return 0x84;   // STY zp
    if (r < 44) return 0xE6;   // INC zp
    if (r < 46) return 0x8D;   // STA abs
    if (r < 48) return 0x81;   // STA (zp,X)
    const u8 v = rnd8();
    return is_jam(v) ? 0xEA : v;
}

// ------------------------------------------------------------------------ instructions: ind and p_bank
struct Cy { bool sync, rw, rdy, ind; u8 d, pbank, exe, indb; u16 a; };
static std::vector<Cy> ins, prev_ins;
static int ndump = 0;
static void dump(const std::vector<Cy>& v, const char* tag) {
    for (size_t k = 0; k < v.size(); ++k)
        std::printf("  %s %2zu: %04X %c rdy%d sync%d ind%d d%02X\n", tag, k, v[k].a, v[k].rw ? 'R' : 'W',
                    int(v[k].rdy), int(v[k].sync), int(v[k].ind), unsigned(v[k].d));
}
static bool prev_stall = false;
static bool rseq = false;   // RES sequence in progress: its cycle with SYNC is not an instruction (until FFFD)
static long n_b1 = 0, n_91 = 0, n_b1x = 0, n_indd = 0;

static void finish() {
    const int n = int(ins.size());
    if (!n) return;
    auto rep = [&](int k) { return k > 0 && !ins[k - 1].rdy && ins[k - 1].rw; };   // repeats prior cycle
    int op = -1;
    if (ins[0].sync) for (int k = 0; k < n; ++k) if (ins[k].rdy) { op = ins[k].d; break; }
    if (rseq) {
        op = -1;
        for (int k = 0; k < n; ++k) if (ins[k].a == 0xFFFD && ins[k].rw && ins[k].rdy) rseq = false;
    }
    int last = n - 1;
    while (rep(last)) --last;
    int groups = 0;
    for (int k = 0; k < n; ++k) if (!rep(k)) ++groups;
    const bool ix = op == 0xB1 || op == 0x91;
    for (int k = 0; k < n; ++k) {
        const bool e = ix && k >= last;
        if (ins[k].ind != e) {
            bad(e ? "ind 0 in the data cycle of B1/91" : "ind 1 outside the data cycle of B1/91");
            if (ndump++ < 2) { dump(prev_ins, "before"); dump(ins, "this"); }
            break;
        }
        if (VAR == 2 && ins[k].pbank != (e ? ins[k].indb : ins[k].exe)) { bad("p_bank differs from the expected bank"); break; }
    }
    if (op == 0xB1) { ++n_b1; if (groups == 6) ++n_b1x; }
    if (op == 0x91) ++n_91;
    if (ix && ins[last].indb != ins[last].exe) ++n_indd;
    prev_ins = ins;
    ins.clear();
}

// ---------------------------------------------------------------------------- coverage
static long c_r[2], c_w[2], c_rp[2], c_wp[2], c_ram_r[2], c_ram_w[2], c_pin, c_nopin;
static long n_ss = 0, n_rst = 0, n_rstss = 0, n_jam = 0, n_idle = 0, last_rst = 0;

static void idle_clocks() {
    const int n = int(rnd() % 3);
    for (int k = 0; k < n; ++k) {
        const SS s0 = get();
        const u16 a0 = t->addr, ra0 = t->r_addr;
        const u8 rw0 = t->rw, sy0 = t->sync, d0 = t->data_out, po = t->p_out, pd = t->p_dir, pb = t->p_bank, i0 = t->ind;
        u32 r0[4]; for (int i = 0; i < 4; ++i) r0[i] = t->r_ss[i];
        t->cen = 0;
        t->d_ext = rnd8(); t->d_int = rnd8(); t->p_in = rnd8(); t->aec = rnd() & 1; t->rdy = rnd() & 1;
        tick();
        bool same = eq(s0, get()) && a0 == t->addr && ra0 == t->r_addr && rw0 == t->rw && sy0 == t->sync &&
                    d0 == t->data_out && po == t->p_out && pd == t->p_dir && pb == t->p_bank && i0 == t->ind;
        for (int i = 0; i < 4; ++i) same = same && r0[i] == t->r_ss[i];
        if (!same) bad("state changes with cen low");
        ++n_idle;
    }
}

// one bus cycle of the module and of the reference
static void step() {
    if (rnd() % 4 == 0) idle_clocks();
    const u8 pin = rnd8();
    const int aec = int(rnd() & 1), rdy = (rnd() % 10) != 0;
    t->p_in = pin; t->aec = u8(aec); t->rdy = u8(rdy); t->rst = 0;
    t->eval();
    const u16 a = t->addr;
    const int rw = t->rw, sy = t->sync;
    const u8 dout = t->data_out;
    if (a != t->r_addr || rw != t->r_rw || sy != t->r_sync || (!rw && dout != t->r_data_out) || t->ind != t->r_ind)
        bad("module bus differs from the reference");
    check_cpu();
    if (VAR != 2) {
        if (t->p_out != m.out || t->p_dir != m.dir) bad("p_out or p_dir differ from the registers");
        if (int(t->addr_en) != aec) bad("addr_en differs from aec");
    }
    u8 de, di;
    if (inside(a)) { de = rnd8(); di = mread(a, pin); }
    else de = di = mem[a];
    t->d_ext = de; t->d_int = di;
    // coverage
    const int r = preg(a);
    if (rw && rdy) {
        if (r >= 0) {
            ++c_r[r];
            if (VAR == 1 && a >= 0x100) ++c_rp[r];
            if (r == 1 && VAR != 2) {
                const u8 inb = u8(~m.dir);
                if (inb & u8((1u << PB) - 1u)) ++c_pin;
                if (PB < 8 && (inb >> PB)) ++c_nopin;
            }
        }
        else if (VAR == 1 && a < 0x200) ++c_ram_r[a >> 8];
    }
    if (!rw) {
        if (r >= 0) { ++c_w[r]; if (VAR == 1 && a >= 0x100) ++c_wp[r]; }
        else if (VAR == 1 && a < 0x200) ++c_ram_w[a >> 8];
    }
    // instruction
    if (sy && !prev_stall) finish();
    ins.push_back(Cy{sy != 0, rw != 0, rdy != 0, t->ind != 0, di, u8(t->p_bank), m.exe, m.indb, a});
    t->cen = 1;
    tick();
    t->cen = 0;
    t->eval();
    if (!rw) { mwrite(a, dout); if (!inside(a)) mem[a] = dout; }
    prev_stall = !rdy && rw;
    ++cyc;
}

// RES for 1-3 clocks; with ss_load at the same time in the first one (rst wins)
static void do_reset(bool with_ss) {
    const int du = 1 + int(rnd() % 3);
    // new program at every RES (external memory regenerated, uniform vector); the 6508 RAM stays
    for (auto& v : mem) v = gen();
    mem[0xFFFC] = rnd8(); mem[0xFFFD] = rnd8();
    t->rst = 1;
    for (int j = 0; j < du; ++j) {
        // the two CPUs receive the same data here too
        const u8 pin = rnd8();
        t->p_in = pin; t->aec = rnd() & 1; t->rdy = rnd() & 1;
        t->eval();
        const u16 a = t->addr;
        u8 de, di;
        if (inside(a)) { de = rnd8(); di = mread(a, pin); }
        else de = di = mem[a];
        t->d_ext = de; t->d_int = di;
        if (j == 0 && with_ss) {
            const SS r = rand_ss();
            for (int i = 0; i < NW; ++i) t->ss_din[i] = r.w[i];
            t->ss_load = 1; t->cen = 0;
            tick();
            t->ss_load = 0;
            for (int i = 0; i < NW; ++i) t->ss_din[i] = rnd();
            ++n_rstss;
        }
        else {
            t->cen = 1;
            tick();
            t->cen = 0;
        }
        mreset();
    }
    t->rst = 0;
    t->eval();
    ins.clear();
    prev_stall = false;
    rseq = true;
    ++n_rst;
    last_rst = cyc;
    check_fields(get(), "registers after reset differ from the model (RAM intact)");
    check_cpu();
}

static void ss_test() {
    const SS s = get();
    check_fields(s, "savestate fields differ from the model");
    const SS r = rand_ss();
    load(r);
    if (!eq(get(), r)) bad("savestate: random load differs from readback");
    load(s);
    if (!eq(get(), s)) bad("savestate: restored state differs");
    ++n_ss;
}

static void bits_test() {
    const SS s0 = get();
    SS ones;
    for (int i = 0; i < NW; ++i) ones.w[i] = ~0u;
    ones = masked(ones);
    for (int b = 0; b < W; ++b) {
        SS z;
        std::memset(&z, 0, sizeof z);
        setb(z, b, 1);
        SS o = ones;
        setb(o, b, 0);
        load(z);
        if (!eq(get(), z)) { bad("savestate: a bit at 1 does not read back"); break; }
        load(o);
        if (!eq(get(), o)) { bad("savestate: a bit at 0 does not read back"); break; }
    }
    load(s0);
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: %s <cycles> <seed>\n", argv[0]); return 2; }
    const long cycles = std::atol(argv[1]);
    rng.seed(u32(std::atol(argv[2])));
    ctx = new VerilatedContext;
    t = new Vrm6502_nv_tb(ctx);
    t->clk = 0; t->cen = 0; t->rst = 0; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->so_n = 1;
    t->d_ext = 0; t->d_int = 0; t->aec = 1; t->p_in = 0; t->ss_load = 0;
    for (int i = 0; i < NW; ++i) t->ss_din[i] = 0;
    t->eval();
    W = int(t->ss_width);
    CW = int(t->cpu_width);
    const int want = CW + (VAR == 0 ? 16 : VAR == 1 ? 16 + 2048 : 8);
    std::printf("module %s, PORT_BITS %d, savestate %d bits (CPU %d), cycles %ld, seed %s\n",
                VAR == 0 ? "rm6510" : VAR == 1 ? "rm6508" : "rm6509", PB, W, CW, cycles, argv[2]);
    if (W != want || W > NW * 32 || CW > 128) { std::printf("FAIL savestate width %d, expected %d\n", W, want); return 1; }
    for (auto& v : mem) v = gen();

    // start: module CPU equal to the reference, random registers and RAM
    SS s = rand_ss();
    for (int i = 0; i < CW; ++i) setb(s, i, int((t->r_ss[i / 32] >> (i % 32)) & 1u));
    load(s);
    if (!eq(get(), s)) bad("savestate: initial state not loaded");
    model_from(s);
    bits_test();
    check_fields(get(), "savestate: initial state not restored");
    check_cpu();
    do_reset(false);

    while (cyc < cycles && fail < MAXMSG) {
        if (rnd() % 64 == 0) ss_test();
        if (cyc - last_rst > 5000 || rnd() % 20000 == 0) do_reset(rnd() % 3 == 0);
        step();
        if (ins.size() > 80) { ++n_jam; do_reset(false); }
    }

    std::printf("reads  reg0 %ld reg1 %ld, writes reg0 %ld reg1 %ld\n", c_r[0], c_r[1], c_w[0], c_w[1]);
    if (VAR != 2) std::printf("reads of 0001 with inputs on a pin %ld, with inputs without a pin %ld\n", c_pin, c_nopin);
    if (VAR == 1)
        std::printf("page 1: port reads %ld %ld, port writes %ld %ld; RAM reads p0 %ld p1 %ld, writes p0 %ld p1 %ld\n",
                    c_rp[0], c_rp[1], c_wp[0], c_wp[1], c_ram_r[0], c_ram_r[1], c_ram_w[0], c_ram_w[1]);
    std::printf("B1 %ld (page crossing %ld), 91 %ld, data cycle with differing banks %ld\n", n_b1, n_b1x, n_91, n_indd);
    std::printf("savestate %ld, reset %ld (with ss_load %ld, after lockup %ld), clocks without cen %ld\n", n_ss, n_rst, n_rstss, n_jam, n_idle);

    // minimum coverage: every case seen at least once
    bool cov = c_r[0] && c_r[1] && c_w[0] && c_w[1] && n_b1 && n_b1x && n_91 && n_ss && n_rst > 1 && n_rstss && n_idle;
    if (VAR != 2) cov = cov && c_pin && (PB == 8 || c_nopin);
    if (VAR == 1) cov = cov && c_rp[0] && c_rp[1] && c_wp[0] && c_wp[1] && c_ram_r[0] && c_ram_r[1] && c_ram_w[0] && c_ram_w[1];
    if (VAR == 2) cov = cov && n_indd;
    if (!cov) bad("insufficient coverage");
    t->final();
    delete t;
    delete ctx;
    std::printf("%s\n", fail ? "FAIL" : "PASS");
    return fail ? 1 : 0;
}
