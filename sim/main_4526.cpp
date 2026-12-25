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

// Bench of one 4510 I/O core (rm4526) against the model of docs/05-65ce02-4510.md §9 (sim/m4510.h).
// On every edge: combinational read (presented register) and outputs compared with the model, then
// the step.
//   R  registers: random accesses (reads and writes, biased values: small latches, START, valid BCD)
//   S  targeted sequences: TOD near the carries (11:59:59.9, 12:59:59.9, hour 0), coinciding alarm,
//      SDR output in continuous mode with fast timer A, SPMODE change midway, TOD latch
//   C  savestate: every bit reads back; save, corrupt, restore midway
//   D  reset midway
// Usage: Vrm4526_tb [cycles]. Exit 0 = PASS.
#include "Vrm4526_tb.h"
#include "verilated.h"
#include "m4510.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>

double sc_time_stamp() { return 0; }
using namespace m4510;

static uint64_t rs = 0x4526A11CE5EEDULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }

static int fail = 0;
static const int MAXMSG = 40;
static const int NW = 8;

struct Acc { bool rd, wr; int ra; u8 wd; };

static Vrm4526_tb* d;
static Core m(5, 3);
static long cyc = 0;
static long nxchk = 0;           // rdat_nx checks (edges without access)

static void clk_edge() { d->clk = 1; d->eval(); d->clk = 0; d->eval(); }

static bool cmp_out(const char* what) {
    const char* k = nullptr;
    if (d->pr1 != m.pr1 || d->ddr1 != m.ddr1 || d->pr2 != m.pr2 || d->ddr2 != m.ddr2) k = "ports";
    else if (d->t1_on != m.t1_on() || d->t2_on != m.t2_on()) k = "CRx1";
    else if (d->t1_out != m.t1_out() || d->t2_out != m.t2_out()) k = "timer output";
    else if (d->ir != m.ir()) k = "IR";
    else if (d->cnt_oe != m.spmode() || d->sp_oe != m.spmode()) k = "CNT/SP oe";
    else if (d->cnt_out != m.cnto || d->sp_out != m.spo) k = "CNT/SP output";
    if (!k) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: cycle %ld: %s (t1 %d/%d t2 %d/%d ir %d/%d cnt %d/%d sp %d/%d)\n", what, cyc, k,
                    d->t1_out, m.t1_out(), d->t2_out, m.t2_out(), d->ir, m.ir(), d->cnt_out, m.cnto, d->sp_out, m.spo);
    return false;
}

// one edge with the given inputs
static bool edge(const Core::In& in, u8 p1, u8 p2, const char* what) {
    d->rst = 0; d->ld = 0;
    d->c1 = in.c1; d->cnt_rise = in.cnt_rise; d->cnt_lv = in.cnt_lv; d->sp_lv = in.sp_lv; d->flg_fall = in.flg_fall;
    d->rd = in.rd; d->wr = in.wr; d->ra = in.ra & 15; d->wd = in.wd; d->p1_rd = p1; d->p2_rd = p2;
    const int rx = int(rnd() & 15);
    d->ra_nx = rx;
    d->eval();
    bool ok = true;
    const u8 ex = m.rdval(in.ra, p1, p2);
    if (d->rdat != ex) {
        ok = false;
        if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: read of register %X: %02X, expected %02X\n", what, cyc, in.ra & 15, d->rdat, ex);
    }
    const u8 nx = d->rdat_nx, p1x = d->pr1_nx, d1x = d->ddr1_nx;
    clk_edge();
    m.step(in);
    ++cyc;
    // read of the state after the edge (rm4510 registers it for the next cycle; ports without pins):
    // only on edges without a CPU access, like the edge before the cycle close
    const u8 exn = (rx < 2) ? 0 : m.rdval(rx, 0, 0);
    if (!in.rd && !in.wr) ++nxchk;
    if (!in.rd && !in.wr && (nx != exn || p1x != m.pr1 || d1x != m.ddr1)) {
        ok = false;
        if (++fail < MAXMSG)
            std::printf("FAIL %s: cycle %ld: read of register %X after the edge: %02X, expected %02X (PR1 %02X/%02X DDR1 %02X/%02X)\n",
                        what, cyc, rx, nx, exn, p1x, m.pr1, d1x, m.ddr1);
    }
    return cmp_out(what) && ok;
}

// generator
static bool cntl = true;
static std::deque<Acc> seq;
static int c1rate = 3;

