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

// Bench of the whole rm4510 against the model of docs/05-65ce02-4510.md §9 (sim/m4510.h for the cores
// and the UART, here the rest: decoding, port C, port E, FSREG and FAST SERIAL, PC/, samples, RESTORE,
// power-on, AEC/DMA/).
// The CPU runs a program generated on the fly; the bench predicts its bus cycle by cycle (LDA #, LDX #,
// LDY #, LDZ #, absolute LDA and STA, MAP, JMP, CLI, NOP: bus of docs/05-65ce02-4510.md §5 and §7) and:
//   - every register read is followed by an STA to memory: the data written is the value read;
//   - an initial MAP with the mapper empty leaves interrupts inhibited (docs/05-65ce02-4510.md §7 M5):
//     internal IRQ and NMI (timers, TOD, SDR, FLAG, UART, RESTORE, ICRB_NMI) are tested on the outputs
//     without stopping the program; at the end CLI, NOP, LDA #: the right vector must be taken (FFFA if
//     an NMI edge has arrived, otherwise FFFE if the IRQ line is low, otherwise none);
//   - IO/ is D000-D3FF (external decoder), A7-A4 random (mirrors), 3XX = memory, mapped accesses
//     (block 6 with offset 0: only MAP/ changes) = memory;
//   - AEC and DMA/ low at random: CPU stopped, no register access, PC/ counts the cens;
//   - random pins; chain: every bit reads back, save/corrupt/restore midway; external reset midway
//     (the power-on count does not restart); power-on at the start (POR_TICKS bcen pulses).
// Outputs and pins compared on every clk. Usage: Vrm4510_tb [cycles]. Exit 0 = PASS.
#include "Vrm4510_tb.h"
#include "verilated.h"
#include "m4510.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>

double sc_time_stamp() { return 0; }
using namespace m4510;

static uint64_t rs = 0x45104510CAFEULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }

static int fail = 0;
static const int MAXMSG = 40;
static Vrm4510_tb* d;
static long cyc = 0;

// bench parameters (rm4510_tb)
static const u32 PT = 20, RT = 37, C1D = 3, D60 = 4, D50 = 3;
static bool ICRB_NMI = false;

