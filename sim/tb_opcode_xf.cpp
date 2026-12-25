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

// tb_opcode_xf -- gate of the opcode transform option (OPC_XF, docs/06-integration.md §9.1): runs the tests of an input
// file (64 KB memory + IRQ/NMI/RDY events per cycle) and writes the bus trace; this program gives no verdict, two
// traces are compared by an external checker. Mode "plain": memory is served as is. Mode "enc PERM COND AMASK": the
// bench applies the transform rule in reverse on the bus: F = 1 on every write (NMOS: also with RDY low), F = 0 on
// every SYNC cycle that completes (RDY high); in SYNC cycles, if COND = 0 or (F = 1 and (address & AMASK) = AMASK),
// it serves P^-1 of the byte, otherwise the byte; all other reads in clear. A CPU that decodes per the rule must give
// the same bus as plain mode on the RTL without the option.
// Input: u32 tests; per test u32 cycles, u16 events, events (u32 cycle, u8 signal 0 IRQ 1 NMI 2 RDY, u8 value),
// 65536 bytes. Trace: per test u32 cycles, per cycle u16 address, u8 flags (bit0 read, bit1 SYNC, bit2 RDY),
// u8 data (read: served value; write: data_out). Reset: 4 ticks with rst=1.
// Usage: tb_opcode_xf <input.bin> <trace.bin> plain | enc PERM COND AMASK   (PERM and AMASK accept C number syntax)
// Output: the trace file and one line "tests N, transformed fetches served M"; PASS/FAIL is given by the trace
// comparison.
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
double sc_time_stamp() { return 0; }
static uint32_t r32(FILE *f) { uint8_t b[4]; if (fread(b, 1, 4, f) != 4) return 0; return b[0] | b[1] << 8 | b[2] << 16 | (uint32_t)b[3] << 24; }
int main(int c, char **v) {
    if (c < 4) { printf("usage: tb_opcode_xf <input.bin> <trace.bin> plain | enc PERM COND AMASK\n"); return 2; }
    Verilated::commandArgs(c, v);
    bool enc = !strcmp(v[3], "enc");
    uint32_t perm = enc ? strtoul(v[4], 0, 0) : 0; int cond = enc ? atoi(v[5]) : 0; int am = enc ? (int)strtol(v[6], 0, 0) : 0;
    uint8_t Pi[256];
    for (int e = 0; e < 256; e++) {                       // P(e): output bit k = bit perm_k of e; Pi = inverse
        int p = 0; for (int k = 0; k < 8; k++) p |= ((e >> ((perm >> (3 * k)) & 7)) & 1) << k;
        if (enc) Pi[p] = (uint8_t)e;
    }
    FILE *fi = fopen(v[1], "rb"), *fo = fopen(v[2], "wb");
    if (!fi || !fo) { printf("cannot open file\n"); return 2; }
    Vrm6502 *t = new Vrm6502;
    uint32_t nt = r32(fi);
    std::vector<uint8_t> mem(65536);
    long xf = 0;
    for (uint32_t k = 0; k < nt; k++) {
        uint32_t nc = r32(fi); uint8_t eb[2]; if (fread(eb, 1, 2, fi) != 2) return 3; int ne = eb[0] | eb[1] << 8;
        std::vector<uint32_t> ec(ne); std::vector<uint8_t> es(ne), ev(ne);
        for (int i = 0; i < ne; i++) { ec[i] = r32(fi); uint8_t sv[2]; if (fread(sv, 1, 2, fi) != 2) return 3; es[i] = sv[0]; ev[i] = sv[1]; }
        if (fread(mem.data(), 1, 65536, fi) != 65536) return 3;
        t->cen = 1; t->ss_load = 0; t->so_n = 1; t->abort_n = 1; t->irq1_n = 1; t->tiq_n = 1; t->irq_n = 1; t->nmi_n = 1; t->rdy = 1;
        t->rst = 1; for (int i = 0; i < 4; i++) { t->clk = 0; t->eval(); t->clk = 1; t->eval(); }
        t->rst = 0;
        fwrite(&nc, 4, 1, fo);
        int F = 0;
        for (uint32_t cy = 0; cy < nc; cy++) {
            for (int i = 0; i < ne; i++) if (ec[i] == cy) { if (es[i] == 0) t->irq_n = ev[i]; else if (es[i] == 1) t->nmi_n = ev[i]; else t->rdy = ev[i]; }
            t->clk = 0; t->eval();
            uint16_t a = t->addr & 0xFFFF; int rd = t->rw, sy = t->sync;
            uint8_t din = mem[a];
            if (enc && rd && sy && (cond == 0 || (F && (a & am) == am))) { din = Pi[mem[a]]; if (din != mem[a] && t->rdy) xf++; }
            t->data_in = rd ? din : 0; t->eval();
            uint8_t d = rd ? din : (t->data_out & 0xFF);
            uint8_t rec[4] = {(uint8_t)(a & 255), (uint8_t)(a >> 8), (uint8_t)((rd ? 1 : 0) | (sy ? 2 : 0) | (t->rdy ? 4 : 0)), d};
            fwrite(rec, 1, 4, fo);
            if (!rd) { mem[a] = d; F = 1; }
            else if (sy && t->rdy) F = 0;
            t->clk = 1; t->eval();
        }
    }
    fclose(fi); fclose(fo); printf("tests %u, transformed fetches served %ld\n", nt, xf);
    return 0;
}
