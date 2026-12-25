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

// Bench of the opcode transformation at fetch (docs/06-integration.md §9 and §9.1
// and §5.1).
//
// Two rm6502 in lockstep with the same inputs: the reference (OPC_XF = 0) reads the program in clear, the
// DUT (OPC_XF = 1, rule A or B) reads the same program encrypted: in the opcode fetches where the condition
// holds the bench serves it P^-1 of the byte, so that after the permutation in the chip the opcode is the
// true one. Operands, data, stack and vectors in clear. F is tracked by the bench from the documents,
// watching the bus: every write that completes sets it to 1 (NMOS: even with RDY low; CMOS: with RDY high),
// every fetch (SYNC) that completes (RDY high) clears it; the condition uses F at the start of the cycle; it
// is 0 at reset.
// In every cycle: DUT bus = reference bus, DUT CPU chain (125 bits, IR included: the decoded opcode is the
// one in clear) = reference state, F of the chain = F of the bench. Clock without cen: nothing changes.
// Savestate: every bit is read back; random load and restore midway; rst wins over ss_load. Reset mid-run
// and after a lockup (JAM, STP). Minimum coverage required, otherwise FAIL.
// P is checked first against the examples of docs/06-integration.md §9.1 (rule A).
// Usage: Vrm6502_xf_tb <cycles> <seed>   (XF_CMOS, XF_RULE from the build command). Exit 0 = PASS.

#include "Vrm6502_xf_tb.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

double sc_time_stamp() { return 0; }

#if !defined(XF_CMOS) || !defined(XF_RULE)
#error "XF_CMOS and XF_RULE must be given with -D"
#endif

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

static std::mt19937 rng;
static u32 rnd() { return rng(); }
static u8 rnd8() { return u8(rng()); }

static const int CMOS = XF_CMOS, RULE = XF_RULE;   // RULE: 1 = A, 2 = B
static int fail = 0;
static const int MAXMSG = 40;
static long cyc = 0;
static void bad(const char* m) { if (++fail < MAXMSG) std::printf("FAIL cycle %ld: %s\n", cyc, m); }

// -------------------------------------------------------------- rule (docs/06-integration.md §9.1)
static int perm[8];                       // perm[k] = input bit that goes to output bit k
static u8 P(u8 b) { u8 o = 0; for (int k = 0; k < 8; ++k) o = u8(o | (((b >> perm[k]) & 1) << k)); return o; }
static u8 Pinv(u8 p) { u8 b = 0; for (int k = 0; k < 8; ++k) b = u8(b | (((p >> k) & 1) << perm[k])); return b; }
static void set_rule() {
    for (int k = 0; k < 8; ++k) perm[k] = k;
    if (RULE == 1) {                      // 7<-6, 6<-5, 5<-3, 4<-4, 3<-2, 2<-7, 1<-1, 0<-0
        perm[7] = 6; perm[6] = 5; perm[5] = 3; perm[4] = 4; perm[3] = 2; perm[2] = 7;
    }
    else { perm[6] = 5; perm[5] = 6; }    // bits 5 and 6 swapped
}
static bool cond(bool f, u16 a) { return RULE == 1 ? (f && (a & 0x0104) == 0x0104) : true; }

// ---------------------------------------------------------------------------- savestate (128 bits)
struct SS { u32 w[4]; };
static bool eq(const SS& a, const SS& b) { return !std::memcmp(&a, &b, sizeof a); }
static int bit(const SS& s, int b) { return int((s.w[b / 32] >> (b % 32)) & 1u); }
static void setb(SS& s, int b, int v) { if (v) s.w[b / 32] |= 1u << (b % 32); else s.w[b / 32] &= ~(1u << (b % 32)); }

static VerilatedContext* ctx;
static Vrm6502_xf_tb* t;
static int W, CW;

