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

// Instruction semantics written from the documents (docs/01-nmos.md §2, docs/01-nmos.md §7),
// shared by the decoder and core benches.
#pragma once
#include <cstdint>
#include <cstdio>
#include <fstream>
#include <string>
#include <vector>

typedef uint8_t u8;

enum { PN = 0x80, PV = 0x40, PD = 0x08, PI = 0x04, PZ = 0x02, PC = 0x01, PALL = 0xCF };
enum { RA = 1, RX = 2, RY = 4, RS = 8, RP = 16 };
static u8 ANE_MAGIC = 0xEE, LXA_MAGIC = 0xEE;  // docs/01-nmos.md §7, default docs/06-integration.md §2

// ----------------------------------------------------------------------------
// Arithmetic of docs/01-nmos.md §2
// ----------------------------------------------------------------------------
struct Ar { u8 r; bool n, v, z, c; };

static Ar adc(u8 a, u8 m, bool c, bool d) {
    Ar o;
    const int bin = a + m + (c ? 1 : 0);
    o.z = (bin & 0xFF) == 0;
    if (!d) {
        o.r = u8(bin);
        o.n = (o.r & 0x80) != 0;
        o.v = ((~(a ^ m) & (a ^ o.r)) & 0x80) != 0;
        o.c = bin > 255;
        return o;
    }
    int l = (a & 0x0F) + (m & 0x0F) + (c ? 1 : 0);
    if (l >= 10) l = ((l + 6) & 0x0F) + 0x10;
    int t = (a & 0xF0) + (m & 0xF0) + l;
    o.n = (t & 0x80) != 0;
    o.v = ((~(a ^ m) & (a ^ t)) & 0x80) != 0;
    if (t >= 0xA0) t += 0x60;
    o.r = u8(t);
    o.c = t >= 0x100;
    return o;
}

static Ar sbc(u8 a, u8 m, bool c, bool d) {
    Ar o = adc(a, u8(~m), c, false);
    if (d) {
        int l = (a & 0x0F) - (m & 0x0F) + (c ? 1 : 0) - 1;
        if (l < 0) l = ((l - 6) & 0x0F) - 0x10;
        int t = (a & 0xF0) - (m & 0xF0) + l;
        if (t < 0) t -= 0x60;
        o.r = u8(t);
    }
    return o;
}

// ----------------------------------------------------------------------------
// State
// ----------------------------------------------------------------------------
struct In { u8 a, x, y, s, p, m, h; };
struct Out { u8 a, x, y, s, p; bool w; u8 mem; };

static void setf(u8& p, int bit, bool v) { p = v ? u8(p | bit) : u8(p & ~bit); }
static void nz(u8& p, u8 v) { setf(p, PN, (v & 0x80) != 0); setf(p, PZ, v == 0); }

// ARR: docs/01-nmos.md §7. t = A AND imm, r = t already rotated; corrects r and the flags
static void arr_tail(u8& p, u8& r, u8 t, bool bcd = true) {
    const bool cin = (p & PC) != 0, d = bcd && (p & PD) != 0;
    if (!d) {
        setf(p, PN, cin);
        setf(p, PZ, r == 0);
        setf(p, PC, (r & 0x40) != 0);
        setf(p, PV, (((r >> 6) ^ (r >> 5)) & 1) != 0);
        return;
    }
    setf(p, PN, cin);
    setf(p, PZ, r == 0);
    setf(p, PV, ((r ^ t) & 0x40) != 0);
    if ((t & 0x0F) + (t & 1) > 5) r = u8((r & 0xF0) | ((r + 6) & 0x0F));
    if ((t >> 4) + ((t >> 4) & 1) > 5) { r = u8(r + 0x60); setf(p, PC, true); }
    else setf(p, PC, false);
}

