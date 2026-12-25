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

// 65816 bench: rm6502 with C816 = 1 (one cen = one bus cycle).
//
// The model (struct Model) is written from docs/04-65816.md and the tables 65816_opcode.tsv /
// 65816_bus.tsv: it generates cycle by cycle the 24-bit address, VDA, VPA, VPB, MLB, RWB and data,
// with the interrupts of docs/04-65816.md §5 (IRQ in the last cycle, NMI with the edge by the
// next-to-last, WAI), the reset and the ABORT (§6). The DUT is compared with the model on every
// cycle, and in the registers at every instruction boundary (read from the savestate chain, after
// the T0 that makes them visible).
//
// Tests: T tables; A every opcode, native and emulation; B arithmetic (ADC, SBC at 8 and 16 bits,
// binary and decimal); C instruction chains with IRQ and NMI; D interrupts in every cycle, expected
// results written from docs/04-65816.md §5; W WAI and STP; E savestate in every cycle and bit by
// bit; F reset; G ABORT in every cycle; M MVN and MVP interrupted; K boundaries (bank at xxFFFF,
// [d] with DL = 0).
// Exit: 0 = PASS, 1 = FAIL, 2 = malformed inputs.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "Vrm6502_816_tb.h"
#include "verilated.h"

double sc_time_stamp() { return 0; }

typedef uint8_t u8;
typedef uint16_t u16;
typedef uint32_t u32;