static void tick() { t->eval(); t->clk = 1; t->eval(); t->clk = 0; t->eval(); }
static SS get() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = t->ss_dout[i]; return s; }
static SS masked(SS s) { for (int b = W; b < 128; ++b) setb(s, b, 0); return s; }
static SS rand_ss() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = rnd(); return masked(s); }
static void load(const SS& s) {
    for (int i = 0; i < 4; ++i) t->ss_din[i] = s.w[i];
    t->ss_load = 1; t->cen = 0;
    tick();
    t->ss_load = 0;
    for (int i = 0; i < 4; ++i) t->ss_din[i] = rnd();
    t->eval();
}

// ---------------------------------------------------------------------------- memory and bench state
static std::vector<u8> mem(65536);
static bool Fm = false;                   // F tracked by the bench
static u8 gen() {
    const u32 r = rnd() % 100;
    if (r < 6)  return 0x85;   // STA zp
    if (r < 9)  return 0x8D;   // STA abs
    if (r < 11) return 0x48;   // PHA
    if (r < 13) return 0x20;   // JSR
    if (r < 15) return 0xE6;   // INC zp
    if (r < 16) return 0x58;   // CLI
    if (r < 17) return 0x00;   // BRK
    return rnd8();
}

static int ndiag = 0;
static void check_cpu() {
    const SS s = get();
    for (int i = 0; i < CW; ++i)
        if (bit(s, i) != int((t->r_ss[i / 32] >> (i % 32)) & 1u)) {
            bad("DUT CPU chain differs from the reference");
            if (ndiag++ < 3) {
                std::printf("  differing bits:");
                for (int j = 0; j < CW; ++j) if (bit(s, j) != int((t->r_ss[j / 32] >> (j % 32)) & 1u)) std::printf(" %d", j);
                std::printf("\n");
            }
            return;
        }
    if (bit(s, CW) != int(Fm)) bad("chain F differs from the bench F");
}

// ---------------------------------------------------------------------------- coverage
static long n_fetch = 0, n_xf = 0, n_f1nm = 0, n_f0m = 0, n_after_int = 0, n_wr_lo = 0, n_sync_lo = 0;
static long n_ss = 0, n_rst = 0, n_rstss = 0, n_jam = 0, n_idle = 0, last_rst = 0, last_sync = 0;
static int wrun = 0;                      // consecutive writes
static bool push3 = false;                // three writes in a row (BRK, IRQ, NMI push) since last fetch

static void idle_clocks() {
    const int n = int(rnd() % 3);
    for (int k = 0; k < n; ++k) {
        const SS s0 = get();
        u32 r0[4]; for (int i = 0; i < 4; ++i) r0[i] = t->r_ss[i];
        const u16 a0 = t->addr; const u8 rw0 = t->rw, sy0 = t->sync, d0 = t->data_out;
        t->cen = 0; t->d_ref = rnd8(); t->d_dut = rnd8(); t->rdy = rnd() & 1;
        tick();
        bool same = eq(s0, get()) && a0 == t->addr && rw0 == t->rw && sy0 == t->sync && d0 == t->data_out;
        for (int i = 0; i < 4; ++i) same = same && r0[i] == t->r_ss[i];
        if (!same) bad("state changes with cen low");
        ++n_idle;
    }
}

static std::vector<u8> irqv, nmiv;
static void lines(int n) {
    irqv.assign(n, 1); nmiv.assign(n, 1);
    int i = 0;
    while (i < n) {
        const int len = 1 + int(rnd() % 12);
        const u32 r = rnd() % 100;
        for (int k = 0; k < len && i < n; ++k, ++i) { if (r < 25) irqv[i] = 0; if (r >= 94 && r < 98) nmiv[i] = 0; }
    }
}

// trace of the last cycles, printed at the first bus error
struct Tr { long c; u16 a, ra; u8 rw, rrw, sy, rsy, dr, dd, rdy; };
static Tr trc[16];
static int ntrb = 0;
static void dump_tr() {
    for (int k = 15; k >= 0; --k) {
        const Tr& x = trc[(cyc - 1 - k) & 15];
        if (x.c < 0 || x.c >= cyc) continue;
        std::printf("    %ld: DUT %04X %c s%d | REF %04X %c s%d | data ref %02X dut %02X rdy%d\n", x.c, x.a, x.rw ? 'R' : 'W', x.sy,
                    x.ra, x.rrw ? 'R' : 'W', x.rsy, x.dr, x.dd, x.rdy);
    }
}

