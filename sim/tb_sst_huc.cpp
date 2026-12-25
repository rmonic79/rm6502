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

// tb_sst_huc -- rm6280 savestate gate. Instance A runs random code (random 2 MB physical memory); at a random clock
// step ss_dout is captured; instance B (started in a completely different state) loads the image; then A and B run
// together for 200 steps with the same inputs: addr, rw, vma, cyc, sync, hsm, o_out, written data and ss_dout must
// stay equal. Negative check: with one bit of the image flipped they must diverge (in at least half of the cases).
// Usage: tb_sst_huc (no arguments).
// Output: one summary line, then a final line PASS or FAIL.
#include "Vrm6280.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
double sc_time_stamp() { return 0; }
struct M { Vrm6280 *t; std::vector<uint8_t> mem; };
static void step(M &m, bool rst, bool ld, const void *din, size_t W) {
    m.t->clk = 0; m.t->cen = !ld; m.t->rst = rst; m.t->ss_load = ld;   // load with cen = 0 (savestate contract, docs/06-integration.md)
    if (ld) memcpy((void *)&m.t->ss_din, din, W);
    m.t->eval();
    uint32_t a = m.t->addr & 0x1FFFFF;
    m.t->data_in = m.mem[a]; m.t->eval();
    if (!rst && !ld && m.t->cyc && m.t->vma && !m.t->rw) m.mem[a] = m.t->data_out;
    m.t->clk = 1; m.t->eval();
}
static void inputs(Vrm6280 *t, int r1, int r2, int r3, int k) { t->irq1_n = r1; t->irq2_n = r2; t->nmi_n = r3; t->k_in = k; }
int main(int c, char **v) {
    Verilated::commandArgs(c, v);
    static M a, b; a.t = new Vrm6280; b.t = new Vrm6280; a.mem.resize(1 << 21); b.mem.resize(1 << 21);
    srand(6280); long tests = 0, bad = 0, neg = 0, negseen = 0; size_t W = sizeof a.t->ss_dout;
    for (int seed = 0; seed < 400; seed++) {
        for (size_t i = 0; i < a.mem.size(); i++) a.mem[i] = rand() & 255;
        a.mem[0x1FFE] = 0x00; a.mem[0x1FFF] = 0xE4;                    // reset -> E400 (physical 000400 with MPR7=00)
        static const uint8_t ok[] = {0xA9, 0x69, 0xE9, 0x85, 0x95, 0x65, 0xE6, 0xC6, 0x06, 0x48, 0x68, 0x08, 0x28, 0xAA, 0xA2, 0xA0,
                                     0x10, 0x9D, 0xFE, 0x20, 0xEA, 0x38, 0xF8, 0x58, 0xF4, 0x53, 0x43, 0x73, 0xE3, 0x54, 0xD4, 0x03,
                                     0x8D, 0xAD, 0x04, 0x14, 0x89, 0x0F, 0x87, 0x83, 0xB2, 0x44, 0x62, 0x02};
        for (int i = 0x400; i < 0x600; i++) a.mem[i] = (i & 1) ? (rand() & 255) : ok[rand() % sizeof ok];
        b.mem = a.mem;
        for (int k = 0; k < 12; k++) { inputs(a.t, 1, 1, 1, 0xFF); inputs(b.t, 1, 1, 1, 0xFF); step(a, 1, 0, 0, W); step(b, 1, 0, 0, W); }
        int warm = 50 + rand() % 3000;
        for (int k = 0; k < warm; k++) { inputs(a.t, (rand() % 60) != 0, (rand() % 80) != 0, (rand() % 200) != 0, rand() & 255); step(a, 0, 0, 0, W); }
        int wb = 7 + rand() % 500; for (int k = 0; k < wb; k++) { inputs(b.t, 1, 1, 1, 0xFF); step(b, 0, 0, 0, W); }
        uint8_t img[1024]; memcpy(img, (const void *)&a.t->ss_dout, W); b.mem = a.mem;
        bool corrupt = (seed % 4 == 3); if (corrupt) { int bt = rand() % 300; img[bt / 8] ^= 1 << (bt % 8); neg++; }   // rm6280 has 300 state bits (declared width)
        inputs(b.t, a.t->irq1_n, a.t->irq2_n, a.t->nmi_n, a.t->k_in);
        step(b, 0, 1, img, W);
        bool diff = memcmp((const void *)&b.t->ss_dout, (const void *)&a.t->ss_dout, W) != 0;
        for (int k = 0; k < 200 && !diff; k++) {
            int r1 = (rand() % 9) != 0, r2 = (rand() % 9) != 0, r3 = (rand() % 15) != 0, kk = rand() & 255;
            inputs(a.t, r1, r2, r3, kk); inputs(b.t, r1, r2, r3, kk);
            step(a, 0, 0, 0, W); step(b, 0, 0, 0, W);
            if (a.t->addr != b.t->addr || a.t->rw != b.t->rw || a.t->vma != b.t->vma || a.t->cyc != b.t->cyc || a.t->sync != b.t->sync ||
                a.t->hsm != b.t->hsm || a.t->o_out != b.t->o_out || (!a.t->rw && a.t->data_out != b.t->data_out) ||
                memcmp((const void *)&a.t->ss_dout, (const void *)&b.t->ss_dout, W)) diff = true;
        }
        if (corrupt) { if (diff) negseen++; } else { tests++; if (diff) bad++; }
    }
    printf("ss_dout bytes: %zu; restores %ld, mismatched %ld; corrupted images %ld, divergences seen %ld\n%s\n", W, tests, bad, neg, negseen,
           (bad || negseen < neg / 2) ? "FAIL" : "PASS");
    return bad ? 1 : 0;
}
