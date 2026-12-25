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

// tb_ss816 -- 65816 gate (rm6502 with C816=1) against the SingleStepTests 65816 suite in packed binary form.
// Prologue (served by address in bank 00 from 8000, data in a separate memory): native mode, D, DBR, S, X, Y, A,
// E, P, JML pbr:pc. Test: the n cycles of the suite are compared (address unless a read with VDA=VPA=0, rw, data,
// VDA, VPA, VPB, MLB); then the fetch at the final pbr:pc. Epilogue served from that address, writes captured:
// PHP PHB PHD CLC XCE PHP REP#30 STA STX STY -> P DBR D E A X Y, S = address of the first write.
// Usage: tb_ss816 <ss816.bin> [opcode_hex ...]   (opcode list: run only those opcodes)
// Output: the first 3 mismatches of each kind; per (opcode, mode) with mismatches (first 40) mismatched/total;
// then a final line with totals and PASS or FAIL.
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <map>
#include <string>
double sc_time_stamp() { return 0; }
struct St { int pc, s, p, a, x, y, dbr, d, pbr, e; std::vector<std::pair<int,int>> ram; };
static int rd8(const unsigned char *b, size_t &o) { return b[o++]; }
static int rd16(const unsigned char *b, size_t &o) { int v = b[o] | b[o+1] << 8; o += 2; return v; }
static St rdst(const unsigned char *b, size_t &o) {
    St s; s.pc = rd16(b,o); s.s = rd16(b,o); s.p = rd8(b,o); s.a = rd16(b,o); s.x = rd16(b,o); s.y = rd16(b,o);
    s.dbr = rd8(b,o); s.d = rd16(b,o); s.pbr = rd8(b,o); s.e = rd8(b,o);
    int n = rd16(b,o); for (int i = 0; i < n; i++) { int a = b[o] | b[o+1] << 8 | b[o+2] << 16; s.ram.push_back({a, b[o+3]}); o += 4; }
    return s;
}
struct Cy { int a, v, w, vda, vpa, vpb, mlb; };
int main(int argc, char **argv) {
    if (argc < 2) { printf("usage: tb_ss816 <ss816.bin> [opcode_hex ...]\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open input file\n"); return 2; }
    std::vector<unsigned char> F; { unsigned char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) F.insert(F.end(), buf, buf + n); }
    fclose(f);
    bool only[256]; bool anyonly = argc > 2; for (int i = 0; i < 256; i++) only[i] = !anyonly;
    for (int i = 2; i < argc; i++) only[strtol(argv[i], 0, 16) & 255] = true;
    Verilated::commandArgs(argc, argv);
    Vrm6502 *t = new Vrm6502;
    long tot[512] = {0}, bad[512] = {0}; int shown[8] = {0};
    const char *kinds[] = {"cycles", "registers", "ram", "out of step", "epilogue", "prologue"};
    size_t o = 0;
    auto tick = [&]() { t->clk = 0; t->eval(); t->clk = 1; t->eval(); };
    while (o + 4 <= F.size()) {
        size_t ln = F[o] | F[o+1] << 8 | F[o+2] << 16 | F[o+3] << 24; o += 4; size_t q = o; o += ln;
        int op = F[q], emu = F[q+1]; q += 2;
        if (!only[op]) continue;
        St i0 = rdst(F.data(), q), f0 = rdst(F.data(), q);
        int nc = rd16(F.data(), q); std::vector<Cy> cy;
        for (int k = 0; k < nc; k++) {
            Cy c; c.a = F[q] | F[q+1] << 8 | F[q+2] << 16; c.v = F[q+3] | F[q+4] << 8; int pn = F[q+5]; q += 6;
            c.w = !(pn & 8); c.vda = pn & 1; c.vpa = (pn >> 1) & 1; c.vpb = (pn & 4) ? 0 : 1; c.mlb = (pn & 0x80) ? 0 : 1; cy.push_back(c);
        }
        int key = op * 2 + emu; tot[key]++;
        bool halt = (op == 0xCB || op == 0xDB);
        // test memory
        std::map<int,int> mem; for (auto &r : i0.ram) mem[r.first] = r.second;
        // prologue
        int s0 = i0.e ? (0x100 | (i0.s & 0xFF)) : i0.s;
        std::vector<int> pr = {0x18, 0xFB, 0xC2, 0x30, 0xA9, i0.d & 255, i0.d >> 8, 0x5B, 0xE2, 0x20, 0xA9, i0.dbr, 0x48, 0xAB, 0xC2, 0x20,
                               0xA2, s0 & 255, s0 >> 8, 0x9A, 0xA2, i0.x & 255, i0.x >> 8, 0xA0, i0.y & 255, i0.y >> 8, 0xA9, i0.a & 255, i0.a >> 8};
        if (i0.e) { pr.push_back(0x38); pr.push_back(0xFB); }
        int pp = i0.e ? (i0.p | 0x30) : i0.p;
        pr.insert(pr.end(), {0xC2, 0xFF, 0xE2, pp, 0x5C, i0.pc & 255, i0.pc >> 8, i0.pbr});
        int prend = 0x8000 + (int)pr.size() - 1;              // last byte of the JML
        std::map<int,int> scratch;
        t->rst = 1; t->cen = 1; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->abort_n = 1; t->so_n = 1; t->ss_load = 0;
        t->irq1_n = 1; t->tiq_n = 1;
        for (int k = 0; k < 4; k++) tick();
        t->rst = 0;
        int phase = 0, n = 0, why = -1, wk = 0, epi0 = -1, safety = 0;
        std::vector<std::pair<int,int>> ew; std::string detail;
        const int epi[] = {0x08, 0x8B, 0x0B, 0x18, 0xFB, 0x08, 0xC2, 0x30, 0x8D, 0x00, 0x00, 0x8E, 0x02, 0x00, 0x8C, 0x04, 0x00};
        while (why < 0 && safety++ < 20000) {
            t->clk = 0; t->eval();
            int a = ((t->addr_hi & 0xFF) << 16) | (t->addr & 0xFFFF), w = !t->rw;
            int vda = t->vda, vpa = t->vpa, vpb = t->vpb, mlb = t->mlb, din = 0xEA;
            if (phase == 0) {                                 // prologue / reset
                if (!vpb) din = (a & 1) ? 0x80 : 0x00;
                else if (vpa && (a >> 16) == 0 && (a & 0xFFFF) >= 0x8000 && (a & 0xFFFF) < 0x8000 + (int)pr.size()) din = pr[(a & 0xFFFF) - 0x8000];
                else if (!w) din = scratch.count(a) ? scratch[a] : 0;
                if (w) scratch[a] = t->data_out;
                t->data_in = din; t->eval();
                if (vpa && a == prend) phase = 1;            // the next cycle is the test
                t->clk = 1; t->eval(); continue;
            }
            if (phase == 1) {                                 // test
                if (n < (int)cy.size()) {
                    Cy c = cy[n];
                    // JMP (a,x), JSR (a,x): pointer read in bank PBR with VDA=0, VPA=1 (W65C816S datasheet Table 5-7,
                    // rows 2a 5-6 and 2b 7-8); the suite marks it VDA=1, VPA=0: the datasheet wins (docs/04-65816.md)
                    if ((op == 0x7C && (n == 4 || n == 5)) || (op == 0xFC && (n == 6 || n == 7))) { c.vda = 0; c.vpa = 1; }
                    if (c.a == 0xFFFFFF) { why = halt ? -2 : 3; break; }
                    din = mem.count(a) ? mem[a] : 0;
                    t->data_in = din; t->eval();
                    int dv = w ? (t->data_out & 0xFF) : din;
                    bool ioread = !w && !c.vda && !c.vpa;
                    if ((!ioread && a != c.a) || w != c.w || vda != c.vda || vpa != c.vpa || vpb != c.vpb || mlb != c.mlb || (c.v != 0xFFFF && dv != c.v)) {
                        why = 0; char b[200]; snprintf(b, sizeof b, "cycle %d: RTL %06X %c %02X %d%d%d%d / suite %06X %c %02X %d%d%d%d", n, a, w ? 'w' : 'r', dv, vda, vpa, vpb, mlb,
                                                       c.a, c.w ? 'w' : 'r', c.v & 0xFF, c.vda, c.vpa, c.vpb, c.mlb); detail = b;
                    }
                    if (w) mem[a] = t->data_out & 0xFF;
                    n++; t->clk = 1; t->eval();
                    if (n == (int)cy.size() && halt) { why = -2; }
                    continue;
                }
                // fetch after the test
                if (!(vda && vpa) || a != ((f0.pbr << 16) | f0.pc)) { why = 3; char b[120]; snprintf(b, sizeof b, "after %d cycles: RTL %06X vda%d vpa%d, expected fetch at %06X", n, a, vda, vpa, (f0.pbr << 16) | f0.pc); detail = b; break; }
                phase = 2; epi0 = a;
            }
            // epilogue
            if (vpa && (a >> 16) == (epi0 >> 16)) { int k = ((a & 0xFFFF) - (epi0 & 0xFFFF)) & 0xFFFF; din = k < 17 ? epi[k] : 0xEA; }
            else din = 0;
            t->data_in = din; t->eval();
            if (w) ew.push_back({a, t->data_out & 0xFF});
            t->clk = 1; t->eval();
            if ((int)ew.size() >= 11) break;
        }
        if (why == -1 && ew.size() < 11) { why = 4; detail = "incomplete epilogue"; }
        if (why == -1) {
            int P = ew[0].second, S = ew[0].first & 0xFFFF, DBR = ew[1].second, D = ew[2].second << 8 | ew[3].second, E = ew[4].second & 1;
            int A = ew[5].second | ew[6].second << 8, X = ew[7].second | ew[8].second << 8, Y = ew[9].second | ew[10].second << 8;
            int got[] = {P, S, DBR, D, E, A, X, Y}, exp[] = {f0.p, f0.s, f0.dbr, f0.d, f0.e, f0.a, f0.x, f0.y};
            const char *nm[] = {"P", "S", "DBR", "D", "E", "A", "X", "Y"};
            for (int k = 0; k < 8; k++) if (got[k] != exp[k]) { why = 1; char b[80]; snprintf(b, sizeof b, "%s RTL %X suite %X", nm[k], got[k], exp[k]); detail = b; break; }
            if (why == -1) for (auto &r : f0.ram) if (!mem.count(r.first) || mem[r.first] != r.second) { why = 2; char b[80]; snprintf(b, sizeof b, "ram %06X RTL %X suite %X", r.first, mem.count(r.first) ? mem[r.first] : -1, r.second); detail = b; break; }
        }
        if (why >= 0) {
            bad[key]++;
            if (shown[why] < 3) { shown[why]++; printf("opcode %02X %s: %s: %s\n", op, emu ? "e" : "n", kinds[why], detail.c_str()); }
        }
    }
    long T = 0, Bd = 0; int nb = 0;
    for (int k = 0; k < 512; k++) { T += tot[k]; Bd += bad[k]; if (bad[k]) { nb++; if (nb <= 40) printf("  %02X %s: %ld/%ld mismatched\n", k >> 1, (k & 1) ? "e" : "n", bad[k], tot[k]); } }
    printf("tests %ld mismatched %ld (opcode/mode pairs with mismatches %d) %s\n", T, Bd, nb, Bd ? "FAIL" : "PASS");
    delete t; return Bd ? 1 : 0;
}