// ----------------------------------------------------------------------------
// Formulas from the documents, per mnemonic. false = mnemonic with no effect on the data
// described here (flow): only class, registers and flags are compared.
// ----------------------------------------------------------------------------
static bool doc_exec(const std::string& mn, bool acc, const In& i, Out& o, bool bcd = true) {
    o.a = i.a; o.x = i.x; o.y = i.y; o.s = i.s; o.p = i.p; o.w = false; o.mem = 0;
    const bool c = (i.p & PC) != 0, d = bcd && (i.p & PD) != 0;  // DECIMAL = 0: docs/01-nmos.md §7
    const u8 src = acc ? i.a : i.m;

    auto put = [&](u8 v) { if (acc) o.a = v; else { o.w = true; o.mem = v; } };
    auto cmp = [&](u8 r, u8 m) { nz(o.p, u8(r - m)); setf(o.p, PZ, r == m); setf(o.p, PC, r >= m); };
    auto ar = [&](const Ar& q) {
        o.a = q.r; setf(o.p, PN, q.n); setf(o.p, PV, q.v); setf(o.p, PZ, q.z); setf(o.p, PC, q.c);
    };

    if (mn == "LDA") { o.a = i.m; nz(o.p, i.m); }
    else if (mn == "LDX") { o.x = i.m; nz(o.p, i.m); }
    else if (mn == "LDY") { o.y = i.m; nz(o.p, i.m); }
    else if (mn == "STA") { o.w = true; o.mem = i.a; }
    else if (mn == "STX") { o.w = true; o.mem = i.x; }
    else if (mn == "STY") { o.w = true; o.mem = i.y; }
    else if (mn == "TAX") { o.x = i.a; nz(o.p, i.a); }
    else if (mn == "TAY") { o.y = i.a; nz(o.p, i.a); }
    else if (mn == "TXA") { o.a = i.x; nz(o.p, i.x); }
    else if (mn == "TYA") { o.a = i.y; nz(o.p, i.y); }
    else if (mn == "TSX") { o.x = i.s; nz(o.p, i.s); }
    else if (mn == "TXS") { o.s = i.x; }
    else if (mn == "ORA") { o.a = i.a | i.m; nz(o.p, o.a); }
    else if (mn == "AND") { o.a = i.a & i.m; nz(o.p, o.a); }
    else if (mn == "EOR") { o.a = i.a ^ i.m; nz(o.p, o.a); }
    else if (mn == "ADC") ar(adc(i.a, i.m, c, d));
    else if (mn == "SBC") ar(sbc(i.a, i.m, c, d));
    else if (mn == "CMP") cmp(i.a, i.m);
    else if (mn == "CPX") cmp(i.x, i.m);
    else if (mn == "CPY") cmp(i.y, i.m);
    else if (mn == "BIT") {
        setf(o.p, PN, (i.m & 0x80) != 0); setf(o.p, PV, (i.m & 0x40) != 0);
        setf(o.p, PZ, (i.a & i.m) == 0);
    }
    else if (mn == "ASL") { const u8 v = u8(src << 1); put(v); nz(o.p, v); setf(o.p, PC, (src & 0x80) != 0); }
    else if (mn == "ROL") { const u8 v = u8((src << 1) | (c ? 1 : 0)); put(v); nz(o.p, v); setf(o.p, PC, (src & 0x80) != 0); }
    else if (mn == "LSR") { const u8 v = u8(src >> 1); put(v); setf(o.p, PN, false); setf(o.p, PZ, v == 0); setf(o.p, PC, (src & 1) != 0); }
    else if (mn == "ROR") { const u8 v = u8((src >> 1) | (c ? 0x80 : 0)); put(v); setf(o.p, PN, c); setf(o.p, PZ, v == 0); setf(o.p, PC, (src & 1) != 0); }
    else if (mn == "INC") { const u8 v = u8(i.m + 1); put(v); nz(o.p, v); }
    else if (mn == "DEC") { const u8 v = u8(i.m - 1); put(v); nz(o.p, v); }
    else if (mn == "INX") { o.x = u8(i.x + 1); nz(o.p, o.x); }
    else if (mn == "INY") { o.y = u8(i.y + 1); nz(o.p, o.y); }
    else if (mn == "DEX") { o.x = u8(i.x - 1); nz(o.p, o.x); }
    else if (mn == "DEY") { o.y = u8(i.y - 1); nz(o.p, o.y); }
    else if (mn == "CLC") setf(o.p, PC, false);
    else if (mn == "SEC") setf(o.p, PC, true);
    else if (mn == "CLI") setf(o.p, PI, false);
    else if (mn == "SEI") setf(o.p, PI, true);
    else if (mn == "CLV") setf(o.p, PV, false);
    else if (mn == "CLD") setf(o.p, PD, false);
    else if (mn == "SED") setf(o.p, PD, true);
    else if (mn == "NOP") { }
    else if (mn == "PHA") { o.w = true; o.mem = i.a; }
    else if (mn == "PHP") { o.w = true; o.mem = u8(i.p | 0x30); }  // docs/01-nmos.md §1
    else if (mn == "PLA") { o.a = i.m; nz(o.p, i.m); }
    else if (mn == "PLP" || mn == "RTI") o.p = i.m & PALL;
    else if (mn == "BRK") setf(o.p, PI, true);
    // docs/01-nmos.md §7
    else if (mn == "SLO") { o.mem = u8(i.m << 1); o.w = true; o.a = i.a | o.mem; nz(o.p, o.a); setf(o.p, PC, (i.m & 0x80) != 0); }
    else if (mn == "RLA") { o.mem = u8((i.m << 1) | (c ? 1 : 0)); o.w = true; o.a = i.a & o.mem; nz(o.p, o.a); setf(o.p, PC, (i.m & 0x80) != 0); }
    else if (mn == "SRE") { o.mem = u8(i.m >> 1); o.w = true; o.a = i.a ^ o.mem; nz(o.p, o.a); setf(o.p, PC, (i.m & 1) != 0); }
    else if (mn == "RRA") { o.mem = u8((i.m >> 1) | (c ? 0x80 : 0)); o.w = true; ar(adc(i.a, o.mem, (i.m & 1) != 0, d)); }
    else if (mn == "DCP") { o.mem = u8(i.m - 1); o.w = true; cmp(i.a, o.mem); }
    else if (mn == "ISB") { o.mem = u8(i.m + 1); o.w = true; ar(sbc(i.a, o.mem, c, d)); }
    // docs/01-nmos.md §7
    else if (mn == "SAX") { o.w = true; o.mem = i.a & i.x; }
    else if (mn == "LAX") { o.a = o.x = i.m; nz(o.p, i.m); }
    else if (mn == "LAS") { o.a = o.x = o.s = i.m & i.s; nz(o.p, o.a); }
    else if (mn == "ANC") { o.a = i.a & i.m; nz(o.p, o.a); setf(o.p, PC, (o.a & 0x80) != 0); }
    else if (mn == "ALR") { const u8 t = i.a & i.m; o.a = u8(t >> 1); setf(o.p, PN, false); setf(o.p, PZ, o.a == 0); setf(o.p, PC, (t & 1) != 0); }
    else if (mn == "ARR") { const u8 t = i.a & i.m; o.a = u8((t >> 1) | (c ? 0x80 : 0)); arr_tail(o.p, o.a, t, bcd); }
    else if (mn == "SBX") { const u8 t = i.a & i.x; o.x = u8(t - i.m); nz(o.p, o.x); setf(o.p, PC, t >= i.m); }
    // docs/01-nmos.md §7
    else if (mn == "ANE") { o.a = (i.a | ANE_MAGIC) & i.x & i.m; nz(o.p, o.a); }
    else if (mn == "LXA") { o.a = o.x = (i.a | LXA_MAGIC) & i.m; nz(o.p, o.a); }
    else if (mn == "SHA") { o.w = true; o.mem = i.a & i.x & u8(i.h + 1); }
    else if (mn == "SHS") { o.s = i.a & i.x; o.w = true; o.mem = o.s & u8(i.h + 1); }
    else if (mn == "SHY") { o.w = true; o.mem = i.y & u8(i.h + 1); }
    else if (mn == "SHX") { o.w = true; o.mem = i.x & u8(i.h + 1); }
    else return false;  // branches, JMP, JSR, RTS, JAM
    return true;
}

// ----------------------------------------------------------------------------
// Tables from docs/data
// ----------------------------------------------------------------------------
struct Row { std::string grp, mn, mode, flag; int bytes, cyc, cyp; };

static std::vector<std::string> split(const std::string& l) {
    std::vector<std::string> v(1);
    for (char ch : l) {
        if (ch == '\t') v.push_back("");
        else if (ch != '\r') v.back() += ch;
    }
    return v;
}

static bool load(const char* path, std::vector<std::vector<std::string>>& t) {
    std::ifstream f(path);
    if (!f) { std::printf("ERROR: missing %s\n", path); return false; }
    std::string l;
    std::getline(f, l);
    while (std::getline(f, l)) {
        t.push_back(split(l));
        if (t.back().size() != 8 || std::stoi(t.back()[0], nullptr, 16) != int(t.size()) - 1) {
            std::printf("ERROR: malformed line %d in %s\n", int(t.size()) + 1, path);
            return false;
        }
    }
    if (t.size() != 256) { std::printf("ERROR: %d lines in %s\n", int(t.size()), path); return false; }
    return true;
}