static uint64_t rs = 0x816C0DE13579BDFULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }
static u16 rnd16() { return u16(rnd()); }
static u8 edge8() {
    static const u8 v[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    return (rnd() & 3) ? rnd8() : v[rnd() % 6];
}
static u16 edge16() {
    static const u16 v[] = {0x0000, 0x0001, 0x00FF, 0x0100, 0x7FFF, 0x8000, 0xFFFE, 0xFFFF};
    return (rnd() & 3) ? rnd16() : v[rnd() % 8];
}

static int fail = 0;
static const int MAXMSG = 60;

// ----------------------------------------------------------------------------
// Tables
// ----------------------------------------------------------------------------
struct Op { std::string mn, mode, blk; int cyc = 0, bytes = 0; };
static Op tab[256];
struct BusRow { std::string blk, cyc, vpb, mlb, vda, vpa, addr, rwb; };
static std::vector<BusRow> bus;

static std::vector<std::string> split(const std::string& l) {
    std::vector<std::string> c;
    std::string cur;
    for (char ch : l) {
        if (ch == '\t') { c.push_back(cur); cur.clear(); }
        else if (ch != '\r') cur += ch;
    }
    c.push_back(cur);
    return c;
}
static bool in(const std::string& s, const char* list) {
    const std::string l = std::string(" ") + list + " ";
    return l.find(" " + s + " ") != std::string::npos;
}

static bool load_tables(const char* opath, const char* bpath) {
    std::ifstream fo(opath), fb(bpath);
    if (!fo || !fb) { std::printf("ERROR: tables\n"); return false; }
    std::string l;
    std::getline(fo, l);
    int n = 0;
    while (std::getline(fo, l)) {
        const auto c = split(l);
        if (c.size() < 6 || std::stoi(c[0], nullptr, 16) != n) { std::printf("ERROR: line %d\n", n); return false; }
        tab[n].mn = c[1]; tab[n].mode = c[2]; tab[n].cyc = std::stoi(c[3]); tab[n].bytes = std::stoi(c[4]); tab[n].blk = c[5];
        ++n;
    }
    std::getline(fb, l);
    while (std::getline(fb, l)) {
        const auto c = split(l);
        if (c.size() < 12) continue;
        bus.push_back({c[0], c[3], c[5], c[6], c[7], c[8], c[9], c[11]});
    }
    return n == 256 && bus.size() == 300;
}

// ----------------------------------------------------------------------------
// Lines, one per cycle (1 = high)
// ----------------------------------------------------------------------------
static int li(const std::vector<u8>& v, int c) { return (c >= 0 && c < int(v.size())) ? v[c] : 1; }
struct Lines {
    std::vector<u8> irq, nmi, abt;
    void init(int n) { irq.assign(n, 1); nmi.assign(n, 1); abt.assign(n, 1); }
};

// ----------------------------------------------------------------------------
// Model
// ----------------------------------------------------------------------------
enum { PC_ = 0x01, PZ = 0x02, PI = 0x04, PD = 0x08, PX = 0x10, PM = 0x20, PV = 0x40, PN = 0x80 };
enum { SQ_NO = 0, SQ_IRQ = 1, SQ_NMI = 2, SQ_ABT = 3, SQ_RES = 4 };

struct Regs { u16 a, x, y, s, d; u8 db, pb, p; bool e; };
static bool operator==(const Regs& u, const Regs& v) {
    return u.a == v.a && u.x == v.x && u.y == v.y && u.s == v.s && u.d == v.d && u.db == v.db && u.pb == v.pb && u.p == v.p && u.e == v.e;
}

struct Cyc {
    u32 a = 0;
    u8 vda = 0, vpa = 0, vpb = 1, mlb = 1, rw = 1, d = 0, op = 0;
    bool t0 = false;      // fetch or cycle 1 of a sequence: start of a unit
    bool chk = false;     // compare the registers after this cycle
    Regs r{};             // registers at the start of the unit (visible after this T0)
    const char* sym = "";
};

struct Model {
    u16 a = 0, x = 0, y = 0, s = 0x01FF, d = 0, pc = 0;
    u8 db = 0, pb = 0, p = 0x34;
    bool e = true;
    u32 seed = 1;
    std::unordered_map<u32, u8> wm;
    std::vector<Cyc> exp;
    const Lines* L = nullptr;
    bool nmi_s = true, nmi_p = false, abq = false;
    bool nmi_pb = false, nmi_ev = false;    // pending before the close of the last cycle; edge within it
    int pend = SQ_NO;
    u8 op = 0;
    u32 lastA = 0;
    u32 nextA = 0;     // address of the T0 after an aborted instruction
    u16 ipc = 0;
    int cap = 1 << 30; // cycle limit (WAI, STP)
    struct Stat { long irq = 0, nmi = 0, abt = 0, wai = 0, mv = 0, dec = 0, e = 0; } st;

    Regs regs() const { return Regs{a, x, y, s, d, db, pb, p, e}; }
    void set(const Regs& r) { a = r.a; x = r.x; y = r.y; s = r.s; d = r.d; db = r.db; pb = r.pb; p = r.p; e = r.e; }
    bool m16() const { return !e && !(p & PM); }
    bool x16() const { return !e && !(p & PX); }
    void setf(u8 f, bool v) { p = v ? u8(p | f) : u8(p & ~f); }
    bool full() const { return int(exp.size()) >= cap; }

    u8 mr(u32 ad) {
        ad &= 0xFFFFFF;
        auto it = wm.find(ad);
        if (it != wm.end()) return it->second;
        u32 h = (ad ^ seed) * 0x9E3779B1u;
        h ^= h >> 15; h *= 0x85EBCA77u; h ^= h >> 13;
        return u8(h);
    }
    void mw(u32 ad, u8 v) { wm[ad & 0xFFFFFF] = v; }

    // one cycle; at its close the lines are sampled as the chip does (NMI on edge, ABORT on pulse)
    u8 cyc(u32 ad, int vda, int vpa, int rw, u8 wv, int vpb, int mlb, const char* sym, bool t0 = false) {
        ad &= 0xFFFFFF;
        Cyc c;
        c.a = ad; c.vda = u8(vda); c.vpa = u8(vpa); c.vpb = u8(vpb); c.mlb = u8(mlb); c.rw = u8(rw); c.op = op; c.sym = sym; c.t0 = t0;
        u8 v;
        if (rw) v = (vda || vpa) ? mr(ad) : rnd8();
        else { v = wv; if (vda || vpa) mw(ad, wv); }
        c.d = v;
        exp.push_back(c);
        lastA = ad;
        const int t = int(exp.size()) - 1;
        nmi_pb = nmi_p;
        const bool nl = li(L->nmi, t) != 0;
        nmi_ev = nmi_s && !nl;
        if (nmi_ev) nmi_p = true;
        nmi_s = nl;
        if (!li(L->abt, t)) abq = true;
        return v;
    }
    int tlast() const { return int(exp.size()) - 1; }
    void io(u32 ad, const char* sym = "IO") { cyc(ad, 0, 0, 1, 0, 1, 1, sym); }
    void ioh(const char* sym = "IO") { io(lastA, sym); }
    u8 prog(const char* sym) { const u8 v = cyc((u32(pb) << 16) | pc, 0, 1, 1, 0, 1, 1, sym); pc = u16(pc + 1); return v; }
    u8 prog0(const char* sym) { return cyc((u32(pb) << 16) | pc, 0, 1, 1, 0, 1, 1, sym); }   // no PC+1
    u8 rd(u32 ad, const char* sym) { return cyc(ad, 1, 0, 1, 0, 1, 1, sym); }
    void wr(u32 ad, u8 v, const char* sym) { cyc(ad, 1, 0, 0, v, 1, 1, sym); }

    // stack: s16 = 16-bit S (native, or the exceptions in emulation), otherwise page 1
    void push(u8 v, bool s16, const char* sym) { wr(s, v, sym); s = s16 ? u16(s - 1) : u16(0x0100 | u8(s - 1)); }
    u8 pull(bool s16, const char* sym) { s = s16 ? u16(s + 1) : u16(0x0100 | u8(s + 1)); return rd(s, sym); }

    // direct page
    bool dl0() const { return (d & 0xFF) == 0; }
    u16 dpa(u8 off, u16 ix, bool w6502) const {
        if (e && dl0() && w6502) return u16((d & 0xFF00) | u8(off + ix));
        return u16(d + off + ix);
    }
    static u16 inc16(u16 v, bool wrap) { return wrap ? u16((v & 0xFF00) | u8(v + 1)) : u16(v + 1); }

    // ---- arithmetic (docs/04-65816.md §4) ----
    void nz(u16 v, bool w) { setf(PN, w ? (v & 0x8000) : (v & 0x80)); setf(PZ, w ? v == 0 : (v & 0xFF) == 0); }
    u16 addsub(u16 r, u16 m, bool w, bool sub) {
        const u32 mask = w ? 0xFFFF : 0xFF, sign = w ? 0x8000 : 0x80;
        r &= mask; m &= mask;
        const bool c = p & PC_;
        if (!(p & PD)) {
            const u32 mm = sub ? (~m & mask) : m;
            const u32 t = r + mm + (c ? 1 : 0);
            setf(PV, (~(r ^ mm) & (r ^ t) & sign) != 0);
            setf(PC_, t > mask);
            const u16 res = u16(t & mask);
            nz(res, w);
            return res;
        }
        ++st.dec;
        const int nd = w ? 4 : 2;
        int cy = sub ? (c ? 0 : 1) : (c ? 1 : 0);
        u32 res = 0;
        int top3 = 0;
        for (int i = 0; i < nd; ++i) {
            const int ai = (r >> (4 * i)) & 15, mi = (m >> (4 * i)) & 15;
            int dg;
            if (!sub) {
                const int raw = ai + mi + cy;
                top3 = (raw >> 3) & 1;
                if (raw > 9) { dg = (raw + 6) & 15; cy = 1; } else { dg = raw & 15; cy = 0; }
            }
            else {
                const int raw = ai - mi - cy;
                top3 = ((raw & 15) >> 3) & 1;
                if (raw < 0) { dg = (raw - 6) & 15; cy = 1; } else { dg = raw & 15; cy = 0; }
            }
            res |= u32(dg) << (4 * i);
        }
        const int rs_ = (r & sign) ? 1 : 0, ms = (m & sign) ? 1 : 0;
        setf(PV, sub ? ((rs_ ^ ms) & (rs_ ^ top3)) : (!(rs_ ^ ms) & (rs_ ^ top3)));
        setf(PC_, sub ? cy == 0 : cy == 1);
        nz(u16(res), w);
        return u16(res);
    }
    void cmp(u16 r, u16 m, bool w) {
        const u32 mask = w ? 0xFFFF : 0xFF;
        r &= mask; m &= mask;
        setf(PC_, r >= m);
        nz(u16((r - m) & mask), w);
    }
    u16 shift(const std::string& mn, u16 v, bool w) {
        const u16 hb = w ? 0x8000 : 0x80;
        const u16 mask = w ? 0xFFFF : 0xFF;
        u16 r = v & mask;
        const bool c = p & PC_;
        if (mn == "ASL") { setf(PC_, r & hb); r = u16((r << 1) & mask); }
        else if (mn == "LSR") { setf(PC_, r & 1); r = u16(r >> 1); }
        else if (mn == "ROL") { const bool o = r & hb; r = u16(((r << 1) | (c ? 1 : 0)) & mask); setf(PC_, o); }
        else if (mn == "ROR") { const bool o = r & 1; r = u16((r >> 1) | (c ? hb : 0)); setf(PC_, o); }
        else if (mn == "INC") r = u16((r + 1) & mask);
        else if (mn == "DEC") r = u16((r - 1) & mask);
        nz(r, w);
        return r;
    }
    // A/X/Y register at its width
    void seta(u16 v, bool w) { a = w ? v : u16((a & 0xFF00) | (v & 0xFF)); }
    void setxy(u16& r, u16 v, bool w) { r = w ? v : u16(v & 0xFF); }

    // normalization: E = 1 => M = X = 1, S high byte 01; X = 1 => high bytes of X and Y at 0
    void norm() {
        if (e) { p |= PM | PX; s = u16(0x0100 | (s & 0xFF)); }
        if (p & PX) { x &= 0xFF; y &= 0xFF; }
    }

    // ---- effective address of the modes with data; cls 0 read, 1 write, 2 RMW ----
    bool dpk = false;      // +1 in bank 0 at 16 bits (direct page, stack)
    u32 eaddr(const std::string& md, int cls) {
        dpk = false;
        const bool xw = x16();
        if (md == "a" || md == "a,x" || md == "a,y") {
            const u8 lo = prog("AAL"), hi = prog("AAH");
            const u16 aa = u16(lo | (hi << 8));
            if (md == "a") return (u32(db) << 16) + aa;
            const u16 ix = md == "a,x" ? x : y;
            const bool cross = (lo + (ix & 0xFF)) > 0xFF;
            if (cross || cls != 0 || xw) io((u32(db) << 16) | (u32(hi) << 8) | u8(lo + ix), "IO idx");
            return ((u32(db) << 16) + aa + ix) & 0xFFFFFF;
        }
        if (md == "al" || md == "al,x") {
            const u8 lo = prog("AAL"), hi = prog("AAH"), bk = prog("AAB");
            u32 ea = (u32(bk) << 16) | u32(lo | (hi << 8));
            if (md == "al,x") ea = (ea + x) & 0xFFFFFF;
            return ea;
        }
        if (md == "d,s" || md == "(d,s),y") {
            const u8 so = prog("SO");
            ioh();
            const u16 pa = u16(s + so);
            if (md == "d,s") { dpk = true; return pa; }
            const u8 lo = rd(pa, "AAL"), hi = rd(u16(pa + 1), "AAH");
            ioh();
            return ((u32(db) << 16) + u32(lo | (hi << 8)) + y) & 0xFFFFFF;
        }
        // direct page
        const u8 dd = prog("DO");
        if (!dl0()) ioh("IO DL");
        if (md == "d") { dpk = true; return dpa(dd, 0, true); }
        if (md == "d,x" || md == "d,y") { ioh(); dpk = true; return dpa(dd, md == "d,x" ? x : y, true); }
        u16 pa;
        bool w6502 = true;
        if (md == "(d,x)") { ioh(); pa = dpa(dd, x, true); }
        else if (md == "[d]" || md == "[d],y") { pa = dpa(dd, 0, false); w6502 = false; }
        else pa = dpa(dd, 0, true);
        const bool wrap = e && dl0() && w6502;
        const u8 lo = rd(pa, "AAL"), hi = rd(inc16(pa, wrap), "AAH");
        const u16 aa = u16(lo | (hi << 8));
        if (md == "(d)" || md == "(d,x)") return (u32(db) << 16) + aa;
        if (md == "(d),y") {
            const bool cross = (lo + (y & 0xFF)) > 0xFF;
            if (cross || cls != 0 || xw) io((u32(db) << 16) | (u32(hi) << 8) | u8(lo + y), "IO idx");
            return ((u32(db) << 16) + aa + y) & 0xFFFFFF;
        }
        const u8 bk = rd(u16(pa + 2), "AAB");
        u32 ea = (u32(bk) << 16) | aa;
        if (md == "[d],y") ea = (ea + y) & 0xFFFFFF;
        return ea;
    }
    u32 ea1(u32 ea) const { return dpk ? u32(u16(ea + 1)) : ((ea + 1) & 0xFFFFFF); }

    // ---- one instruction ----
    u8 p_late = 0;
    bool late_p = false;        // RMW after the modify, RTI after cycle 3: P stays even with ABORT
    bool late_pbz = false;      // BRK, COP: ABORT after cycle 2, PBR = 00 (note 3)
    bool late_id = false;       // I = 1, D = 0 written with P (choice: they stay after P is written)
    void instr() {
        const Regs r0 = regs();
        ipc = pc;
        late_p = false; late_pbz = false; late_id = false;
        op = cyc((u32(pb) << 16) | pc, 1, 1, 1, 0, 1, 1, "OP", true);
        exp.back().r = r0;
        exp.back().chk = true;
        pc = u16(pc + 1);
        const Op& t = tab[op];
        const std::string& mn = t.mn;
        const std::string& md = t.mode;
        const bool mw16 = m16(), xw16 = x16();
        const u8 p_old = p;
        bool oldi = false;
        const bool s16x = !e || in(mn, "PEA PEI PER PHD PLD JSL RTL PLB") || op == 0xFC;

        if (in(mn, "LDA LDX LDY ADC SBC AND ORA EOR CMP CPX CPY BIT")) {
            const bool w = in(mn, "LDX LDY CPX CPY") ? xw16 : mw16;
            u16 v;
            if (md == "#") { v = prog("IDL"); if (w) v = u16(v | (prog("IDH") << 8)); }
            else {
                const u32 ea = eaddr(md, 0);
                v = rd(ea, "DL");
                if (w) v = u16(v | (rd(ea1(ea), "DH") << 8));
            }
            if (mn == "LDA") { seta(v, w); nz(v, w); }
            else if (mn == "LDX") { setxy(x, v, w); nz(v, w); }
            else if (mn == "LDY") { setxy(y, v, w); nz(v, w); }
            else if (mn == "ADC" || mn == "SBC") seta(addsub(a, v, w, mn == "SBC"), w);
            else if (mn == "AND") { const u16 r = u16(a & v); seta(r, w); nz(r, w); }
            else if (mn == "ORA") { const u16 r = u16(a | v); seta(r, w); nz(r, w); }
            else if (mn == "EOR") { const u16 r = u16(a ^ v); seta(r, w); nz(r, w); }
            else if (mn == "CMP") cmp(a, v, w);
            else if (mn == "CPX") cmp(x, v, w);
            else if (mn == "CPY") cmp(y, v, w);
            else {   // BIT; BIT # only Z (docs/04-65816.md §4)
                setf(PZ, w ? (a & v) == 0 : (a & v & 0xFF) == 0);
                if (md != "#") { setf(PN, w ? (v & 0x8000) : (v & 0x80)); setf(PV, w ? (v & 0x4000) : (v & 0x40)); }
            }
        }
        else if (in(mn, "STA STX STY STZ")) {
            const bool w = in(mn, "STX STY") ? xw16 : mw16;
            const u16 v = mn == "STA" ? a : mn == "STX" ? x : mn == "STY" ? y : 0;
            const u32 ea = eaddr(md, 1);
            wr(ea, u8(v), "W DL");
            if (w) wr(ea1(ea), u8(v >> 8), "W DH");
        }
        else if (in(mn, "ASL LSR ROL ROR INC DEC TSB TRB") && md != "A" && md != "i") {
            const bool w = mw16;
            const u32 ea = eaddr(md, 2);
            const u32 e1 = ea1(ea);
            u16 v = cyc(ea, 1, 0, 1, 0, 1, 0, "R DL");
            if (w) v = u16(v | (cyc(e1, 1, 0, 1, 0, 1, 0, "R DH") << 8));
            if (e) cyc(lastA, 0, 0, 0, u8(v), 1, 0, "MOD W");       // emulation: old value (note 17)
            else cyc(lastA, 0, 0, 1, 0, 1, 0, "MOD");
            u16 nv;
            if (mn == "TSB" || mn == "TRB") {
                setf(PZ, w ? (a & v) == 0 : (a & v & 0xFF) == 0);
                nv = mn == "TSB" ? u16(v | a) : u16(v & ~a);
                if (!w) nv &= 0xFF;
            }
            else nv = shift(mn, v, w);
            if (!abq) { late_p = true; p_late = p; }               // note 3: P changes after modify
            if (w) cyc(e1, 1, 0, 0, u8(nv >> 8), 1, 0, "W DH");
            cyc(ea, 1, 0, 0, u8(nv), 1, 0, "W DL");
        }
        else if (md == "A" || (md == "i" && in(mn, "INX INY DEX DEY"))) {
            io((u32(pb) << 16) | pc);
            if (md == "A") seta(shift(mn, a, mw16), mw16);
            else if (mn == "INX") { setxy(x, u16(x + 1), xw16); nz(x, xw16); }
            else if (mn == "DEX") { setxy(x, u16(x - 1), xw16); nz(x, xw16); }
            else if (mn == "INY") { setxy(y, u16(y + 1), xw16); nz(y, xw16); }
            else { setxy(y, u16(y - 1), xw16); nz(y, xw16); }
        }
        else if (in(mn, "TAX TAY TXA TYA TSX TXS TXY TYX TCD TDC TCS TSC")) {
            io((u32(pb) << 16) | pc);
            if (mn == "TAX") { setxy(x, a, xw16); nz(x, xw16); }
            else if (mn == "TAY") { setxy(y, a, xw16); nz(y, xw16); }
            else if (mn == "TXA") { seta(x, mw16); nz(x, mw16); }
            else if (mn == "TYA") { seta(y, mw16); nz(y, mw16); }
            else if (mn == "TSX") { setxy(x, s, xw16); nz(s, xw16); }
            else if (mn == "TXS") s = e ? u16(0x0100 | (x & 0xFF)) : x;
            else if (mn == "TXY") { setxy(y, x, xw16); nz(x, xw16); }
            else if (mn == "TYX") { setxy(x, y, xw16); nz(y, xw16); }
            else if (mn == "TCD") { d = a; nz(a, true); }
            else if (mn == "TDC") { a = d; nz(d, true); }
            else if (mn == "TCS") s = e ? u16(0x0100 | (a & 0xFF)) : a;
            else { a = s; nz(s, true); }
        }
        else if (in(mn, "CLC SEC CLI SEI CLD SED CLV NOP XCE")) {
            io((u32(pb) << 16) | pc);
            if (mn == "CLC") setf(PC_, false);
            else if (mn == "SEC") setf(PC_, true);
            else if (mn == "CLI") { setf(PI, false); oldi = true; }
            else if (mn == "SEI") { setf(PI, true); oldi = true; }
            else if (mn == "CLD") setf(PD, false);
            else if (mn == "SED") setf(PD, true);
            else if (mn == "CLV") setf(PV, false);
            else if (mn == "XCE") { const bool c = p & PC_; setf(PC_, e); e = c; }
        }
        else if (mn == "XBA") {
            io((u32(pb) << 16) | pc); ioh();
            a = u16((a >> 8) | (a << 8));
            nz(a & 0xFF, false);
        }
        else if (mn == "WDM") { io((u32(pb) << 16) | pc); pc = u16(pc + 1); }
        else if (mn == "REP" || mn == "SEP") {
            const u8 v = prog("IDL");
            ioh();
            p = mn == "REP" ? u8(p & ~v) : u8(p | v);
            oldi = true;
        }
        else if (in(mn, "BPL BMI BVC BVS BCC BCS BNE BEQ BRA")) {
            const u8 off = prog("OFF");
            bool tk = true;
            if (mn == "BPL") tk = !(p & PN); else if (mn == "BMI") tk = p & PN;
            else if (mn == "BVC") tk = !(p & PV); else if (mn == "BVS") tk = p & PV;
            else if (mn == "BCC") tk = !(p & PC_); else if (mn == "BCS") tk = p & PC_;
            else if (mn == "BNE") tk = !(p & PZ); else if (mn == "BEQ") tk = p & PZ;
            if (tk) {
                const u16 tg = u16(pc + int8_t(off));
                ioh();
                if (e && (tg & 0xFF00) != (pc & 0xFF00)) ioh();      // note 6
                pc = tg;
            }
        }
        else if (mn == "BRL") {
            const u8 lo = prog("OFFL"), hi = prog("OFFH");
            ioh();
            pc = u16(pc + (lo | (hi << 8)));
        }
        else if (mn == "JMP" || mn == "JSR" || mn == "JSL") {
            if (op == 0x4C) { const u8 lo = prog("PCL"); const u8 hi = prog0("PCH"); pc = u16(lo | (hi << 8)); }
            else if (op == 0x5C) { const u8 lo = prog("PCL"), hi = prog("PCH"), bk = prog0("PBR"); pc = u16(lo | (hi << 8)); pb = bk; }
            else if (op == 0x6C || op == 0xDC) {
                const u8 lo = prog("AAL"), hi = prog("AAH");
                const u16 aa = u16(lo | (hi << 8));
                const u8 nl = rd(aa, "PCL"), nh = rd(u16(aa + 1), "PCH");
                if (op == 0xDC) pb = rd(u16(aa + 2), "PBR");
                pc = u16(nl | (nh << 8));
            }
            else if (op == 0x7C) {
                const u8 lo = prog("AAL"), hi = prog0("AAH");
                ioh();
                const u16 pa = u16((lo | (hi << 8)) + x);
                const u8 nl = cyc((u32(pb) << 16) | pa, 0, 1, 1, 0, 1, 1, "PCL");
                const u8 nh = cyc((u32(pb) << 16) | u16(pa + 1), 0, 1, 1, 0, 1, 1, "PCH");
                pc = u16(nl | (nh << 8));
            }
            else if (op == 0x20) {
                const u8 lo = prog("PCL"), hi = prog0("PCH");
                ioh();
                push(u8(pc >> 8), s16x, "W PCH"); push(u8(pc), s16x, "W PCL");
                pc = u16(lo | (hi << 8));
            }
            else if (op == 0xFC) {
                const u8 lo = prog("AAL");
                push(u8(pc >> 8), s16x, "W PCH"); push(u8(pc), s16x, "W PCL");
                const u8 hi = prog0("AAH");
                ioh();
                const u16 pa = u16((lo | (hi << 8)) + x);
                const u8 nl = cyc((u32(pb) << 16) | pa, 0, 1, 1, 0, 1, 1, "PCL");
                const u8 nh = cyc((u32(pb) << 16) | u16(pa + 1), 0, 1, 1, 0, 1, 1, "PCH");
                pc = u16(nl | (nh << 8));
            }
            else {   // JSL 22
                const u8 lo = prog("PCL"), hi = prog("PCH");
                push(pb, s16x, "W PBR");
                ioh();
                const u8 bk = prog0("PBR");
                push(u8(pc >> 8), s16x, "W PCH"); push(u8(pc), s16x, "W PCL");
                pc = u16(lo | (hi << 8)); pb = bk;
            }
        }
        else if (in(mn, "PHA PHX PHY PHD PHB PHK PHP")) {
            io((u32(pb) << 16) | pc);
            u16 v; bool w;
            if (mn == "PHA") { v = a; w = mw16; } else if (mn == "PHX") { v = x; w = xw16; } else if (mn == "PHY") { v = y; w = xw16; }
            else if (mn == "PHD") { v = d; w = true; } else if (mn == "PHB") { v = db; w = false; } else if (mn == "PHK") { v = pb; w = false; }
            else { v = e ? u8((p & 0xCF) | 0x30) : p; w = false; }
            if (w) push(u8(v >> 8), s16x, "W H");
            push(u8(v), s16x, "W L");
        }
        else if (in(mn, "PLA PLX PLY PLD PLB PLP")) {
            io((u32(pb) << 16) | pc); ioh();
            bool w = mn == "PLA" ? mw16 : (mn == "PLX" || mn == "PLY") ? xw16 : mn == "PLD";
            u16 v = pull(s16x, "R L");
            if (w) v = u16(v | (pull(s16x, "R H") << 8));
            if (mn == "PLA") { seta(v, w); nz(v, w); }
            else if (mn == "PLX") { setxy(x, v, w); nz(v, w); }
            else if (mn == "PLY") { setxy(y, v, w); nz(v, w); }
            else if (mn == "PLD") { d = v; nz(v, true); }
            else if (mn == "PLB") { db = u8(v); nz(v, false); }
            else { p = u8(v); oldi = true; }
        }
        else if (mn == "PEA" || mn == "PEI" || mn == "PER") {
            u16 v;
            if (mn == "PEA") { const u8 lo = prog("AAL"), hi = prog("AAH"); v = u16(lo | (hi << 8)); }
            else if (mn == "PER") { const u8 lo = prog("OFFL"), hi = prog("OFFH"); ioh(); v = u16(pc + (lo | (hi << 8))); }
            else {
                const u8 dd = prog("DO");
                if (!dl0()) ioh("IO DL");
                const u16 pa = dpa(dd, 0, false);
                const u8 lo = rd(pa, "AAL"), hi = rd(u16(pa + 1), "AAH");
                v = u16(lo | (hi << 8));
            }
            push(u8(v >> 8), s16x, "W H"); push(u8(v), s16x, "W L");
        }
        else if (mn == "RTS" || mn == "RTL") {
            io((u32(pb) << 16) | pc); ioh();
            const u8 lo = pull(s16x, "R PCL"), hi = pull(s16x, "R PCH");
            if (mn == "RTS") { ioh(); }
            else pb = pull(s16x, "R PBR");
            pc = u16((lo | (hi << 8)) + 1);
        }
        else if (mn == "RTI") {
            io((u32(pb) << 16) | pc); ioh();
            const bool ab3 = abq;                      // ABORT by cycle 3: P does not change
            const u8 np = pull(s16x, "R P");
            const u8 lo = pull(s16x, "R PCL"), hi = pull(s16x, "R PCH");
            if (!e) pb = pull(s16x, "R PBR");
            p = e ? u8((np & 0xCF) | 0x30) : np;
            if (p & PX) { x &= 0xFF; y &= 0xFF; }
            if (!ab3) { late_p = true; p_late = p; }
            pc = u16(lo | (hi << 8));
        }
        else if (mn == "BRK" || mn == "COP") {
            prog("SIG");
            late_pbz = !abq;                         // after cycle 2 PBR = 00 (note 3)
            sequence_body(SQ_NO, mn == "COP");
        }
        else if (mn == "WAI") {
            io((u32(pb) << 16) | pc); ioh();
            ++st.wai;
            int wk = wake();
            while (!full()) {
                ioh("WAIT");
                if (wk == 1) break;
                wk = (wk == 2) ? 1 : wake();
            }
        }
        else if (mn == "STP") {
            io((u32(pb) << 16) | pc); ioh();
            while (!full()) ioh("STOP");
        }
        else if (mn == "MVN" || mn == "MVP") {
            ++st.mv;
            const u8 dba = prog("DBA"), sba = prog("SBA");
            const u8 v = rd((u32(sba) << 16) | x, "R SRC");
            wr((u32(dba) << 16) | y, v, "W DST");
            ioh(); ioh();
            const int dl = mn == "MVN" ? 1 : -1;
            x = xw16 ? u16(x + dl) : u16(u8(x + dl));
            y = xw16 ? u16(y + dl) : u16(u8(y + dl));
            a = u16(a - 1);
            db = dba;
            if (a != 0xFFFF) pc = ipc;
        }
        else { std::printf("ERROR: model without %02X %s %s\n", op, mn.c_str(), md.c_str()); std::exit(2); }

        if (mn == "XCE" || in(mn, "REP SEP PLP RTI")) norm();
        norm();
        end_unit(oldi ? p_old : p, r0);
    }

    // P, PBR, vector: BRK/COP (from cycle 3) and sequences (from cycle 3)
    void sequence_body(int sk, bool cop) {
        const u16 pcv = sk == SQ_ABT ? ipc : pc;
        if (!e) push(pb, true, "W PBR");
        const bool rd_ = sk == SQ_RES;
        if (rd_) {
            for (int k = 0; k < 3; ++k) { rd(s, "R S"); s = u16(0x0100 | u8(s - 1)); }
        }
        else {
            push(u8(pcv >> 8), !e, "W PCH");
            push(u8(pcv), !e, "W PCL");
            const bool abp = abq;
            push(e ? u8((p & 0xCF) | 0x20 | (sk == SQ_NO ? 0x10 : 0)) : p, !e, "W P");
            if (!abp) { p = u8((p | PI) & ~PD); late_id = true; }
        }
        u16 v;
        if (sk == SQ_RES) v = 0xFFFC;
        else if (sk == SQ_ABT) v = e ? 0xFFF8 : 0xFFE8;
        else if (sk == SQ_NMI) v = e ? 0xFFFA : 0xFFEA;
        else if (sk == SQ_IRQ) v = e ? 0xFFFE : 0xFFEE;
        else if (cop) v = e ? 0xFFF4 : 0xFFE4;
        else v = e ? 0xFFFE : 0xFFE6;
        const u8 lo = cyc(v, 1, 0, 1, 0, 0, 1, "VL"), hi = cyc(u16(v + 1), 1, 0, 1, 0, 0, 1, "VH");
        pc = u16(lo | (hi << 8));
        pb = 0;
    }

    // WAI wake-up (docs/04-65816.md §5): IRQ low -> cycle 1 at k+2; NMI edge -> k+3
    int wake() const {
        const int t = tlast();
        if (!li(L->irq, t)) return 1;
        if (nmi_ev) return 2;
        if (nmi_pb) return 1;
        return 0;
    }

    // a sequence without opcode: IRQ, NMI, ABORT, reset
    void seq(int sk) {
        const Regs r0 = regs();
        op = 0;
        const u32 fa = sk == SQ_ABT ? nextA : ((u32(pb) << 16) | pc);
        cyc(fa, 1, 1, 1, 0, 1, 1, "SEQ", true);
        exp.back().r = r0;
        exp.back().chk = true;
        if (sk == SQ_NMI) nmi_p = nmi_ev;          // the NMI is consumed
        const bool ab12 = abq;
        ioh("IO SEQ");
        if (sk == SQ_ABT) abq = !li(L->abt, tlast());   // latch cleared at cycle 2 (docs/04-65816.md §6)
        if (sk == SQ_IRQ) ++st.irq; else if (sk == SQ_NMI) ++st.nmi; else if (sk == SQ_ABT) ++st.abt;
        (void)ab12;
        late_p = false; late_pbz = false; late_id = false;
        sequence_body(sk, false);
        norm();
        end_unit(p, r0);
    }

    // end of a unit: ABORT (registers as at the start, except the cases of note 3), then the request
    void end_unit(u8 pi_poll, const Regs& r0) {
        const int t = tlast();
        if (abq) {
            nextA = (u32(pb) << 16) | pc;
            set(r0);
            if (late_p) { p = p_late; if (p & PX) { x &= 0xFF; y &= 0xFF; } }
            if (late_pbz) pb = 0;
            if (late_id) p = u8((p | PI) & ~PD);
            pend = SQ_ABT;
        }
        else if (nmi_pb) pend = SQ_NMI;
        else if (!li(L->irq, t) && !(pi_poll & PI)) pend = SQ_IRQ;
        else pend = SQ_NO;
        late_p = false; late_pbz = false; late_id = false;
    }

    void reset_seq() {
        // the reset cycle (rst just fallen), then the 22a sequence in emulation with reads
        e = true; p = 0x34; a = x = y = 0; s = 0x0100; d = 0; db = pb = 0; pc = 0;
        nmi_s = true; nmi_p = false; abq = false;
        op = 0;
        cyc(0, 0, 0, 1, 0, 1, 1, "RST");
        const Regs r0 = regs();
        cyc(0, 1, 1, 1, 0, 1, 1, "SEQ", true);
        exp.back().r = r0;
        exp.back().chk = true;
        ioh("IO SEQ");
        sequence_body(SQ_RES, false);
        end_unit(p, r0);
    }

    void unit() { if (pend) seq(pend); else instr(); }
};

// ----------------------------------------------------------------------------
// DUT
// ----------------------------------------------------------------------------
static const int SSW = 302;
struct SS { u32 w[10]; };
struct Field { const char* n; int bits; };
static const Field FIELDS[] = {   // rm6502_ss816_t, MSB first
    {"addr", 16}, {"rw", 1}, {"sync", 1}, {"bank", 8}, {"vda", 1}, {"vpa", 1}, {"vpb", 1}, {"mlb", 1}, {"dout", 8},
    {"a", 16}, {"x", 16}, {"y", 16}, {"s", 16}, {"d", 16}, {"pc", 16}, {"ipc", 16}, {"is_", 16}, {"aa", 16}, {"opd", 16},
    {"db", 8}, {"pb", 8}, {"p", 8}, {"ir", 8}, {"ol", 8}, {"oh", 8}, {"ob", 8}, {"ab", 8}, {"e", 1},
    {"ck", 5}, {"sb", 2}, {"wk", 2}, {"sk", 3}, {"pend", 3}, {"nmi_s", 1}, {"nmi_p", 1}, {"abq", 1},
    {"res", 16}, {"fc", 1}, {"fv", 1}, {"fnb", 1}, {"c8", 1}, {"bx", 1}};
static int fpos(const char* n) {
    int pos = SSW;
    for (const Field& f : FIELDS) { pos -= f.bits; if (!std::strcmp(f.n, n)) return pos; }
    std::printf("ERROR: field %s\n", n); std::exit(2);
}
static int fbits(const char* n) { for (const Field& f : FIELDS) if (!std::strcmp(f.n, n)) return f.bits; return 0; }
static u32 sget(const SS& s, const char* n) {
    const int p0 = fpos(n), nb = fbits(n);
    u32 v = 0;
    for (int b = 0; b < nb; ++b) if ((s.w[(p0 + b) / 32] >> ((p0 + b) % 32)) & 1) v |= 1u << b;
    return v;
}
static void sput(SS& s, const char* n, u32 v) {
    const int p0 = fpos(n), nb = fbits(n);
    for (int b = 0; b < nb; ++b) {
        const int k = p0 + b;
        if ((v >> b) & 1) s.w[k / 32] |= 1u << (k % 32); else s.w[k / 32] &= ~(1u << (k % 32));
    }
}

struct Dut {
    VerilatedContext ctx;
    Vrm6502_816_tb top;
    bool idle = false;
    Dut() : top(&ctx) {
        top.clk = 0; top.cen = 0; top.rst = 0; top.rdy = 1; top.ss_load = 0; top.data_in = 0;
        top.irq_n = 1; top.nmi_n = 1; top.abort_n = 1;
        for (int i = 0; i < 10; ++i) top.ss_din[i] = 0;
        top.eval();
    }
    void clock() { top.eval(); top.clk = 1; top.eval(); top.clk = 0; top.eval(); }
    SS get() { SS s; for (int i = 0; i < 10; ++i) s.w[i] = top.ss_dout[i]; return s; }
    void load(const SS& s) {
        for (int i = 0; i < 10; ++i) top.ss_din[i] = s.w[i];
        top.ss_load = 1; top.cen = 0;
        clock();
        top.ss_load = 0;
        for (int i = 0; i < 10; ++i) top.ss_din[i] = rnd();
        top.eval();
    }
    // state held on the opcode read at PBR:PC, previous instruction with no effect (IR = EA, NOP)
    void boot(const Model& m) {
        SS s;
        std::memset(&s, 0, sizeof s);
        sput(s, "addr", m.pc); sput(s, "rw", 1); sput(s, "sync", 1); sput(s, "bank", m.pb); sput(s, "vda", 1); sput(s, "vpa", 1);
        sput(s, "vpb", 1); sput(s, "mlb", 1);
        sput(s, "a", m.a); sput(s, "x", m.x); sput(s, "y", m.y); sput(s, "s", m.s); sput(s, "d", m.d); sput(s, "pc", m.pc);
        sput(s, "ipc", m.pc); sput(s, "is_", m.s); sput(s, "db", m.db); sput(s, "pb", m.pb); sput(s, "p", m.p); sput(s, "ir", 0xEA);
        sput(s, "e", m.e); sput(s, "ck", 0); sput(s, "pend", u32(m.pend)); sput(s, "nmi_s", m.nmi_s); sput(s, "nmi_p", m.nmi_p);
        sput(s, "abq", m.abq);
        load(s);
    }
    void step(u8 d, int irq, int nmi, int abt) {
        if (idle) {
            const int n = int(rnd() % 3);
            for (int k = 0; k < n; ++k) {
                const SS q0 = get();
                const u32 a0 = top.a24; const u8 v0 = top.vda, p0 = top.vpa, r0 = top.rw;
                top.cen = 0; top.data_in = rnd8(); top.irq_n = rnd() & 1; top.nmi_n = rnd() & 1; top.abort_n = rnd() & 1;
                clock();
                const SS q1 = get();
                if (std::memcmp(&q0, &q1, sizeof q0) || a0 != top.a24 || v0 != top.vda || p0 != top.vpa || r0 != top.rw) {
                    if (++fail < MAXMSG) std::printf("FAIL C: state changed with cen low\n");
                }
            }
            // RDY low: everything stalled even with cen
            if (rnd() & 1) {
                const SS q0 = get();
                top.rdy = 0; top.cen = 1; top.data_in = rnd8(); top.irq_n = rnd() & 1; top.nmi_n = rnd() & 1; top.abort_n = rnd() & 1;
                clock();
                top.rdy = 1; top.cen = 0; top.eval();
                const SS q1 = get();
                if (std::memcmp(&q0, &q1, sizeof q0)) { if (++fail < MAXMSG) std::printf("FAIL C: state changed with RDY low\n"); }
            }
        }
        top.data_in = d; top.irq_n = irq; top.nmi_n = nmi; top.abort_n = abt;
        top.cen = 1;
        clock();
        top.cen = 0;
        top.eval();
    }
};
static Dut* dut;

static bool same(const Cyc& c, const char* what, int t) {
    const Vrm6502_816_tb& p = dut->top;
    const char* kind = nullptr;
    if (p.vda != c.vda) kind = "VDA";
    else if (p.vpa != c.vpa) kind = "VPA";
    else if (p.sync != (c.vda & c.vpa)) kind = "SYNC";
    else if (p.vma != (c.vda | c.vpa)) kind = "vma";
    else if (p.vpb != c.vpb) kind = "VPB";
    else if (p.mlb != c.mlb) kind = "MLB";
    else if (p.rw != c.rw) kind = "RWB";
    else if (p.a24 != c.a) kind = "address";
    else if (!c.rw && p.data_out != c.d) kind = "data";
    else if (p.hsm != 1) kind = "hsm";
    else if ((p.ind != 0) != ((c.op == 0xB1 || c.op == 0x91) &&
             (!std::strcmp(c.sym, "DL") || !std::strcmp(c.sym, "DH") || !std::strcmp(c.sym, "W DL") || !std::strcmp(c.sym, "W DH"))))
        kind = "ind";
    if (!kind) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: cycle %d (op %02X %s): %s, got %06X da%d pa%d pb%d ml%d %c %02X, expected %06X da%d pa%d pb%d ml%d %c %02X\n",
                    what, t, c.op, c.sym, kind, p.a24, p.vda, p.vpa, p.vpb, p.mlb, p.rw ? 'R' : 'W', p.data_out,
                    c.a, c.vda, c.vpa, c.vpb, c.mlb, c.rw ? 'R' : 'W', c.d);
    return false;
}