// ---------------------------------------------------------------------------------------------------
// Module model
// ---------------------------------------------------------------------------------------------------
struct Pins {
    bool cnta, spa, cntb, spb, flaga, flagb, rxd, pc2, restr, prc57, prc46;
    u8 pa, pb, pd, pe;
};
struct Top {
    Core ca{D60, D50}, cb{D60, D50};
    Uart u;
    u8 fsreg = 0, pre = 0, ddre = 0, pcs = 0;
    u16 smp = 0x3FF;
    u32 c1c = 0, rsc = 0, porc = 0;
    struct Cov { long rd[3], wr[3], r3xx, rmapped, stall_acc, pcn, rest, fast_in, fast_out, extrst, nmi_i, irq_i; } cov{};
    void reset_all() { ca.reset(); cb.reset(); u.reset(); fsreg = pre = ddre = pcs = 0; smp = 0x3FF; c1c = 0; rsc = 0; }
    bool por() const { return porc != PT; }
    bool sb(int k) const { return (smp >> k) & 1; }
    u8 portc(const Pins& p) const {
        const u8 pr = cb.pr1, dd = cb.ddr1;
        return u8((p.prc57 << 7) | (p.prc46 << 6) | (((dd >> 5) & 1) ? ((pr >> 5) & 1) : 1) << 5 |
                  (((dd >> 4) & 1) ? ((pr >> 4) & 1) : 1) << 4 | (((dd >> 3) & 1) ? ((pr >> 3) & 1) : 1) << 3 |
                  (p.pc2 << 2) | (pr & 3));
    }
    u8 rv(int g, int ra, const Pins& p) const {
        if (g == 0) return ca.rdval(ra, p.pa, p.pb);
        if (g == 1) return ra == 0 ? portc(p) : cb.rdval(ra, portc(p), p.pd);
        if (ra < 7) return u.rdval(ra);
        if (ra == 7) return p.pe & 3;
        if (ra == 8) return ddre;
        if (ra == 9) return u8(fsreg << 6);
        return 0;
    }
    bool irq_i() const { return ca.ir() || (cb.ir() && !ICRB_NMI) || u.irq(); }
    bool nmi_i() const { return rsc != 0 || u.nmi() || (cb.ir() && ICRB_NMI); }
    // one edge; acc/rd/wr already decided by the bus before the edge
    void step(bool cen, bool bcen, bool rst, bool ss_load, bool acc, bool rd, bool wr, int g, int ra, u8 wd, const Pins& p) {
        const bool por0 = por();
        if (!ss_load && bcen && por0) ++porc;
        if (rst || (por0 && !ss_load)) { reset_all(); return; }
        const bool r_cnta = bcen && p.cnta && !sb(9), r_cntb = bcen && p.cntb && !sb(7);
        const bool f_fla = bcen && !p.flaga && sb(5), f_flb = bcen && !p.flagb && sb(4);
        const bool r_pc2 = bcen && p.pc2 && !sb(2), f_rst = bcen && !p.restr && sb(1);
        const bool c1 = bcen && c1c == C1D - 1;
        const bool dmode = fsreg & 2;
        Core::In ia{c1, r_cnta && !dmode, p.cnta, p.spa, f_fla && !dmode, rd && g == 0, wr && g == 0, ra, wd};
        Core::In ib{c1, r_cntb, p.cntb, p.spb, f_flb, rd && g == 1, wr && g == 1, ra, wd};
        Uart::In iu{bcen, p.rxd, r_pc2, rd && g == 2 && ra < 7, wr && g == 2 && ra < 7, ra & 7, wd};
        const bool prd = acc && g == 1 && ra == 1;
        ca.step(ia); cb.step(ib); u.step(iu);
        if (bcen) {
            smp = u16((p.cnta << 9) | (p.spa << 8) | (p.cntb << 7) | (p.spb << 6) | (p.flaga << 5) | (p.flagb << 4) |
                      (p.rxd << 3) | (p.pc2 << 2) | (p.restr << 1) | p.prc57);
            c1c = c1 ? 0 : c1c + 1;
        }
        if (cen) pcs = u8(((pcs << 1) | (prd ? 1 : 0)) & 7);
        if (wr && g == 2) {
            if (ra == 7) pre = wd & 3;
            if (ra == 8) ddre = wd & 3;
            if (ra == 9) fsreg = (wd >> 6) & 3;
        }
        if (rsc) { if (bcen) --rsc; }
        else if (f_rst) { rsc = RT; ++cov.rest; }
    }
};
static Top M;

