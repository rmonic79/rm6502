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

// 65CE02 bench (docs/05-65ce02-4510.md §5 and §6, docs/02-cmos.md §2, docs/01-nmos.md §2 and §6,
// docs/06-integration.md §7).
//
// The model generates, cycle by cycle, address, R/W, SYNC and write data from the bus of
// docs/05-65ce02-4510.md §5 and the choices of §6, looked up by mnemonic and mode in 65ce02_opcode.tsv (not
// from the RTL classes): 1-cycle instructions, dead cycles at the current PC, JSR and BSR "op b1 push push
// b2", no extra cycle. Flags and decimal: docs/02-cmos.md §2 and docs/01-nmos.md §2. Interrupts: sampled
// every cycle; decision in the last cycle of a multi-cycle instruction with the line at the close of the
// next-to-last, never after a 1-cycle instruction nor after a sequence; the NMI hijacks the IRQ if present
// by the PCL push, does not hijack BRK, is lost if it arrives later and the line goes back high by the high
// vector read (docs/01-nmos.md §6, as on the 65C02).
// Registers are compared after every T0 (the previous instruction executes there); the bus every cycle.
//   T  table: classes and cycles of §5 (ROW 3 bytes and 7 cycles, §6)
//   A  every opcode on random states, E = 0 and 1, D = 0 and 1
//   B  random programs with IRQ, NMI, RDY low (everything stalled) and clocks without cen
//   C  savestate: every bit reads back; save, dirty, restore in the middle of instructions
//   D  reset: 4 cycles without effect, FFFC, FFFD, registers of §6
//   E  interrupts: 1-cycle chains, hijacking, BRK, late NMI, CLI SEI PLP RTI, S.O.
//   F  NMI arriving with RDY low
//   M  (MAPV = 1 only, 4510, docs/05-65ce02-4510.md §7) MAP and translation, inhibition until the NOP with
//      IRQ and NMI, NMI remembered, reset that clears mapper and inhibition
// docs/05-65ce02-4510.md §7: 2-cycle CLI (M6); CLI and SEI: the new I already applies to the decision of
// their last cycle (M6b). With MAPV = 1: 5C = MAP, 1 byte, 4 cycles "op - - -"; translation of every cycle
// (M3), mapper and inhibition in the chain; the mapper is compared with the registers after every T0.
// Build: -DMAPV=0 (65CE02) or -DMAPV=1 (4510, bench with MAP = 1).
// Usage: Vrm6502_ce02_tb <65ce02_opcode.tsv> [cases per opcode]. Exit 0 = PASS.

#ifndef MAPV
#define MAPV 0
#endif

#include "Vrm6502_ce02_tb.h"
#include "verilated.h"
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

double sc_time_stamp() { return 0; }

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

static uint64_t rs = 0xCE02C0DE2468ACEULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }
static u8 edge8() {
    static const u8 E[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF, 0x09, 0x10, 0x99, 0x0F};
    return (rnd() & 1) ? E[rnd() % 10] : rnd8();
}

static int fail = 0;
static const int MAXMSG = 60;

// ----------------------------------------------------------------------------
// Table
// ----------------------------------------------------------------------------
struct Op { std::string mn, mode; int bytes = 0, cyc = 0; };
static Op tab[256];
static bool load_table(const char* path) {
    std::ifstream f(path);
    if (!f) return false;
    std::string l;
    std::getline(f, l);
    int n = 0;
    while (std::getline(f, l)) {
        std::vector<std::string> c;
        std::stringstream ss(l);
        std::string x;
        while (std::getline(ss, x, '\t')) c.push_back(x);
        if (c.size() < 5) continue;
        const int op = std::stoi(c[0], nullptr, 16);
        tab[op].mn = c[1]; tab[op].mode = c[2]; tab[op].bytes = std::stoi(c[3]); tab[op].cyc = std::stoi(c[4]);
        ++n;
    }
    // docs/05-65ce02-4510.md §6: ROW 3 bytes, 7 cycles, bus as ASW
    tab[0xEB].bytes = 3; tab[0xEB].cyc = 7;
    // docs/05-65ce02-4510.md §7 M6: CLI 2 cycles, bus "op -"
    // (the table remains the transcription of the source)
    tab[0x58].cyc = 2;
    // docs/05-65ce02-4510.md §7 M1-M2: with MAP = 1, 5C is MAP, implied, 1 byte, 4 cycles
    if (MAPV) { tab[0x5C].mn = "MAP"; tab[0x5C].mode = "IMPL"; tab[0x5C].bytes = 1; tab[0x5C].cyc = 4; }
    return n == 256;
}
static bool is(const std::string& s, const char* list) {
    std::stringstream ss(list);
    std::string w;
    while (ss >> w) if (w == s) return true;
    return false;
}

// ----------------------------------------------------------------------------
// Lines, one per cycle (1 = high); pulse: NMI pulse within a cycle with RDY low before the cycle
// ----------------------------------------------------------------------------
static int li(const std::vector<u8>& v, int c) { return (c >= 0 && c < int(v.size())) ? v[c] : 1; }
struct Lines {
    std::vector<u8> irq, nmi, so, pulse;
    void init(int n) { irq.assign(n, 1); nmi.assign(n, 1); so.assign(n, 1); pulse.assign(n, 0); }
};

// ----------------------------------------------------------------------------
// Model
// ----------------------------------------------------------------------------
enum { PC_ = 0x01, PZ = 0x02, PI = 0x04, PD = 0x08, PB = 0x10, PE = 0x20, PV = 0x40, PN = 0x80 };
enum { SQ_NO = 0, SQ_IRQ = 1, SQ_NMI = 2 };

// with MAPV = 1 also the mapper registers and the inhibition (with MAPV = 0 they stay 0)
struct Regs { u8 a, x, y, z, b, p; u16 s; u8 ma, mx, my, mz, inh; };
static bool operator==(const Regs& u, const Regs& v) {
    return u.a == v.a && u.x == v.x && u.y == v.y && u.z == v.z && u.b == v.b && u.p == v.p && u.s == v.s &&
           u.ma == v.ma && u.mx == v.mx && u.my == v.my && u.mz == v.mz && u.inh == v.inh;
}

// docs/05-65ce02-4510.md §7: block = A15-A13; 0-3 low region (MAP BLK0-3 = X[4..7], offset LOWER =
// X[3:0]:A), 4-7 high (MAP BLK4-7 = Z[4..7], offset UPPER = Z[3:0]:Y). Mapped: output[19:8] = (A15-A8
// + offset) mod 2^12, output[7:0] = A[7:0], MAP/ low. Not mapped: output = input, A19-A16 = 0, MAP/
// high.
static u32 xlat(u16 ad, u8 ma, u8 mx, u8 my, u8 mz, bool* mapped) {
    const int blk = ad >> 13;
    const bool hi = blk >= 4;
    const bool m = hi ? ((mz >> (4 + blk - 4)) & 1) : ((mx >> (4 + blk)) & 1);
    if (mapped) *mapped = m;
    if (!m) return ad;
    const u32 off = hi ? u32(((mz & 0x0F) << 8) | my) : u32(((mx & 0x0F) << 8) | ma);
    return (((u32(ad >> 8) + off) & 0xFFF) << 8) | (ad & 0xFF);
}

struct Cyc {
    u16 a = 0;
    u8 ahi = 0, mapn = 1;  // expected A19-A16 and MAP/
    u8 ma = 0, mx = 0, my = 0, mz = 0;   // mapper at cycle start (MAPV: the chain after the previous cycle)
    u16 la = 0;                          // logical address of the cycle (MAPV: addr field of the chain)
    u8 rw = 1, sync = 0, d = 0, op = 0;
    bool chk = false;     // compare the registers after this cycle (a T0)
    bool nocmp = false;   // reset cycle without effect: bus not compared
    bool ind = false;     // data cycle of B1, 91
    Regs r{};
    const char* sym = "";
    bool pnmi = false, pirq = false;   // samples before the close (for the decision)
};

struct Model {
    u8 a = 0, x = 0, y = 0, z = 0, b = 0, p = PE | PI;
    u16 s = 0x01FF, pc = 0;
    u8 ma = 0, mx = 0, my = 0, mz = 0;  // mapper (MAPV = 1)
    bool inh = false;                  // interrupts inhibited after MAP, until a NOP executes
    bool nmi_held = false;             // an NMI was held back by the inhibition
    bool after_nop = false;            // NOP turned off the inhibition, next decision to be counted
    u32 seed = 1;
    std::unordered_map<u32, u8> wm;    // physical memory (20 bits)
    std::vector<Cyc> exp;
    const Lines* L = nullptr;
    bool nmi_l = true, nmi_p = false, irq_s = false, so_l = true;
    int pend = SQ_NO;
    u8 op = 0;
    int pulsed = -1;                   // NMI pulse with RDY low already applied to this cycle
    struct Stat {
        long irq = 0, nmi = 0, hij = 0, lost = 0, brkn = 0, chain = 0, e0 = 0, e1 = 0, d1 = 0, rts_t0 = 0, so = 0, pulse = 0;
        long cli_irq = 0, sei_blk = 0;                                    // M6b
        long map = 0, mapped = 0, inhb = 0, nmirem = 0, after_nop = 0, rinh = 0;   // MAPV
        long ops[256] = {0};
    } st;

