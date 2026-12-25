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

// Bench of the opcode transformation set at run time (OPC_RT = 1, docs/06-integration.md §9).
//
// Three rm6502 in lockstep with the same inputs: u_rt (OPC_RT = 1, configuration from the ports), u_dut
// (OPC_XF = 1, rule A or B of the build in the parameters) and u_ref (plain). Each core is served the program
// encrypted for its own configuration: in the opcode fetches where its condition holds it reads P^-1 of the
// byte. F is tracked by the bench from the documents (every write that completes sets it, NMOS also with RDY
// low; every fetch that completes clears it; 0 at reset).
// The configuration of u_rt changes at every reset, with rst = 1 for 2 or 3 ticks after the change: no
// transformation (opc_xf_i = 0, the other ports random), rule A, rule B (the exact values of
// docs/06-integration.md §9), or a random permutation with random condition and mask.
// In every cycle: the three buses are equal; u_rt and u_dut CPU chain = u_ref state, their F = bench F;
// with the ports at the rule of the parameters the whole u_rt chain = u_dut chain (OPC_RT = 1 with the ports
// = OPC_RT = 0 with the parameters); with opc_xf_i = 0 u_rt = u_ref (= OPC_XF = 0). Savestate of u_rt: random
// load and restore midway, a load during reset. Minimum coverage required, otherwise FAIL.
// Usage: Vrm6502_xr_tb <cycles> <seed>   (XR_CMOS, XR_RULE from the build command). Exit 0 = PASS.

#include "Vrm6502_xr_tb.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <vector>

double sc_time_stamp() { return 0; }

#if !defined(XR_CMOS) || !defined(XR_RULE)
#error "XR_CMOS and XR_RULE must be given with -D"
#endif

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

static std::mt19937 rng;
static u32 rnd() { return rng(); }
static u8 rnd8() { return u8(rng()); }

static const int CMOS = XR_CMOS, RULE = XR_RULE;   // rule of u_dut: 1 = A, 2 = B
static int fail = 0;
static const int MAXMSG = 40;
static long cyc = 0;
static void bad(const char* m) { if (++fail < MAXMSG) std::printf("FAIL cycle %ld: %s\n", cyc, m); }

// ---------------------------------------------------------------- configurations
struct Cfg { int xf; int perm[8]; int cond; u16 amask; };
static u32 perm_word(const Cfg& c) { u32 w = 0; for (int k = 0; k < 8; ++k) w |= u32(c.perm[k]) << (3 * k); return w; }
static u8 P(const Cfg& c, u8 b) { u8 o = 0; for (int k = 0; k < 8; ++k) o = u8(o | (((b >> c.perm[k]) & 1) << k)); return o; }
static u8 Pinv(const Cfg& c, u8 p) { u8 b = 0; for (int k = 0; k < 8; ++k) b = u8(b | (((p >> k) & 1) << c.perm[k])); return b; }
static bool cond(const Cfg& c, bool f, u16 a) { return c.xf && (!c.cond || (f && (a & c.amask) == c.amask)); }
static Cfg rule(int r) {                  // 1 = A, 2 = B (docs/06-integration.md §9)
    Cfg c; c.xf = 1; c.cond = 0; c.amask = 0;
    for (int k = 0; k < 8; ++k) c.perm[k] = k;
    if (r == 1) { c.perm[7] = 6; c.perm[6] = 5; c.perm[5] = 3; c.perm[4] = 4; c.perm[3] = 2; c.perm[2] = 7; c.cond = 1; c.amask = 0x0104; }
    else { c.perm[6] = 5; c.perm[5] = 6; }
    return c;
}
static Cfg Cd, Cr;                        // u_dut (fixed), u_rt (changes at reset)
static int mode = 0, prev_mode = -1;      // u_rt: 0 none, 1 rule A, 2 rule B, 3 random
static Cfg random_cfg(int m) {
    if (m == 1 || m == 2) return rule(m);
    Cfg c;
    if (m == 0) {                         // no transformation: the other ports hold garbage
        c.xf = 0; c.cond = int(rnd() & 1); c.amask = u16(rnd());
        for (int k = 0; k < 8; ++k) c.perm[k] = int(rnd() % 8);
        return c;
    }
    c.xf = 1; c.cond = int(rnd() & 1);
    for (int k = 0; k < 8; ++k) c.perm[k] = k;
    for (int k = 7; k > 0; --k) { const int j = int(rnd() % (k + 1)); const int x = c.perm[k]; c.perm[k] = c.perm[j]; c.perm[j] = x; }
    c.amask = 0;
    const int nb = int(rnd() % 4);        // a few mask bits, so that both sides of the condition occur
    for (int i = 0; i < nb; ++i) c.amask = u16(c.amask | (1u << (rnd() % 16)));
    return c;
}