// ---------------------------------------------------------------------------------------------------
// Output comparison
// ---------------------------------------------------------------------------------------------------
static bool cmp_pins(const char* what) {
    const Core& a = M.ca; const Core& b = M.cb;
    const bool dmode = M.fsreg & 2, fsdir = M.fsreg & 1;
    const u8 pb_out = u8((a.pr2 & 0x3F) | ((a.t1_on() ? a.t1_out() : ((a.pr2 >> 6) & 1)) << 6) | ((a.t2_on() ? a.t2_out() : (a.pr2 >> 7)) << 7));
    const u8 pb_dir = u8(a.ddr2 | (a.t1_on() << 6) | (a.t2_on() << 7));
    const u8 pd_out = u8((b.pr2 & 0x3F) | ((b.t1_on() ? b.t1_out() : ((b.pr2 >> 6) & 1)) << 6) | ((b.t2_on() ? b.t2_out() : (b.pr2 >> 7)) << 7));
    const u8 pd_dir = u8(b.ddr2 | (b.t1_on() << 6) | (b.t2_on() << 7));
    const bool povr = M.u.pc2_ovr();
    const bool pc2_out = povr ? M.u.pc2o : ((b.pr1 >> 2) & 1);
    const bool pc2_dir = povr || ((b.ddr1 >> 2) & 1);
    auto drv = [&](int k) { return ((b.ddr1 >> k) & 1) ? bool((b.pr1 >> k) & 1) : true; };
    const bool p57 = drv(5) || (dmode && fsdir && !M.sb(8));
    const bool fin = dmode && !fsdir;
    const char* k = nullptr;
    if (d->pa_out != a.pr1 || d->pa_dir != a.ddr1) k = "port A";
    else if (d->pb_out != pb_out || d->pb_dir != pb_dir) k = "port B";
    else if (d->pd_out != pd_out || d->pd_dir != pd_dir) k = "port D";
    else if (d->pe_out != M.pre || d->pe_dir != M.ddre) k = "port E";
    else if (d->pc2_out != pc2_out || d->pc2_dir != pc2_dir) k = "PRC2";
    else if (d->prc3_drv != drv(3) || d->prc46_drv != drv(4) || d->prc57_drv != p57) k = "PRC3/46/57";
    else if (d->pc_n != !(((M.pcs >> 1) & 1) || ((M.pcs >> 2) & 1))) k = "PC/";
    else if (d->cnta_oe != (fin || a.spmode()) || d->cnta_out != (fin ? M.sb(5) : a.cnto)) k = "CNTA";
    else if (d->spa_oe != (fin || a.spmode()) || d->spa_out != (fin ? M.sb(0) : a.spo)) k = "SPA";
    else if (d->flaga_oe != (dmode && fsdir) || d->flaga_out != M.sb(9)) k = "FLAGA";
    else if (d->cntb_oe != b.spmode() || d->cntb_out != b.cnto || d->spb_oe != b.spmode() || d->spb_out != b.spo) k = "CNTB/SPB";
    else if (d->fs_dmode != dmode || d->fs_dir != fsdir) k = "FSREG";
    else if (d->txd != M.u.txd) k = "TXD";
    else if (d->irq_drv_n != !M.irq_i() || d->nmi_drv_n != !M.nmi_i()) k = "IRQ/NMI";
    else if (d->extrst_n != !M.por() || d->rst_drv_n != !M.por()) k = "EXTRST/RESET";
    if (!k) return true;
    if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: %s\n", what, cyc, k);
    return false;
}

// ---------------------------------------------------------------------------------------------------
// Program and expected bus
// ---------------------------------------------------------------------------------------------------
enum Kind { K_PROG, K_IMMA, K_MEMR, K_REGR, K_W, K_DEAD };
struct Ex { u16 a; bool rw, sync; Kind k; bool mp = false; };   // mp: access to a mapped block (MAP/ low)
static std::map<u16, u8> mem;
static std::deque<Ex> q;
static u16 pc = 0x0400;
static u8 A = 0;
static bool running = false, mapped6 = false, final_phase = false, final_done = false;
static int final_stage = 0;
static long nmi_edges = 0;          // NMI edges latched by the CPU since last reset (inhibited after MAP)
static bool nmi_line_cpu = true;    // NMI line sampled by the CPU on every cen
static long prog_cycles = 0;        // CPU cycles since the reset vector (RESTORE only after the initial MAP)
static bool irq_last = false, irq_moved = false;

static u8 hashm(u16 a) { u32 h = a * 0x9E3779B1u; h ^= h >> 15; return u8(h); }
static u8 rdmem(u16 a) { auto it = mem.find(a); return it != mem.end() ? it->second : hashm(a); }
static bool is_io(u16 a) { return (a & 0xFC00) == 0xD000; }

static void put(u8 v) { mem[pc] = v; ++pc; }
static void i_imm(u8 op, u8 v) {
    const u16 p = pc; put(op); put(v);
    q.push_back({p, true, true, K_PROG});
    q.push_back({u16(p + 1), true, false, op == 0xA9 ? K_IMMA : K_PROG});   // LDA #: A = immediate
}
static void i_abs(u8 op, u16 ad, bool write) {
    const u16 p = pc; put(op); put(u8(ad)); put(u8(ad >> 8));
    q.push_back({p, true, true, K_PROG}); q.push_back({u16(p + 1), true, false, K_PROG}); q.push_back({u16(p + 2), true, false, K_PROG});
    const bool mp = mapped6 && (ad >> 13) == 6;
    if (write) q.push_back({ad, false, false, K_W, mp});
    else q.push_back({ad, true, false, (is_io(ad) && !mp && ((ad >> 8) & 3) != 3) ? K_REGR : K_MEMR, mp});
}
static void i_map(u8 a, u8 x, u8 y, u8 z) {
    i_imm(0xA9, a); i_imm(0xA2, x); i_imm(0xA0, y); i_imm(0xA3, z);
    const u16 p = pc; put(0x5C);
    q.push_back({p, true, true, K_PROG});
    for (int k = 0; k < 3; ++k) q.push_back({u16(p + 1), true, false, K_DEAD});
    mapped6 = (z & 0x40) != 0;
}