    Regs regs() const { return Regs{a, x, y, z, b, p, s, ma, mx, my, mz, u8(inh)}; }
    bool E() const { return (p & PE) != 0; }
    void setf(u8 f, bool v) { p = v ? u8(p | f) : u8(p & ~f); }
    u8 setnz(u8 v) { setf(PN, v & 0x80); setf(PZ, v == 0); return v; }

    // physical address with the current mapper (MAPV = 0: same)
    u32 phys(u16 ad, bool* mapped = nullptr) const {
        if (!MAPV) { if (mapped) *mapped = false; return ad; }
        return xlat(ad, ma, mx, my, mz, mapped);
    }
    u8 mrp(u32 pa) const {
        auto it = wm.find(pa);
        if (it != wm.end()) return it->second;
        u32 h = (pa ^ seed) * 0x9E3779B1u;
        h ^= h >> 15; h *= 0x85EBCA77u; h ^= h >> 13;
        return u8(h);
    }
    u8 mr(u16 ad) const { return mrp(phys(ad)); }       // logical addresses, current mapper
    void mw(u16 ad, u8 v) { wm[phys(ad)] = v; }

    // one cycle; at its close the lines are sampled as the chip does (at every cen)
    u8 cyc(u16 ad, bool rw, u8 wv, bool sy, const char* sym, bool clrnmi = false, bool lost_if_high = false) {
        Cyc c;
        const int t = int(exp.size());
        prepulse();
        bool mp = false;
        const u32 pa = phys(ad, &mp);
        c.a = u16(pa); c.ahi = u8(pa >> 16); c.mapn = mp ? 0 : 1;
        c.ma = ma; c.mx = mx; c.my = my; c.mz = mz; c.la = ad;
        if (mp) ++st.mapped;
        c.rw = rw; c.sync = sy; c.op = op; c.sym = sym;
        c.pnmi = nmi_p; c.pirq = irq_s;
        u8 v;
        if (rw) v = mrp(pa);
        else { v = wv; wm[pa] = wv; }
        c.d = v;
        exp.push_back(c);
        const bool nl = li(L->nmi, t) != 0;
        if (clrnmi) nmi_p = false;
        if (nmi_l && !nl) nmi_p = true;
        nmi_l = nl;
        if (lost_if_high && nl && nmi_p) { nmi_p = false; ++st.lost; }
        irq_s = !li(L->irq, t);
        const bool sl = li(L->so, t) != 0;
        if (so_l && !sl) { p |= PV; ++st.so; }
        so_l = sl;
        return v;
    }
    // NMI pulse within a cycle with RDY low before cycle t: the chip samples it there
    void prepulse() {
        const int t = int(exp.size());
        if (pulsed == t || !li(L->pulse, t)) return;
        if (nmi_l) nmi_p = true;
        nmi_l = false;
        pulsed = t;
        ++st.pulse;
    }
    u8 rd(u16 ad, const char* sym) { return cyc(ad, true, 0, false, sym); }
    void wr(u16 ad, u8 v, const char* sym) { cyc(ad, false, v, false, sym); }
    u8 opnd(const char* sym) { const u8 v = rd(pc, sym); pc = u16(pc + 1); return v; }
    void dead() { rd(pc, "-"); }
    u16 sdec() const { return E() ? u16((s & 0xFF00) | u8(s - 1)) : u16(s - 1); }
    u16 sinc() const { return E() ? u16((s & 0xFF00) | u8(s + 1)) : u16(s + 1); }
    void push(u8 v, const char* sym) { wr(s, v, sym); s = sdec(); }
    u8 pull(const char* sym) { s = sinc(); return rd(s, sym); }
    u16 bp(int off) const { return u16((b << 8) | u8(off)); }

    // --- ALU (docs/02-cmos.md §2, docs/01-nmos.md §2)
    void adc(u8 v) {
        const int c = p & PC_;
        if (p & PD) {
            int lo = (a & 0x0F) + (v & 0x0F) + c;
            if (lo >= 0x0A) lo = ((lo + 6) & 0x0F) + 0x10;
            int t = (a & 0xF0) + (v & 0xF0) + lo;
            setf(PV, (~(a ^ v) & (a ^ t)) & 0x80);
            if (t >= 0xA0) t += 0x60;
            setf(PC_, t >= 0x100);
            a = setnz(u8(t));
            ++st.d1;
        }
        else {
            const int t = a + v + c;
            setf(PV, (~(a ^ v) & (a ^ t)) & 0x80);
            setf(PC_, t > 0xFF);
            a = setnz(u8(t));
        }
    }
    void sbc(u8 v) {
        const int c = p & PC_;
        const int tb = a + u8(~v) + c;                    // binary: C and V
        const bool cb = tb > 0xFF, vb = ((a ^ v) & (a ^ tb)) & 0x80;
        if (p & PD) {
            int t = a - v - (1 - c);
            const int lo = (a & 0x0F) - (v & 0x0F) - (1 - c);
            if (t < 0) t -= 0x60;
            if (lo < 0) t -= 6;
            a = setnz(u8(t));
            ++st.d1;
        }
        else a = setnz(u8(tb));
        setf(PC_, cb); setf(PV, vb);
    }
    void cmp(u8 r, u8 v) { setnz(u8(r - v)); setf(PC_, r >= v); }
    void bit(u8 v) { setf(PN, v & 0x80); setf(PV, v & 0x40); setf(PZ, (a & v) == 0); }
    u8& reg(char r) { return r == 'X' ? x : r == 'Y' ? y : r == 'Z' ? z : a; }

    bool cond(const std::string& mn) const {
        if (mn == "BPL") return !(p & PN);
        if (mn == "BMI") return p & PN;
        if (mn == "BVC") return !(p & PV);
        if (mn == "BVS") return p & PV;
        if (mn == "BCC") return !(p & PC_);
        if (mn == "BCS") return p & PC_;
        if (mn == "BNE") return !(p & PZ);
        if (mn == "BEQ") return p & PZ;
        return true;                                       // BRU
    }
    void alu(const std::string& mn, u8 v) {
        if (mn == "LDA") a = setnz(v);
        else if (mn == "LDX") x = setnz(v);
        else if (mn == "LDY") y = setnz(v);
        else if (mn == "LDZ") z = setnz(v);
        else if (mn == "ORA") a = setnz(a | v);
        else if (mn == "AND") a = setnz(a & v);
        else if (mn == "EOR") a = setnz(a ^ v);
        else if (mn == "ADC") adc(v);
        else if (mn == "SBC") sbc(v);
        else if (mn == "CMP") cmp(a, v);
        else if (mn == "CPX") cmp(x, v);
        else if (mn == "CPY") cmp(y, v);
        else if (mn == "CPZ") cmp(z, v);
        else if (mn == "BIT") bit(v);
        else { std::printf("ERROR model: alu %s\n", mn.c_str()); std::exit(2); }
    }
    u8 rmw(const std::string& mn, u8 v) {
        const int c = p & PC_;
        u8 w;
        if (mn == "ASL") { setf(PC_, v & 0x80); w = setnz(u8(v << 1)); }
        else if (mn == "LSR") { setf(PC_, v & 1); w = setnz(u8(v >> 1)); }
        else if (mn == "ROL") { setf(PC_, v & 0x80); w = setnz(u8((v << 1) | c)); }
        else if (mn == "ROR") { setf(PC_, v & 1); w = setnz(u8((v >> 1) | (c << 7))); }
        else if (mn == "ASR") { setf(PC_, v & 1); w = setnz(u8((v >> 1) | (v & 0x80))); }
        else if (mn == "INC") w = setnz(u8(v + 1));
        else if (mn == "DEC") w = setnz(u8(v - 1));
        else if (mn == "TSB") { setf(PZ, (a & v) == 0); w = v | a; }
        else if (mn == "TRB") { setf(PZ, (a & v) == 0); w = v & u8(~a); }
        else if (mn.compare(0, 3, "RMB") == 0) w = v & u8(~(1 << (mn[3] - '0')));
        else if (mn.compare(0, 3, "SMB") == 0) w = v | u8(1 << (mn[3] - '0'));
        else { std::printf("ERROR model: rmw %s\n", mn.c_str()); std::exit(2); }
        return w;
    }
    void word(const std::string& mn, u16 ad, bool page) {     // INW DEW (base page) ASW ROW
        const u16 a1 = page ? u16((ad & 0xFF00) | u8(ad + 1)) : u16(ad + 1);
        const u8 lo = rd(ad, "R lo"), hi = rd(a1, "R hi");
        const u16 v = u16((hi << 8) | lo);
        u16 w;
        if (mn == "INW") w = u16(v + 1);
        else if (mn == "DEW") w = u16(v - 1);
        else if (mn == "ASW") { w = u16(v << 1); setf(PC_, v & 0x8000); }
        else { w = u16((v << 1) | (p & PC_)); setf(PC_, v & 0x8000); }   // ROW
        setf(PN, w & 0x8000); setf(PZ, w == 0);
        wr(ad, u8(w), "W lo"); wr(a1, u8(w >> 8), "W hi");
    }
    void exec1(const std::string& mn) {                        // implied: effect
        if (mn == "CLC") setf(PC_, false);
        else if (mn == "SEC") setf(PC_, true);
        else if (mn == "CLI") setf(PI, false);
        else if (mn == "SEI") setf(PI, true);
        else if (mn == "CLD") setf(PD, false);
        else if (mn == "SED") setf(PD, true);
        else if (mn == "CLV") setf(PV, false);
        else if (mn == "CLE") setf(PE, false);
        else if (mn == "SEE") setf(PE, true);
        else if (mn == "TAX") x = setnz(a);
        else if (mn == "TAY") y = setnz(a);
        else if (mn == "TXA") a = setnz(x);
        else if (mn == "TYA") a = setnz(y);
        else if (mn == "TAZ") z = setnz(a);
        else if (mn == "TZA") a = setnz(z);
        else if (mn == "TAB") b = a;
        else if (mn == "TBA") a = setnz(b);
        else if (mn == "TXS") s = u16((s & 0xFF00) | x);
        else if (mn == "TYS") s = u16((y << 8) | (s & 0xFF));
        else if (mn == "TSX") x = setnz(u8(s));
        else if (mn == "TSY") y = setnz(u8(s >> 8));
        else if (mn == "INX") x = setnz(u8(x + 1));
        else if (mn == "INY") y = setnz(u8(y + 1));
        else if (mn == "INZ") z = setnz(u8(z + 1));
        else if (mn == "DEX") x = setnz(u8(x - 1));
        else if (mn == "DEY") y = setnz(u8(y - 1));
        else if (mn == "DEZ") z = setnz(u8(z - 1));
        else if (mn == "NEG") a = setnz(u8(-a));
        else if (mn == "NOP") {
            if (inh) { inh = false; after_nop = true; }          // docs/05-65ce02-4510.md §7 M5: the NOP turns off the inhibition
        }
        else if (is(mn, "ASL LSR ROL ROR ASR INC DEC")) a = rmw(mn, a);
        else { std::printf("ERROR model: implied %s\n", mn.c_str()); std::exit(2); }
    }