// ---------------------------------------------------------------- savestate (128 bits)
struct SS { u32 w[4]; };
static bool eq(const SS& a, const SS& b) { return !std::memcmp(&a, &b, sizeof a); }
static int bit(const SS& s, int b) { return int((s.w[b / 32] >> (b % 32)) & 1u); }
static void setb(SS& s, int b, int v) { if (v) s.w[b / 32] |= 1u << (b % 32); else s.w[b / 32] &= ~(1u << (b % 32)); }

static VerilatedContext* ctx;
static Vrm6502_xr_tb* t;
static int W, CW;

static void tick() { t->eval(); t->clk = 1; t->eval(); t->clk = 0; t->eval(); }
static SS get() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = t->ss_dout[i]; return s; }
static SS getp() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = t->p_ss[i]; return s; }
static SS getr() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = t->r_ss[i]; return s; }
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
static void set_ports(const Cfg& c) {
    t->opc_xf = u8(c.xf); t->opc_perm = perm_word(c); t->opc_cond = u8(c.cond); t->opc_amask = c.amask;
}

// ---------------------------------------------------------------- memory and bench state
static std::vector<u8> mem(65536);
static bool Fm = false;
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
static void diff_bits(const char* what, const SS& a, const SS& b, int n) {
    bad(what);
    if (ndiag++ < 3) {
        std::printf("  differing bits:");
        for (int j = 0; j < n; ++j) if (bit(a, j) != bit(b, j)) std::printf(" %d", j);
        std::printf("\n");
    }
}
static void check_chains() {
    const SS s = get(), p = getp(), r = getr();
    for (int i = 0; i < CW; ++i) if (bit(s, i) != bit(r, i)) { diff_bits("u_rt CPU chain differs from the reference", s, r, CW); break; }
    for (int i = 0; i < CW; ++i) if (bit(p, i) != bit(r, i)) { diff_bits("u_dut CPU chain differs from the reference", p, r, CW); break; }
    if (bit(s, CW) != int(Fm)) bad("u_rt chain F differs from the bench F");
    if (bit(p, CW) != int(Fm)) bad("u_dut chain F differs from the bench F");
    if (mode == RULE && !eq(s, p)) diff_bits("ports at the rule of the parameters: u_rt chain differs from u_dut", s, p, W);
}

// ---------------------------------------------------------------- coverage
static long n_fetch = 0, n_xf_rt = 0, n_xf_dut = 0, n_f1nm = 0, n_f0m = 0, n_wr_lo = 0, n_sync_lo = 0;
static long n_ss = 0, n_rst = 0, n_rstss = 0, n_jam = 0, n_idle = 0, n_change = 0, last_rst = 0, last_sync = 0;
static long n_mode[4] = {0, 0, 0, 0}, n_same = 0;