static int prev_op = -1;
static bool regs_ok(const Regs& r, const char* what, int t) {
    const SS s = dut->get();
    const Regs q{u16(sget(s, "a")), u16(sget(s, "x")), u16(sget(s, "y")), u16(sget(s, "s")), u16(sget(s, "d")),
                 u8(sget(s, "db")), u8(sget(s, "pb")), u8(sget(s, "p")), sget(s, "e") != 0};
    const bool ok = q == r && dut->top.emu == r.e && dut->top.mx == (((r.p >> 5) & 1) << 1 | ((r.p >> 4) & 1));
    if (ok) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X, registers after cycle %d: A %04X/%04X X %04X/%04X Y %04X/%04X S %04X/%04X D %04X/%04X DB %02X/%02X PB %02X/%02X P %02X/%02X E %d/%d\n",
                    what, prev_op & 0xFF, t, q.a, r.a, q.x, r.x, q.y, r.y, q.s, r.s, q.d, r.d, q.db, r.db, q.pb, r.pb, q.p, r.p, q.e, r.e);
    return false;
}

static bool drive(const Model& m, const Lines& L, int t0, int t1, const char* what) {
    for (int t = t0; t < t1; ++t) {
        const Cyc& c = m.exp[t];
        if (!same(c, what, t)) {
            if (fail < 6)
                for (int j = (t > 24 ? t - 24 : 0); j < t; ++j)
                    std::printf("    %d: %02X %-8s %06X da%d pa%d %c\n", j, m.exp[j].op, m.exp[j].sym, m.exp[j].a, m.exp[j].vda, m.exp[j].vpa, m.exp[j].rw ? 'R' : 'W');
            return false;
        }
        const u8 d = (c.rw && (c.vda || c.vpa)) ? c.d : rnd8();
        dut->step(d, li(L.irq, t), li(L.nmi, t), li(L.abt, t));
        if (c.chk && t > 0 && !regs_ok(c.r, what, t)) {
            if (fail < 6)
                for (int j = (t > 30 ? t - 30 : 0); j <= t; ++j)
                    std::printf("    %d: %02X %-8s %06X %c d%02X%s\n", j, m.exp[j].op, m.exp[j].sym, m.exp[j].a, m.exp[j].rw ? 'R' : 'W', m.exp[j].d,
                                m.exp[j].chk ? " <- unit start" : "");
            return false;
        }
        if (c.t0) prev_op = c.op;
    }
    return true;
}