    // an interrupt sequence (discarded op, dead at the opcode, PCH, PCL, P, vector)
    Regs r_t0{};
    void interrupt() {
        op = 0x00;
        cyc(pc, true, 0, true, "op discarded");
        r_t0 = regs();
        rd(pc, "-");
        push(u8(pc >> 8), "PCH");
        push(u8(pc), "PCL");
        prepulse();
        const bool vn = nmi_p;                             // the vector is chosen in the P push
        if (vn && pend == SQ_IRQ) ++st.hij;
        if (vn) ++st.nmi; else ++st.irq;
        if (vn && nmi_held) ++st.nmirem;
        if (vn) nmi_held = false;
        cyc(s, false, u8(p & ~PB), false, "P", true);
        s = sdec();
        setf(PI, true); setf(PD, false);
        const u16 v = vn ? 0xFFFA : 0xFFFE;
        const u8 lo = rd(v, "VL");
        const u8 hi = cyc(u16(v + 1), true, 0, false, "VH", false, true);
        pc = u16((hi << 8) | lo);
        pend = SQ_NO;
    }

    // one instruction (or a sequence); registers to compare after the T0
    void step() {
        const int t0 = int(exp.size());
        if (pend != SQ_NO) {
            interrupt();
            exp[t0].chk = true; exp[t0].r = r_t0;
            return;
        }
        op = mr(pc);
        cyc(pc, true, 0, true, "op");
        // registers seen after the T0: those at the instruction start, with what the T0 itself changes (S.O.)
        Regs r0 = regs();
        pc = u16(pc + 1);
        const Op& d = tab[op];
        const std::string& mn = d.mn;
        const std::string& md = d.mode;
        ++st.ops[op];
        if (E()) ++st.e1; else ++st.e0;
        if (mn == "RTS") { r0.s = sinc(); ++st.rts_t0; }     // RTS pulls the first byte already after the T0
        exp[t0].chk = true; exp[t0].r = r0;
        const u8 p0 = p;
        bool seq = false;
        if (md == "IMPL" || md == "ACC") {
            if (mn == "BRK") {
                opnd("b1");
                push(u8(pc >> 8), "PCH"); push(u8(pc), "PCL"); push(u8(p | PB), "P");
                setf(PI, true); setf(PD, false);
                const u8 lo = rd(0xFFFE, "VL"), hi = rd(0xFFFF, "VH");
                pc = u16((hi << 8) | lo);
                seq = true;
                if (nmi_p) ++st.brkn;
            }
            else if (mn == "RTI") {
                dead();
                const u8 np = pull("P");
                p = u8((np & ~(PE | PB)) | (p & PE));            // E and B held
                const u8 lo = pull("PCL"), hi = pull("PCH");
                pc = u16((hi << 8) | lo);
            }
            else if (mn == "RTS") {
                const u8 lo = pull("PCL");
                const u8 hi = pull("PCH");
                const u16 r = u16((hi << 8) | lo);
                rd(r, "-");
                pc = u16(r + 1);
            }
            else if (mn == "AUG") { opnd("b1"); opnd("b2"); opnd("b3"); }
            else if (mn == "MAP") {                               // docs/05-65ce02-4510.md §7 M2: op - - -, no flags
                dead(); dead(); dead();
                ma = a; mx = x; my = y; mz = z;                   // from the end of the last cycle
                inh = true;                                       // M5: already valid for the decision below
                ++st.map;
            }
            else if (is(mn, "PHA PHX PHY PHZ PHP")) {
                dead();
                const u8 v = mn == "PHP" ? u8(p | PB) : reg(mn[2]);
                push(v, "push");
            }
            else if (is(mn, "PLA PLX PLY PLZ PLP")) {
                dead();
                const u8 v = pull("pull");
                if (mn == "PLP") p = u8((v & ~(PE | PB)) | (p & PE));
                else reg(mn[2]) = setnz(v);
            }
            else if (d.cyc == 1) exec1(mn);
            else { dead(); exec1(mn); }                         // CLE SEE NEG ASR SEI
        }
        else if (md == "IMM") {
            if (mn == "RTN") {
                const u8 n = opnd("b1");
                const u8 lo = pull("PCL"), hi = pull("PCH");
                const u16 r = u16((hi << 8) | lo);
                rd(r, "-"); rd(r, "-"); rd(r, "-");
                s = E() ? u16((s & 0xFF00) | u8(s + n)) : u16(s + n);
                pc = u16(r + 1);
            }
            else alu(mn, opnd("b1"));
        }
        else if (md == "IMMW") { const u8 lo = opnd("b1"), hi = opnd("b2"); push(hi, "push hi"); push(lo, "push lo"); }
        else if (md == "ABSW") {
            const u8 lo = opnd("b1"), hi = opnd("b2");
            const u16 ad = u16((hi << 8) | lo);
            const u8 vl = rd(ad, "R"), vh = rd(u16(ad + 1), "R+1");
            push(vh, "push hi"); push(vl, "push lo");
        }
        else if (md == "BP" || md == "BP,X" || md == "BP,Y") {
            const u8 o1 = opnd("b1");
            const u16 ad = bp(o1 + (md == "BP,X" ? x : md == "BP,Y" ? y : 0));
            if (mn == "INW" || mn == "DEW") word(mn, bp(o1), true);
            else if (mn == "BIT") { const u8 v = rd(ad, "R"); dead(); bit(v); }
            else if (is(mn, "STA STX STY STZ")) wr(ad, reg(mn[2]), "W");
            else if (is(mn, "ASL LSR ROL ROR ASR INC DEC TSB TRB") || !mn.compare(0, 3, "RMB") || !mn.compare(0, 3, "SMB")) {
                const u8 v = rd(ad, "R");
                wr(ad, rmw(mn, v), "W");
            }
            else alu(mn, rd(ad, "R"));
        }
        else if (md == "BPREL") {
            const u8 o1 = opnd("b1");
            const u8 v = rd(bp(o1), "R");
            const u8 off = opnd("b2");
            const bool bs = mn[2] == 'S';
            if ((((v >> (mn[3] - '0')) & 1) != 0) == bs) pc = u16(pc + int8_t(off));
        }
        else if (md == "ABS" || md == "ABS,X" || md == "ABS,Y") {
            if (mn == "JMP") { const u8 lo = opnd("b1"), hi = opnd("b2"); pc = u16((hi << 8) | lo); }
            else if (mn == "JSR") {
                const u8 lo = opnd("b1");
                push(u8(pc >> 8), "PCH"); push(u8(pc), "PCL");
                const u8 hi = rd(pc, "b2");
                pc = u16((hi << 8) | lo);
            }
            else if (mn == "ASW" || mn == "ROW") {
                const u8 lo = opnd("b1"), hi = opnd("b2");
                word(mn, u16((hi << 8) | lo), false);
            }
            else {
                const u8 lo = opnd("b1"), hi = opnd("b2");
                const u16 ad = u16(((hi << 8) | lo) + (md == "ABS,X" ? x : md == "ABS,Y" ? y : 0));
                if (mn == "BIT") { const u8 v = rd(ad, "R"); dead(); bit(v); }
                else if (is(mn, "STA STX STY STZ")) wr(ad, reg(mn[2]), "W");
                else if (is(mn, "ASL LSR ROL ROR ASR INC DEC TSB TRB")) { const u8 v = rd(ad, "R"); wr(ad, rmw(mn, v), "W"); }
                else alu(mn, rd(ad, "R"));
            }
        }
        else if (md == "(ABS)" || md == "(ABS,X)") {
            const u8 lo = opnd("b1");
            u8 hi;
            if (mn == "JSR") {
                hi = rd(pc, "b2");                               // saved PC = address of b2
                push(u8(pc >> 8), "PCH"); push(u8(pc), "PCL");
            }
            else hi = opnd("b2");
            const u16 ptr = u16(((hi << 8) | lo) + (md == "(ABS,X)" ? x : 0));
            const u8 pl = rd(ptr, "PTL"), ph = rd(u16(ptr + 1), "PTH");
            pc = u16((ph << 8) | pl);
        }
        else if (md == "(BP,X)") {
            const u8 o1 = opnd("b1");
            const u8 q = u8(o1 + x);
            const u8 lo = rd(bp(q), "PTL"), hi = rd(bp(q + 1), "PTH");
            const u16 ad = u16((hi << 8) | lo);
            if (mn == "STA") wr(ad, a, "W"); else alu(mn, rd(ad, "R"));
        }
        else if (md == "(BP),Y" || md == "(BP),Z") {
            const u8 o1 = opnd("b1");
            const u8 lo = rd(bp(o1), "PTL"), hi = rd(bp(o1 + 1), "PTH");
            const u16 ad = u16(((hi << 8) | lo) + (md == "(BP),Y" ? y : z));
            const size_t k = exp.size();
            if (mn == "STA") wr(ad, a, "W"); else alu(mn, rd(ad, "R"));
            if (md == "(BP),Y" && (op == 0xB1 || op == 0x91)) exp[k].ind = true;
        }
        else if (md == "(D,SP),Y") {
            const u8 o1 = opnd("b1");
            const u16 b0 = E() ? u16((s & 0xFF00) | u8(s + o1)) : u16(s + o1);
            const u16 b1a = E() ? u16((s & 0xFF00) | u8(s + o1 + 1)) : u16(s + o1 + 1);
            const u8 lo = rd(b0, "PTL"), hi = rd(b1a, "PTH");
            dead();
            const u16 ad = u16(((hi << 8) | lo) + y);
            if (mn == "STA") wr(ad, a, "W"); else alu(mn, rd(ad, "R"));
        }
        else if (md == "REL") { const u8 o1 = opnd("b1"); if (cond(mn)) pc = u16(pc + int8_t(o1)); }
        else if (md == "WREL") {
            const u8 lo = opnd("b1");
            if (mn == "BSR") {
                push(u8(pc >> 8), "PCH"); push(u8(pc), "PCL");
                const u8 hi = rd(pc, "b2");
                pc = u16(pc + ((hi << 8) | lo));                 // address of b2 + word
            }
            else {
                const u16 b2a = pc;
                const u8 hi = opnd("b2");
                if (cond(mn)) pc = u16(b2a + ((hi << 8) | lo));
            }
        }
        else { std::printf("ERROR model: mode %s\n", md.c_str()); std::exit(2); }
        // interrupt: decided in the last cycle of a multi-cycle instruction (I as it was; RTI: new P; CLI
        // and SEI: new I, docs/05-65ce02-4510.md §7 M6b). With the inhibition after MAP no decision (M5)
        const int n = int(exp.size()) - t0;
        if (n > 1 && !seq) {
            const Cyc& lc = exp.back();
            const bool im = ((mn == "RTI" || mn == "CLI" || mn == "SEI") ? p : p0) & PI;
            pend = lc.pnmi ? SQ_NMI : ((lc.pirq && !im) ? SQ_IRQ : SQ_NO);
            if (mn == "CLI" && pend == SQ_IRQ) ++st.cli_irq;
            if (mn == "SEI" && !lc.pnmi && lc.pirq && !(p0 & PI)) ++st.sei_blk;
            if (inh && pend != SQ_NO) {
                ++st.inhb;
                if (pend == SQ_NMI) nmi_held = true;
                pend = SQ_NO;
            }
            if (after_nop && pend != SQ_NO) ++st.after_nop;
            after_nop = false;
        }
        else pend = SQ_NO;
        if (n == 1 && !exp.empty() && exp.back().pirq && !(p0 & PI)) ++st.chain;
        if (n != d.cyc) { std::printf("ERROR model: %02X %s %s: %d cycles, table %d\n", op, mn.c_str(), md.c_str(), n, d.cyc); std::exit(2); }
    }