static void step(int li) {
    if (rnd() % 4 == 0) idle_clocks();
    const int rdy = (rnd() % 10) != 0;
    t->rdy = u8(rdy); t->rst = 0; t->irq_n = irqv[li]; t->nmi_n = nmiv[li]; t->so_n = 1;
    t->eval();
    const u16 a = t->addr;
    const int rw = t->rw, sy = t->sync;
    const u8 dout = t->data_out;
    if (a != t->r_addr || rw != t->r_rw || sy != t->r_sync || (!rw && dout != t->r_data_out)) {
        bad("DUT bus differs from the reference");
        if (ntrb++ < 1) { dump_tr(); std::printf("    %ld: DUT %04X %c s%d | RIF %04X %c s%d\n", cyc, a, rw ? 'R' : 'W', sy, t->r_addr, t->r_rw ? 'R' : 'W', t->r_sync); }
    }
    check_cpu();
    const u8 plain = mem[a];
    const bool c = sy && cond(Fm, a);
    t->d_ref = plain;
    t->d_dut = c ? Pinv(plain) : plain;
    if (sy && rdy) {
        ++n_fetch;
        if (c) ++n_xf;
        if (RULE == 1 && Fm && (a & 0x0104) != 0x0104) ++n_f1nm;
        if (RULE == 1 && !Fm && (a & 0x0104) == 0x0104) ++n_f0m;
        if (Fm && push3) ++n_after_int;
        last_sync = cyc;
    }
    if (!rw && !rdy) ++n_wr_lo;
    if (sy && !rdy) ++n_sync_lo;
    trc[cyc & 15] = Tr{cyc, a, t->r_addr, u8(rw), t->r_rw, u8(sy), t->r_sync, t->d_ref, t->d_dut, u8(rdy)};
    t->cen = 1;
    tick();
    t->cen = 0;
    t->eval();
    // F and memory: did the cycle complete?
    const bool done = rdy || (!CMOS && !rw);
    if (done) {
        if (!rw) { Fm = true; mem[a] = dout; wrun = (wrun < 8) ? wrun + 1 : 8; if (wrun >= 3) push3 = true; }
        else { if (sy) { Fm = false; push3 = false; } wrun = 0; }
    }
    ++cyc;
}

static void do_reset(bool with_ss) {
    for (auto& v : mem) v = gen();
    mem[0xFFFC] = rnd8(); mem[0xFFFD] = rnd8();
    const int du = 1 + int(rnd() % 3);
    t->rst = 1;
    for (int j = 0; j < du; ++j) {
        t->rdy = rnd() & 1;
        t->eval();
        t->d_ref = t->d_dut = mem[t->addr];
        if (j == 0 && with_ss) {
            const SS r = rand_ss();
            for (int i = 0; i < 4; ++i) t->ss_din[i] = r.w[i];
            t->ss_load = 1; t->cen = 0;
            tick();
            t->ss_load = 0;
            ++n_rstss;
        }
        else { t->cen = 1; tick(); t->cen = 0; }
    }
    t->rst = 0;
    t->eval();
    Fm = false; wrun = 0; push3 = false;
    ++n_rst;
    last_rst = last_sync = cyc;
    check_cpu();
}

