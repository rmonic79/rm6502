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

// tb_sstce02 -- 65CE02 savestate gate (rm6502, CE02=1; also used for the 4510 CPU side with MAP=1). Instance A runs
// random code (random 64 KB memory) with random IRQ/NMI/RDY/S.O.; at a random cycle ss_dout is captured; instance B
// (in a completely different state) loads it with cen=0; then A and B run together for 200 cycles with the same
// inputs: address, rw, sync, written data and ss_dout must be equal. Half of the runs switch to a 16-bit SP (CLE at
// reset). Negative check: one flipped bit of the image must cause a divergence (in at least half of the cases).
// Usage: tb_sstce02 [NB]   NB = number of meaningful state bits in ss_dout (the flipped bit is chosen among them);
//   missing, 0 or larger than ss_dout: the whole ss_dout width.
// Output: one summary line, then a final line PASS or FAIL.
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
double sc_time_stamp() { return 0; }
struct M { Vrm6502 *t; std::vector<uint8_t> mem; };
static void step(M &m, bool rst, bool ld, const void *din, size_t W) {
    m.t->clk = 0; m.t->cen = !ld; m.t->rst = rst; m.t->ss_load = ld;
    if (ld) memcpy((void *)&m.t->ss_din, din, W);
    m.t->eval();
    uint32_t a = m.t->addr & 0xFFFF;
    m.t->data_in = m.mem[a]; m.t->eval();
    if (!rst && !ld && !m.t->rw) m.mem[a] = m.t->data_out;
    m.t->clk = 1; m.t->eval();
}
static void inp(Vrm6502 *t, int irq, int nmi, int rdy, int so) { t->irq_n = irq; t->nmi_n = nmi; t->rdy = rdy; t->so_n = so; t->abort_n = 1; t->irq1_n = 1; t->tiq_n = 1; }
int main(int c, char **v) {
    Verilated::commandArgs(c, v);
    int NB = c > 1 ? atoi(v[1]) : 0;
    static M a, b; a.t = new Vrm6502; b.t = new Vrm6502; a.mem.resize(1 << 16); b.mem.resize(1 << 16);
    size_t W = sizeof a.t->ss_dout; if (NB <= 0 || NB > (int)(W * 8)) NB = (int)(W * 8);
    srand(6502); long tests = 0, bad = 0, neg = 0, negseen = 0;
    for (int seed = 0; seed < 400; seed++) {
        for (size_t i = 0; i < a.mem.size(); i++) a.mem[i] = rand() & 255;
        a.mem[0xFFFC] = 0x00; a.mem[0xFFFD] = 0x80; a.mem[0x8000] = (seed & 1) ? 0x02 : 0xEA;   // CLE: 16-bit SP in half of the runs
        b.mem = a.mem;
        for (int k = 0; k < 10; k++) { inp(a.t, 1, 1, 1, 1); inp(b.t, 1, 1, 1, 1); step(a, 1, 0, 0, W); step(b, 1, 0, 0, W); }
        int warm = 20 + rand() % 2000;
        for (int k = 0; k < warm; k++) { inp(a.t, (rand() % 40) != 0, (rand() % 150) != 0, (rand() % 25) != 0, (rand() % 60) != 0); step(a, 0, 0, 0, W); }
        int wb = 7 + rand() % 300; for (int k = 0; k < wb; k++) { inp(b.t, 1, 1, 1, 1); step(b, 0, 0, 0, W); }
        uint8_t img[1024]; memcpy(img, (const void *)&a.t->ss_dout, W); b.mem = a.mem;
        bool corrupt = (seed % 4 == 3); if (corrupt) { int bt = rand() % NB; img[bt / 8] ^= 1 << (bt % 8); neg++; }
        inp(b.t, a.t->irq_n, a.t->nmi_n, a.t->rdy, a.t->so_n);
        step(b, 0, 1, img, W);
        bool diff = memcmp((const void *)&b.t->ss_dout, (const void *)&a.t->ss_dout, W) != 0;
        for (int k = 0; k < 200 && !diff; k++) {
            int i1 = (rand() % 9) != 0, n1 = (rand() % 15) != 0, r1 = (rand() % 9) != 0, s1 = (rand() % 30) != 0;
            inp(a.t, i1, n1, r1, s1); inp(b.t, i1, n1, r1, s1);
            step(a, 0, 0, 0, W); step(b, 0, 0, 0, W);
            if (a.t->addr != b.t->addr || a.t->rw != b.t->rw || a.t->sync != b.t->sync ||
                (!a.t->rw && a.t->data_out != b.t->data_out) || memcmp((const void *)&a.t->ss_dout, (const void *)&b.t->ss_dout, W)) diff = true;
        }
        if (corrupt) { if (diff) negseen++; } else { tests++; if (diff) bad++; }
    }
    printf("state bits: %d (ss_dout bytes %zu); restores %ld, mismatched %ld; corrupted images %ld, divergences seen %ld\n%s\n",
           NB, W, tests, bad, neg, negseen, (bad || negseen < neg / 2) ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
