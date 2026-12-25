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

// rm6502 decoder bench: 256 opcodes against docs/data and docs/01-nmos.md.
//
// For each opcode the following are checked:
//   group, mode, bytes, cycles, page-cross cycles       -> nmos_opcode_256.tsv
//   flags of the documented opcodes                     -> flag column of the same table
//   mnemonic -> class, registers read and written, expected flags (EXP table below)
//                + execution: the decoded fields, interpreted according to the package
//                format, must give the same result as the formulas of the documents.
//   opcode lists of docs/01-nmos.md §7, transcribed below: the 105 undocumented ones
//                are checked also without going through the table mnemonic.
// Internal negative check: every expected cell is altered and the comparison must fail;
// every row is compared with ALL the other mnemonics and must always fail.
//
// Exit: 0 = PASS, 1 = FAIL, 2 = input file missing or malformed.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <vector>

#include "Vrm6502_decode_tb.h"
#include "verilated.h"

double sc_time_stamp() { return 0; }

#include "doc_model.h"

// ----------------------------------------------------------------------------
// Decoder output
// ----------------------------------------------------------------------------
struct Dec {
    std::string grp, cls, mode, alu, rmw, fk, br;
    int bytes, cyc, cyp, rd, wr, pmask;
    bool nor_equal, nor_but_rmw, nor_noror;
};

