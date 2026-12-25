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

// Bench of the 4510 UART (rm4511) against the model of docs/05-65ce02-4510.md §9 (sim/m4510.h).
// On every edge: combinational read (presented register), TXD, PRC2, irq/nmi compared, then the step.
// Receive line in stretches: TXD looped back to RXD (valid characters, also synchronous with PRC2
// looped back), or noise (parity and framing errors, false starts), or RXD held at 1 (IDLE).
//   R  biased random registers (URCR, small divisor, DREG, URSR with ENDT and IDLE, URIEN, reads)
//   C  savestate: every bit reads back; save, corrupt, restore midway
//   D  reset midway
// Usage: Vrm4511_tb [cycles]. Exit 0 = PASS.
#include "Vrm4511_tb.h"
#include "verilated.h"
#include "m4510.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>

double sc_time_stamp() { return 0; }
using namespace m4510;

static uint64_t rs = 0x4511BEEF1234ULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }

static int fail = 0;
static const int MAXMSG = 40;
static int NW = 4;                 // chain words (from the real width)
static Vrm4511_tb* d;
static Uart m;
static long cyc = 0;
static long nxchk = 0;           // rdat_nx checks (edges without access)

static void clk_edge() { d->clk = 1; d->eval(); d->clk = 0; d->eval(); }

static bool cmp_out(const char* what) {
    const char* k = nullptr;
    if (d->txd != m.txd) k = "TXD";
    else if (d->pc2o != m.pc2o) k = "PRC2";
    else if (d->pc2_ovr != m.pc2_ovr()) k = "PRC2 output";
    else if (d->irq != m.irq()) k = "irq";
    else if (d->nmi != m.nmi()) k = "nmi";
    if (!k) return true;
    if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: %s\n", what, cyc, k);
    return false;
}

static bool edge(const Uart::In& in, const char* what) {
    d->rst = 0; d->ld = 0;
    d->bcen = in.bcen; d->rxd_lv = in.rxd; d->pc2_rise = in.pc2_rise;
    d->rd = in.rd; d->wr = in.wr; d->ra = in.ra & 7; d->wd = in.wd;
    const int rx = int(rnd() & 7);
    d->ra_nx = rx;
    d->eval();
    bool ok = true;
    const u8 ex = m.rdval(in.ra);
    if (d->rdat != ex) {
        ok = false;
        if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: read of register %d: %02X, expected %02X\n", what, cyc, in.ra & 7, d->rdat, ex);
    }
    const u8 nx = d->rdat_nx;
    clk_edge();
    m.step(in);
    ++cyc;
    // only on edges without a CPU access, like the edge before the cycle close
    if (!in.rd && !in.wr) ++nxchk;
    if (!in.rd && !in.wr && nx != m.rdval(rx)) {
        ok = false;
        if (++fail < MAXMSG) std::printf("FAIL %s: cycle %ld: read of register %d after the edge: %02X, expected %02X\n", what, cyc, rx, nx, m.rdval(rx));
    }
    return cmp_out(what) && ok;
}

// line and generator, in phases: at the start of a phase URCR, divisor and URIEN are written;
// within the phase DREG with pauses (TDONE), DREG reads at variable rate (OVR), URSR with ENDT,
// IDLE and rare URCR
static int mode = 0;            // 0 TXD to RXD, 1 noise, 2 RXD at 1
static bool noise = true, pc2line = true, pc2smp = true;
static int brate = 2, rdrate = 4, wrgap = 2;
struct Wq { int ra; u8 wd; };
static Wq setup[4];
static int nsetup = 0;

static void phase() {
    mode = int(rnd() % 8); mode = mode < 4 ? 0 : mode < 7 ? 1 : 2;
    brate = 1 + int(rnd() % 3);
    rdrate = 1 + int(rnd() % 12);
    wrgap = 1 << (rnd() % 8);                                                         // pauses between chars
    u8 v = u8(0xC0 | (rnd() & 0x0F));                                                // XMITR EN, RCVER EN, CH, parity
    const u32 um = rnd() % 10;
    v = u8(v | (um < 6 ? 0x00 : um < 8 ? 0x10 : 0x20));
    if ((rnd() % 10) == 0) v &= u8(~0x80);
    if ((rnd() % 10) == 0) v &= u8(~0x40);
    nsetup = 0;
    setup[nsetup++] = {2, v};
    setup[nsetup++] = {3, u8(rnd() % 3)};
    setup[nsetup++] = {4, 0};
    setup[nsetup++] = {5, rnd8()};
}

static Uart::In gen() {
    Uart::In in{};
    in.bcen = (rnd() % brate) == 0;
    bool rx;
    if (mode == 0) rx = m.txd;
    else if (mode == 1) { if ((rnd() % 6) == 0) noise = !noise; rx = noise; }
    else rx = true;
    in.rxd = rx;
    // PRC2: looped back in synchronous transmission, otherwise random; rising edge at bcen
    if (m.pc2_ovr()) pc2line = m.pc2o;
    else if ((rnd() % 5) == 0) pc2line = !pc2line;
    in.pc2_rise = in.bcen && pc2line && !pc2smp;
    if (in.bcen) pc2smp = pc2line;
    // accesses
    if (nsetup > 0) {
        const Wq w = setup[--nsetup];
        in.wr = true; in.ra = w.ra; in.wd = w.wd;
    }
    else if ((rnd() % 6) == 0) {
        const u32 r = rnd() % 1000;
        if (r < 400) { if ((rnd() % rdrate) == 0) { in.rd = true; in.ra = 0; } }          // DREG: clears flags
        else if (r < 650) { if (m.tempty() && (rnd() % wrgap) == 0) { in.wr = true; in.ra = 0; in.wd = rnd8(); } }
        else if (r < 850) { in.rd = true; in.ra = int(rnd() % 8); }
        else if (r < 900) { in.wr = true; in.ra = 1; in.wd = u8((rnd() & 1) ? 0x20 : 0x00); }          // ENDT
        else if (r < 905) { in.wr = true; in.ra = 1; in.wd = 0x10; }                                    // IDLE
        else if (r < 907) { in.wr = true; in.ra = 2; in.wd = u8(m.urcr ^ ((rnd() & 1) ? 0x10 : 0x20)); } // mode change
        else if (r < 950) { in.wr = true; in.ra = 5; in.wd = rnd8(); }
        else { in.wr = (rnd() & 1); in.rd = !in.wr; in.ra = 6 + int(rnd() % 2); in.wd = rnd8(); }
    }
    return in;
}