    // reset (after RES): 4 cycles with no effect, then FFFC, FFFD (docs/05-65ce02-4510.md §5, §6)
    void reset() {
        op = 0xEA;
        // docs/05-65ce02-4510.md §7 M4: mapper at 0 and inhibition off (already from RES)
        if (inh || ma || mx || my || mz) ++st.rinh;
        ma = mx = my = mz = 0; inh = false; nmi_held = false; after_nop = false;
        for (int k = 0; k < 4; ++k) { cyc(0, true, 0, false, "RES"); exp.back().nocmp = true; }
        p = u8((p | PE | PI) & ~PD); s = u16(0x0100 | (s & 0xFF)); b = 0; z = 0;
        nmi_p = false; pend = SQ_NO;
        const u8 lo = rd(0xFFFC, "VL"), hi = rd(0xFFFD, "VH");
        pc = u16((hi << 8) | lo);
    }
};

// ----------------------------------------------------------------------------
// DUT
// ----------------------------------------------------------------------------
static const int SSW = 189 + (MAPV ? 33 : 0);
static const int NW = (SSW + 31) / 32;
struct SS { u32 w[NW]; };
struct Field { const char* n; int bits; };
static const Field FIELDS[] = {   // MSB first: rm6502_ssmap_t (MAPV = 1), then rm6502_ssce_t
#if MAPV
    {"ma", 8}, {"mx", 8}, {"my", 8}, {"mz", 8}, {"inh", 1},
#endif
    {"addr", 16}, {"rw", 1}, {"sync", 1}, {"dout", 8}, {"a", 8}, {"x", 8}, {"y", 8}, {"z", 8}, {"b", 8},
    {"s", 16}, {"p", 7}, {"pc", 16}, {"ir", 8}, {"ol", 8}, {"oh", 8}, {"aa", 16}, {"opd", 16},
    {"ck", 5}, {"sb", 2}, {"cn", 2}, {"sk", 2}, {"pend", 2}, {"nmi_l", 1}, {"nmi_p", 1}, {"irq_s", 1}, {"so_l", 1},
    {"res", 8}, {"fn", 1}, {"fv", 1}, {"fc", 1}};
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
static u32 p7(u8 p) { return u32(((p & 0xE0) >> 1) | (p & 0x0F)); }
static u8 p8(u32 q) { return u8(((q & 0x70) << 1) | (q & 0x0F)); }