static bool no_nmi = false;         // variant "i": no NMI source (RESTORE idle, UART NMIEN at 0)
static u8 bcd(int v) { return u8(((v / 10) << 4) | (v % 10)); }
static u8 wval(int g, int ra) {
    if (no_nmi && g == 2 && ra == 5) return u8(rnd8() & 0xC0);
    if (g < 2) {
        switch (ra) {
            case 0x4: case 0x6: return (rnd() & 3) ? u8(rnd() % 6) : rnd8();
            case 0x5: case 0x7: return (rnd() & 3) ? 0 : rnd8();
            case 0x8: return u8(rnd() % 10);
            case 0x9: case 0xA: { const u32 r = rnd() % 4; return r == 0 ? 0x59 : r == 1 ? 0x58 : bcd(int(rnd() % 60)); }
            case 0xB: { const u32 r = rnd() % 4; const u8 h = r == 0 ? 0x11 : r == 1 ? 0x12 : bcd(1 + int(rnd() % 12)); return u8(h | ((rnd() & 1) ? 0x80 : 0)); }
            case 0xE: case 0xF: { u8 v = rnd8(); if (rnd() % 10 < 7) v |= 1; if (rnd() % 4) v &= u8(~0x10); return v; }
            default: return rnd8();
        }
    }
    switch (ra) {
        case 2: { u8 v = rnd8(); if (rnd() % 10 < 8) v |= 0xC0; const u32 um = rnd() % 6; return u8((v & ~0x30) | (um < 3 ? 0 : um < 5 ? 0x10 : 0x20)); }
        case 3: return u8(rnd() % 3);
        case 4: return 0;
        case 1: return u8(rnd8() & 0x30);
        default: return rnd8();
    }
}
static u16 regaddr(int g, int ra) { return u16(0xD000 | (g << 8) | ((rnd() & 15) << 4) | ra); }