static void idle_clocks() {
    const int n = int(rnd() % 3);
    for (int k = 0; k < n; ++k) {
        const SS s0 = get(), p0 = getp(), r0 = getr();
        const u16 a0 = t->addr; const u8 rw0 = t->rw, sy0 = t->sync, d0 = t->data_out;
        t->cen = 0; t->d_ref = rnd8(); t->d_dut = rnd8(); t->d_rt = rnd8(); t->rdy = rnd() & 1;
        tick();
        const bool same = eq(s0, get()) && eq(p0, getp()) && eq(r0, getr()) && a0 == t->addr && rw0 == t->rw &&
                          sy0 == t->sync && d0 == t->data_out;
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

static void step(int li) {
    if (rnd() % 4 == 0) idle_clocks();
    const int rdy = (rnd() % 10) != 0;
    t->rdy = u8(rdy); t->rst = 0; t->irq_n = irqv[li]; t->nmi_n = nmiv[li]; t->so_n = 1;
    t->eval();
    const u16 a = t->addr;
    const int rw = t->rw, sy = t->sync;
    const u8 dout = t->data_out;
    if (a != t->r_addr || rw != t->r_rw || sy != t->r_sync || (!rw && dout != t->r_data_out))
        bad("u_rt bus differs from the reference");
    if (t->p_addr != t->r_addr || t->p_rw != t->r_rw || t->p_sync != t->r_sync || (!t->p_rw && t->p_data_out != t->r_data_out))
        bad("u_dut bus differs from the reference");
    check_chains();
    const u8 plain = mem[a];
    const bool cr = sy && cond(Cr, Fm, a), cd = sy && cond(Cd, Fm, a);
    t->d_ref = plain;
    t->d_rt  = cr ? Pinv(Cr, plain) : plain;
    t->d_dut = cd ? Pinv(Cd, plain) : plain;
    if (sy && rdy) {
        ++n_fetch;
        if (cr) ++n_xf_rt;
        if (cd) ++n_xf_dut;
        if (Cr.xf && Cr.cond && Fm && (a & Cr.amask) != Cr.amask) ++n_f1nm;
        if (Cr.xf && Cr.cond && !Fm && (a & Cr.amask) == Cr.amask) ++n_f0m;
        last_sync = cyc;
    }
    if (!rw && !rdy) ++n_wr_lo;
    if (sy && !rdy) ++n_sync_lo;
    ++n_mode[mode];
    if (mode == RULE) ++n_same;
    t->cen = 1;
    tick();
    t->cen = 0;
    t->eval();
    const bool done = rdy || (!CMOS && !rw);
    if (done) {
        if (!rw) { Fm = true; mem[a] = dout; }
        else if (sy) Fm = false;
    }
    ++cyc;
}

// reset: the ports change at its first tick and rst stays 1 for 2 or 3 ticks after the change
static void do_reset(bool with_ss) {
    for (auto& v : mem) v = gen();
    mem[0xFFFC] = rnd8(); mem[0xFFFD] = rnd8();
    mode = int(rnd() % 4);
    Cr = random_cfg(mode);
    if (prev_mode >= 0 && mode != prev_mode) ++n_change;
    prev_mode = mode;
    const int du = 2 + int(rnd() % 2);
    t->rst = 1;
    set_ports(Cr);
    for (int j = 0; j < du; ++j) {
        t->rdy = rnd() & 1;
        t->eval();
        t->d_ref = t->d_dut = t->d_rt = mem[t->addr];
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
    Fm = false;
    ++n_rst;
    last_rst = last_sync = cyc;
    check_chains();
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
    Cd = rule(RULE);
    for (int m = 1; m <= 3; ++m) {
        const Cfg c = random_cfg(m);
        for (int b = 0; b < 256; ++b) if (Pinv(c, P(c, u8(b))) != b) { std::printf("FAIL P^-1\n"); return 1; }
    }

    ctx = new VerilatedContext;
    t = new Vrm6502_xr_tb(ctx);
    t->clk = 0; t->cen = 0; t->rst = 0; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->so_n = 1;
    t->d_ref = 0; t->d_dut = 0; t->d_rt = 0; t->ss_load = 0;
    set_ports(rule(1));
    for (int i = 0; i < 4; ++i) t->ss_din[i] = 0;
    t->eval();
    W = int(t->ss_width); CW = int(t->cpu_width);
    std::printf("%s, rule of the parameters %c, savestate %d bits (CPU %d), cycles %ld, seed %s\n", CMOS ? "CMOS" : "NMOS",
                RULE == 1 ? 'A' : 'B', W, CW, cycles, argv[2]);
    if (W != CW + 1 || int(t->dut_width) != W || W > 128) { std::printf("FAIL savestate width %d, expected %d\n", W, CW + 1); return 1; }

    // every bit of u_rt is read back
    for (int b = 0; b < W && fail < MAXMSG; ++b)
        for (int v = 0; v < 2; ++v) {
            SS z;
            for (int i = 0; i < 4; ++i) z.w[i] = v ? ~0u : 0u;
            z = masked(z);
            setb(z, b, v ? 0 : 1);
            load(z);
            if (!eq(get(), z)) bad("savestate: a bit does not read back");
        }
    // u_rt CPU = reference (the registers are not cleared by reset), random F; then reset of all three
    SS st = getr();
    setb(st, CW, int(rnd() & 1));
    load(masked(st));
    do_reset(false);

    lines(int(cycles) + 16);
    while (cyc < cycles && fail < MAXMSG) {
        if (rnd() % 64 == 0) ss_test();
        if (cyc - last_rst > 4000 || rnd() % 20000 == 0) do_reset(rnd() % 3 == 0);
        if (cyc - last_sync > 40) { ++n_jam; do_reset(false); }   // JAM, STP, WAI with no wake-up
        step(int(cyc));
    }

    std::printf("fetch %ld, transformed u_rt %ld u_dut %ld, u_rt F=1 outside mask %ld, F=0 inside mask %ld\n",
                n_fetch, n_xf_rt, n_xf_dut, n_f1nm, n_f0m);
    std::printf("cycles with the ports: none %ld, rule A %ld, rule B %ld, random %ld; equal to the parameters %ld\n",
                n_mode[0], n_mode[1], n_mode[2], n_mode[3], n_same);
    std::printf("writes with RDY low %ld, fetch with RDY low %ld, savestate %ld, reset %ld (rule changed %ld, with ss_load %ld, after lockup %ld), clocks without cen %ld\n",
                n_wr_lo, n_sync_lo, n_ss, n_rst, n_change, n_rstss, n_jam, n_idle);
    bool cov = n_xf_rt && n_xf_dut && n_f1nm && n_f0m && n_sync_lo && n_ss && n_rst > 4 && n_change && n_rstss && n_idle &&
               n_mode[0] && n_mode[1] && n_mode[2] && n_mode[3] && n_same;
    if (!CMOS) cov = cov && n_wr_lo;
    if (!cov) bad("insufficient coverage");
    t->final();
    delete t;
    delete ctx;
    std::printf("%s\n", fail ? "FAIL" : "PASS");
    return fail ? 1 : 0;
}