static void ss_test() {
    const SS s = get();
    const SS r = rand_ss();
    load(r);
    if (!eq(get(), r)) bad("savestate: random load differs from readback");
    load(s);
    if (!eq(get(), s)) bad("savestate: restored state differs");
    ++n_ss;
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: %s <cycles> <seed>\n", argv[0]); return 2; }
    const long cycles = std::atol(argv[1]);
    rng.seed(u32(std::atol(argv[2])));
    set_rule();
    // P against the examples of docs/06-integration.md §9.1 (byte read -> true opcode), and
    // P^-1 inverse of P
    if (RULE == 1) {
        static const u8 EX[][2] = {{0x6E, 0xEA}, {0x08, 0x20}, {0xCD, 0xAD}, {0xC1, 0x85}, {0xC5, 0x8D}, {0x4D, 0xA9}, {0x64, 0xC8},
                                   {0x54, 0x98}, {0x66, 0xCA}, {0x74, 0xD8}, {0x26, 0x4A}, {0xC0, 0x84}, {0xEA, 0xE6}};
        for (auto& e : EX) if (P(e[0]) != e[1]) { std::printf("FAIL P: %02X -> %02X, docs/06-integration.md §9.1 says %02X\n", e[0], P(e[0]), e[1]); return 1; }
    }
    else if (P(0x20) != 0x40 || P(0x60) != 0x60) { std::printf("FAIL P: rule B\n"); return 1; }
    for (int b = 0; b < 256; ++b) if (Pinv(P(u8(b))) != b) { std::printf("FAIL P^-1\n"); return 1; }

    ctx = new VerilatedContext;
    t = new Vrm6502_xf_tb(ctx);
    t->clk = 0; t->cen = 0; t->rst = 0; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->so_n = 1;
    t->d_ref = 0; t->d_dut = 0; t->ss_load = 0;
    for (int i = 0; i < 4; ++i) t->ss_din[i] = 0;
    t->eval();
    W = int(t->ss_width); CW = int(t->cpu_width);
    std::printf("%s, rule %c, savestate %d bits (CPU %d), cycles %ld, seed %s\n", CMOS ? "CMOS" : "NMOS", RULE == 1 ? 'A' : 'B',
                W, CW, cycles, argv[2]);
    if (W != CW + 1 || W > 128) { std::printf("FAIL savestate width %d, expected %d\n", W, CW + 1); return 1; }

    // every bit is read back; then DUT CPU = reference, random F, and reset of both
    const SS s0 = get();
    for (int b = 0; b < W && fail < MAXMSG; ++b)
        for (int v = 0; v < 2; ++v) {
            SS z;
            for (int i = 0; i < 4; ++i) z.w[i] = v ? ~0u : 0u;
            z = masked(z);
            setb(z, b, v ? 0 : 1);
            load(z);
            if (!eq(get(), z)) bad("savestate: a bit does not read back");
        }
    SS st = s0;
    for (int i = 0; i < CW; ++i) setb(st, i, int((t->r_ss[i / 32] >> (i % 32)) & 1u));
    setb(st, CW, int(rnd() & 1));
    load(st);
    do_reset(false);

    lines(int(cycles) + 16);
    while (cyc < cycles && fail < MAXMSG) {
        if (rnd() % 64 == 0) ss_test();
        if (cyc - last_rst > 5000 || rnd() % 20000 == 0) do_reset(rnd() % 3 == 0);
        if (cyc - last_sync > 40) { ++n_jam; do_reset(false); }   // JAM, STP, WAI with no wake-up
        step(int(cyc));
    }

    std::printf("fetch %ld, transformed %ld, F=1 outside mask %ld, F=0 inside mask %ld, fetch after interrupt push with F=1 %ld\n",
                n_fetch, n_xf, n_f1nm, n_f0m, n_after_int);
    std::printf("writes with RDY low %ld, fetch with RDY low %ld, savestate %ld, reset %ld (with ss_load %ld, after lockup %ld), clocks without cen %ld\n",
                n_wr_lo, n_sync_lo, n_ss, n_rst, n_rstss, n_jam, n_idle);
    bool cov = n_xf && n_after_int && n_sync_lo && n_ss && n_rst > 1 && n_rstss && n_idle;
    if (RULE == 1) cov = cov && n_f1nm && n_f0m;
    if (!CMOS) cov = cov && n_wr_lo;
    if (!cov) bad("insufficient coverage");
    t->final();
    delete t;
    delete ctx;
    std::printf("%s\n", fail ? "FAIL" : "PASS");
    return fail ? 1 : 0;
}