static void gen_next() {
    if (pc > 0x1F00) {                                   // back to the start of the code
        const u16 p = pc; put(0x4C); put(0x10); put(0x04);
        q.push_back({p, true, true, K_PROG}); q.push_back({u16(p + 1), true, false, K_PROG}); q.push_back({u16(p + 2), true, false, K_PROG});
        pc = 0x0410;
        return;
    }
    if (final_done) return;
    if (final_phase) {
        // sources off (URIEN, ICR masks), wait for the RESTORE window to end, ICRA mask fully set
        // (IRQ = level of the ICRA data), then CLI, NOP, LDA #: the interrupt is taken after LDA
        switch (final_stage++) {
            case 0: i_imm(0xA9, 0x00); i_abs(0x8D, 0xD205, true); return;
            case 1:                                       // masks = 0; timer A continuous from latch 0 (flag TA)
                i_imm(0xA9, 0x1F); i_abs(0x8D, 0xD00D, true); i_abs(0x8D, 0xD10D, true);
                i_imm(0xA9, 0x00); i_abs(0x8D, 0xD004, true); i_abs(0x8D, 0xD005, true);
                i_imm(0xA9, 0x11); i_abs(0x8D, 0xD00E, true);
                return;
            case 2: for (int k = 0; k < 80; ++k) i_imm(0xA9, rnd8()); return;
            case 3: i_imm(0xA9, 0x9F); i_abs(0x8D, 0xD00D, true); for (int k = 0; k < 8; ++k) i_imm(0xA9, rnd8()); return;
            default: {
                const u16 p = pc;
                put(0x58); q.push_back({p, true, true, K_PROG}); q.push_back({u16(p + 1), true, false, K_DEAD});
                const u16 p2 = pc; put(0xEA); q.push_back({p2, true, true, K_PROG});
                i_imm(0xA9, 0x00);
                final_done = true;
                irq_moved = false; irq_last = M.irq_i();
                return;
            }
        }
    }
    const u32 r = rnd() % 100;
    if (r < 40) {                                        // register write
        const int g = int(rnd() % 3), ra = int(rnd() & 15);
        i_imm(0xA9, wval(g, ra));
        i_abs(0x8D, regaddr(g, ra), true);
    }
    else if (r < 85) {                                   // register read, then to memory
        const int g = int(rnd() % 3), ra = int(rnd() & 15);
        i_abs(0xAD, regaddr(g, ra), false);
        i_abs(0x8D, u16(0x0200 + (rnd() & 0xFF)), true);
    }
    else if (r < 90) {                                   // 3XX: memory
        i_abs(0xAD, u16(0xD300 | (rnd() & 0xFF)), false);
        i_abs(0x8D, u16(0x0200 + (rnd() & 0xFF)), true);
    }
    else if (r < 93) {                                   // block 6 mapped with offset 0: the registers are memory
        i_map(0, 0, 0, 0x40);
        const int g = int(rnd() % 3), ra = int(rnd() & 15);
        i_abs(0xAD, regaddr(g, ra), false);
        i_abs(0x8D, u16(0x0200 + (rnd() & 0xFF)), true);
        i_abs(0xAD, regaddr(g, ra), false);
        i_abs(0x8D, u16(0x0200 + (rnd() & 0xFF)), true);
        i_map(0, 0, 0, 0);
    }
    else {                                               // write of FSREG, port E, targeted URCR
        const int ra = 7 + int(rnd() % 3);
        i_imm(0xA9, rnd8());
        i_abs(0x8D, regaddr(2, ra), true);
    }
}

static void start_prog() {
    q.clear();
    mem.clear();
    mem[0xFFFC] = 0x00; mem[0xFFFD] = 0x04;
    pc = 0x0400;
    mapped6 = false; final_phase = false; final_done = false; final_stage = 0;
    i_map(0, 0, 0, 0);                                   // interrupts inhibited until a NOP
    running = false;
    prog_cycles = 0;
}

// ---------------------------------------------------------------------------------------------------
// Chain
// ---------------------------------------------------------------------------------------------------
static int SSW = 0, NW = 0;
static bool cen_prev = false;       // cen of the previous tick (never on two ticks in a row)
static long last_load = -1;         // cycle of the last chain load (for the messages)
static bool after_load = false;     // the previous tick was a chain load
struct SS { u32 w[64]; };
static SS get() { SS s{}; for (int i = 0; i < NW; ++i) s.w[i] = d->ss_dout[i]; return s; }
static void mask(SS& s) { for (int b = SSW; b < 32 * NW; ++b) s.w[b / 32] &= ~(1u << (b % 32)); }
static bool same(const SS& a, const SS& b) { return std::memcmp(a.w, b.w, sizeof(u32) * NW) == 0; }
static void clk_edge() { d->clk = 1; d->eval(); d->clk = 0; d->eval(); }
static void load(const SS& s) {
    for (int i = 0; i < NW; ++i) d->ss_din[i] = s.w[i];
    d->ss_load = 1; d->cen = 0; d->bcen = 0;
    cen_prev = true;                 // docs/06-integration.md §8: after ss_load cen = 0, as after a cen
    after_load = true;
    last_load = cyc;
    clk_edge();
    d->ss_load = 0;
    for (int i = 0; i < NW; ++i) d->ss_din[i] = rnd();
    d->eval();
}

// ---------------------------------------------------------------------------------------------------
// One clk
// ---------------------------------------------------------------------------------------------------
static Pins P{true, true, true, true, true, true, true, true, true, true, true, 0xFF, 0xFF, 0xFF, 3};
static int cen_rate = 8, bcen_rate = 2, stall_rate = 16;
static bool no_restore = false;

