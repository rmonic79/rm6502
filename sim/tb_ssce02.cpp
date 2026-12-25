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

// tb_ssce02 -- 65CE02 / 4510 CPU-side gate (rm6502 with CE02=1, plus MAP=1 for the 4510) against per-cycle test
// vectors from a behavioural model (format v2: 20-bit physical addresses, MAP/, mapper state; docs/05-65ce02-4510.md).
// Reset, vector 8000 (mapper at zero). Prologue from 8000: [map mode: LDA #a_m, LDX #x_m, LDY #y_m, LDZ #z_m, MAP: from
// here the prologue bytes are served at the addresses translated with the test's mapper] CLE, LDA #b, TAB, LDX #s0l,
// TXS, LDY #s0h, TYS, LDZ #z, LDX #x, LDY #y, LDA #a, [SEE if E=1], RTI. The three stack reads of RTI (s0+1..s0+3,
// within the page if E=1, translated) receive the test's P, PCL, PCH; s0 = test SP - 3. Test: from the first SYNC
// after RTI, cycles compared (20-bit address, rw, data, SYNC, MAP/); then the fetch at the final PC translated with the
// final mapper. Epilogue served from there (translated): PHP, STA 0000, STA 2000, STA 4000, STA 6000, STA 8000,
// STA A000, STA C000, STA E000, STX 0002, STY 0004, STZ 0006, TBA, STA 0008: 13 writes, addresses and data expected
// from the final mapper (the mapper state also shows in the addresses of the 8 STA).
// Usage: tb_ssce02 <file.bin> ce02|map [neg] [opcode_hex ...]
//   map: 4510 build (MAP=1, mapper prologue). neg: negative check, expected A altered in the A9 tests (those must all
//   mismatch, every other test must match). Opcode list: run only those opcodes.
// Output: the first 4 mismatches of each kind; per opcode with mismatches (first 60) mismatched/total; then a final
// line with totals and PASS or FAIL.
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <map>
#include <string>
double sc_time_stamp() { return 0; }
struct St { int pc, sp, p, a, x, y, z, b, lo, hi, blk; std::vector<std::pair<int,int>> ram; };
static St rdst(const unsigned char *b, size_t &o) {
    St s; s.pc = b[o] | b[o+1] << 8; s.sp = b[o+2] | b[o+3] << 8; s.p = b[o+4]; s.a = b[o+5]; s.x = b[o+6]; s.y = b[o+7];
    s.z = b[o+8]; s.b = b[o+9]; s.lo = b[o+10] | b[o+11] << 8; s.hi = b[o+12] | b[o+13] << 8; s.blk = b[o+14]; o += 15;
    int n = b[o] | b[o+1] << 8; o += 2;
    for (int i = 0; i < n; i++) { s.ram.push_back({b[o] | b[o+1] << 8 | b[o+2] << 16, b[o+3]}); o += 4; }
    return s;
}
static int tr(int ad, int lo, int hi, int blk) {             // mapper translation, docs/05-65ce02-4510.md
    ad &= 0xFFFF; int n = (ad >> 13) & 7;
    if (!((blk >> n) & 1)) return ad;
    int off = n < 4 ? lo : hi;
    return ((((ad >> 8) & 0xFF) + off) & 0xFFF) << 8 | (ad & 0xFF);
}
static int mapped(int ad, int blk) { return (blk >> ((ad >> 13) & 7)) & 1; }
struct Cy { int a, v, w, sy, mn; };
int main(int argc, char **argv) {
    if (argc < 3) { printf("usage: tb_ssce02 <file.bin> ce02|map [neg] [opcode_hex ...]\n"); return 2; }
    FILE *f = fopen(argv[1], "rb");
    if (!f) { printf("cannot open input file\n"); return 2; }
    bool mapm = !strcmp(argv[2], "map");
    std::vector<unsigned char> F; { unsigned char buf[65536]; size_t n; while ((n = fread(buf, 1, sizeof buf, f)) > 0) F.insert(F.end(), buf, buf + n); }
    fclose(f);
    bool neg = false, only[256], anyonly = false;
    for (int i = 3; i < argc; i++) { if (!strcmp(argv[i], "neg")) neg = true; else anyonly = true; }
    for (int i = 0; i < 256; i++) only[i] = !anyonly;
    for (int i = 3; i < argc; i++) if (strcmp(argv[i], "neg")) only[strtol(argv[i], 0, 16) & 255] = true;
    Verilated::commandArgs(argc, argv);
    Vrm6502 *t = new Vrm6502;
    long tot[256] = {0}, bad[256] = {0}; int shown[8] = {0};
    const char *kinds[] = {"cycles", "registers", "ram", "out of step", "epilogue", "prologue"};
    auto tick = [&]() { t->clk = 0; t->eval(); t->clk = 1; t->eval(); };
    size_t o = 0;
    while (o + 4 <= F.size()) {
        size_t ln = F[o] | F[o+1] << 8 | F[o+2] << 16 | F[o+3] << 24; o += 4; size_t q = o; o += ln;
        int op = F[q++];
        St i0 = rdst(F.data(), q), f0 = rdst(F.data(), q);
        int nc = F[q] | F[q+1] << 8; q += 2; std::vector<Cy> cy;
        for (int k = 0; k < nc; k++) { Cy c; c.a = F[q] | F[q+1] << 8 | F[q+2] << 16; c.v = F[q+3]; c.w = F[q+4] & 1; c.sy = (F[q+4] >> 1) & 1; c.mn = (F[q+4] >> 2) & 1; q += 5; cy.push_back(c); }
        if (!only[op]) continue;
        tot[op]++;
        if (neg && op == 0xA9) f0.a ^= 1;
        std::map<int,int> mem; for (auto &r : i0.ram) mem[r.first] = r.second;
        int E = i0.p & 0x20;
        int s0 = E ? ((i0.sp & 0xFF00) | ((i0.sp - 3) & 0xFF)) : ((i0.sp - 3) & 0xFFFF);
        std::vector<int> pr;
        int nmap = 0;                                           // prologue bytes before the mapping (up to and including MAP)
        if (mapm) {
            pr = {0xA9, i0.lo & 255, 0xA2, ((i0.blk & 15) << 4) | (i0.lo >> 8), 0xA0, i0.hi & 255, 0xA3, ((i0.blk >> 4) << 4) | (i0.hi >> 8), 0x5C};
            nmap = (int)pr.size();
        }
        std::vector<int> rest = {0x02, 0xA9, i0.b, 0x5B, 0xA2, s0 & 255, 0x9A, 0xA0, s0 >> 8, 0x2B, 0xA3, i0.z, 0xA2, i0.x, 0xA0, i0.y, 0xA9, i0.a};
        pr.insert(pr.end(), rest.begin(), rest.end());
        if (E) pr.push_back(0x03);
        pr.push_back(0x40);
        int L0 = mapm ? i0.lo : 0, H0 = mapm ? i0.hi : 0, K0 = mapm ? i0.blk : 0;
        std::map<int,int> pre, post;                            // physical address -> prologue byte
        for (int k = 0; k < (int)pr.size(); k++) { if (k < nmap) pre[0x8000 + k] = pr[k]; else post[tr(0x8000 + k, L0, H0, K0)] = pr[k]; }
        if (!mapm) for (auto &kv : post) pre[kv.first] = kv.second;
        int rti = tr(0x8000 + (int)pr.size() - 1, L0, H0, K0), pull[3], pv[3] = {i0.p, i0.pc & 255, i0.pc >> 8};
        for (int k = 0; k < 3; k++) pull[k] = tr(E ? ((s0 & 0xFF00) | ((s0 + k + 1) & 0xFF)) : ((s0 + k + 1) & 0xFFFF), L0, H0, K0);
        t->rst = 1; t->cen = 1; t->rdy = 1; t->irq_n = 1; t->nmi_n = 1; t->abort_n = 1; t->so_n = 1; t->ss_load = 0;
        t->irq1_n = 1; t->tiq_n = 1;
        for (int k = 0; k < 4; k++) tick();
        t->rst = 0;
        int phase = 0, n = 0, why = -1, safety = 0, mapwait = mapm ? -1 : 0; bool rtiseen = false, live = !mapm;
        std::vector<std::pair<int,int>> ew; std::string detail;
        const int epi[] = {0x08, 0x8D, 0x00, 0x00, 0x8D, 0x00, 0x20, 0x8D, 0x00, 0x40, 0x8D, 0x00, 0x60, 0x8D, 0x00, 0x80, 0x8D, 0x00, 0xA0,
                           0x8D, 0x00, 0xC0, 0x8D, 0x00, 0xE0, 0x8E, 0x02, 0x00, 0x8C, 0x04, 0x00, 0x9C, 0x06, 0x00, 0x7B, 0x8D, 0x08, 0x00};
        const int NE = sizeof epi / sizeof epi[0];
        std::map<int,int> epim; for (int k = 0; k < NE; k++) epim[tr(f0.pc + k, f0.lo, f0.hi, f0.blk)] = epi[k];
        while (why < 0 && safety++ < 3000) {
            t->clk = 0; t->eval();
            int a = ((t->addr_hi & 0xF) << 16) | (t->addr & 0xFFFF), w = !t->rw, sy = t->sync, mn = t->map_n, din = 0xEA;
            if (phase == 0) {
                if (rtiseen && sy) phase = 1;                       // first fetch after RTI: cycle 0 of the test
                else {
                    if (rtiseen) { for (int k = 0; k < 3; k++) if (a == pull[k]) din = pv[k]; }
                    else if (a == 0xFFFC) din = 0x00; else if (a == 0xFFFD) din = 0x80;
                    else if (!live && pre.count(a)) din = pre[a];
                    else if (live && post.count(a)) din = post[a];
                    if (mapm && !live) {                            // MAP: fetch at 8000+nmap-1, then 3 dead cycles with the old mapping
                        if (sy && a == 0x8000 + nmap - 1) mapwait = 3;
                        else if (mapwait > 0 && --mapwait == 0) live = true;
                    }
                    if (sy && a == rti && live) rtiseen = true;
                    t->data_in = din; t->eval(); t->clk = 1; t->eval();
                    if (safety > 500) { why = 5; detail = "endless prologue"; }
                    continue;
                }
            }
            if (phase == 1) {
                if (n < (int)cy.size()) {
                    Cy c = cy[n];
                    din = mem.count(a) ? mem[a] : 0;
                    t->data_in = din; t->eval();
                    int dv = w ? (t->data_out & 0xFF) : din;
                    if (a != c.a || w != c.w || sy != c.sy || dv != c.v || mn != c.mn) {
                        why = 0; char b[220]; snprintf(b, sizeof b, "cycle %d: RTL %05X %c %02X s%d m%d / model %05X %c %02X s%d m%d", n, a, w ? 'w' : 'r', dv, sy, mn,
                                                       c.a, c.w ? 'w' : 'r', c.v, c.sy, c.mn); detail = b; break;
                    }
                    if (w) mem[a] = t->data_out & 0xFF;
                    n++; t->clk = 1; t->eval(); continue;
                }
                int exp = tr(f0.pc, f0.lo, f0.hi, f0.blk), expm = mapped(f0.pc, f0.blk) ? 0 : 1;
                if (!sy || a != exp || mn != expm) { why = 3; char b[120]; snprintf(b, sizeof b, "after %d cycles: RTL %05X s%d m%d, expected fetch at %05X m%d", n, a, sy, mn, exp, expm); detail = b; break; }
                phase = 2;
            }
            din = (!w && epim.count(a)) ? epim[a] : 0xEA;
            t->data_in = din; t->eval();
            if (w) ew.push_back({a, t->data_out & 0xFF});
            t->clk = 1; t->eval();
            if ((int)ew.size() >= 13) break;
        }
        if (why == -1 && ew.size() < 13) { why = 4; detail = "incomplete epilogue"; }
        if (why == -1) {
            int ea[14], ev[14];
            ea[0] = tr(f0.sp, f0.lo, f0.hi, f0.blk); ev[0] = f0.p | 0x10;
            for (int k = 0; k < 8; k++) { ea[1 + k] = tr(k << 13, f0.lo, f0.hi, f0.blk); ev[1 + k] = f0.a; }
            ea[9] = tr(2, f0.lo, f0.hi, f0.blk); ev[9] = f0.x; ea[10] = tr(4, f0.lo, f0.hi, f0.blk); ev[10] = f0.y;
            ea[11] = tr(6, f0.lo, f0.hi, f0.blk); ev[11] = f0.z; ea[12] = tr(8, f0.lo, f0.hi, f0.blk); ev[12] = f0.b;
            const char *nm[] = {"P/SP", "A@0000", "A@2000", "A@4000", "A@6000", "A@8000", "A@A000", "A@C000", "A@E000", "X", "Y", "Z", "TBA", "B"};
            // there is no 14th write (TBA does not write): the last one is STA 0008 = B, index 12; 13 writes expected
            for (int j = 0; j < 13; j++) if (ew[j].first != ea[j] || ew[j].second != ev[j]) {
                why = 1; char b[120]; snprintf(b, sizeof b, "%s RTL %05X=%02X model %05X=%02X", nm[j == 12 ? 13 : j], ew[j].first, ew[j].second, ea[j], ev[j]); detail = b; break; }
            if (why == -1) for (auto &r : f0.ram) if (!mem.count(r.first) || mem[r.first] != r.second) {
                why = 2; char b[80]; snprintf(b, sizeof b, "ram %05X RTL %X model %X", r.first, mem.count(r.first) ? mem[r.first] : -1, r.second); detail = b; break; }
        }
        if (why >= 0) {
            bad[op]++;
            if (shown[why] < 4) { shown[why]++; printf("opcode %02X: %s: %s\n", op, kinds[why], detail.c_str()); }
        }
    }
    long T = 0, Bd = 0; int nb = 0;
    for (int k = 0; k < 256; k++) { T += tot[k]; Bd += bad[k]; if (bad[k]) { nb++; if (nb <= 60) printf("  %02X: %ld/%ld mismatched\n", k, bad[k], tot[k]); } }
    printf("tests %ld mismatched %ld (opcodes with mismatches %d) %s\n", T, Bd, nb, Bd ? "FAIL" : "PASS");
    delete t; return Bd ? 1 : 0;
}