struct Dut {
    VerilatedContext ctx;
    Vrm6502_ce02_tb top;
    bool idle = false;
    u8 li_irq = 1, li_nmi = 1, li_so = 1;    // lines of the previous cycle (held while RDY is low)
    Dut() : top(&ctx) {
        top.clk = 0; top.cen = 0; top.rst = 0; top.rdy = 1; top.ss_load = 0; top.data_in = 0;
        top.irq_n = 1; top.nmi_n = 1; top.so_n = 1;
        for (int i = 0; i < NW; ++i) top.ss_din[i] = 0;
        top.eval();
    }
    void clock() { top.eval(); top.clk = 1; top.eval(); top.clk = 0; top.eval(); }
    SS get() { SS s; for (int i = 0; i < NW; ++i) s.w[i] = top.ss_dout[i]; return s; }
    void load(const SS& s) {
        for (int i = 0; i < NW; ++i) top.ss_din[i] = s.w[i];
        top.ss_load = 1; top.cen = 0;
        clock();
        top.ss_load = 0;
        for (int i = 0; i < NW; ++i) top.ss_din[i] = rnd();
        top.eval();
    }
    // state held on the opcode read at PC; previous instruction with no effect (IR = EA, NOP)
    void boot(const Model& m) {
        SS s;
        std::memset(&s, 0, sizeof s);
        sput(s, "addr", m.pc); sput(s, "rw", 1); sput(s, "sync", 1);
        sput(s, "a", m.a); sput(s, "x", m.x); sput(s, "y", m.y); sput(s, "z", m.z); sput(s, "b", m.b);
        sput(s, "s", m.s); sput(s, "p", p7(m.p)); sput(s, "pc", m.pc); sput(s, "ir", 0xEA);
        sput(s, "ck", 0); sput(s, "pend", u32(m.pend)); sput(s, "nmi_l", m.nmi_l); sput(s, "nmi_p", m.nmi_p);
        sput(s, "irq_s", m.irq_s); sput(s, "so_l", m.so_l);
#if MAPV
        // IR = EA: the previous NOP would turn off the inhibition at the first T0,
        // so here it is always off
        sput(s, "ma", m.ma); sput(s, "mx", m.mx); sput(s, "my", m.my); sput(s, "mz", m.mz); sput(s, "inh", 0);
#endif
        load(s);
        li_irq = m.irq_s ? 0 : 1; li_nmi = m.nmi_l; li_so = m.so_l;
    }
    void step(u8 d, int irq, int nmi, int so, bool pulse) {
        if (idle) {
            const int n = int(rnd() % 3);
            for (int k = 0; k < n; ++k) {
                const SS q0 = get();
                const u16 a0 = top.addr; const u8 r0 = top.rw, s0 = top.sync, d0 = top.data_out;
                const u8 h0 = top.addr_hi, n0 = top.map_n;
                top.cen = 0; top.data_in = rnd8(); top.irq_n = rnd() & 1; top.nmi_n = rnd() & 1; top.so_n = rnd() & 1;
                top.rdy = rnd() & 1;
                clock();
                top.rdy = 1;
                const SS q1 = get();
                if (std::memcmp(&q0, &q1, sizeof q0) || a0 != top.addr || r0 != top.rw || s0 != top.sync || d0 != top.data_out ||
                    h0 != top.addr_hi || n0 != top.map_n) {
                    if (++fail < MAXMSG) std::printf("FAIL C: state changed with cen low\n");
                }
            }
            // RDY low: everything stalled even with cen (lines stay those of the previous cycle)
            if (rnd() & 1) {
                const SS q0 = get();
                top.rdy = 0; top.cen = 1; top.data_in = rnd8(); top.irq_n = li_irq; top.nmi_n = li_nmi; top.so_n = li_so;
                clock();
                top.rdy = 1; top.cen = 0; top.eval();
                const SS q1 = get();
                if (std::memcmp(&q0, &q1, sizeof q0)) { if (++fail < MAXMSG) std::printf("FAIL C: state changed with RDY low\n"); }
            }
        }
        if (pulse) {   // F: NMI down in a cycle with RDY low, then up again
            top.rdy = 0; top.cen = 1; top.data_in = rnd8(); top.irq_n = li_irq; top.nmi_n = 0; top.so_n = li_so;
            clock();
            top.rdy = 1; top.cen = 0; top.eval();
        }
        top.data_in = d; top.irq_n = irq; top.nmi_n = nmi; top.so_n = so;
        top.cen = 1;
        clock();
        top.cen = 0;
        top.eval();
        li_irq = u8(irq); li_nmi = u8(nmi); li_so = u8(so);
    }
};
static Dut* dut;

static bool same(const Cyc& c, const char* what, int t) {
    const Vrm6502_ce02_tb& q = dut->top;
    const char* kind = nullptr;
    if (q.rw != c.rw) kind = "R/W";
    else if (q.sync != c.sync) kind = "SYNC";
    else if (q.addr != c.a) kind = "address";
    else if (!c.rw && q.data_out != c.d) kind = "data";
    else if ((q.ind != 0) != c.ind) kind = "ind";
    else if (q.addr_hi != c.ahi) kind = "A19-A16";
    else if ((q.map_n != 0) != (c.mapn != 0)) kind = "MAP/";
    else if (q.vma != 1 || q.vda != 1 || q.vpa != q.sync || q.vpb != 1 || q.mlb != 1 || q.emu != 1 || q.mx != 3 ||
             q.hsm != 1) kind = "fixed ports";
    if (!kind) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: cycle %d (op %02X %s): %s, got %X:%04X /%d %c s%d %02X, expected %X:%04X /%d %c s%d %02X\n",
                    what, t, c.op, c.sym, kind, q.addr_hi, q.addr, q.map_n, q.rw ? 'R' : 'W', q.sync, q.data_out,
                    c.ahi, c.a, c.mapn, c.rw ? 'R' : 'W', c.sync, c.d);
    return false;
}

static int prev_op = -1;
static bool regs_ok(const Regs& r, const char* what, int t) {
    const SS s = dut->get();
    Regs q{u8(sget(s, "a")), u8(sget(s, "x")), u8(sget(s, "y")), u8(sget(s, "z")), u8(sget(s, "b")),
           p8(sget(s, "p")), u16(sget(s, "s")), 0, 0, 0, 0, 0};
#if MAPV
    q.ma = u8(sget(s, "ma")); q.mx = u8(sget(s, "mx")); q.my = u8(sget(s, "my")); q.mz = u8(sget(s, "mz"));
    q.inh = u8(sget(s, "inh"));
#endif
    if (q == r) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X, registers after cycle %d: A %02X/%02X X %02X/%02X Y %02X/%02X Z %02X/%02X B %02X/%02X S %04X/%04X P %02X/%02X"
                    " mapper %02X%02X%02X%02X/%02X%02X%02X%02X inhibit %d/%d\n",
                    what, prev_op & 0xFF, t, q.a, r.a, q.x, r.x, q.y, r.y, q.z, r.z, q.b, r.b, q.s, r.s, q.p, r.p,
                    q.ma, q.mx, q.my, q.mz, r.ma, r.mx, r.my, r.mz, q.inh, r.inh);
    return false;
}

static void dump(const Model& m, int t, int back) {
    for (int j = (t > back ? t - back : 0); j <= t && j < int(m.exp.size()); ++j)
        std::printf("    %d: %02X %-12s %X:%04X /%d %c s%d d%02X%s\n", j, m.exp[j].op, m.exp[j].sym, m.exp[j].ahi, m.exp[j].a,
                    m.exp[j].mapn, m.exp[j].rw ? 'R' : 'W', m.exp[j].sync, m.exp[j].d, m.exp[j].chk ? " <- T0" : "");
}

// savestate in the middle (C): save, load random, restore
static long n_ssmid = 0;
static void ss_mid() {
    const SS s0 = dut->get();
    SS r;
    for (int i = 0; i < NW; ++i) r.w[i] = rnd();
    r.w[NW - 1] &= (1u << (SSW % 32)) - 1;
    dut->load(r);
    const SS g = dut->get();
    if (std::memcmp(&g, &r, sizeof r)) { if (++fail < MAXMSG) std::printf("FAIL C: random savestate differs from readback\n"); }
    dut->load(s0);
    ++n_ssmid;
}

static bool drive(const Model& m, const Lines& L, int t0, int t1, const char* what, bool ssmid = false) {
    for (int t = t0; t < t1; ++t) {
        const Cyc& c = m.exp[t];
        if (ssmid && (rnd() % 23) == 0) ss_mid();
        if (!c.nocmp && !same(c, what, t)) { if (fail < 6) dump(m, t, 24); return false; }
        const u8 d = c.rw ? c.d : rnd8();
        dut->step(d, li(L.irq, t), li(L.nmi, t), li(L.so, t), li(L.pulse, t) != 0);
#if MAPV
        // the mapper in the chain after every cycle: changes only at the end of the last MAP cycle
        if (t + 1 < t1) {
            const Cyc& nc = m.exp[t + 1];
            const SS q = dut->get();
            if (sget(q, "ma") != nc.ma || sget(q, "mx") != nc.mx || sget(q, "my") != nc.my || sget(q, "mz") != nc.mz) {
                if (++fail < MAXMSG)
                    std::printf("FAIL %s: cycle %d (op %02X %s): mapper in chain %02X%02X%02X%02X, expected %02X%02X%02X%02X\n",
                                what, t, c.op, c.sym, sget(q, "ma"), sget(q, "mx"), sget(q, "my"), sget(q, "mz"),
                                nc.ma, nc.mx, nc.my, nc.mz);
                if (fail < 6) dump(m, t, 12);
                return false;
            }
            // the logical address in the chain (the logical one runs inside, the physical one outside): that
            // of the next cycle
            if (!nc.nocmp && sget(q, "addr") != nc.la) {
                if (++fail < MAXMSG)
                    std::printf("FAIL %s: cycle %d (op %02X %s): logical address in chain %04X, expected %04X\n",
                                what, t, c.op, c.sym, sget(q, "addr"), nc.la);
                if (fail < 6) dump(m, t, 12);
                return false;
            }
        }
#endif
        if (c.chk && !regs_ok(c.r, what, t)) { if (fail < 6) dump(m, t, 30); return false; }
        if (c.chk) prev_op = c.op;
    }
    return true;
}