// random state: native or emulation, random flags and registers, normalized
static void rnd_state(Model& m, int emu) {
    m.e = emu < 0 ? (rnd() & 1) : emu;
    m.p = rnd8();
    m.a = edge16(); m.x = edge16(); m.y = edge16(); m.s = edge16(); m.d = (rnd() & 1) ? u16(rnd8() << 8) : edge16();
    m.db = edge8(); m.pb = edge8(); m.pc = edge16();
    m.nmi_s = true; m.nmi_p = false; m.abq = false; m.pend = SQ_NO; m.st.e += m.e;
    m.seed = rnd();
    m.wm.clear();
    m.norm();
}
static void begin(Model& m, const Lines* L) { m.exp.clear(); m.L = L; m.cap = 100000; }

// ----------------------------------------------------------------------------
// T. Tables: Table 5-7 block of each opcode, matrix cycles, bus rows
// ----------------------------------------------------------------------------
static void test_t() {
    const int f0 = fail;
    std::map<std::string, int> blk;
    for (const BusRow& r : bus) blk[r.blk]++;
    int nb = 0;
    for (int o = 0; o < 256; ++o) if (!blk.count(tab[o].blk)) { if (++fail < MAXMSG) std::printf("FAIL T: %02X block %s missing\n", o, tab[o].blk.c_str()); } else ++nb;
    // matrix cycles (M = X = 1, emulation for BRK and COP, native RTI, branches not taken, DL = 0)
    long ok = 0;
    for (int o = 0; o < 256; ++o) {
        const Op& t = tab[o];
        if (in(t.mn, "WAI STP MVN MVP") || o == 0x87) continue;     // halting, per byte; 87: typo (docs/04-65816.md §7)
        Model m;
        Lines L; L.init(64);
        rnd_state(m, (in(t.mn, "BRK COP") ? 1 : (t.mn == "RTI" ? 0 : -1)));
        m.p |= PM | PX; m.d &= 0xFF00;
        if (in(t.mn, "BPL BMI BVC BVS BCC BCS BNE BEQ")) {
            const char* f[] = {"BPL", "BMI", "BVC", "BVS", "BCC", "BCS", "BNE", "BEQ"};
            const u8 fl[] = {PN, PN, PV, PV, PC_, PC_, PZ, PZ};
            for (int k = 0; k < 8; ++k) if (t.mn == f[k]) m.setf(fl[k], (k & 1) == 0);   // not taken
        }
        m.wm[(u32(m.pb) << 16) | m.pc] = u8(o);
        // no page crossing for the indexes
        m.x = 0; m.y = 0;
        for (int k = 1; k < 4; ++k) m.wm[(u32(m.pb) << 16) | u16(m.pc + k)] = u8(k == 1 ? 0x10 : 0x20);
        begin(m, &L);
        m.unit();
        const int n = int(m.exp.size());
        const int want = t.cyc + (t.mn == "BRA" ? 1 : 0);   // BRA is always taken (note 5)
        if (n == want) ++ok;
        else if (++fail < MAXMSG) std::printf("FAIL T: %02X %s %s: %d cycles, matrix %d\n", o, t.mn.c_str(), t.mode.c_str(), n, want);
    }
    std::printf("T  blocks present %d/256, bus rows %zu, cycles matching the matrix %ld: %s\n", nb, bus.size(), ok, fail == f0 ? "ok" : "FAIL");
}

