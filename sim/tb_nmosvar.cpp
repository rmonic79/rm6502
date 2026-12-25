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

// tb_nmosvar -- checks of the NMOS variant modules (docs/01-nmos.md), one per build: -DT6510 (top rm6510, with
// -GPORT_BITS=N), -DT6508 (top rm6508), -DT6509 (top rm6509). A program runs from reset; checks on external writes,
// outputs and cycles: 6510/6508 I/O port at 0000/0001 (direction, output, pin reads, writes visible on the bus),
// 6508 internal RAM seen in pages 0 and 1, 6509 indirect bank for LDA/STA (zp),Y and execution bank switch.
// Usage: tb_nmosvar [port_bits]   (number of port pins of the build: PORT_BITS for the 6510, 8 for the 6508;
//   default 8; ignored by the 6509 build)
// Output: one line per failed check, then a final line PASS or FAIL.
#if defined(T6510)
#include "Vrm6510.h"
typedef Vrm6510 Top;
#elif defined(T6508)
#include "Vrm6508.h"
typedef Vrm6508 Top;
#else
#include "Vrm6509.h"
typedef Vrm6509 Top;
#endif
#include "verilated.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <string>
double sc_time_stamp() { return 0; }
static int fails = 0;
static void chk(bool ok, const char *what, int got, int exp) { if (!ok) { fails++; printf("check failed: %s (RTL %02X, expected %02X)\n", what, got, exp); } }
int main(int argc, char **argv) {
    Verilated::commandArgs(argc, argv);
    Top *t = new Top;
    int PB = argc > 1 ? atoi(argv[1]) : 8;                   // PORT_BITS of the build (6510 only)
    std::vector<unsigned char> mem(1 << 20, 0xEA);
    std::vector<std::pair<int,int>> ext_w;                     // external writes (address, data)
    auto put = [&](int a, std::vector<int> b) { for (size_t i = 0; i < b.size(); i++) mem[(a + i) & 0xFFFFF] = b[i]; };
#if defined(T6509)
    const int BK = 0xF0000;                                    // code in bank F (banks are F after reset)
#else
    const int BK = 0;
#endif
    mem[BK | 0xFFFC] = 0x00; mem[BK | 0xFFFD] = 0xE0;
#if defined(T6510) || defined(T6508)
    const int PIN = 0x95;
    put(0xE000, {0xA9, 0x3F, 0x85, 0x00, 0xA9, 0x2A, 0x85, 0x01,       // DDR = 3F, output = 2A
                 0xA5, 0x00, 0x8D, 0x00, 0x02, 0xA5, 0x01, 0x8D, 0x01, 0x02, // read back DDR and port
                 0xA9, 0x00, 0x85, 0x00, 0xA5, 0x01, 0x8D, 0x02, 0x02,       // all inputs, read the pins
                 0xA9, 0xFF, 0x85, 0x00, 0xA5, 0x01, 0x8D, 0x03, 0x02,       // all outputs
#if defined(T6508)
                 0xA9, 0x77, 0x85, 0x50, 0xAD, 0x50, 0x01, 0x8D, 0x04, 0x02, // internal RAM: page 0 seen in page 1
                 0xA9, 0x66, 0x8D, 0x60, 0x01, 0xA5, 0x60, 0x8D, 0x05, 0x02, // and vice versa
#endif
                 0x4C, 0x00, 0xF0});
    put(0xF000, {0x4C, 0x00, 0xF0});
#if defined(T6508)
    mem[0x0150] = 0x00; mem[0x0060] = 0x00;                    // external memory holds other values: internal RAM must win
#endif
    t->p_in = PIN;
#else
    put(BK | 0xE000, {0xA9, 0x05, 0x85, 0x01, 0xA9, 0x34, 0x85, 0x10, 0xA9, 0x12, 0x85, 0x11,   // indirect = 5; pointer 1234
                      0xA0, 0x00, 0xB1, 0x10, 0x8D, 0x00, 0x02,                              // LDA (10),Y from bank 5
                      0xA9, 0xEE, 0x91, 0x10,                                                // STA (10),Y into bank 5
                      0xA5, 0x01, 0x8D, 0x01, 0x02, 0xA5, 0x00, 0x8D, 0x02, 0x02,            // read back the registers
                      0xA9, 0x03, 0x85, 0x00});                                              // execution in bank 3
    put(0x30000 | 0xE025, {0xEA, 0xEA, 0xEA, 0x8D, 0x03, 0x02, 0x4C, 0x2B, 0xE0});          // in bank 3 (after STA 00 the fetch is at E025): NOP, STA 0203, loop
    mem[0x51234] = 0xAB; mem[BK | 0x1234] = 0xCD;
#endif
    t->clk = 0; t->cen = 1; t->rst = 1; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->so_n = 1; t->ss_load = 0;
#if defined(T6510) || defined(T6508)
    t->aec = 1;
#endif
    for (int k = 0; k < 4; k++) { t->clk = 0; t->eval(); t->clk = 1; t->eval(); }
    t->rst = 0;
#if defined(T6510) || defined(T6508)
    t->clk = 0; t->eval();
    chk(t->p_dir == 0x00, "direction after reset", t->p_dir, 0x00);
    chk(t->p_out == 0x00, "output after reset", t->p_out, 0x00);
#endif
    int bad_bank = 0, ind_cycles = 0, ext00 = 0;
    for (int cy = 0; cy < 400; cy++) {
        t->clk = 0; t->eval();
#if defined(T6509)
        int a = ((t->p_bank & 15) << 16) | (t->addr & 0xFFFF);
        if (t->ind) { ind_cycles++; if ((t->p_bank & 15) != 5 && cy < 120) bad_bank++; }
#else
        int a = t->addr & 0xFFFF;
        if ((a == 0 || a == 1) && !t->rw) ext00++;
#endif
        t->data_in = mem[a & 0xFFFFF]; t->eval();
        if (!t->rw) { ext_w.push_back({a, t->data_out}); mem[a & 0xFFFFF] = t->data_out; }
        t->clk = 1; t->eval();
    }
    auto wv = [&](int a) { int v = -1; for (auto &x : ext_w) if (x.first == a) v = x.second; return v; };
#if defined(T6510) || defined(T6508)
    int m = (1 << PB) - 1, ddr = 0x3F, lat = 0x2A;
    int rd1 = ((lat & ddr) | (PIN & ~ddr)) & m; rd1 |= ((lat & ddr) | (~ddr & 0xFF)) & ~m & 0xFF;   // bits without a pin: latch if output, 1 if input
    int rd2 = (PIN & m) | (~m & 0xFF);
    int rd3 = lat;
    chk(wv(0x0200) == 0x3F, "read of 0000 (direction)", wv(0x0200), 0x3F);
    chk(wv(0x0201) == rd1, "read of 0001 with direction 3F", wv(0x0201), rd1);
    chk(wv(0x0202) == rd2, "read of 0001, all inputs", wv(0x0202), rd2);
    chk(wv(0x0203) == rd3, "read of 0001, all outputs", wv(0x0203), rd3);
    chk(ext00 >= 4, "writes to 0000/0001 visible on the bus", ext00, 4);
    chk(t->p_out == lat, "output register", t->p_out, lat);
    chk(t->p_dir == 0xFF, "direction register", t->p_dir, 0xFF);
#if defined(T6508)
    chk(wv(0x0204) == 0x77, "internal RAM: 0050 read at 0150", wv(0x0204), 0x77);
    chk(wv(0x0205) == 0x66, "internal RAM: 0160 read at 0060", wv(0x0205), 0x66);
#endif
#else
    chk(wv(0xF0200) == 0xAB, "LDA (zp),Y from the indirect bank", wv(0xF0200), 0xAB);
    chk(mem[0x51234] == 0xEE, "STA (zp),Y into the indirect bank", mem[0x51234], 0xEE);
    chk(mem[0xF1234] == 0xCD, "execution bank untouched", mem[0xF1234], 0xCD);
    chk(wv(0xF0201) == 0x05, "read of 0001 (upper 4 bits 0)", wv(0xF0201), 0x05);
    chk(wv(0xF0202) == 0x0F, "read of 0000 (bank F from reset)", wv(0xF0202), 0x0F);
    chk(wv(0x30203) != -1, "execution moved to bank 3", wv(0x30203) & 0xFF, 0);
    chk(ind_cycles == 2, "cycles with ind=1 (one for LDA, one for STA)", ind_cycles, 2);
    chk(bad_bank == 0, "P0-P3 = indirect bank in cycles with ind=1", bad_bank, 0);
#endif
    printf("%s\n", fails ? "FAIL" : "PASS"); delete t; return fails ? 1 : 0;
}
