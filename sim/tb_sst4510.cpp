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

// tb_sst4510 -- rm4510 savestate gate. Instance A runs random code (random 1 MB memory, the internal registers at
// D000-D3FF reached by the code) with random external inputs; at a random tick ss_dout is captured; instance B (in a
// completely different state) loads it; then A and B run together for 400 ticks with the same inputs: bus, peripheral
// outputs and ss_dout must be equal. Negative check: one flipped bit of the image must cause a divergence (in at least
// half of the cases). cen on even ticks only; the load happens on an even tick with cen = 0 and the following (odd)
// tick has no cen. bcen on every tick, except on the load tick (held for both, so A stays at the captured state).
// Built with reduced dividers (-GPOR_TICKS=0 -GRESTORE_TICKS=40 -GC1_DIV=7 -GTOD_DIV60=20 -GTOD_DIV50=13).
// Usage: tb_sst4510 [NB]   NB = number of meaningful state bits in ss_dout (the flipped bit is chosen among them);
//   missing, 0 or larger than ss_dout: the whole ss_dout width.
// Output: one summary line, then a final line PASS or FAIL.
#include "Vrm4510.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
double sc_time_stamp() { return 0; }
struct In { int pa, pb, pd, pe, pc2, l46, l57, cna, spa, cnb, spb, fla, flb, rxd, rst; };
struct M { Vrm4510 *t; std::vector<uint8_t> mem; };
static void drive(M &m, const In &x, bool cen, bool rst, bool ld, const void *din, size_t W, bool bc = true) {
    Vrm4510 *d = m.t;
    d->clk = 0; d->cen = cen && !ld; d->bcen = bc; d->rst = rst; d->ss_load = ld; d->aec = 1; d->dma_n = 1; d->irq_n = 1; d->nmi_n = 1;
    if (ld) memcpy((void *)&d->ss_din, din, W);
    d->eval();
    d->pa_in = ((d->pa_dir & d->pa_out) | (~d->pa_dir & x.pa)) & 255;
    d->pb_in = ((d->pb_dir & d->pb_out) | (~d->pb_dir & x.pb)) & 255;
    d->pd_in = ((d->pd_dir & d->pd_out) | (~d->pd_dir & x.pd)) & 255;
    d->pe_in = ((d->pe_dir & d->pe_out) | (~d->pe_dir & x.pe)) & 3;
    d->pc2_in = d->pc2_dir ? d->pc2_out : x.pc2;
    d->prc46_in = d->prc46_drv ? 0 : x.l46; d->prc57_in = d->prc57_drv ? 0 : x.l57;
    d->cnta_in = (d->cnta_oe && !d->cnta_out) ? 0 : x.cna; d->spa_in = (d->spa_oe && !d->spa_out) ? 0 : x.spa;
    d->cntb_in = (d->cntb_oe && !d->cntb_out) ? 0 : x.cnb; d->spb_in = (d->spb_oe && !d->spb_out) ? 0 : x.spb;
    d->flaga_n_in = (d->flaga_oe && !d->flaga_out) ? 0 : x.fla; d->flagb_n_in = x.flb; d->rxd = x.rxd; d->restr_n = x.rst;
    d->eval();
    int a = (d->addr & 0xFFFF), ah = d->addr_hi & 15;
    d->io_n = (d->map_n && ah == 0 && (a & 0xFC00) == 0xD000) ? 0 : 1; d->eval();
    uint32_t pa = ((uint32_t)ah << 16) | a;
    d->data_in = m.mem[pa]; d->eval();
    if (cen && !ld && !rst && !d->rw && !d->ireg) m.mem[pa] = d->data_out;
    d->clk = 1; d->eval();
}
static bool same(Vrm4510 *a, Vrm4510 *b, size_t W) {
    return a->addr == b->addr && a->addr_hi == b->addr_hi && a->rw == b->rw && a->sync == b->sync && a->map_n == b->map_n &&
           (a->rw || a->data_out == b->data_out) && a->ireg == b->ireg && a->pa_out == b->pa_out && a->pa_dir == b->pa_dir &&
           a->pb_out == b->pb_out && a->pb_dir == b->pb_dir && a->pd_out == b->pd_out && a->pd_dir == b->pd_dir &&
           a->pe_out == b->pe_out && a->pe_dir == b->pe_dir && a->pc2_out == b->pc2_out && a->pc2_dir == b->pc2_dir &&
           a->prc3_drv == b->prc3_drv && a->prc46_drv == b->prc46_drv && a->prc57_drv == b->prc57_drv && a->pc_n == b->pc_n &&
           a->cnta_out == b->cnta_out && a->cnta_oe == b->cnta_oe && a->spa_out == b->spa_out && a->spa_oe == b->spa_oe &&
           a->cntb_out == b->cntb_out && a->cntb_oe == b->cntb_oe && a->spb_out == b->spb_out && a->spb_oe == b->spb_oe &&
           a->flaga_out == b->flaga_out && a->flaga_oe == b->flaga_oe && a->fs_dmode == b->fs_dmode && a->fs_dir == b->fs_dir &&
           a->txd == b->txd && a->irq_drv_n == b->irq_drv_n && a->nmi_drv_n == b->nmi_drv_n &&
           !memcmp((const void *)&a->ss_dout, (const void *)&b->ss_dout, W);
}
static void rin(In &x) {
    if (rand() % 300 == 0) x.pa = rand() & 255; if (rand() % 300 == 0) x.pb = rand() & 255; if (rand() % 300 == 0) x.pd = rand() & 255;
    if (rand() % 500 == 0) x.pe = rand() & 3; if (rand() % 200 == 0) x.pc2 ^= 1; if (rand() % 300 == 0) x.l46 ^= 1; if (rand() % 300 == 0) x.l57 ^= 1;
    if (rand() % 60 == 0) x.cna ^= 1; if (rand() % 60 == 0) x.cnb ^= 1; if (rand() % 90 == 0) x.spa ^= 1; if (rand() % 90 == 0) x.spb ^= 1;
    if (rand() % 400 == 0) x.fla ^= 1; if (rand() % 400 == 0) x.flb ^= 1; if (rand() % 150 == 0) x.rxd ^= 1; if (rand() % 3000 == 0) x.rst ^= 1;
}
int main(int c, char **v) {
    Verilated::commandArgs(c, v);
    int NB = c > 1 ? atoi(v[1]) : 0;
    static M a, b; a.t = new Vrm4510; b.t = new Vrm4510; a.mem.resize(1 << 20); b.mem.resize(1 << 20);
    size_t W = sizeof a.t->ss_dout; if (NB <= 0 || NB > (int)(W * 8)) NB = (int)(W * 8);
    srand(4510); long tests = 0, bad = 0, neg = 0, negseen = 0;
    std::vector<uint8_t> img(W);
    for (int seed = 0; seed < 200; seed++) {
        for (size_t i = 0; i < a.mem.size(); i++) {
            int r = rand() & 255;
            if ((i & 15) == 3 && (rand() & 3) == 0) r = 0xD0 | (rand() & 3);       // many absolute addresses pointing to D000-D3FF
            a.mem[i] = r;
        }
        a.mem[0xFFFC] = 0x00; a.mem[0xFFFD] = 0x80; b.mem = a.mem;
        In xa = {255, 255, 255, 3, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, xb = xa;
        for (int k = 0; k < 8; k++) { drive(a, xa, true, true, false, 0, W); drive(b, xb, true, true, false, 0, W); }
        long k = 0;
        int warm = 2 * (20 + rand() % 4000);
        for (; k < warm; k++) { rin(xa); drive(a, xa, k % 2 == 0, false, false, 0, W); }
        int wb = 2 * (7 + rand() % 600);
        for (long j = 0; j < wb; j++) { rin(xb); drive(b, xb, j % 2 == 0, false, false, 0, W); }
        memcpy(img.data(), (const void *)&a.t->ss_dout, W); b.mem = a.mem; xb = xa;
        bool corrupt = (seed % 4 == 3); if (corrupt) { int bt = rand() % NB; img[bt / 8] ^= 1 << (bt % 8); neg++; }
        // k is even: B loads on this tick (cen = 0), A does a tick without cen; then an odd tick without cen
        drive(b, xb, false, false, true, img.data(), W, false); drive(a, xa, false, false, false, 0, W, false); k++;   // held tick for A (neither cen nor bcen)
        bool diff = !same(a.t, b.t, W);
        for (int j = 0; j < 400 && !diff; j++, k++) {
            rin(xa); xb = xa;
            drive(a, xa, k % 2 == 0, false, false, 0, W); drive(b, xb, k % 2 == 0, false, false, 0, W);
            if (!same(a.t, b.t, W)) diff = true;
        }
        if (corrupt) { if (diff) negseen++; } else { tests++; if (diff) bad++; }
    }
    printf("state bits: %d (ss_dout bytes %zu); restores %ld, mismatched %ld; corrupted images %ld, divergences seen %ld\n%s\n",
           NB, W, tests, bad, neg, negseen, (bad || negseen < neg / 2) ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