// ----------------------------------------------------------------------------
// A. Every opcode, native and emulation, random states
// ----------------------------------------------------------------------------
static void test_a(int ncases) {
    const int f0 = fail;
    long cases = 0;
    for (int o = 0; o < 256; ++o) {
        const int g0 = fail;
        for (int n = 0; n < ncases && fail - g0 < 3; ++n) {
            Model m;
            Lines L; L.init(400);
            rnd_state(m, n & 1);
            if (n % 7 == 3) m.d &= 0xFF00;          // DL = 0
            if (tab[o].mn == "MVN" || tab[o].mn == "MVP") m.a = u16(rnd() % 4);
            m.wm[(u32(m.pb) << 16) | m.pc] = u8(o);
            const Model q = m;
            begin(m, &L);
            m.cap = 60;
            m.unit();
            if (!m.full()) m.unit();                 // the next instruction exposes the registers
            if (!m.full()) m.unit();
            dut->boot(q);
            drive(m, L, 0, int(m.exp.size()), "A");
            ++cases;
        }
    }
    std::printf("A  256 opcodes, cases %ld (emulation %ld, decimal %s): %s\n", cases, cases / 2, "si'", fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// B. ADC and SBC: all 8-bit pairs (C, D), 16 bits random; immediate
// ----------------------------------------------------------------------------
static void test_b() {
    const int f0 = fail;
    long n8 = 0, n16 = 0;
    for (int op = 0; op < 2; ++op)
        for (int dm = 0; dm < 2; ++dm)
            for (int av = 0; av < 256; ++av) {
                // a chain of 256 instructions (m = 0..255) with the same A and C reloaded at each step
                Model m;
                Lines L; L.init(20000);
                rnd_state(m, 0);
                m.p = u8((m.p & ~(PD | PM)) | (dm ? PD : 0) | PM);
                m.pc = 0x1000; m.pb = 0x00; m.d = 0x0000; m.s = 0x01FF;   // data and stack far from program
                u16 lpc = m.pc;
                auto put = [&](u8 v) { m.wm[lpc++] = v; };
                for (int mv = 0; mv < 256; ++mv) {
                    put(0xA9); put(u8(av));                        // LDA #a
                    put((mv & 1) ? 0x38 : 0x18);                   // SEC / CLC
                    put(op ? 0xE9 : 0x69); put(u8(mv));            // SBC/ADC #m
                    put(0x85); put(u8(mv));                        // STA d: the result on the bus
                    put(0x08);                                     // PHP: the flags on the bus
                }
                const Model q = m;
                begin(m, &L);
                for (int k = 0; k < 256 * 5; ++k) m.unit();
                dut->boot(q);
                drive(m, L, 0, int(m.exp.size()), "B");
                n8 += 256;
            }
    for (int k = 0; k < 400; ++k) {
        Model m;
        Lines L; L.init(4000);
        rnd_state(m, 0);
        m.p = u8((m.p & ~(PM | PD)) | ((k & 1) ? PD : 0));
        m.pb = 0; m.pc = 0x2000; m.d = 0x0000; m.s = 0x01FF;
        u16 lpc = m.pc;
        auto put = [&](u8 v) { m.wm[lpc++] = v; };
        for (int j = 0; j < 40; ++j) {
            const u16 av = edge16(), mv = edge16();
            put(0xA9); put(u8(av)); put(u8(av >> 8));
            put((rnd() & 1) ? 0x38 : 0x18);
            put((rnd() & 1) ? 0xE9 : 0x69); put(u8(mv)); put(u8(mv >> 8));
            put(0x85); put(0x40);
            put(0x08);
        }
        const Model q = m;
        begin(m, &L);
        for (int j = 0; j < 40 * 5; ++j) m.unit();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "B16");
        n16 += 40;
    }
    std::printf("B  8-bit ADC and SBC %ld cases (all pairs, C, D), 16-bit %ld: %s\n", n8, n16, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// C. Chains of random instructions, with random IRQ and NMI and idle clock cycles
// ----------------------------------------------------------------------------
static void test_c(int nseg) {
    static const char* names[] = {"instructions only", "IRQ", "NMI", "all, idle clocks"};
    for (int kind = 0; kind < 4; ++kind) {
        const int f0 = fail;
        long cyc = 0, irq = 0, nmi = 0;
        for (int sgm = 0; sgm < nseg; ++sgm) {
            Model m;
            Lines L; L.init(3000);
            if (kind == 1 || kind == 3) for (int k = 0; k < 3000; ++k) if ((rnd() % 50) == 0) for (int j = 0; j < 6 && k + j < 3000; ++j) L.irq[k + j] = 0;
            if (kind == 2 || kind == 3) for (int k = 0; k < 3000; ++k) if ((rnd() % 90) == 0) { for (int j = 0; j < 3 && k + j < 3000; ++j) L.nmi[k + j] = 0; k += 3; }
            rnd_state(m, sgm & 1);
            m.p &= u8(~PI);
            // memory: random opcodes (no STP), WAI only where there is an interrupt that wakes it
            m.seed = rnd();
            const Model q = m;
            begin(m, &L);
            m.cap = 2500;
            while (!m.full()) {
                const u32 fa = (u32(m.pb) << 16) | m.pc;
                if (!m.pend) {
                    u8 v = m.mr(fa);
                    if (v == 0xDB || (v == 0xCB && kind == 0)) { v = 0xEA; m.mw(fa, v); }
                }
                m.unit();
            }
            dut->idle = kind == 3;
            dut->boot(q);
            drive(m, L, 0, int(m.exp.size()), "C");
            dut->idle = false;
            cyc += long(m.exp.size()); irq += m.st.irq; nmi += m.st.nmi;
        }
        std::printf("C  %s: %ld cycles (IRQ %ld, NMI %ld): %s\n", names[kind], cyc, irq, nmi, fail == f0 ? "zero differences" : "FAIL");
    }
}

// ----------------------------------------------------------------------------
// D. Interrupts in every cycle: expectations from docs/04-65816.md §5, not from the model
// ----------------------------------------------------------------------------
static void test_d() {
    const int f0 = fail;
    long np = 0;
    int bad = 0;
    for (int o = 0; o < 256; ++o) {
        const Op& t = tab[o];
        if (in(t.mn, "WAI STP")) continue;
        for (int rep = 0; rep < 2; ++rep) {
            Model m0;
            rnd_state(m0, rep);
            m0.p &= u8(~PI);
            if (t.mn == "CLI" || t.mn == "PLP" || t.mn == "RTI") m0.p |= PI;
            if (in(t.mn, "MVN MVP")) m0.a = 0;
            m0.wm[(u32(m0.pb) << 16) | m0.pc] = u8(o);
            // instruction length with no lines
            Model mx = m0;
            Lines L0; L0.init(200);
            begin(mx, &L0);
            mx.unit();
            const int n = int(mx.exp.size());
            const bool imask = (mx.p & PI) != 0;
            for (int kind = 0; kind < 2; ++kind)
                for (int k = 0; k < n; ++k) {
                    Model m = m0;
                    Lines L; L.init(200);
                    if (kind == 0) L.irq[k] = 0; else { L.nmi[k] = 0; L.nmi[k + 1] = 0; }
                    begin(m, &L);
                    m.unit();
                    const int got = m.pend;
                    // docs/04-65816.md §5: IRQ present in the last cycle (with the I in effect then);
                    // NMI with the edge by the next-to-last
                    int want;
                    if (kind == 0) want = (k == n - 1 && !(in(t.mn, "CLI SEI PLP REP SEP") ? (m0.p & PI) : imask)) ? SQ_IRQ : SQ_NO;
                    else want = (k <= n - 2) ? SQ_NMI : SQ_NO;
                    if (got != want) { ++bad; if (bad < 10) std::printf("FAIL D: model, op %02X %s cycle %d/%d: %d expected %d\n", o, kind ? "NMI" : "IRQ", k, n, got, want); }
                    m.cap = int(m.exp.size()) + 24;
                    m.unit();
                    if (!m.full()) m.unit();
                    dut->boot(m0);
                    drive(m, L, 0, int(m.exp.size()), kind ? "D NMI" : "D IRQ");
                    ++np;
                }
        }
    }
    fail += bad;
    std::printf("D  pulses %ld: %s\n", np, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// W. WAI and STP: wake-up 2 cycles after the IRQ, 3 after the NMI (docs/04-65816.md §5)
// ----------------------------------------------------------------------------
static void test_w() {
    const int f0 = fail;
    long nw = 0;
    int bad = 0;
    for (int rep = 0; rep < 120; ++rep) {
        Model m;
        rnd_state(m, rep & 1);
        const int kind = rep % 3;                  // 0 IRQ with I = 0, 1 IRQ with I = 1, 2 NMI
        if (kind == 1) m.p |= PI; else m.p &= u8(~PI);
        m.wm[(u32(m.pb) << 16) | m.pc] = 0xCB;     // WAI
        m.wm[(u32(m.pb) << 16) | u16(m.pc + 1)] = 0xEA;
        const int k = 3 + int(rnd() % 12);         // cycle in which the line is sampled low
        Lines L; L.init(200);
        if (kind == 2) { for (int j = k; j < k + 3; ++j) L.nmi[j] = 0; }
        else for (int j = k; j < 200; ++j) L.irq[j] = 0;
        const Model q = m;
        begin(m, &L);
        m.unit();
        const int last = int(m.exp.size()) - 1;    // last wait cycle
        // cycle 1 of the sequence (or the fetch with I = 1) comes at k+2 for IRQ, k+3 for NMI
        const int want = k + (kind == 2 ? 3 : 2);
        if (last + 1 != want) { ++bad; if (bad < 10) std::printf("FAIL W: model, WAI %d: cycle after %d expected %d\n", kind, last + 1, want); }
        if ((kind == 1) != (m.pend == SQ_NO)) { ++bad; if (bad < 10) std::printf("FAIL W: model, WAI with I = %d\n", kind == 1); }
        m.unit();
        m.cap = int(m.exp.size()) + 10;
        if (!m.full()) m.unit();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "W WAI");
        ++nw;
    }
    for (int rep = 0; rep < 20; ++rep) {          // STP: internal cycles until the end
        Model m;
        rnd_state(m, rep & 1);
        m.wm[(u32(m.pb) << 16) | m.pc] = 0xDB;
        Lines L; L.init(100);
        for (int j = 10; j < 100; ++j) L.irq[j] = 0;
        L.nmi[20] = 0;
        const Model q = m;
        begin(m, &L);
        m.cap = 80;
        m.unit();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "W STP");
        ++nw;
    }
    fail += bad;
    std::printf("W  WAI e STP %ld: %s\n", nw, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// E. Savestate: in every cycle save, dirty, reload; then every bit
// ----------------------------------------------------------------------------
static void test_e(int nseg) {
    const int f0 = fail;
    if (int(dut->top.ss_width) != SSW) { if (++fail < MAXMSG) std::printf("FAIL E: width %u, expected %d\n", dut->top.ss_width, SSW); }
    long saves = 0;
    for (int sgm = 0; sgm < nseg; ++sgm) {
        Model m;
        Lines L; L.init(1200);
        for (int k = 0; k < 1200; ++k) if ((rnd() % 60) == 0) L.irq[k] = 0;
        rnd_state(m, sgm & 1);
        m.p &= u8(~PI);
        const Model q = m;
        begin(m, &L);
        m.cap = 1000;
        while (!m.full()) {
            const u32 fa = (u32(m.pb) << 16) | m.pc;
            if (!m.pend) { const u8 v = m.mr(fa); if (v == 0xDB || v == 0xCB) m.mw(fa, 0xEA); }
            m.unit();
        }
        dut->boot(q);
        for (int t = 0; t < int(m.exp.size()); ++t) {
            const SS s = dut->get();
            // dirty: load a random state and then the saved one
            SS junk; for (int i = 0; i < 10; ++i) junk.w[i] = rnd();
            dut->load(junk);
            dut->load(s);
            ++saves;
            if (!drive(m, L, t, t + 1, "E")) break;
        }
    }
    // every bit: loaded and read back equal
    int bits = 0;
    for (int b = 0; b < SSW; ++b) {
        SS s; std::memset(&s, 0, sizeof s);
        s.w[b / 32] = 1u << (b % 32);
        dut->load(s);
        const SS r = dut->get();
        if (std::memcmp(&s, &r, sizeof s)) { if (++fail < MAXMSG) std::printf("FAIL E: bit %d does not match\n", b); }
        else ++bits;
    }
    std::printf("E  width %d, saves in every cycle %ld, bits loaded and read back %d: %s\n", SSW, saves, bits, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// F. Reset (docs/04-65816.md §6): expectations written here
// ----------------------------------------------------------------------------
static void test_f() {
    const int f0 = fail;
    int bad = 0;
    for (int rep = 0; rep < 60; ++rep) {
        // the DUT starts from any random state (even mid-instruction)
        Model m0;
        rnd_state(m0, rep & 1);
        dut->boot(m0);
        for (int k = 0; k < int(rnd() % 20); ++k) dut->step(rnd8(), 1, 1, 1);
        Model m;
        m.seed = rnd();
        Lines L; L.init(100);
        begin(m, &L);
        m.reset_seq();
        m.cap = int(m.exp.size()) + 6;
        m.unit();
        // expected: reset cycle, then PBR,PC (VDA = VPA = 1), IO, three stack reads, FFFC, FFFD with VPB = 0
        static const u32 wa[] = {0, 0, 0, 0x0100, 0x01FF, 0x01FE, 0xFFFC, 0xFFFD};
        for (int k = 0; k < 8; ++k)
            if (m.exp[k].a != wa[k] || (k >= 3 && (!m.exp[k].rw || !m.exp[k].vda)) || ((k >= 6) != (m.exp[k].vpb == 0))) {
                ++bad; if (bad < 10) std::printf("FAIL F: model, cycle %d\n", k);
            }
        dut->top.rst = 1;
        for (int k = 0; k < 1 + int(rnd() % 3); ++k) {
            dut->top.cen = rnd() & 1; dut->clock();
            if (dut->top.vda || dut->top.vpa || !dut->top.vpb || !dut->top.rw || dut->top.mx != 3 || !dut->top.emu) {
                if (++fail < MAXMSG) std::printf("FAIL F: lines during reset\n");
            }
        }
        dut->top.rst = 0; dut->top.cen = 0; dut->top.eval();
        drive(m, L, 0, int(m.exp.size()), "F");
    }
    fail += bad;
    std::printf("F  reset 60: %s\n", fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// G. ABORT in every cycle (docs/04-65816.md §6): expectations written here
// ----------------------------------------------------------------------------
static void test_g() {
    const int f0 = fail;
    long np = 0;
    int bad = 0;
    for (int o = 0; o < 256; ++o) {
        const Op& t = tab[o];
        if (in(t.mn, "WAI STP")) continue;
        Model m0;
        rnd_state(m0, o & 1);
        m0.p |= PI;
        if (in(t.mn, "MVN MVP")) m0.a = 1;
        m0.wm[(u32(m0.pb) << 16) | m0.pc] = u8(o);
        Model mx = m0;
        Lines L0; L0.init(200);
        begin(mx, &L0);
        mx.unit();
        const int n = int(mx.exp.size());
        for (int k = 0; k < n; ++k) {
            Model m = m0;
            Lines L; L.init(200);
            L.abt[k] = 0;
            begin(m, &L);
            m.unit();
            // expected: ABORT after the instruction; registers as at start except P of RMW and RTI
            if (m.pend != SQ_ABT) { ++bad; if (bad < 10) std::printf("FAIL G: model, op %02X cycle %d without ABORT\n", o, k); }
            const Regs r0 = m0.regs();
            Regs r1 = m.regs();
            const bool latep = (in(t.mn, "ASL LSR ROL ROR INC DEC TSB TRB") && t.mode != "A" && t.mode != "i") || t.mn == "RTI";
            if (latep) { r1.p = r0.p; r1.x = r0.x; r1.y = r0.y; }
            if (!(r1 == r0) && !in(t.mn, "BRK COP")) { ++bad; if (bad < 10) std::printf("FAIL G: model, op %02X cycle %d registers changed\n", o, k); }
            const int s0 = int(m.exp.size());
            m.unit();                                   // ABORT sequence
            // saved PC = aborted opcode; vector FFE8/FFF8
            const u16 v = m0.e ? 0xFFF8 : 0xFFE8;
            bool vok = false, pcok = false;
            for (int j = s0; j < int(m.exp.size()); ++j) {
                if (m.exp[j].vpb == 0 && m.exp[j].a == v) vok = true;
                if (!std::strcmp(m.exp[j].sym, "W PCL") && m.exp[j].d == u8(m0.pc)) pcok = true;
            }
            if (!vok || !pcok) { ++bad; if (bad < 10) std::printf("FAIL G: model, op %02X cycle %d vector %d PC %d\n", o, k, vok, pcok); }
            m.cap = int(m.exp.size()) + 8;
            if (!m.full()) m.unit();
            dut->boot(m0);
            drive(m, L, 0, int(m.exp.size()), "G");
            ++np;
        }
    }
    // WAI: ABORT does not wake; the IRQ after starts the ABORT, which saves WAI
    for (int rep = 0; rep < 20; ++rep) {
        Model m;
        rnd_state(m, rep & 1);
        m.p &= u8(~PI);
        m.wm[(u32(m.pb) << 16) | m.pc] = 0xCB;
        Lines L; L.init(200);
        L.abt[6] = 0;
        for (int j = 14; j < 200; ++j) L.irq[j] = 0;
        const Model q = m;
        begin(m, &L);
        m.unit();
        if (m.pend != SQ_ABT || int(m.exp.size()) != 16) { ++bad; if (bad < 10) std::printf("FAIL G: model, WAI with ABORT\n"); }
        m.unit();
        m.cap = int(m.exp.size()) + 8;
        if (!m.full()) m.unit();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "G WAI");
        ++np;
    }
    fail += bad;
    std::printf("G  ABORT %ld: %s\n", np, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// M. MVN and MVP: IRQ at the end of each byte, saved PC points to MVN/MVP (docs/04-65816.md §5)
// ----------------------------------------------------------------------------
static void test_m() {
    const int f0 = fail;
    long nm = 0;
    int bad = 0;
    for (int rep = 0; rep < 80; ++rep) {
        Model m;
        rnd_state(m, rep & 1);
        m.p &= u8(~PI);
        const u8 o = (rep & 2) ? 0x54 : 0x44;
        m.wm[(u32(m.pb) << 16) | m.pc] = o;
        m.a = u16(3 + rnd() % 4);
        const int byte = int(rnd() % 3);
        Lines L; L.init(200);
        // line low in the last cycle of byte "byte"
        L.irq[7 * byte + 6] = 0;
        const Model q = m;
        const u16 mpc = m.pc;
        begin(m, &L);
        for (int k = 0; k <= byte; ++k) m.unit();
        if (m.pend != SQ_IRQ) { ++bad; if (bad < 10) std::printf("FAIL M: model, IRQ not taken\n"); }
        m.unit();
        bool ok = false;
        for (const Cyc& c : m.exp) if (!std::strcmp(c.sym, "W PCL") && c.d == u8(mpc)) ok = true;
        if (!ok) { ++bad; if (bad < 10) std::printf("FAIL M: model, saved PC\n"); }
        m.cap = int(m.exp.size()) + 10;
        if (!m.full()) m.unit();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "M");
        ++nm;
    }
    fail += bad;
    std::printf("M  MVN, MVP interrupted %ld: %s\n", nm, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// K. Boundaries (docs/04-65816.md §4): 16-bit data at xxFFFF, the +1 carries into the bank, in
// every mode with a 24-bit sum; [d], [d],y and PEI in emulation with DL = 0 do not stay in the page
// ----------------------------------------------------------------------------
static void test_k() {
    const int f0 = fail;
    long n24 = 0, ndl = 0;
    static const u8 ops24[] = {0xAD, 0xAF, 0xBD, 0xB9, 0xBF, 0xB2, 0xA1, 0xB1, 0xA7, 0xB7, 0xB3,
                               0x8D, 0x8F, 0x9D, 0x91, 0x97, 0x83, 0xEE, 0xFE, 0x6D, 0xED};
    for (u8 o : ops24)
        for (int rep = 0; rep < 24; ++rep) {
            Model m;
            Lines L; L.init(200);
            rnd_state(m, 0);
            m.p &= u8(~PM);
            m.norm();
            const std::string& md = tab[o].mode;
            auto prog = [&](int k, u8 v) { m.wm[(u32(m.pb) << 16) | u16(m.pc + k)] = v; };
            auto put16 = [&](u16 ad, u16 v) { m.wm[ad] = u8(v); m.wm[u16(ad + 1)] = u8(v >> 8); };
            prog(0, o);
            const u8 dd = rnd8();
            const u16 bk = rnd8();
            if (md == "a" || md == "al") { prog(1, 0xFF); prog(2, 0xFF); prog(3, u8(bk)); }
            else if (md == "a,x" || md == "a,y" || md == "al,x") {
                const u16 aa = u16(0xFFFF - (md == "a,y" ? m.y : m.x));
                prog(1, u8(aa)); prog(2, u8(aa >> 8)); prog(3, u8(bk));
            }
            else if (md == "d,s") { prog(1, dd); }
            else if (md == "(d,s),y") { prog(1, dd); put16(u16(m.s + dd), u16(0xFFFF - m.y)); }
            else {
                prog(1, dd);
                const u16 pa = u16(m.d + dd + (md == "(d,x)" ? m.x : 0));
                const u16 pv = u16(0xFFFF - ((md == "(d),y" || md == "[d],y") ? m.y : 0));
                put16(pa, pv);
                m.wm[u16(pa + 2)] = u8(bk);
            }
            const Model q = m;
            begin(m, &L);
            m.cap = 60;
            m.unit(); if (!m.full()) m.unit(); if (!m.full()) m.unit();
            dut->boot(q);
            drive(m, L, 0, int(m.exp.size()), "K 24");
            ++n24;
        }
    static const u8 opsdl[] = {0x07, 0x27, 0x47, 0x67, 0x87, 0xA7, 0xC7, 0xE7,
                               0x17, 0x37, 0x57, 0x77, 0x97, 0xB7, 0xD7, 0xF7, 0xD4};
    for (u8 o : opsdl)
        for (int rep = 0; rep < 16; ++rep) {
            Model m;
            Lines L; L.init(200);
            rnd_state(m, 1);
            m.d = u16(rnd8() << 8);                                  // DL = 0
            m.wm[(u32(m.pb) << 16) | m.pc] = o;
            m.wm[(u32(m.pb) << 16) | u16(m.pc + 1)] = (rep & 1) ? 0xFF : 0xFE;
            const Model q = m;
            begin(m, &L);
            m.cap = 60;
            m.unit(); if (!m.full()) m.unit(); if (!m.full()) m.unit();
            dut->boot(q);
            drive(m, L, 0, int(m.exp.size()), "K DL");
            ++ndl;
        }
    std::printf("K  boundaries: bank at xxFFFF %ld, [d] [d],y PEI with DL = 0 in emulation %ld: %s\n", n24, ndl, fail == f0 ? "zero differences" : "FAIL");
}

// diagnosis: RM816_DBG=op prints one case of that opcode cycle by cycle
static void debug_op(int o) {
    Model m;
    Lines L; L.init(400);
    rnd_state(m, 0);
    m.wm[(u32(m.pb) << 16) | m.pc] = u8(o);
    const Model q = m;
    begin(m, &L);
    m.cap = 40;
    m.unit(); if (!m.full()) m.unit(); if (!m.full()) m.unit();
    dut->boot(q);
    for (int t = 0; t < int(m.exp.size()); ++t) {
        const Cyc& c = m.exp[t];
        const SS s0 = dut->get();
        std::printf("%2d %-8s m:%06X %c d%02X r.p %02X | dut %06X %c ck %2u p %02X a %04X\n", t, c.sym, c.a, c.rw ? 'R' : 'W', c.d, c.r.p,
                    dut->top.a24, dut->top.rw ? 'R' : 'W', sget(s0, "ck"), sget(s0, "p"), sget(s0, "a"));
        dut->step((c.rw && (c.vda || c.vpa)) ? c.d : 0, 1, 1, 1);
    }
}

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: %s 65816_opcode.tsv 65816_bus.tsv [cases]\n", argv[0]); return 2; }
    if (!load_tables(argv[1], argv[2])) return 2;
    const int cases = argc > 3 ? std::atoi(argv[3]) : 400;
    Dut d;
    dut = &d;
    std::printf("65816, savestate %u bit\n", d.top.ss_width);
    if (std::getenv("RM816_DBG")) { debug_op(int(std::strtol(std::getenv("RM816_DBG"), nullptr, 16))); return 0; }
    test_t();
    test_a(cases);
    test_b();
    test_c(24);
    test_d();
    test_w();
    test_e(12);
    test_f();
    test_g();
    test_m();
    test_k();
    std::printf(fail ? "FAIL (%d errors)\n" : "PASS (0 errors)\n", fail);
    return fail ? 1 : 0;
}