static u8 bcd(int v) { return u8(((v / 10) << 4) | (v % 10)); }
static u8 wval(int ra) {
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
static void push(int ra, u8 wd) { seq.push_back(Acc{false, true, ra, wd}); }
static void pushr(int ra) { seq.push_back(Acc{true, false, ra, 0}); }

static void scenario() {
    switch (rnd() % 7) {
        case 0: {   // TOD one step from the hour carry (11 -> 12 toggles PM, 12 -> 1)
            push(0xF, u8(m.crb & 0x7F));
            push(0xB, u8(((rnd() & 1) ? 0x11 : 0x12) | ((rnd() & 1) ? 0x80 : 0)));
            push(0xA, 0x59); push(0x9, 0x59); push(0x8, 0x08 + (rnd() & 1));
            break;
        }
        case 1: {   // alarm equal to the time, then a write of the time with the same value
            push(0xF, u8(m.crb | 0x80));
            for (int k = 3; k >= 0; --k) push(0x8 + k, m.tod[k]);
            push(0xF, u8(m.crb & 0x7F));
            push(0x9, m.tod[1]);
            break;
        }
        case 2: {   // alarm at the time of the next tenth
            u8 t = m.tod[0];
            push(0xF, u8(m.crb | 0x80));
            push(0xB, m.tod[3]); push(0xA, m.tod[2]); push(0x9, m.tod[1]); push(0x8, u8(t == 9 ? 9 : t + 1));
            push(0xF, u8(m.crb & 0x7F));
            break;
        }
        case 3: {   // SDR output: fast timer A, continuous, SPMODE = 1, data
            push(0x4, u8(rnd() % 3)); push(0x5, 0x00); push(0xE, u8(0x51 | (m.cra & 0x80)));
            for (int k = 0; k < 3; ++k) push(0xC, rnd8());
            break;
        }
        case 4: {   // TOD latch: hours, minutes, seconds, tenths, with a second read of the hours
            pushr(0xB); pushr(0xA); pushr(0xB); pushr(0x9); pushr(0x8); pushr(0x8);
            break;
        }
        case 5: {   // hour 0 from reset: minutes and seconds without touching hours (carry 0 -> 1)
            push(0xA, 0x59); push(0x9, 0x59); push(0x8, 0x09);
            break;
        }
        default: {  // timer B from the underflows of A
            push(0x4, u8(rnd() % 3)); push(0x5, 0x00); push(0x6, u8(rnd() % 3)); push(0x7, 0x00);
            push(0xE, u8(0x11 | (rnd() & 0x8))); push(0xF, u8(0x41 | ((rnd() & 1) << 5) | (rnd() & 0x0C)));
            break;
        }
    }
}

static Core::In gen(u8& p1, u8& p2) {
    Core::In in{};
    in.c1 = (rnd() % c1rate) == 0;
    const bool old = cntl;
    if ((rnd() & 3) == 0) cntl = !cntl;
    in.cnt_rise = !old && cntl;
    in.cnt_lv = cntl;
    in.sp_lv = rnd() & 1;
    in.flg_fall = (rnd() % 32) == 0;
    p1 = rnd8(); p2 = rnd8();
    if (seq.empty() && (rnd() % 400) == 0) scenario();
    if (!seq.empty() && (rnd() & 1)) {
        const Acc a = seq.front(); seq.pop_front();
        in.rd = a.rd; in.wr = a.wr; in.ra = a.ra; in.wd = a.wd;
    }
    else if ((rnd() % 3) == 0) {
        in.ra = int(rnd() & 15);
        if (rnd() % 5 < 2) in.rd = true;
        else { in.wr = true; in.wd = wval(in.ra); }
    }
    else in.ra = int(rnd() & 15);
    return in;
}

// savestate
struct SS { u32 w[NW]; };
static int SSW = 0;
static SS get() { SS s; for (int i = 0; i < NW; ++i) s.w[i] = d->ss_dout[i]; return s; }
static void load(const SS& s) {
    for (int i = 0; i < NW; ++i) d->ss_din[i] = s.w[i];
    d->ld = 1; d->rd = 0; d->wr = 0; d->c1 = 0; d->cnt_rise = 0; d->flg_fall = 0;
    (void)(2 + int(rnd() % 14));    // rdat_nx on the load edge does not count (the next tick has cen=0)
    d->eval();
    clk_edge();
    d->ld = 0;
    d->rd = 0; d->eval();
    for (int i = 0; i < NW; ++i) d->ss_din[i] = rnd();
    d->eval();
}
static void mask(SS& s) {
    for (int b = SSW; b < 32 * NW; ++b) s.w[b / 32] &= ~(1u << (b % 32));
}
static bool same(const SS& a, const SS& b) { return std::memcmp(&a, &b, sizeof a) == 0; }

int main(int argc, char** argv) {
    const long N = argc > 1 ? std::atol(argv[1]) : 2000000;
    d = new Vrm4526_tb;
    d->clk = 0; d->rst = 1; d->ld = 0; d->eval();
    clk_edge(); clk_edge();
    d->rst = 0; d->eval();
    m.reset();
    push(0xA, 0x59); push(0x9, 0x59); push(0x8, 0x09);       // hour 0 from reset: carry 0 -> 1
    SSW = int(d->ss_width);
    std::printf("rm4526: chain %d bits, %ld cycles\n", SSW, N);
    if (SSW > 32 * NW) { std::printf("FAIL: chain wider than the bench\n"); return 1; }
    // C1: every chain bit reads back
    {
        const int f0 = fail;
        const SS s0 = get();
        for (int b = 0; b < SSW && fail < MAXMSG; ++b)
            for (int v = 0; v < 2; ++v) {
                SS z;
                for (int i = 0; i < NW; ++i) z.w[i] = v ? ~0u : 0u;
                if (v) z.w[b / 32] &= ~(1u << (b % 32)); else z.w[b / 32] |= 1u << (b % 32);
                mask(z);
                load(z);
                if (!same(get(), z)) { if (++fail < MAXMSG) std::printf("FAIL C: bit %d at %d does not read back\n", b, v ? 0 : 1); }
            }
        load(s0);
        std::printf("C  savestate: %d bits, each at 0 and at 1: %s\n", SSW, fail == f0 ? "PASS" : "FAIL");
    }
    // R, S, C2, D
    const int f0 = fail;
    long nss = 0, nrst = 0;
    for (long k = 0; k < N && fail < MAXMSG; ++k) {
        if ((k % 50000) == 0) c1rate = 1 + int(rnd() % 4);
        u8 p1, p2;
        const Core::In in = gen(p1, p2);
        if (!edge(in, p1, p2, "R")) break;
        if ((rnd() % 997) == 0) {               // save, corrupt, restore
            const SS s = get();
            SS r; for (int i = 0; i < NW; ++i) r.w[i] = rnd(); mask(r);
            load(r);
            if (!same(get(), r)) { if (++fail < MAXMSG) std::printf("FAIL C: random savestate differs from readback\n"); }
            load(s);
            if (!same(get(), s)) { if (++fail < MAXMSG) std::printf("FAIL C: restored state differs\n"); }
            ++nss;
        }
        if ((rnd() % 150001) == 0) {            // reset midway
            const int rx = 2 + int(rnd() % 14);
            d->rst = 1; d->ra_nx = rx; d->eval();
            const u8 nx = d->rdat_nx;
            clk_edge(); d->rst = 0; d->eval();
            m.reset(); seq.clear(); ++nrst;
            if (nx != m.rdval(rx, 0, 0)) { if (++fail < MAXMSG) std::printf("FAIL D: read after the reset edge, register %X: %02X, expected %02X\n", rx, nx, m.rdval(rx, 0, 0)); }
            push(0xA, 0x59); push(0x9, 0x59); push(0x8, 0x09);   // hour 0: carry 0 -> 1
        }
    }
    std::printf("R  registers and sequences: savestates mid-run %ld, reset %ld: %s\n", nss, nrst, fail == f0 ? "PASS" : "FAIL");
    const Core::Cov& c = m.cov;
    std::printf("coverage: underflow one-shot %ld, continuous %ld, B from modes %ld %ld %ld %ld, toggle %ld, pulses closed by C1 %ld, CNT source %ld\n",
                c.uf_os, c.uf_cont, c.ufb_mode[0], c.ufb_mode[1], c.ufb_mode[2], c.ufb_mode[3], c.tgl, c.pulse_c1, c.cnt_src);
    std::printf("           TOD: carries s %ld, m %ld, 11->12 %ld, 12->1 %ld, 0->1 %ld, alarms %ld, latch %ld/%ld\n",
                c.carry_s, c.carry_m, c.h11, c.h12, c.h0, c.alarm, c.latch, c.unlatch);
    std::printf("           SDR: output bytes %ld, gapless %ld, input %ld, SPMODE changes on the fly %ld\n",
                c.sdr_out, c.sdr_gapless, c.sdr_in, c.spmode_abort);
    std::printf("           ICR: events on read %ld, mask +%ld -%ld; LOAD %ld, high byte while stopped %ld, START from stopped %ld\n",
                c.icr_keep, c.mask_set, c.mask_clr, c.load, c.hi_stopped, c.start_tgl);
    std::printf("           post-edge reads checked (edges without access) %ld\n", nxchk);
    const bool cov = c.uf_os && c.uf_cont && c.ufb_mode[0] && c.ufb_mode[1] && c.ufb_mode[2] && c.ufb_mode[3] && c.tgl &&
                     c.pulse_c1 && c.cnt_src && c.carry_s && c.carry_m && c.h11 && c.h12 && c.h0 && c.alarm && c.latch &&
                     c.unlatch && c.sdr_out && c.sdr_gapless && c.sdr_in && c.spmode_abort && c.icr_keep && c.mask_set &&
                     c.mask_clr && c.load && c.hi_stopped && c.start_tgl && nss && nrst && nxchk;
    if (!cov) { ++fail; std::printf("FAIL insufficient coverage\n"); }
    std::printf(fail ? "FAIL (%d errors)\n" : "ALL PASS\n", fail);
    delete d;
    return fail ? 1 : 0;
}
