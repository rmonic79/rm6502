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

// tb_4510 -- rm4510 trace generator: runs the test programs of an input file and writes a per-tick trace, which an
// external model checker compares with its model (this program gives no verdict). Built with reduced dividers
// (-GPOR_TICKS=0 -GRESTORE_TICKS=40 -GC1_DIV=7 -GTOD_DIV60=20 -GTOD_DIV50=13).
// clk tick k: bcen = (k % 2 == 0), cen = (k % 4 == 0). External memory 64 KB (the programs do not use MAP: physical =
// logical). io_n combinational: 0 when MAP/ is high, A19-A16 = 0 and the address is in D000-D3FF. External inputs:
// random values that change rarely (seeded per test); open-drain lines resolved with the chip's drive; push-pull
// ports: pin = output when the direction bit is 1, otherwise the external value. RXD: depending on the test mode,
// equal to TXD, slow random, or mixed.
// Input: u32 test count; per test u32 seed, u8 mode, 65536 bytes of memory.
// Trace: per test u32 tick count, then 20 bytes per tick (layout: the b[] packing below): inputs seen by the chip,
// CPU bus, chip outputs before the edge (= state after the previous edge).
// Usage: tb_4510 <programs.bin> <trace.bin> <ticks>
// Output: the trace file and one line "tests N"; PASS/FAIL is given by the model checker on the trace.
#include "Vrm4510.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
double sc_time_stamp() { return 0; }
static uint64_t rs;
static uint32_t rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return (uint32_t)rs; }
int main(int c, char **v) {
    if (c < 4) { printf("usage: tb_4510 <programs.bin> <trace.bin> <ticks>\n"); return 2; }
    Verilated::commandArgs(c, v);
    FILE *fp = fopen(v[1], "rb"), *fo = fopen(v[2], "wb"); long NCLK = atol(v[3]);
    if (!fp || !fo) { printf("cannot open file\n"); return 2; }
    uint32_t nt; if (fread(&nt, 4, 1, fp) != 1) return 3;
    std::vector<uint8_t> mem(65536);
    for (uint32_t t = 0; t < nt; t++) {
        uint32_t seed; uint8_t mode;
        if (fread(&seed, 4, 1, fp) != 1 || fread(&mode, 1, 1, fp) != 1 || fread(mem.data(), 1, 65536, fp) != 65536) return 3;
        rs = 0x9E3779B97F4A7C15ull ^ seed; if (!rs) rs = 1;
        Vrm4510 *d = new Vrm4510;
        // external inputs
        int pa = 0xFF, pb = 0xFF, pdx = 0xFF, pe = 3, pc2 = 1, l46 = 1, l57 = 1, cna = 1, spa = 1, cnb = 1, spb = 1, fla = 1, flb = 1, rxr = 1, rst = 1;
        d->clk = 0; d->rst = 1; d->cen = 0; d->bcen = 0; d->ss_load = 0; d->aec = 1; d->dma_n = 1; d->irq_n = 1; d->nmi_n = 1;
        for (int i = 0; i < 8; i++) { d->cen = 1; d->bcen = 1; d->clk = 0; d->eval(); d->clk = 1; d->eval(); }
        d->rst = 0;
        uint32_t ncl = (uint32_t)NCLK; fwrite(&ncl, 4, 1, fo);
        for (long k = 0; k < NCLK; k++) {
            int bcen = (k % 2 == 0), cen = (k % 4 == 0);
            // rare changes of the external inputs
            uint32_t r = rnd();
            if ((r & 1023) < 3) pa = rnd() & 255;
            if ((r >> 10 & 1023) < 3) pb = rnd() & 255;
            if ((r >> 20 & 1023) < 3) pdx = rnd() & 255;
            uint32_t q = rnd();
            if ((q & 1023) < 2) pe = rnd() & 3;
            if ((q >> 10 & 1023) < 4) pc2 ^= 1;
            if ((q >> 20 & 1023) < 3) l46 ^= 1;
            uint32_t w = rnd();
            if ((w & 1023) < 3) l57 ^= 1;
            if ((w >> 10 & 255) < 3) cna ^= 1;
            if ((w >> 18 & 255) < 3) cnb ^= 1;
            uint32_t x = rnd();
            if ((x & 255) < 2) spa ^= 1;
            if ((x >> 8 & 255) < 2) spb ^= 1;
            if ((x >> 16 & 1023) < 2) fla ^= 1;
            if ((x >> 26 & 63) < 1 && (rnd() & 3) == 0) flb ^= 1;
            uint32_t y = rnd();
            if ((y & 2047) < 3) rxr ^= 1;
            if ((y >> 11 & 8191) < 1) rst ^= 1;
            d->clk = 0; d->cen = cen; d->bcen = bcen; d->eval();
            // lines resolved from the current outputs (state after the previous edge)
            int pa_in = ((d->pa_dir & d->pa_out) | (~d->pa_dir & pa)) & 255;
            int pb_in = ((d->pb_dir & d->pb_out) | (~d->pb_dir & pb)) & 255;
            int pd_in = ((d->pd_dir & d->pd_out) | (~d->pd_dir & pdx)) & 255;
            int pe_in = ((d->pe_dir & d->pe_out) | (~d->pe_dir & pe)) & 3;
            int pc2_in = d->pc2_dir ? d->pc2_out : pc2;
            int p46 = d->prc46_drv ? 0 : l46, p57 = d->prc57_drv ? 0 : l57;
            int cnta = (d->cnta_oe && !d->cnta_out) ? 0 : cna, spai = (d->spa_oe && !d->spa_out) ? 0 : spa;
            int cntb = (d->cntb_oe && !d->cntb_out) ? 0 : cnb, spbi = (d->spb_oe && !d->spb_out) ? 0 : spb;
            int flai = (d->flaga_oe && !d->flaga_out) ? 0 : fla;
            int rxd = mode == 0 ? d->txd : mode == 1 ? rxr : ((k / 50000) & 1 ? d->txd : rxr);
            d->pa_in = pa_in; d->pb_in = pb_in; d->pd_in = pd_in; d->pe_in = pe_in; d->pc2_in = pc2_in; d->prc46_in = p46; d->prc57_in = p57;
            d->cnta_in = cnta; d->spa_in = spai; d->cntb_in = cntb; d->spb_in = spbi; d->flaga_n_in = flai; d->flagb_n_in = flb; d->rxd = rxd;
            d->restr_n = rst;
            d->eval();
            int addr = d->addr & 0xFFFF, ah = d->addr_hi & 15, mapn = d->map_n;
            d->io_n = (mapn && ah == 0 && (addr & 0xFC00) == 0xD000) ? 0 : 1;
            d->eval();
            d->data_in = mem[addr]; d->eval();
            uint8_t b[20] = {0};
            b[0] = cen | bcen << 1 | rst << 2 | pc2_in << 3 | p46 << 4 | p57 << 5 | rxd << 6 | (d->ireg & 1) << 7;
            b[1] = cnta | spai << 1 | cntb << 2 | spbi << 3 | flai << 4 | flb << 5 | pe_in << 6;
            b[2] = pa_in; b[3] = pb_in; b[4] = pd_in; b[5] = addr & 255; b[6] = addr >> 8;
            b[7] = ah | (d->rw & 1) << 4 | (d->sync & 1) << 5 | (mapn & 1) << 6; b[8] = d->data_out;
            b[9] = d->pa_out; b[10] = d->pa_dir; b[11] = d->pb_out; b[12] = d->pb_dir; b[13] = d->pd_out; b[14] = d->pd_dir;
            b[15] = (d->pe_out & 3) | (d->pe_dir & 3) << 2 | (d->pc2_out & 1) << 4 | (d->pc2_dir & 1) << 5 | (d->prc3_drv & 1) << 6 | (d->prc46_drv & 1) << 7;
            b[16] = (d->prc57_drv & 1) | (d->pc_n & 1) << 1 | (d->cnta_out & 1) << 2 | (d->cnta_oe & 1) << 3 | (d->spa_out & 1) << 4 | (d->spa_oe & 1) << 5 |
                    (d->cntb_out & 1) << 6 | (d->cntb_oe & 1) << 7;
            b[17] = (d->spb_out & 1) | (d->spb_oe & 1) << 1 | (d->flaga_out & 1) << 2 | (d->flaga_oe & 1) << 3 | (d->fs_dmode & 1) << 4 |
                    (d->fs_dir & 1) << 5 | (d->txd & 1) << 6 | (d->irq_drv_n & 1) << 7;
            b[18] = d->nmi_drv_n & 1; b[19] = mem[addr];
            fwrite(b, 1, 20, fo);
            if (cen && !d->rw && !d->ireg) mem[addr] = d->data_out;
            d->clk = 1; d->eval();
        }
        delete d;
    }
    fclose(fp); fclose(fo); printf("tests %u\n", nt);
    return 0;
}