static std::string text8(uint64_t v) {
    std::string s;
    for (int i = 7; i >= 0; --i) s += char((v >> (8 * i)) & 0xFF);
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

// {N,V,D,I,Z,C} -> P bits
static int flmask(int fl) {
    return ((fl & 32) ? PN : 0) | ((fl & 16) ? PV : 0) | ((fl & 8) ? PD : 0) |
           ((fl & 4) ? PI : 0) | ((fl & 2) ? PZ : 0) | ((fl & 1) ? PC : 0);
}

// ----------------------------------------------------------------------------
// Interpreter of the decoded fields, according to the package format
// ----------------------------------------------------------------------------
struct Sh { u8 v; bool c; };

static bool modify(const std::string& op, u8 v, bool c, Sh& o) {
    o.c = c;
    o.v = v;
    if (op == "NONE") return true;
    if (op == "ASL") { o.v = u8(v << 1); o.c = (v & 0x80) != 0; return true; }
    if (op == "ROL") { o.v = u8((v << 1) | (c ? 1 : 0)); o.c = (v & 0x80) != 0; return true; }
    if (op == "LSR") { o.v = u8(v >> 1); o.c = (v & 1) != 0; return true; }
    if (op == "ROR") { o.v = u8((v >> 1) | (c ? 0x80 : 0)); o.c = (v & 1) != 0; return true; }
    if (op == "INC") { o.v = u8(v + 1); return true; }
    if (op == "DEC") { o.v = u8(v - 1); return true; }
    return false;
}

static bool dec_exec(const Dec& k, const In& i, Out& o) {
    o.a = i.a; o.x = i.x; o.y = i.y; o.s = i.s; o.p = i.p; o.w = false; o.mem = 0;
    const bool c = (i.p & PC) != 0, d = (i.p & PD) != 0;

    u8 r = 0xFF;
    if (k.rd & RA) r &= i.a;
    if (k.rd & RX) r &= i.x;
    if (k.rd & RY) r &= i.y;
    if (k.rd & RS) r &= i.s;

    Sh sh;
    u8 m = i.m;
    bool cin = c;
    if (k.cls == "RMW") {                    // modification before the ALU
        if (!modify(k.rmw, i.m, c, sh)) return false;
        m = sh.v; cin = sh.c;
        o.w = true; o.mem = sh.v;
    }

    Ar q;
    q.v = (i.p & PV) != 0; q.c = cin;
    bool alu_c = false;   // C comes from the ALU
    bool alu_nz = false;  // N and Z come from the ALU (decimal), not from the final result
    if (k.alu == "R") q.r = r;
    else if (k.alu == "M") q.r = m;
    else if (k.alu == "OR") q.r = r | m;
    else if (k.alu == "AND") q.r = r & m;
    else if (k.alu == "EOR") q.r = r ^ m;
    else if (k.alu == "ADC") { q = adc(r, m, cin, d); alu_c = alu_nz = true; }
    else if (k.alu == "SBC") { q = sbc(r, m, cin, d); alu_c = alu_nz = true; }
    else if (k.alu == "CMP") { const bool v = q.v; q = adc(r, u8(~m), true, false); q.v = v; alu_c = true; }
    else if (k.alu == "MAG") q.r = u8((i.a | ((k.rd & RX) ? ANE_MAGIC : LXA_MAGIC)) & m & ((k.rd & RX) ? i.x : 0xFF));
    else if (k.alu == "SH") q.r = r & u8(i.h + 1);
    else return false;

    u8 v = q.r;
    const u8 t = q.r;
    bool cout = q.c;
    if (k.cls != "RMW") {                    // modification after the ALU
        if (!modify(k.rmw, v, c, sh)) return false;
        v = sh.v;
        if (!alu_c) cout = sh.c;
    }
    if (!alu_nz) { q.n = (v & 0x80) != 0; q.z = v == 0; }

    if (k.cls == "WRITE") { o.w = true; o.mem = v; v = r; }
    if (k.cls == "PUSH") { o.w = true; o.mem = (k.rd & RP) ? u8(i.p | 0x30) : v; }

    u8 p = i.p;
    if (k.wr & RP) p = i.m & PALL;
    else if (k.fk == "RES") { setf(p, PN, q.n); setf(p, PZ, q.z); setf(p, PC, cout); setf(p, PV, q.v); }
    else if (k.fk == "BIT") { setf(p, PN, (i.m & 0x80) != 0); setf(p, PV, (i.m & 0x40) != 0); setf(p, PZ, q.z); }
    else if (k.fk == "ANC") { setf(p, PN, q.n); setf(p, PZ, q.z); setf(p, PC, q.n); }
    else if (k.fk == "ARR") arr_tail(p, v, t);  // the rotation comes from the rmw field
    else if (k.fk == "CLR") p = 0;
    else if (k.fk == "SET") p = PALL;
    else return false;
    o.p = u8((i.p & ~k.pmask) | (p & k.pmask));

    if (k.wr & RA) o.a = v;
    if (k.wr & RX) o.x = v;
    if (k.wr & RY) o.y = v;
    if (k.wr & RS) o.s = v;
    return true;
}

// ----------------------------------------------------------------------------
// Expected values per mnemonic (docs/01-nmos.md §2, §4, §7)
// ----------------------------------------------------------------------------
struct Exp { const char* mn; const char* cls; int rd; int wr; int fl; };
#define NZ_ (PN | PZ)
#define NZC_ (PN | PZ | PC)
#define NVZC_ (PN | PV | PZ | PC)
static const Exp EXP[] = {
    {"LDA", "READ", 0, RA, NZ_},       {"LDX", "READ", 0, RX, NZ_},       {"LDY", "READ", 0, RY, NZ_},
    {"STA", "WRITE", RA, 0, 0},        {"STX", "WRITE", RX, 0, 0},        {"STY", "WRITE", RY, 0, 0},
    {"TAX", "IMP", RA, RX, NZ_},       {"TAY", "IMP", RA, RY, NZ_},       {"TXA", "IMP", RX, RA, NZ_},
    {"TYA", "IMP", RY, RA, NZ_},       {"TSX", "IMP", RS, RX, NZ_},       {"TXS", "IMP", RX, RS, 0},
    {"ORA", "READ", RA, RA, NZ_},      {"AND", "READ", RA, RA, NZ_},      {"EOR", "READ", RA, RA, NZ_},
    {"ADC", "READ", RA, RA, NVZC_},    {"SBC", "READ", RA, RA, NVZC_},    {"CMP", "READ", RA, 0, NZC_},
    {"CPX", "READ", RX, 0, NZC_},      {"CPY", "READ", RY, 0, NZC_},      {"BIT", "READ", RA, 0, PN | PV | PZ},
    {"ASL", "RMW", 0, 0, NZC_},        {"ROL", "RMW", 0, 0, NZC_},        {"LSR", "RMW", 0, 0, NZC_},
    {"ROR", "RMW", 0, 0, NZC_},        {"INC", "RMW", 0, 0, NZ_},         {"DEC", "RMW", 0, 0, NZ_},
    {"INX", "IMP", RX, RX, NZ_},       {"INY", "IMP", RY, RY, NZ_},       {"DEX", "IMP", RX, RX, NZ_},
    {"DEY", "IMP", RY, RY, NZ_},       {"CLC", "IMP", 0, 0, PC},          {"SEC", "IMP", 0, 0, PC},
    {"CLI", "IMP", 0, 0, PI},          {"SEI", "IMP", 0, 0, PI},          {"CLV", "IMP", 0, 0, PV},
    {"CLD", "IMP", 0, 0, PD},          {"SED", "IMP", 0, 0, PD},          {"NOP", "IMP", 0, 0, 0},
    {"BPL", "BRANCH", 0, 0, 0},        {"BMI", "BRANCH", 0, 0, 0},        {"BVC", "BRANCH", 0, 0, 0},
    {"BVS", "BRANCH", 0, 0, 0},        {"BCC", "BRANCH", 0, 0, 0},        {"BCS", "BRANCH", 0, 0, 0},
    {"BNE", "BRANCH", 0, 0, 0},        {"BEQ", "BRANCH", 0, 0, 0},        {"PHA", "PUSH", RA, 0, 0},
    {"PHP", "PUSH", RP, 0, 0},         {"PLA", "PULL", 0, RA, NZ_},       {"PLP", "PULL", 0, RP, PALL},
    {"JMP", "JMP", 0, 0, 0},           {"JSR", "JSR", 0, 0, 0},           {"RTS", "RTS", 0, 0, 0},
    {"RTI", "RTI", 0, RP, PALL},       {"BRK", "BRK", RP, 0, PI},
    {"SLO", "RMW", RA, RA, NZC_},      {"RLA", "RMW", RA, RA, NZC_},      {"SRE", "RMW", RA, RA, NZC_},
    {"RRA", "RMW", RA, RA, NVZC_},     {"DCP", "RMW", RA, 0, NZC_},       {"ISB", "RMW", RA, RA, NVZC_},
    {"SAX", "WRITE", RA | RX, 0, 0},   {"LAX", "READ", 0, RA | RX, NZ_},  {"LAS", "READ", RS, RA | RX | RS, NZ_},
    {"ANC", "READ", RA, RA, NZC_},     {"ALR", "READ", RA, RA, NZC_},     {"ARR", "READ", RA, RA, NVZC_},
    {"SBX", "READ", RA | RX, RX, NZC_}, {"ANE", "READ", RA | RX, RA, NZ_}, {"LXA", "READ", RA, RA | RX, NZ_},
    {"SHA", "WRITE", RA | RX, 0, 0},   {"SHS", "WRITE", RA | RX, RS, 0},  {"SHY", "WRITE", RY, 0, 0},
    {"SHX", "WRITE", RX, 0, 0},        {"JAM", "JAM", 0, 0, 0}};
static const int NEXP = int(sizeof(EXP) / sizeof(EXP[0]));

static const int NVEC = 4096;
static std::vector<In> vec;

static void make_vectors() {
    uint32_t s = 0x6502A5A5u;
    auto rnd = [&]() { s ^= s << 13; s ^= s >> 17; s ^= s << 5; return u8(s >> 11); };
    for (int n = 0; n < NVEC; ++n) {
        In i;
        i.a = rnd(); i.x = rnd(); i.y = rnd(); i.s = rnd();
        i.p = rnd() & PALL; i.m = rnd(); i.h = rnd();
        // one vector in eight has operand 00, one in eight FF: Z and C boundaries
        if ((n & 7) == 0) i.m = 0x00;
        if ((n & 7) == 1) i.m = 0xFF;
        vec.push_back(i);
    }
}

// Counts the errors of mnemonic `mn` on decoded row `k`
static int mnem_errors(const std::string& mn, const Dec& k, bool first_only, std::string* why) {
    int err = 0;
    auto bad = [&](const std::string& w) { ++err; if (why) *why += " [" + w + "]"; };

    const Exp* e = nullptr;
    for (int n = 0; n < NEXP; ++n) if (mn == EXP[n].mn) e = &EXP[n];
    if (!e) { bad("unknown mnemonic " + mn); return err; }

    std::string cls = e->cls;
    int rd = e->rd, wr = e->wr;
    const bool acc = k.mode == "acc";
    if (acc && (mn == "ASL" || mn == "LSR" || mn == "ROL" || mn == "ROR")) { cls = "IMP"; rd = wr = RA; }
    if (mn == "NOP" && k.mode != "imp") cls = "READ";

    if (k.cls != cls) bad("class " + k.cls + " expected " + cls);
    if (first_only && err) return err;
    if (k.rd != rd) bad("read " + std::to_string(k.rd) + " expected " + std::to_string(rd));
    if (k.wr != wr) bad("written " + std::to_string(k.wr) + " expected " + std::to_string(wr));
    if (k.pmask != e->fl) bad("flag " + std::to_string(k.pmask) + " expected " + std::to_string(e->fl));
    if (cls == "BRANCH" && k.br != mn) bad("branch " + k.br + " expected " + mn);
    if (first_only && err) return err;

    for (int n = 0; n < NVEC; ++n) {
        Out a, b;
        if (!doc_exec(mn, acc, vec[n], a)) break;  // control flow: no effect on the data
        if (!dec_exec(k, vec[n], b)) { bad("uninterpretable fields: " + k.alu + " " + k.rmw + " " + k.fk); break; }
        if (a.a != b.a || a.x != b.x || a.y != b.y || a.s != b.s || a.p != b.p || a.w != b.w || (a.w && a.mem != b.mem)) {
            bad("effect differs from the document, vector " + std::to_string(n));
            break;
        }
    }
    return err;
}

// ----------------------------------------------------------------------------
// Tables
// ----------------------------------------------------------------------------
// Table flag column -> mask and, for constants, source
static bool flagcol(const std::string& s, int& mask, std::string& fk) {
    fk = "";
    if (s == "-") mask = 0;
    else if (s == "NZ") mask = NZ_;
    else if (s == "NZC" || s == "N=0 ZC") mask = NZC_;
    else if (s == "NZC V") mask = NVZC_;
    else if (s == "N=M7 V=M6 Z") { mask = PN | PV | PZ; fk = "BIT"; }
    else if (s == "stack") mask = PALL;
    else if (s.size() == 3 && s[1] == '=' && (s[2] == '0' || s[2] == '1')) {
        mask = s[0] == 'C' ? PC : s[0] == 'I' ? PI : s[0] == 'D' ? PD : s[0] == 'V' ? PV : -1;
        if (mask < 0) return false;
        fk = s[2] == '0' ? "CLR" : "SET";
    }
    else return false;
    return true;
}

// Lists of docs/01-nmos.md §7: opcode, and mode where the document states it.
struct Doc04 { const char* mn; const char* grp; const char* ops; };
static const Doc04 DOC04[] = {
    {"SLO", "undocume", "03 07 0F 13 17 1B 1F"}, {"RLA", "undocume", "23 27 2F 33 37 3B 3F"},
    {"SRE", "undocume", "43 47 4F 53 57 5B 5F"}, {"RRA", "undocume", "63 67 6F 73 77 7B 7F"},
    {"DCP", "undocume", "C3 C7 CF D3 D7 DB DF"}, {"ISB", "undocume", "E3 E7 EF F3 F7 FB FF"},
    {"SAX", "undocume", "83 87 8F 97:zpy"},      {"LAX", "undocume", "A3 A7 AF B3 B7:zpy BF:aby"},
    {"LAS", "undocume", "BB:aby"},               {"ANC", "undocume", "0B:imm 2B:imm"},
    {"ALR", "undocume", "4B:imm"},               {"ARR", "undocume", "6B:imm"},
    {"SBX", "undocume", "CB:imm"},               {"SBC", "undocume", "EB:imm"},
    {"NOP", "undocume", "1A:imp 3A:imp 5A:imp 7A:imp DA:imp FA:imp"},
    {"NOP", "undocume", "80:imm 82:imm 89:imm C2:imm E2:imm"},
    {"NOP", "undocume", "04:zp 44:zp 64:zp 14:zpx 34:zpx 54:zpx 74:zpx D4:zpx F4:zpx 0C:abs"},
    {"NOP", "undocume", "1C:abx 3C:abx 5C:abx 7C:abx DC:abx FC:abx"},
    {"SHA", "unstable", "93:izy 9F:aby"},        {"SHS", "unstable", "9B:aby"},
    {"SHY", "unstable", "9C:abx"},               {"SHX", "unstable", "9E:aby"},
    {"ANE", "unstable", "8B"},                   {"LXA", "unstable", "AB"},
    {"JAM", "jam", "02 12 22 32 42 52 62 72 92 B2 D2 F2"}};

enum { C_GRP, C_MODE, C_BYTE, C_CYC, C_CYP, C_FLAG, C_MNEM, NCOL };
static const char* COLNAME[NCOL] = {"group", "mode", "bytes", "cycles", "cycles_page", "flags", "mnemonic"};

static int col_errors(int col, const Row& r, const Dec& k, std::string* why) {
    auto num = [&](int got, int want) {
        if (got == want) return 0;
        if (why) *why = " got " + std::to_string(got) + " expected " + std::to_string(want);
        return 1;
    };
    auto txt = [&](const std::string& got, const std::string& want) {
        if (got == want) return 0;
        if (why) *why = " got " + got + " expected " + want;
        return 1;
    };
    switch (col) {
        case C_GRP: return txt(k.grp, r.grp.substr(0, 8));
        case C_MODE: return txt(k.mode, r.mode);
        case C_BYTE: return num(k.bytes, r.bytes);
        case C_CYC: return num(k.cyc, r.cyc);
        case C_CYP: return num(k.cyp, r.cyp);
        case C_FLAG: {
            // illegal and unstable ones refer to docs/01-nmos.md §7: checked by the mnemonic column
            if (r.grp == "undocumented" || r.grp == "unstable") return txt(r.flag, "01-nmos.md");
            int mask;
            std::string fk;
            if (!flagcol(r.flag, mask, fk)) { if (why) *why = " flag column unreadable: " + r.flag; return 1; }
            if (fk != "" && k.fk != fk) return txt(k.fk, fk);
            return num(k.pmask, mask);
        }
        default: return mnem_errors(r.mn, k, false, why);
    }
}

int main(int argc, char** argv) {
    if (argc != 3) { std::printf("usage: %s nmos_opcode_256.tsv nmos_opcode.tsv\n", argv[0]); return 2; }
    std::vector<std::vector<std::string>> t256, t151;
    if (!load(argv[1], t256) || !load(argv[2], t151)) return 2;
    make_vectors();

    VerilatedContext ctx;
    Vrm6502_decode_tb top(&ctx);
    int fail = 0;

    std::vector<Row> rows;
    std::vector<Dec> dec;
    for (int op = 0; op < 256; ++op) {
        const std::vector<std::string>& c = t256[op];
        Row r;
        r.grp = c[1]; r.mn = c[2]; r.mode = c[3];
        r.bytes = std::stoi(c[4]); r.cyc = std::stoi(c[5]); r.cyp = std::stoi(c[6]);
        r.flag = c[7];
        rows.push_back(r);

        top.opcode = u8(op);
        top.eval();
        Dec k;
        k.grp = text8(top.t_grp); k.cls = text8(top.t_cls); k.mode = text8(top.t_mode);
        k.alu = text8(top.t_alu); k.rmw = text8(top.t_rmw); k.fk = text8(top.t_fk); k.br = text8(top.t_br);
        k.bytes = top.bytes; k.cyc = top.cyc; k.cyp = top.cyc_page;
        k.rd = top.q_rd; k.wr = top.q_wr; k.pmask = flmask(top.q_fl);
        k.nor_equal = top.nor_equal; k.nor_but_rmw = top.nor_equal_but_rmw; k.nor_noror = top.nor_rmw_noror;
        dec.push_back(k);
    }

    // 1. The 256 opcodes against the table and against the documents
    int good[NCOL] = {0}, opgood = 0;
    for (int op = 0; op < 256; ++op) {
        bool okrow = true;
        for (int col = 0; col < NCOL; ++col) {
            std::string why;
            if (col_errors(col, rows[op], dec[op], &why) == 0) { ++good[col]; continue; }
            okrow = false;
            ++fail;
            std::printf("FAIL %02X %s %s: %s%s\n", op, rows[op].mn.c_str(), rows[op].mode.c_str(), COLNAME[col], why.c_str());
        }
        if (okrow) ++opgood;
    }
    for (int col = 0; col < NCOL; ++col) std::printf("  %-13s %d/256\n", COLNAME[col], good[col]);
    std::printf("correct opcodes: %d/256, vectors per opcode: %d\n", opgood, NVEC);

    // 2. The 151 documented ones against nmos_opcode.tsv (cycles with the asterisks)
    int doc = 0, docgood = 0;
    for (int op = 0; op < 256; ++op) {
        const std::vector<std::string>& c = t151[op];
        const Dec& k = dec[op];
        if (c[1] == "-") {
            if (k.grp == "document") { ++fail; std::printf("FAIL %02X: documented for the RTL, not assigned in the manual\n", op); }
            continue;
        }
        ++doc;
        std::string cy = c[4];
        int stars = 0;
        while (!cy.empty() && cy.back() == '*') { cy.pop_back(); ++stars; }
        const int cyc = std::stoi(cy);
        bool ok = k.grp == "document" && k.mode == c[2] && k.bytes == std::stoi(c[3]) && k.cyc == cyc &&
                  mnem_errors(c[1], k, true, nullptr) == 0;
        if (stars == 2) ok = ok && k.cls == "BRANCH" && k.cyp == cyc;
        else ok = ok && k.cls != "BRANCH" && k.cyp == cyc + stars;
        if (ok) ++docgood;
        else { ++fail; std::printf("FAIL %02X %s: differs from nmos_opcode.tsv\n", op, c[1].c_str()); }
    }
    std::printf("documented against nmos_opcode.tsv: %d/%d\n", docgood, doc);
    if (doc != 151) { ++fail; std::printf("FAIL: expected 151 documented\n"); }

    // 3. HAS_ROR = 0 changes only the five RORs, and only the operation
    int norgood = 0;
    for (int op = 0; op < 256; ++op) {
        const Dec& k = dec[op];
        const bool ror = rows[op].grp == "documented" && rows[op].mn == "ROR";
        const bool ok = ror ? (!k.nor_equal && k.nor_but_rmw && k.nor_noror) : k.nor_equal;
        if (ok) ++norgood;
        else { ++fail; std::printf("FAIL %02X %s: effect of HAS_ROR=0\n", op, rows[op].mn.c_str()); }
    }
    std::printf("HAS_ROR=0: %d/256 as expected\n", norgood);

    // 4. Savestate: zero flip-flops, legal width
    if (top.ss_bits != 0 || top.ss_width != (top.ss_total ? top.ss_total : 1)) { ++fail; std::printf("FAIL savestate: decoder %u, width %u, total %u\n", top.ss_bits, top.ss_width, top.ss_total); }
    else std::printf("savestate: 0 flip-flops in the decoder, published width %u\n", top.ss_width);

    // 4b. The 105 undocumented ones against the lists of docs/01-nmos.md §7
    int und = 0, undgood = 0;
    bool listed[256] = {false};
    for (const Doc04& e : DOC04) {
        std::string w;
        for (const char* p = e.ops;; ++p) {
            if (*p && *p != ' ') { w += *p; continue; }
            if (!w.empty()) {
                const int op = std::stoi(w.substr(0, 2), nullptr, 16);
                const std::string md = w.size() > 3 ? w.substr(3) : "";
                const Dec& k = dec[op];
                ++und;
                const bool ok = !listed[op] && k.grp == e.grp && (md.empty() || k.mode == md) &&
                                mnem_errors(e.mn, k, true, nullptr) == 0;
                listed[op] = true;
                if (ok) ++undgood;
                else { ++fail; std::printf("FAIL %02X %s: differs from docs/04\n", op, e.mn); }
                w.clear();
            }
            if (!*p) break;
        }
    }
    for (int op = 0; op < 256; ++op)
        if (listed[op] != (t151[op][1] == "-")) { ++fail; std::printf("FAIL %02X: docs/01-nmos.md sec. 7 list and manual overlap\n", op); }
    std::printf("undocumented vs docs/04: %d/%d\n", undgood, und);
    if (und != 105) { ++fail; std::printf("FAIL: expected 105 undocumented\n"); }

    // 5. Negative check: every altered expected cell must make the comparison fail
    int neg = 0, negseen = 0;
    auto must_fail = [&](bool failed, int op, const char* what) {
        ++neg;
        if (failed) ++negseen;
        else { ++fail; std::printf("FAIL %02X: alteration not seen (%s)\n", op, what); }
    };
    for (int op = 0; op < 256; ++op) {
        const Row& r = rows[op];
        Row q = r; q.grp = r.grp == "documented" ? "undocumented" : "documented";
        must_fail(col_errors(C_GRP, q, dec[op], nullptr) != 0, op, "group");
        q = r; q.mode = r.mode == "abx" ? "aby" : "abx";
        must_fail(col_errors(C_MODE, q, dec[op], nullptr) != 0, op, "mode");
        q = r; q.bytes = r.bytes % 3 + 1;
        must_fail(col_errors(C_BYTE, q, dec[op], nullptr) != 0, op, "byte");
        q = r; q.cyc = r.cyc + 1;
        must_fail(col_errors(C_CYC, q, dec[op], nullptr) != 0, op, "cycles");
        q = r; q.cyp = r.cyp + 1;
        must_fail(col_errors(C_CYP, q, dec[op], nullptr) != 0, op, "cycles_page");
        q = r; q.flag = r.flag == "NZ" ? "NZC" : "NZ";
        must_fail(col_errors(C_FLAG, q, dec[op], nullptr) != 0, op, "flag");
    }
    std::printf("negative check, altered cells seen: %d/%d\n", negseen, neg);
    neg = negseen = 0;
    for (int op = 0; op < 256; ++op)
        for (int n = 0; n < NEXP; ++n)
            if (rows[op].mn != EXP[n].mn)
                must_fail(mnem_errors(EXP[n].mn, dec[op], true, nullptr) != 0, op, EXP[n].mn);
    std::printf("negative check, wrong mnemonics rejected: %d/%d\n", negseen, neg);

    // 6. Mutation of the decoded fields: every wrong value of a field must be
    //    seen, except where the field has no effect by construction (rules below).
    const char* CLS[] = {"READ", "WRITE", "RMW", "IMP", "BRANCH", "JMP", "JAM", "PUSH", "PULL", "JSR", "RTS", "RTI", "BRK"};
    const char* ALU[] = {"OR", "AND", "EOR", "ADC", "R", "M", "CMP", "SBC", "MAG", "SH"};
    const char* RMW[] = {"ASL", "ROL", "LSR", "ROR", "NONE", "NOROR", "DEC", "INC"};
    const char* FK[] = {"RES", "BIT", "ANC", "ARR", "CLR", "SET"};
    const char* BR[] = {"BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ"};
    int mut = 0, seen = 0, inert = 0;
    for (int op = 0; op < 256; ++op) {
        const Dec& k = dec[op];
        const std::string& mn = rows[op].mn;
        const int data = RA | RX | RY | RS;
        // no data out of the ALU: control flow, P, constants on the flags, NOP
        const bool nodata = k.cls == "BRANCH" || k.cls == "JMP" || k.cls == "JSR" || k.cls == "RTS" || k.cls == "RTI" ||
                            k.cls == "BRK" || k.cls == "JAM" || (k.rd & RP) || (k.wr & RP) ||
                            ((k.cls == "IMP" || k.cls == "READ") && !(k.wr & data) &&
                             (k.pmask == 0 || k.fk == "CLR" || k.fk == "SET"));
        auto mutate = [&](const char* field, const std::string& from, const std::string& to, const Dec& m, bool allowed) {
            if (from == to) return;
            ++mut;
            if (mnem_errors(mn, m, true, nullptr) != 0) { ++seen; return; }
            if (allowed) { ++inert; return; }
            ++fail;
            std::printf("FAIL %02X %s: field %s from %s to %s not seen\n", op, mn.c_str(), field, from.c_str(), to.c_str());
        };
        for (const char* v : CLS) { Dec m = k; m.cls = v; mutate("cls", k.cls, v, m, false); }
        for (const char* v : ALU) {
            Dec m = k; m.alu = v;
            const std::string w = v;
            // without registers R = FF: R & M and M are the same thing
            const bool same = !(k.rd & data) && ((k.alu == "M" && w == "AND") || (k.alu == "AND" && w == "M"));
            mutate("alu", k.alu, w, m, nodata || same);
        }
        for (const char* v : RMW) { Dec m = k; m.rmw = v; mutate("rmw", k.rmw, v, m, nodata); }
        for (const char* v : FK) {
            Dec m = k; m.fk = v;
            const std::string w = v;
            const bool none = k.pmask == 0 || (k.wr & RP);
            const bool anc = k.fk == "RES" && w == "ANC" && !(k.pmask & PC);          // C untouched
            const bool bit = k.fk == "RES" && w == "BIT" && k.pmask == NZ_ && k.alu == "M" && k.cls != "RMW";  // result = M
            // without registers the result is FF: N, and bits 6 and 5 of ARR, are constant
            const bool ff = (mn == "SEC" && (w == "ANC" || w == "ARR")) || (mn == "CLV" && w == "ARR");
            // LXA: bit 7 of the constant EE is 1, so N = M7 anyway
            const bool lxa = mn == "LXA" && w == "BIT" && (LXA_MAGIC & 0x80);
            mutate("fk", k.fk, w, m, none || anc || bit || ff || lxa);
        }
        for (const char* v : BR) { Dec m = k; m.br = v; mutate("br", k.br, v, m, k.cls != "BRANCH"); }
        for (int b = 0; b < 5; ++b) {
            Dec m = k; m.rd ^= 1 << b; mutate("rd", "", "bit " + std::to_string(b), m, false);
            m = k; m.wr ^= 1 << b; mutate("wr", "", "bit " + std::to_string(b), m, false);
        }
        for (int b : {PN, PV, PD, PI, PZ, PC}) { Dec m = k; m.pmask ^= b; mutate("fl", "", "bit " + std::to_string(b), m, false); }
    }
    std::printf("field mutations: %d, seen %d, no effect by construction %d\n", mut, seen, inert);

    top.final();
    std::printf("%s (%d errors)\n", fail ? "FAIL" : "PASS", fail);
    return fail ? 1 : 0;
}