struct SS { u32 w[8]; };
static int SSW = 0;
static SS get() { SS s{}; for (int i = 0; i < NW; ++i) s.w[i] = d->ss_dout[i]; return s; }
static void mask(SS& s) { for (int b = SSW; b < 32 * NW; ++b) s.w[b / 32] &= ~(1u << (b % 32)); }
static void load(const SS& s) {
    for (int i = 0; i < NW; ++i) d->ss_din[i] = s.w[i];
    d->ld = 1; d->rd = 0; d->wr = 0; d->bcen = 0; d->pc2_rise = 0;
    (void)rnd();                    // rdat_nx on the load edge does not count (the next tick has cen=0)
    d->eval();
    clk_edge();
    d->ld = 0;
    d->rd = 0; d->eval();
    for (int i = 0; i < NW; ++i) d->ss_din[i] = rnd();
    d->eval();
}
static bool same(const SS& a, const SS& b) { return std::memcmp(a.w, b.w, sizeof(u32) * NW) == 0; }

int main(int argc, char** argv) {
    const long N = argc > 1 ? std::atol(argv[1]) : 2000000;
    d = new Vrm4511_tb;
    d->clk = 0; d->rst = 1; d->ld = 0; d->eval();
    clk_edge(); clk_edge();
    d->rst = 0; d->eval();
    m.reset();
    SSW = int(d->ss_width);
    std::printf("rm4511: chain %d bits, %ld cycles\n", SSW, N);
    NW = (SSW + 31) / 32;
    if (NW > 8) { std::printf("FAIL: chain wider than the bench\n"); return 1; }
    {
        const int f0 = fail;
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
        std::printf("C  savestate: %d bits, each at 0 and at 1: %s\n", SSW, fail == f0 ? "PASS" : "FAIL");
    }
    const int f0 = fail;
    long nss = 0, nrst = 0;
    for (long k = 0; k < N && fail < MAXMSG; ++k) {
        if ((k % 20000) == 0) phase();
        const Uart::In in = gen();
        if (!edge(in, "R")) break;
        if ((rnd() % 1009) == 0) {
            const SS s = get();
            SS r{}; for (int i = 0; i < NW; ++i) r.w[i] = rnd(); mask(r);
            load(r);
            if (!same(get(), r)) { if (++fail < MAXMSG) std::printf("FAIL C: random savestate differs from readback\n"); }
            load(s);
            if (!same(get(), s)) { if (++fail < MAXMSG) std::printf("FAIL C: restored state differs\n"); }
            ++nss;
        }
        if ((rnd() % 200003) == 0) {
            const int rx = int(rnd() & 7);
            d->rst = 1; d->ra_nx = rx; d->eval();
            const u8 nx = d->rdat_nx;
            clk_edge(); d->rst = 0; d->eval(); m.reset(); ++nrst;
            if (nx != m.rdval(rx)) { if (++fail < MAXMSG) std::printf("FAIL D: read after the reset edge, register %d: %02X, expected %02X\n", rx, nx, m.rdval(rx)); }
        }
    }
    std::printf("R  registers and line: savestates mid-run %ld, reset %ld: %s\n", nss, nrst, fail == f0 ? "PASS" : "FAIL");
    const Uart::Cov& c = m.cov;
    std::printf("coverage: async TX 8/7/6/5 bit %ld %ld %ld %ld, with parity %ld, sync %ld, gapless %ld, TDONE %ld, XMITR EN off with data %ld\n",
                c.tx_async[0], c.tx_async[1], c.tx_async[2], c.tx_async[3], c.tx_par, c.tx_sync, c.tx_gapless, c.tdone, c.xmit_off_pending);
    std::printf("           RX: good %ld, sync %ld, parity %ld, framing %ld, OVR %ld, false starts %ld, IDLE ended %ld, mode changes on the fly %ld, events on read %ld\n",
                c.rx_ok, c.rx_sync, c.perr, c.ferr, c.ovr, c.false_start, c.idle_done, c.rx_mode_abort, c.read_keep);
    std::printf("           post-edge reads checked (edges without access) %ld\n", nxchk);
    const bool cov = c.tx_async[0] && c.tx_async[1] && c.tx_async[2] && c.tx_async[3] && c.tx_par && c.tx_sync && c.tx_gapless &&
                     c.tdone && c.xmit_off_pending && c.rx_ok && c.rx_sync && c.perr && c.ferr && c.ovr && c.false_start &&
                     c.idle_done && c.rx_mode_abort && c.read_keep && nss && nrst && nxchk;
    if (!cov) { ++fail; std::printf("FAIL insufficient coverage\n"); }
    std::printf(fail ? "FAIL (%d errors)\n" : "ALL PASS\n", fail);
    delete d;
    return fail ? 1 : 0;
}