static void rnd_state(Model& m) {
    m.a = edge8(); m.x = edge8(); m.y = edge8(); m.z = edge8(); m.b = edge8();
    m.p = u8(rnd8() & ~PB);
    m.s = u16((edge8() << 8) | edge8());
    m.pc = u16(rnd());
    m.nmi_l = true; m.nmi_p = false; m.irq_s = false; m.so_l = true; m.pend = SQ_NO;
    m.seed = rnd();
    m.wm.clear();
    // MAPV: random mapper (empty one time in four); inhibition off (see Dut::boot)
    m.ma = m.mx = m.my = m.mz = 0; m.inh = false; m.nmi_held = false; m.after_nop = false;
    if (MAPV && (rnd() & 3)) { m.ma = edge8(); m.mx = rnd8(); m.my = edge8(); m.mz = rnd8(); }
}
static void begin(Model& m, const Lines* L) { m.exp.clear(); m.L = L; }

// ----------------------------------------------------------------------------
// T. Table
// ----------------------------------------------------------------------------
static void test_t() {
    const int f0 = fail;
    int n1 = 0;
    for (int op = 0; op < 256; ++op) if (tab[op].cyc == 1) ++n1;
    if (n1 != 30) { ++fail; std::printf("FAIL T: 1-cycle instructions %d, docs/05-65ce02-4510.md sec. 4 counts 31, minus CLI (M6) 30\n", n1); }
    if (tab[0x58].cyc != 2) { ++fail; std::printf("FAIL T: CLI %d cycles, M6 (docs/05-65ce02-4510.md sec. 7) says 2\n", tab[0x58].cyc); }
    if (MAPV && (tab[0x5C].mn != "MAP" || tab[0x5C].bytes != 1 || tab[0x5C].cyc != 4)) { ++fail; std::printf("FAIL T: 5C is not MAP 1 byte 4 cycles\n"); }
    std::printf("T  table: 256 opcodes, 30 of 1 cycle, CLI 2 cycles, ROW 3 bytes 7 cycles%s: %s\n",
                MAPV ? ", 5C = MAP 1 byte 4 cycles" : "", fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// A. Every opcode, random states (random E and D); three instructions: the registers
// are seen after the next T0
// ----------------------------------------------------------------------------
static void test_a(int ncases) {
    const int f0 = fail;
    long runs = 0;
    Lines L;
    L.init(64);
    for (int op = 0; op < 256 && fail < MAXMSG; ++op) {
        for (int k = 0; k < ncases && fail < MAXMSG; ++k) {
            Model m;
            rnd_state(m);
            if (k < 4) { m.p = u8((m.p & ~(PE | PD)) | ((k & 1) ? PE : 0) | ((k & 2) ? PD : 0)); }
            m.mw(m.pc, u8(op));
            // first operand at the boundaries: page wraps of base-page pointers and of the stack
            if (k % 4 == 1) m.mw(u16(m.pc + 1), 0xFF);
            else if (k % 4 == 3) m.mw(u16(m.pc + 1), edge8());
            begin(m, &L);
            dut->idle = (k % 3) == 2;
            dut->boot(m);
            m.step(); m.step(); m.step();
            if (!drive(m, L, 0, int(m.exp.size()), "A")) break;
            ++runs;
        }
    }
    dut->idle = false;
    std::printf("A  opcodes: %ld tests: %s\n", runs, fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// B. Random programs with IRQ, NMI, RDY low, clocks without cen; C savestate in the middle
// ----------------------------------------------------------------------------
static void lines_rnd(Lines& L, int n, int dens) {
    L.init(n);
    int i = 0;
    while (i < n) {
        const int len = 1 + int(rnd() % 12);
        const u32 r = rnd() % 100;
        for (int k = 0; k < len && i < n; ++k, ++i) {
            if (r < u32(dens)) L.irq[i] = 0;
            if (r >= 95 - u32(dens) / 3 && r < 99) L.nmi[i] = 0;
        }
    }
}

static Model::Stat tot;
static void add(const Model::Stat& s) {
    tot.irq += s.irq; tot.nmi += s.nmi; tot.hij += s.hij; tot.lost += s.lost; tot.brkn += s.brkn; tot.chain += s.chain;
    tot.e0 += s.e0; tot.e1 += s.e1; tot.d1 += s.d1; tot.rts_t0 += s.rts_t0; tot.so += s.so; tot.pulse += s.pulse;
    tot.cli_irq += s.cli_irq; tot.sei_blk += s.sei_blk;
    tot.map += s.map; tot.mapped += s.mapped; tot.inhb += s.inhb; tot.nmirem += s.nmirem; tot.after_nop += s.after_nop;
    tot.rinh += s.rinh;
    for (int i = 0; i < 256; ++i) tot.ops[i] += s.ops[i];
}

static void test_b(int nseg) {
    const int f0 = fail;
    long cyc = 0;
    for (int g = 0; g < nseg && fail < MAXMSG; ++g) {
        Model m;
        rnd_state(m);
        Lines L;
        lines_rnd(L, 4000, int(rnd() % 40));
        begin(m, &L);
        dut->idle = (g & 1) != 0;
        dut->boot(m);
        while (m.exp.size() < 1500) m.step();
        const bool ok = drive(m, L, 0, int(m.exp.size()), "B", (g % 3) == 0);
        cyc += long(m.exp.size());
        add(m.st);
        if (!ok) break;
    }
    dut->idle = false;
    std::printf("B  random programs: %d segments, %ld cycles, savestates mid-run %ld: %s\n", nseg, cyc, n_ssmid,
                fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// C. Every savestate bit reads back
// ----------------------------------------------------------------------------
static void test_c() {
    const int f0 = fail;
    const int w = int(dut->top.ss_width);
    if (w != SSW) { ++fail; std::printf("FAIL C: width %d, expected %d\n", w, SSW); }
    const SS s0 = dut->get();
    for (int b = 0; b < SSW && fail < MAXMSG; ++b) {
        for (int v = 0; v < 2; ++v) {
            SS z;
            for (int i = 0; i < NW; ++i) z.w[i] = v ? ~0u : 0u;
            z.w[NW - 1] &= (1u << (SSW % 32)) - 1;
            if (v) z.w[b / 32] &= ~(1u << (b % 32)); else z.w[b / 32] |= 1u << (b % 32);
            dut->load(z);
            const SS g = dut->get();
            if (std::memcmp(&g, &z, sizeof z)) { if (++fail < MAXMSG) std::printf("FAIL C: bit %d at %d does not read back\n", b, v ? 0 : 1); }
        }
    }
    dut->load(s0);
    std::printf("C  savestate: %d bits, each loaded at 0 and at 1 and read back: %s\n", SSW, fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// D. Reset: RES for two clocks, then 4 cycles with no effect, FFFC, FFFD;
// E = 1, SPH = 01, B = Z = 0, I = 1, D = 0
// ----------------------------------------------------------------------------
static void test_d(int n) {
    const int f0 = fail;
    for (int k = 0; k < n && fail < MAXMSG; ++k) {
        Model m;
        rnd_state(m);
        Lines L;
        L.init(64);
        begin(m, &L);
        dut->boot(m);
        // a few instructions before RES, then RES at any point
        m.step(); m.step();
        if (!drive(m, L, 0, int(m.exp.size()), "D before")) break;
        // RES leaves the registers as they are at that moment (the execution at T0 of the last
        // instruction has not happened, as in the NMOS and 65C02 cores): start from those of the DUT
        {
            const SS q = dut->get();
            m.a = u8(sget(q, "a")); m.x = u8(sget(q, "x")); m.y = u8(sget(q, "y")); m.z = u8(sget(q, "z"));
            m.b = u8(sget(q, "b")); m.s = u16(sget(q, "s")); m.p = p8(sget(q, "p"));
        }
        dut->top.rst = 1;
        dut->top.cen = 1; dut->clock(); dut->clock();
        dut->top.rst = 0; dut->top.cen = 0; dut->top.eval();
        if (!dut->top.rw || dut->top.sync) { if (++fail < MAXMSG) std::printf("FAIL D: write or SYNC during RES\n"); }
        const int t0 = int(m.exp.size());
        m.reset();
        m.step(); m.step(); m.step();
        if (!drive(m, L, t0, int(m.exp.size()), "D")) break;
        add(m.st);
    }
    std::printf("D  reset: %d tests: %s\n", n, fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// E. Targeted interrupts: programs written in memory, lines placed precisely
// ----------------------------------------------------------------------------
static void prog(Model& m, const std::vector<u8>& code) {
    for (size_t i = 0; i < code.size(); ++i) m.mw(u16(m.pc + i), code[i]);
}
// runs up to ncyc cycles and compares; the model decides the interrupts with the same lines
static bool run_e(Model& m, Lines& L, int ncyc, const char* what) {
    begin(m, &L);
    dut->boot(m);
    while (int(m.exp.size()) < ncyc) m.step();
    const bool ok = drive(m, L, 0, int(m.exp.size()), what);
    add(m.st);
    return ok;
}
// first cycle of an interrupt sequence in the model (discarded op), -1 if none
static int first_seq(const Model& m) {
    for (size_t t = 0; t < m.exp.size(); ++t) if (!std::strcmp(m.exp[t].sym, "op discarded")) return int(t);
    return -1;
}
static void test_e() {
    const int f0 = fail;
    int runs = 0;
    // E1 1-cycle chain with IRQ down and I = 0: nothing until the end of the first multi-cycle instruction
    for (int k = 0; k < 40 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m); m.p &= u8(~PI);
        std::vector<u8> c;
        const int n1 = 1 + int(rnd() % 10);
        static const u8 ONE[] = {0xE8, 0xC8, 0x1B, 0xCA, 0x88, 0x3B, 0xAA, 0xA8, 0x4B, 0x5B, 0xEA, 0x18, 0x38, 0x9A, 0x2B};
        for (int i = 0; i < n1; ++i) c.push_back(ONE[rnd() % 15]);
        c.push_back(0xA9); c.push_back(rnd8());              // LDA #
        prog(m, c);
        Lines L; L.init(200);
        for (int i = int(rnd() % 3); i < 200; ++i) L.irq[i] = 0;
        if (!run_e(m, L, 40, "E1")) break;
        ++runs;
    }
    // E2 hijacking: IRQ, then NMI edge at every cycle of the sequence; line up after 2 or after many cycles
    for (int k = 0; k < 8 * 6 && fail < MAXMSG; ++k) {
        const u32 sd = rnd();
        Model m0; rnd_state(m0); m0.p &= u8(~PI); m0.seed = sd;
        const Model base = m0;
        Lines L; L.init(200);
        for (int i = 0; i < 200; ++i) L.irq[i] = 0;
        Model m1 = base;
        begin(m1, &L);
        while (m1.exp.size() < 60) m1.step();
        const int c0 = first_seq(m1);
        if (c0 < 0) continue;
        const int at = c0 + (k % 8) - 1;
        const int up = (k / 8) % 2 ? 2 : 40;
        for (int i = at; i < at + up && i < 200; ++i) if (i >= 0) L.nmi[i] = 0;
        Model m = base;
        if (!run_e(m, L, 80, "E2")) break;
        ++runs;
    }
    // E3 BRK with NMI at every cycle: no hijacking
    for (int k = 0; k < 7 * 2 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        prog(m, {0x00, rnd8()});
        Lines L; L.init(200);
        const int at = k % 7, up = (k / 7) ? 2 : 50;
        for (int i = at; i < at + up; ++i) L.nmi[i] = 0;
        if (!run_e(m, L, 60, "E3")) break;
        ++runs;
    }
    // E4 mask: CLI (2 cycles, new I already at the decision: the IRQ is taken right after),
    // SEI (2, new I: not taken after SEI), PLP (3, new I from the next instruction),
    // RTI (5, immediately), with IRQ down
    for (int k = 0; k < 40 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        std::vector<u8> c;
        switch (k % 4) {
            case 0: m.p |= PI; c = {0x58, 0xA9, 0x00, 0xEA, 0xEA}; break;               // CLI, LDA #
            case 1: m.p &= u8(~PI); c = {0x78, 0xEA, 0xA9, 0x01}; break;                 // SEI
            case 2: m.p = u8(m.p ^ PI); c = {0x28, 0xA9, 0x02, 0xEA}; break;             // PLP
            default: m.p |= PI; c = {0x40, 0xEA, 0xEA}; break;                           // RTI
        }
        prog(m, c);
        // stack: a P with random I and a return address
        const u16 s1 = m.sinc(), s2 = u16(m.E() ? ((m.s & 0xFF00) | u8(m.s + 2)) : m.s + 2), s3 = u16(m.E() ? ((m.s & 0xFF00) | u8(m.s + 3)) : m.s + 3);
        m.mw(s1, u8(rnd8() & ~PB)); m.mw(s2, rnd8()); m.mw(s3, rnd8());
        Lines L; L.init(200);
        for (int i = 0; i < 200; ++i) L.irq[i] = 0;
        if (!run_e(m, L, 30, "E4")) break;
        ++runs;
    }
    // E5 S.O.: edge during a run of NOPs (no instruction writes V)
    for (int k = 0; k < 10 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m); m.p &= u8(~PV);
        prog(m, std::vector<u8>(30, 0xEA));
        Lines L; L.init(200);
        for (int i = 3 + int(rnd() % 10); i < 200; ++i) L.so[i] = 0;
        if (!run_e(m, L, 25, "E5")) break;
        ++runs;
    }
    // E6 stack at T0: RTS right after TXS, TYS, CLE, SEE, RTN, with SPL and X at the page edges
    for (int k = 0; k < 60 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        static const u8 SP[] = {0xFF, 0xFE, 0x00, 0x01};
        m.s = u16((m.s & 0xFF00) | SP[rnd() % 4]);
        m.x = SP[rnd() % 4];
        std::vector<u8> c;
        switch (k % 5) {
            case 0: c = {0x9A, 0x60}; break;                     // TXS, RTS
            case 1: c = {0x2B, 0x60}; break;                     // TYS, RTS
            case 2: m.p |= PE; c = {0x02, 0x60}; break;          // CLE, RTS
            case 3: m.p &= u8(~PE); c = {0x03, 0x60}; break;     // SEE, RTS
            default: c = {0x62, SP[rnd() % 4]}; break;           // RTN #n, then RTS on return
        }
        prog(m, c);
        if (k % 5 == 4) {                                        // RTN returns to an RTS
            const u16 tg = u16(m.pc + 0x40 + (rnd() & 0x3F));
            const u16 s1 = m.sinc(), s2 = m.E() ? u16((m.s & 0xFF00) | u8(m.s + 2)) : u16(m.s + 2);
            m.mw(s1, u8(tg - 1)); m.mw(s2, u8((tg - 1) >> 8)); m.mw(tg, 0x60);
        }
        Lines L; L.init(200);
        if (!run_e(m, L, 30, "E6")) break;
        ++runs;
    }
    // E7 (d,SP),Y right after a CLE/SEE that changes E: S + d crosses the page, the wrap
    //    already depends on the new E
    for (int k = 0; k < 40 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        const bool cle = (k & 1) != 0;
        if (cle) m.p |= PE; else m.p &= u8(~PE);
        m.s = u16((m.s & 0xFF00) | (0xF0 + (rnd() & 0x0F)));
        prog(m, {u8(cle ? 0x02 : 0x03), u8((k & 2) ? 0xE2 : 0x82), u8(0x20 + (rnd() % 0xE0))});
        Lines L; L.init(200);
        if (!run_e(m, L, 30, "E7")) break;
        ++runs;
    }
    std::printf("E  targeted interrupts: %d tests: %s\n", runs, fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// F. NMI arriving only in a cycle with RDY low: the chip remembers it
// ----------------------------------------------------------------------------
static void test_f() {
    const int f0 = fail;
    int runs = 0;
    for (int k = 0; k < 20 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        std::vector<u8> c(6, 0xEA);
        c.push_back(0xA9); c.push_back(0x00);
        prog(m, c);
        Lines L; L.init(200);
        L.pulse[1 + int(rnd() % 6)] = 1;
        if (!run_e(m, L, 40, "F")) break;
        ++runs;
    }
    std::printf("F  NMI with RDY low: %d tests: %s\n", runs, fail == f0 ? "PASS" : "FAIL");
}

// ----------------------------------------------------------------------------
// M. 4510 (MAPV = 1, docs/05-65ce02-4510.md §7): MAP and translation, inhibition until the NOP,
//    remembered NMI, reset
// ----------------------------------------------------------------------------
// writes code at logical addresses from 'at' with the mapper that will be active when it runs
static void put_map(Model& m, u8 ma, u8 mx, u8 my, u8 mz, u16 at, const std::vector<u8>& code) {
    const u8 a0 = m.ma, x0 = m.mx, y0 = m.my, z0 = m.mz;
    m.ma = ma; m.mx = mx; m.my = my; m.mz = mz;
    for (size_t i = 0; i < code.size(); ++i) m.mw(u16(at + i), code[i]);
    m.ma = a0; m.mx = x0; m.my = y0; m.mz = z0;
}
static int find_op(const Model& m, u8 op, int from) {
    for (int t = (from < 0 ? 0 : from); t < int(m.exp.size()); ++t)
        if (m.exp[t].sync && m.exp[t].op == op && !std::strcmp(m.exp[t].sym, "op")) return t;
    return -1;
}
static void test_m() {
    if (!MAPV) return;
    const int f0 = fail;
    int runs = 0;
    // M1 LDA LDX LDY LDZ #, MAP, 0-4 instructions, NOP, LDA #...: bus "op - - -", new mapper from
    //    the fetch after MAP; IRQ (I = 0) and NMI edge during the inhibition: taken at the decision
    //    of the instruction after the NOP
    static const u8 MID[] = {0xA9, 0xE8, 0x09, 0x1B, 0x29, 0xC8};   // LDA # INX ORA # INZ AND # INY
    for (int k = 0; k < 160 && fail < MAXMSG; ++k) {
        Model base; rnd_state(base);
        base.p &= u8(~PI);
        u8 va = edge8(), vx = rnd8(), vy = edge8(), vz = rnd8();
        if (k % 8 == 0) { vx &= 0x0F; vz &= 0x0F; }                        // no block mapped
        else if (k % 8 == 1) { vx |= 0xF0; vz |= 0xF0; }                   // all mapped
        else if (k % 8 == 2) { va = 0; vx &= 0xF0; vy = 0; vz &= 0xF0; }   // offset 0: only MAP/ changes
        const u16 pc0 = base.pc;
        put_map(base, base.ma, base.mx, base.my, base.mz, pc0, {0xA9, va, 0xA2, vx, 0xA0, vy, 0xA3, vz, 0x5C});
        const int v = k % 4;
        const int j = (v == 3) ? 0 : int(rnd() % 5);
        std::vector<u8> c2;
        for (int i = 0; i < j; ++i) {
            const u8 o = MID[rnd() % 6];
            c2.push_back(o);
            if (o == 0xA9 || o == 0x09 || o == 0x29) c2.push_back(rnd8());
        }
        c2.push_back(0xEA);
        for (int i = 0; i < 12; ++i) { c2.push_back(0xA9); c2.push_back(rnd8()); }
        put_map(base, va, vx, vy, vz, u16(pc0 + 9), c2);
        // dry run, lines held steady: where MAP and NOP fall
        Lines L0; L0.init(300);
        Model m1 = base;
        begin(m1, &L0);
        while (m1.exp.size() < 60) m1.step();
        const int tm = find_op(m1, 0x5C, 0), tn = find_op(m1, 0xEA, tm + 1);
        if (tm < 0 || tn < 0) { ++fail; std::printf("FAIL M1: program without MAP or without NOP\n"); break; }
        Lines L; L.init(300);
        if (v != 1) for (int i = tm + int(rnd() % 4); i < 300; ++i) L.irq[i] = 0;
        if (v == 1 || v == 2) {
            const int at = tm + int(rnd() % (tn - tm + 1)), up = (rnd() & 1) ? 2 : 60;
            for (int i = at; i < at + up && i < 300; ++i) L.nmi[i] = 0;
        }
        Model m = base;
        if (!run_e(m, L, 70, "M1")) break;
        ++runs;
    }
    // M2 MAP with block 7 mapped and an offset, a few instructions, RES: FFFC vector not translated,
    //    MAP/ high, inhibition off (CLI, and the low IRQ is taken right after)
    for (int k = 0; k < 40 && fail < MAXMSG; ++k) {
        Model m; rnd_state(m);
        m.p |= PI;
        const u8 va = edge8(), vx = rnd8(), vy = u8(rnd8() | 1), vz = u8(rnd8() | 0x80);
        const u16 pc0 = m.pc;
        put_map(m, m.ma, m.mx, m.my, m.mz, pc0, {0xA9, va, 0xA2, vx, 0xA0, vy, 0xA3, vz, 0x5C});
        std::vector<u8> c2;
        for (int i = 0; i < 8; ++i) { c2.push_back(0xA9); c2.push_back(rnd8()); }
        put_map(m, va, vx, vy, vz, u16(pc0 + 9), c2);
        const u16 tg = u16(0x0200 + (rnd() % 0x7E00));
        put_map(m, 0, 0, 0, 0, 0xFFFC, {u8(tg), u8(tg >> 8)});
        put_map(m, 0, 0, 0, 0, tg, {0x58, 0xA9, rnd8(), 0xA9, rnd8(), 0xEA, 0xEA});
        Lines L; L.init(400);
        begin(m, &L);
        dut->boot(m);
        const int nst = 5 + int(rnd() % 4);
        for (int i = 0; i < nst; ++i) m.step();
        if (!drive(m, L, 0, int(m.exp.size()), "M2 before")) break;
        {
            const SS q = dut->get();
            m.a = u8(sget(q, "a")); m.x = u8(sget(q, "x")); m.y = u8(sget(q, "y")); m.z = u8(sget(q, "z"));
            m.b = u8(sget(q, "b")); m.s = u16(sget(q, "s")); m.p = p8(sget(q, "p"));
        }
        dut->top.rst = 1;
        dut->top.cen = 1; dut->clock(); dut->clock();
        dut->top.rst = 0; dut->top.cen = 0; dut->top.eval();
        // M4 in the chain right after RES (not on the bus: the reset IR at EA would clear the
        // inhibition at the first T0 anyway)
        {
            const SS q = dut->get();
            if (sget(q, "ma") || sget(q, "mx") || sget(q, "my") || sget(q, "mz") || sget(q, "inh")) {
                if (++fail < MAXMSG)
                    std::printf("FAIL M2: chain after RES: mapper %02X%02X%02X%02X inhibit %u, expected all 0\n",
                                sget(q, "ma"), sget(q, "mx"), sget(q, "my"), sget(q, "mz"), sget(q, "inh"));
                break;
            }
        }
        const int t0 = int(m.exp.size());
        for (int i = t0; i < 400; ++i) L.irq[i] = 0;
        m.reset();
        m.step(); m.step(); m.step(); m.step();
        if (!drive(m, L, t0, int(m.exp.size()), "M2")) break;
        add(m.st);
        ++runs;
    }
    std::printf("M  4510, MAP: %d tests: %s\n", runs, fail == f0 ? "PASS" : "FAIL");
}

int main(int argc, char** argv) {
    if (argc < 2 || !load_table(argv[1])) { std::printf("usage: %s <65ce02_opcode.tsv> [cases]\n", argv[0]); return 2; }
    const int cases = argc > 2 ? std::atoi(argv[2]) : 40;
    Dut d;
    dut = &d;
    dut->top.rst = 1; dut->clock(); dut->clock(); dut->top.rst = 0; dut->top.eval();
    std::printf("%s, savestate %u bits, %d cases per opcode\n", MAPV ? "4510 (CE02 = 1, MAP = 1)" : "65CE02",
                dut->top.ss_width, cases);
    test_t();
    test_c();
    test_a(cases);
    test_b(cases * 4);
    test_d(cases);
    test_e();
    test_f();
    test_m();
    long nops = 0;
    for (int i = 0; i < 256; ++i) if (tot.ops[i]) ++nops;
    std::printf("coverage: IRQ %ld, NMI %ld, hijacks %ld, NMI lost %ld, NMI during BRK %ld, IRQ on 1-cycle instructions %ld\n",
                tot.irq, tot.nmi, tot.hij, tot.lost, tot.brkn, tot.chain);
    std::printf("           E=0 %ld, E=1 %ld, decimal %ld, RTS %ld, S.O. %ld, NMI with RDY low %ld, opcodes seen in programs %ld\n",
                tot.e0, tot.e1, tot.d1, tot.rts_t0, tot.so, tot.pulse, nops);
    std::printf("           IRQ right after CLI %ld, IRQ stopped by SEI %ld\n", tot.cli_irq, tot.sei_blk);
    if (MAPV)
        std::printf("           MAP %ld, translated cycles %ld, inhibited decisions %ld, NMI latched %ld, interrupts after NOP %ld, reset with full mapper %ld\n",
                    tot.map, tot.mapped, tot.inhb, tot.nmirem, tot.after_nop, tot.rinh);
    const bool cov = tot.irq && tot.nmi && tot.hij && tot.lost && tot.brkn && tot.chain && tot.e0 && tot.e1 && tot.d1 &&
                     tot.rts_t0 && tot.so && tot.pulse && tot.cli_irq && tot.sei_blk &&
                     (!MAPV || (tot.map && tot.mapped && tot.inhb && tot.nmirem && tot.after_nop && tot.rinh));
    if (!cov) { ++fail; std::printf("FAIL insufficient coverage\n"); }
    std::printf(fail ? "FAIL (%d errors)\n" : "PASS (0 errors)\n", fail);
    if (!fail) std::printf("ALL PASS\n");
    return fail ? 1 : 0;
}