static void walk() {
    auto fl = [](bool& b, int n) { if ((rnd() % n) == 0) b = !b; };
    fl(P.cnta, 6); fl(P.spa, 4); fl(P.cntb, 6); fl(P.spb, 4); fl(P.flaga, 24); fl(P.flagb, 24); fl(P.rxd, 8);
    fl(P.pc2, 6); fl(P.prc57, 6); fl(P.prc46, 6);
    if (!no_restore && !no_nmi && prog_cycles > 16) fl(P.restr, 400);   // RESTORE only during the MAP interrupt inhibit
    else if (prog_cycles <= 16) P.restr = true;
    if ((rnd() & 7) == 0) P.pa = rnd8();
    if ((rnd() & 7) == 0) P.pb = rnd8();
    if ((rnd() & 7) == 0) P.pd = rnd8();
    if ((rnd() & 7) == 0) P.pe = u8(rnd() & 3);
}

static bool tick(bool rst, const char* what) {
    walk();
    const bool cen = !cen_prev && (rnd() % cen_rate) != 0;
    if (cen && cen_prev) { if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: cen on two consecutive ticks (or right after ss_load)\n", what, cyc); }
    if (cen && after_load) { if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: cen on the tick after ss_load\n", what, cyc); }
    cen_prev = cen;
    after_load = false;
    const bool bcen = (rnd() % bcen_rate) == 0;
    const bool aec = (rnd() % stall_rate) != 0 || !running;
    const bool dma_n = (rnd() % (2 * stall_rate)) != 0 || !running;
    d->rst = rst; d->cen = cen; d->bcen = bcen; d->aec = aec; d->dma_n = dma_n; d->ss_load = 0;
    d->irq_n = 1; d->nmi_n = 1;
    d->cnta_in = P.cnta; d->spa_in = P.spa; d->cntb_in = P.cntb; d->spb_in = P.spb; d->flaga_n_in = P.flaga;
    d->flagb_n_in = P.flagb; d->rxd = P.rxd; d->pc2_in = P.pc2; d->restr_n = P.restr; d->prc57_in = P.prc57;
    d->prc46_in = P.prc46; d->pa_in = P.pa; d->pb_in = P.pb; d->pd_in = P.pd; d->pe_in = P.pe;
    const u16 a = d->addr;
    const bool rw = d->rw;
    d->io_n = !is_io(a);
    // memory data (program, vectors, data)
    d->data_in = rw ? rdmem(a) : rnd8();
    d->eval();
    // before the first edge the registers do not have the power-on reset yet (they get it at the
    // first edge)
    bool ok = (cyc == 0) || cmp_pins(what);
    // expected decoding
    const bool aen = aec && dma_n;
    const bool ireg = !d->io_n && d->map_n && ((a >> 8) & 3) != 3 && aen;
    if (d->addr_en != aen || d->ireg != ireg) { ok = false; if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: addr_en/ireg\n", what, cyc); }
    const bool acc = ireg && cen;
    const int g = (a >> 8) & 3, ra = a & 15;
    const bool done = cen && aen;                        // the CPU cycle closes
    // expected bus
    if (running && !q.empty() && !rst && !M.por()) {
        const Ex& e = q.front();
        if (a != e.a || rw != e.rw || d->sync != e.sync || d->map_n != !e.mp || d->addr_hi != 0) {
            ok = false;
            if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: bus %X:%04X /%d %c s%d, expected 0:%04X /%d %c s%d\n", what, cyc, d->addr_hi, a,
                                             d->map_n, rw ? 'R' : 'W', d->sync, e.a, !e.mp, e.rw ? 'R' : 'W', e.sync);
        }
        else if (!rw && d->data_out != A) {
            ok = false;
            if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: wrote %02X to %04X, expected %02X (last chain load at cycle %ld)\n",
                                             what, cyc, d->data_out, a, A, last_load);
        }
        if (ok && done) {
            if (e.k == K_REGR) { A = M.rv(g, ra, P); ++M.cov.rd[g]; }
            else if (e.k == K_MEMR) {
                A = rdmem(a);
                if (is_io(a) && ((a >> 8) & 3) == 3) ++M.cov.r3xx;
                if (is_io(a) && e.mp) ++M.cov.rmapped;
            }
            else if (e.k == K_IMMA) A = rdmem(a);           // immediate of LDA #
            if (e.k == K_W) {
                if (ireg) ++M.cov.wr[g];
                else mem[a] = A;
            }
            q.pop_front();
            ++prog_cycles;
            if (final_done) { const bool il = M.irq_i(); if (il != irq_last) irq_moved = true; irq_last = il; }
            if (q.empty()) gen_next();
        }
    }
    else if (!running && !rst && !M.por() && done && rw && a == 0xFFFD) {
        running = true;                                  // after the reset vector the program starts
    }
    if (!aen && cen && running && !q.empty() && is_io(q.front().a)) ++M.cov.stall_acc;   // CPU stopped on register
    // NMI line seen by the CPU: sampled on every cen (smp), edge latched if the CPU is not in reset
    const bool nl = !M.nmi_i();
    if (cen) { if (nmi_line_cpu && !nl && !rst && !M.por()) ++nmi_edges; nmi_line_cpu = nl; }
    // edge
    const bool rd = acc && rw, wr = acc && !rw;
    const u8 wd = d->data_out;
    clk_edge();
    M.step(cen, bcen, rst, false, acc, rd, wr, g, ra, wd, P);
    if (M.irq_i()) ++M.cov.irq_i;
    if (M.nmi_i()) ++M.cov.nmi_i;
    if (M.fsreg == 2) ++M.cov.fast_in;
    if (M.fsreg == 3) ++M.cov.fast_out;
    if (!d->pc_n) ++M.cov.pcn;
    ++cyc;
    return ok;
}

int main(int argc, char** argv) {
    const long N = argc > 1 ? std::atol(argv[1]) : 2000000;
    no_nmi = argc > 2 && argv[2][0] == 'i';
    d = new Vrm4510_tb;
    d->clk = 0; d->rst = 0; d->ss_load = 0; d->cen = 0; d->bcen = 0; d->aec = 1; d->dma_n = 1; d->irq_n = 1; d->nmi_n = 1;
    d->eval();
    ICRB_NMI = d->icrb_nmi;
    SSW = int(d->ss_width);
    NW = (SSW + 31) / 32;
    std::printf("rm4510: chain %d bits, ICRB_NMI %d, %ld cycles\n", SSW, ICRB_NMI, N);
    if (NW > 64) { std::printf("FAIL: chain too wide for the bench\n"); return 1; }
    start_prog();
    // power-on: POR_TICKS bcen pulses from configuration, then the CPU reset and the program
    const int f0 = fail;
    long k = 0;
    while (k < 400 && fail < MAXMSG) { if (!tick(false, "P")) break; ++k; }
    if (M.por()) { ++fail; std::printf("FAIL P: power-on not completed\n"); }
    if (!running) { ++fail; std::printf("FAIL P: program did not start after power-on\n"); }
    std::printf("P  power-on and start: %s\n", fail == f0 ? "PASS" : "FAIL");
    // C1: every chain bit reads back
    {
        const int f1 = fail;
        const SS s0 = get();
        for (int b = 0; b < SSW && fail < MAXMSG; ++b)
            for (int v = 0; v < 2; ++v) {
                SS z{};
                for (int i = 0; i < NW; ++i) z.w[i] = v ? ~0u : 0u;
                if (v) z.w[b / 32] &= ~(1u << (b % 32)); else z.w[b / 32] |= 1u << (b % 32);
                mask(z);
                load(z);
                if (!same(get(), z)) { if (++fail < MAXMSG) std::printf("FAIL C: bit %d at %d does not read back\n", b, v ? 0 : 1); }
            }
        load(s0);
        std::printf("C  savestate: %d bits, each at 0 and at 1: %s\n", SSW, fail == f1 ? "PASS" : "FAIL");
    }
    // R: program with registers, pins, blocks, chain midway, external reset
    const int f2 = fail;
    long nss = 0, nrst = 0;
    for (; k < N && fail < MAXMSG; ++k) {
        if ((k % 40000) == 0) { cen_rate = 2 + int(rnd() % 12); bcen_rate = 1 + int(rnd() % 3); stall_rate = 4 + int(rnd() % 30); }
        if (!tick(false, "R")) break;
        if (running && (rnd() % 1499) == 0) {
            const SS s = get();
            SS r{}; for (int i = 0; i < NW; ++i) r.w[i] = rnd(); mask(r);
            load(r);
            if (!same(get(), r)) { if (++fail < MAXMSG) std::printf("FAIL C: random savestate differs from readback\n"); }
            load(s);
            if (!same(get(), s)) { if (++fail < MAXMSG) std::printf("FAIL C: restored state differs\n"); }
            ++nss;
        }
        if (running && (rnd() % 300007) == 0) {          // external reset: CPU and peripherals, power-on kept
            if (!tick(true, "D")) break;
            ++k; ++nrst; ++M.cov.extrst;
            start_prog();
            nmi_edges = 0;                               // reset clears the latched NMI (the line is always sampled)
        }
    }
    std::printf("R  program: savestates mid-run %ld, reset %ld: %s\n", nss, nrst, fail == f2 ? "PASS" : "FAIL");
    // F: interrupts to the CPU after NOP: latched NMI edge -> FFFA; else IRQ line low -> FFFE; else none
    {
        const int f3 = fail;
        no_restore = true;
        stall_rate = 1000000;
        final_phase = true;
        long w = 0;
        // URIEN and masks at 0, wait for RESTORE, ICRA mask set, CLI, NOP, LDA #: up to the last cycle
        // of LDA the bus stays as expected
        while (!(final_done && q.empty()) && w < 20000 && fail < MAXMSG) { if (!tick(false, "F")) break; ++w; }
        const bool expn = nmi_edges > 0, expi = M.irq_i();
        const long ne = nmi_edges;
        // now the CPU decides: the bus is observed without predicting it
        running = false;
        int vec = 0;
        for (int t = 0; t < 60 && !vec; ++t) {
            const u16 a = d->addr;
            if (d->rw && (a == 0xFFFA || a == 0xFFFE)) vec = a;
            tick(false, "F");
        }
        const int want = expn ? 0xFFFA : (expi ? 0xFFFE : 0);
        if (!final_done || !q.empty()) { ++fail; std::printf("FAIL F: final sequence did not reach the end\n"); }
        else if (irq_moved && !expn) std::printf("F  IRQ line changed in the last cycles: vector test not conclusive (%04X)\n", vec);
        else if (vec != want) { ++fail; std::printf("FAIL F: vector %04X, expected %04X (NMI edges %ld, IRQ %d)\n", vec, want, ne, expi); }
        std::printf("F  interrupts after NOP: vector %04X (NMI edges %ld, IRQ %d): %s\n", vec, ne, expi, fail == f3 ? "PASS" : "FAIL");
    }
    const Top::Cov& c = M.cov;
    std::printf("coverage: reads A %ld B %ld UART %ld, writes A %ld B %ld UART %ld, 3XX %ld, mapped %ld, stalled cycles %ld, PC/ %ld\n",
                c.rd[0], c.rd[1], c.rd[2], c.wr[0], c.wr[1], c.wr[2], c.r3xx, c.rmapped, c.stall_acc, c.pcn);
    std::printf("           RESTORE %ld, FAST SERIAL in %ld out %ld, external resets %ld, cycles with IRQ %ld, with NMI %ld\n",
                c.rest, c.fast_in, c.fast_out, c.extrst, c.irq_i, c.nmi_i);
    const bool cov = c.rd[0] && c.rd[1] && c.rd[2] && c.wr[0] && c.wr[1] && c.wr[2] && c.r3xx && c.rmapped && c.stall_acc &&
                     c.pcn && (c.rest || no_nmi) && c.fast_in && c.fast_out && c.extrst && c.irq_i && (c.nmi_i || no_nmi) && nss;
    if (!cov) { ++fail; std::printf("FAIL insufficient coverage\n"); }
    std::printf(fail ? "FAIL (%d errors)\n" : "ALL PASS\n", fail);
    delete d;
    return fail ? 1 : 0;
}
