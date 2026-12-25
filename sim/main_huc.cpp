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

// HuC6280 bench: rm6502 with HUC = 1 (CPU MODE, one cen = one cycle) and rm6280 (6280 MODE,
// one cen = one period, with timer, interrupt registers, ports, chip enable).
//
// The model (struct Model) is written from docs/03-huc6280.md: it generates,
// cycle by cycle, access (vma), R/W, PHYSICAL address, data, SYNC and speed, with the
// interrupts of §4 and, in 6280 mode, the registers of §6 period by period. Each cycle
// carries a bus symbol ("R PC+1", "i", "W S-1"...): the optional test T compares the symbols
// with a table of bus symbols row by row, when one is given (it is not distributed); the
// other tests compare the DUT with the model at every cycle.
//
// Tests: T table; A opcodes; B arithmetic and T = 1; C chains with interrupts, VDC wait,
// transfers; D interrupts in every cycle; E savestate in every cycle; F reset; G speed;
// H rm6280: timer, registers, masks, ports, chip enable.
// Exit: 0 = PASS, 1 = FAIL, 2 = malformed inputs.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <string>
#include <vector>

#include "Vrm6502_huc_tb.h"
#include "doc_model.h"
#include "verilated.h"

double sc_time_stamp() { return 0; }

typedef uint16_t u16;
typedef uint32_t u32;

static bool TOP = false;   // DUT = rm6280

// ----------------------------------------------------------------------------
// Random
// ----------------------------------------------------------------------------
static uint64_t rs = 0x6280C0DE7654321ULL;
static u32 rnd() { rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17; return u32(rs >> 24); }
static u8 rnd8() { return u8(rnd()); }
static u8 edge8() {
    static const u8 e[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    return (rnd() & 3) ? rnd8() : e[rnd() % 6];
}

// ----------------------------------------------------------------------------
// Tables
// ----------------------------------------------------------------------------
struct HRow { std::string mn, mode; int bytes, cyc; };
static HRow tab[256];
static std::map<std::string, std::string> busrow;   // "op|variant" -> bus

static bool in(const std::string& s, const char* list) {
    const std::string l = std::string(" ") + list + " ";
    return l.find(" " + s + " ") != std::string::npos;
}
static bool bits_op(const std::string& m) { return m.size() == 4 && (m.compare(0, 3, "RMB") == 0 || m.compare(0, 3, "SMB") == 0); }
static bool bb_op(const std::string& m) { return m.size() == 4 && (m.compare(0, 3, "BBR") == 0 || m.compare(0, 3, "BBS") == 0); }
static bool blk_op(const std::string& m) { return in(m, "TII TDD TIN TIA TAI"); }

// ----------------------------------------------------------------------------
// Lines (one per CPU cycle) and 6280-mode registers
// ----------------------------------------------------------------------------
static int li(const std::vector<u8>& v, int c) { return (c >= 0 && c < int(v.size())) ? v[c] : 1; }

struct Lines {
    std::vector<u8> irq2, irq1, tiq, nmi;   // 1 = high; tiq only in CPU mode
    std::vector<int> edges;
    void init(int n) { irq2.assign(n, 1); irq1.assign(n, 1); tiq.assign(n, 1); nmi.assign(n, 1); }
    void seal() {
        edges.assign(nmi.size(), 0);
        int c = 0;
        for (size_t t = 0; t < nmi.size(); ++t) { if ((t ? nmi[t - 1] : 1) && !nmi[t]) ++c; edges[t] = c; }
    }
};

struct Dev {   // docs/03-huc6280.md §6
    u8 reload = 0, count = 0, dis = 0, o = 0xFF, k = 0;
    int pre = 0;
    bool run = false, tiq = false;
};

struct Cyc { u32 a; bool vma, rw; u8 d; bool sync, hs; std::string sym; int op; };

struct Stat { long irq2, irq1, tim, nmi, brk, vdc, blk, tmode, dec, rdpc, nopoll, maskwr, devrd, devwr; };
static Stat stat;

static bool vdc_range(u32 p) { return p >= 0x1FE000 && p <= 0x1FE7FF; }

// ----------------------------------------------------------------------------
// Model
// ----------------------------------------------------------------------------
struct Model {
    u8 a = 0, x = 0, y = 0, s = 0, p = 0, t = 0;
    u16 pc = 0;
    u8 mpr[8] = {0};
    bool hs = true;
    std::vector<u8> mem;
    std::vector<Cyc> exp;
    std::vector<int> ends;
    const Lines* L = nullptr;
    Dev dev;
    int n = 0;          // cycles emitted
    int nmi_from = -1;
    bool take = false;
    int vsel = 0;
    int hs_after = -1;
    int cur = -1;       // current opcode (-1 = interrupt sequence), for messages
    std::vector<u8> tiqv;   // 6280 mode: TIQ seen by the CPU at the close of each cycle  // CSL, CSH: new speed after the access, before any VDC wait
    bool tx = false;    // the current instruction has T = 1
    bool crossed = false;

    Model() : mem(1u << 21) {}
    bool full() const { return n + 400 > int(L->nmi.size()); }

    u32 phys(u16 la) const { return (u32(mpr[la >> 13]) << 13) | (la & 0x1FFF); }

    // 6280-mode registers: read in the period that closes the cycle
    bool devsel(u32 ph) const { return TOP && (ph >> 13) == 0xFF && ((ph >> 10) & 7) >= 3; }
    u8 devread(u32 ph) const {
        const int sub = (ph >> 10) & 7;
        if (sub == 3) return dev.count & 0x7F;
        if (sub == 4) return dev.k;
        if (sub == 5) {
            const int r = ph & 3;
            if (r == 2) return dev.dis;
            if (r == 3) return u8((dev.tiq ? 4 : 0) | (!li(L->irq1, n) ? 2 : 0) | (!li(L->irq2, n) ? 1 : 0));
        }
        return 0;
    }
    // one timer period
    void tick() {
        if (!dev.run) return;
        if (dev.pre == 1023) {
            dev.pre = 0;
            if (dev.count == 0) { dev.count = dev.reload; dev.tiq = true; }
            else --dev.count;
        }
        else ++dev.pre;
    }
    void devwrite(u32 ph, u8 d, bool borrow) {
        const int sub = (ph >> 10) & 7;
        if (sub == 3) {
            if (!(ph & 1)) dev.reload = d & 0x7F;
            else {
                if ((d & 1) && !dev.run) { dev.count = dev.reload; dev.pre = 1; }   // start: the period of the write counts
                dev.run = d & 1;
            }
        }
        else if (sub == 4) dev.o = d;
        else if (sub == 5) {
            if ((ph & 3) == 2) dev.dis = d & 7;
            if ((ph & 3) == 3 && !borrow) dev.tiq = false;
        }
        ++stat.devwr;
    }

    // one cycle; in 6280 mode the timer advances by 1 or 4 periods
    void emit(u32 ph, bool vma, bool rw, u8 d, bool sy, const std::string& sym) {
        if (TOP) {
            const int tempi = hs ? 1 : 4;
            for (int k = 0; k < tempi - 1; ++k) tick();
            const bool will_borrow = dev.run && dev.pre == 1023 && dev.count == 0;
            // TIQ at the close: the value before the borrow of this period, minus a write that clears it now
            const bool tiq_pre = dev.tiq && !(vma && !rw && devsel(ph) && ((ph >> 10) & 7) == 5 && (ph & 3) == 3);
            if (int(tiqv.size()) <= n) tiqv.resize(n + 1, 0);
            tiqv[n] = tiq_pre;
            if (vma && rw && devsel(ph)) { d = devread(ph); ++stat.devrd; }
            const bool dw = vma && !rw && devsel(ph);
            if (dw && ((ph >> 10) & 7) == 3 && (ph & 1) && (d & 1) && !dev.run) {
                tick();
                devwrite(ph, d, will_borrow);   // the start wins over the decrement of this period
            }
            else {
                tick();
                if (dw) devwrite(ph, d, will_borrow);
            }
        }
        exp.push_back(Cyc{ph, vma, rw, d, sy, hs, sym, cur});
        ends.push_back(n);
        ++n;
        if (hs_after >= 0) { hs = hs_after != 0; hs_after = -1; }
        if (vma && vdc_range(ph)) { ++stat.vdc; idle(); }   // VDC wait (docs/03-huc6280.md §7)
    }
    u8 rd(u16 la, const std::string& sym, bool sy = false) {
        const u32 ph = phys(la);
        const size_t i = exp.size();
        emit(ph, true, true, mem[ph], sy, sym);
        return exp[i].d;
    }
    u8 rdp(u32 ph, const std::string& sym) { const size_t i = exp.size(); emit(ph, true, true, mem[ph], false, sym); return exp[i].d; }
    void wr(u16 la, u8 d, const std::string& sym) { const u32 ph = phys(la); emit(ph, true, false, d, false, sym); if (!devsel(ph)) mem[ph] = d; }
    void wrp(u32 ph, u8 d, const std::string& sym) { emit(ph, true, false, d, false, sym); if (!devsel(ph)) mem[ph] = d; }
    void idle() { emit(0, false, true, 0, false, "i"); }
    u16 zp(u8 z) const { return u16(0x2000 | z); }
    u16 sp(u8 v) const { return u16(0x2100 | v); }

    // lines seen by the CPU at the close of cycle c (6280 mode: masks and TIQ of the model,
    // with the write of that same cycle already valid)
    void lines(int c, bool& i2, bool& i1, bool& ti) const {
        if (!TOP) { i2 = !li(L->irq2, c); i1 = !li(L->irq1, c); ti = !li(L->tiq, c); return; }
        i2 = !li(L->irq2, c) && !(dev.dis & 1);
        i1 = !li(L->irq1, c) && !(dev.dis & 2);
        ti = (c < int(tiqv.size()) && tiqv[c]) && !(dev.dis & 4);
    }
    int nedges(int ts) const { return ts < 0 ? 0 : L->edges[ts < int(L->edges.size()) ? ts : int(L->edges.size()) - 1]; }
    bool pend(int ts) const { return nedges(ts) > nedges(nmi_from); }
    // docs/03-huc6280.md §4: IRQ in the last cycle, NMI with the edge by the second-to-last
    bool poll(u8 pm, bool nmi_only = false) {
        const int e = ends.back();
        bool i2, i1, ti;
        lines(e, i2, i1, ti);
        const bool m = !(pm & PI) && !nmi_only;
        if (pend(e - 1)) { vsel = 0; nmi_from = e - 1; return true; }
        if (m && ti) { vsel = 1; return true; }
        if (m && i1) { vsel = 2; return true; }
        if (m && i2) { vsel = 3; return true; }
        return false;
    }

    void push(u8 d, int k) { wr(sp(u8(s - 0)), d, "W S" + std::string(k ? "-" : "+") + std::to_string(k)); --s; }

    void vectors(bool brk) {
        static const u16 vec[4] = {0xFFFC, 0xFFFA, 0xFFF8, 0xFFF6};
        const u16 v = brk ? 0xFFF6 : vec[vsel];
        char b[16];
        std::snprintf(b, sizeof b, "R V%04X", v);
        const u8 lo = rd(v, b);
        std::snprintf(b, sizeof b, "R V%04X", v + 1);
        const u8 hi = rd(u16(v + 1), b);
        pc = u16(lo | (hi << 8));
        p = u8((p | PI) & ~PD);
        t = 0;
        if (brk) ++stat.brk;
        else if (vsel == 0) ++stat.nmi; else if (vsel == 1) ++stat.tim; else if (vsel == 2) ++stat.irq1; else ++stat.irq2;
        take = poll(p, true);                    // after the sequence only the NMI
    }

    void interrupt() {
        ends.clear();
        cur = -1;
        rd(pc, "R PC", true);
        rd(pc, "R PC");
        idle();
        push(u8(pc >> 8), 0);
        push(u8(pc), 1);
        push(u8((p & PALL) | (t ? 0x20 : 0)), 2);
        vectors(false);
    }

    // semantics (docs/03-huc6280.md §3, §1; docs/02-cmos.md §2, §3 for the rest)
    void data(const std::string& mn, const std::string& mode, u8 m, Out& o) {
        In i = {a, x, y, s, p, m, 0};
        o.a = a; o.x = x; o.y = y; o.s = s; o.p = p; o.w = false; o.mem = 0;
        const bool c = (p & PC) != 0, d = (p & PD) != 0;
        if (mn == "ADC" || mn == "SBC") {
            Ar q = mn == "ADC" ? adc(a, m, c, false) : adc(a, u8(~m), c, false);
            if (d) {
                if (mn == "ADC") q.r = adc(a, m, c, true).r, q.c = adc(a, m, c, true).c;
                else {   // docs/03-huc6280.md §1: per digit, low first, with each digit's borrow
                    int bor = c ? 0 : 1, r8 = 0;
                    for (int k = 0; k < 2; ++k) {
                        int dg = ((a >> (4 * k)) & 15) - ((m >> (4 * k)) & 15) - bor;
                        if (dg < 0 || dg > 9) { dg = (dg - 6) & 15; bor = 1; }
                        else bor = 0;
                        r8 |= dg << (4 * k);
                    }
                    q.r = u8(r8);
                    q.c = bor == 0;
                }
                q.n = (q.r & 0x80) != 0; q.z = q.r == 0; q.v = (p & PV) != 0;   // V unchanged
            }
            o.a = q.r; setf(o.p, PN, q.n); setf(o.p, PV, q.v); setf(o.p, PZ, q.z); setf(o.p, PC, q.c);
            return;
        }
        if (mode == "acc" && mn == "INC") { o.a = u8(a + 1); nz(o.p, o.a); return; }
        if (mode == "acc" && mn == "DEC") { o.a = u8(a - 1); nz(o.p, o.a); return; }
        // docs/03-huc6280.md §7: BIT (also #), TSB, TRB set N = M7 and V = M6
        if (mn == "BIT") { setf(o.p, PN, (m & 0x80) != 0); setf(o.p, PV, (m & 0x40) != 0); setf(o.p, PZ, (a & m) == 0); return; }
        if (mn == "STZ") { o.w = true; o.mem = 0; return; }
        if (mn == "TSB" || mn == "TRB") {
            // docs/03-huc6280.md §7: Z from the written result (TSB: A OR M; TRB: M AND NOT A)
            o.w = true; o.mem = mn == "TSB" ? u8(m | a) : u8(m & ~a);
            setf(o.p, PN, (m & 0x80) != 0); setf(o.p, PV, (m & 0x40) != 0); setf(o.p, PZ, o.mem == 0);
            return;
        }
        if (mn == "PLX") { o.x = m; nz(o.p, m); return; }
        if (mn == "PLY") { o.y = m; nz(o.p, m); return; }
        if (mn == "CLA") { o.a = 0; return; }
        if (mn == "CLX") { o.x = 0; return; }
        if (mn == "CLY") { o.y = 0; return; }
        if (mn == "SXY") { o.x = y; o.y = x; return; }
        if (mn == "SAX") { o.a = x; o.x = a; return; }
        if (mn == "SAY") { o.a = y; o.y = a; return; }
        if (bits_op(mn)) {
            const u8 b = u8(1 << (mn[3] - '0'));
            o.w = true; o.mem = mn[0] == 'R' ? u8(m & ~b) : u8(m | b);
            return;
        }
        doc_exec(mn, mode == "acc", i, o);
        if (mn == "PLP" || mn == "RTI") o.p = m & PALL;
    }
    void commit(const Out& o) { a = o.a; x = o.x; y = o.y; s = o.s; p = o.p; }

    // T = 1 (docs/03-huc6280.md §1, §7): the operation on M(X), A unchanged
    void tmode(const std::string& mn, u8 m) {
        idle();
        const u8 mx = rd(zp(x), "R M(X)");
        const u8 sa = a;
        a = mx;
        Out o;
        data(mn, "", m, o);
        a = sa;
        wr(zp(x), o.a, "W M(X)");
        p = o.p;
        ++stat.tmode;
        if (mn == "ADC" && (p & PD)) idle();   // T = 1, D = 1: the extra cycle after the write
    }

    // memory operands
    void mem_op(const HRow& r, int op) {
        const std::string& md = r.mode;
        const std::string& mn = r.mn;
        const bool w = in(mn, "STA STX STY STZ"), rmw = in(mn, "ASL LSR ROL ROR INC DEC TSB TRB") || bits_op(mn);
        const bool top = tx && in(mn, "ADC AND EOR ORA");
        u16 ea = 0;
        std::string sym;
        Out o;
        if (md == "imm") {
            const u8 v = rd(u16(pc + 1), "R PC+1");
            pc = u16(pc + 2);
            if (top) { tmode(mn, v); return; }
            data(mn, md, v, o);
            commit(o);
            if (in(mn, "ADC SBC") && (o.p & PD)) { idle(); ++stat.dec; }
            return;
        }
        const u8 b1 = rd(u16(pc + 1), "R PC+1");
        if (md == "zp" || md == "zpx" || md == "zpy") {
            idle();
            ea = zp(u8(b1 + (md == "zpx" ? x : md == "zpy" ? y : 0)));
            sym = md == "zp" ? "zp" : md == "zpx" ? "zp+X" : "zp+Y";
        }
        else if (md == "abs" || md == "abx" || md == "aby") {
            const u8 hi = rd(u16(pc + 2), "R PC+2");
            idle();
            ea = u16((b1 | (hi << 8)) + (md == "abx" ? x : md == "aby" ? y : 0));
            sym = md == "abs" ? "abs" : md == "abx" ? "abs+X" : "abs+Y";
        }
        else if (md == "izx") {
            idle();
            const u8 lo = rd(zp(u8(b1 + x)), "R zp+X"), hi = rd(zp(u8(b1 + x + 1)), "R zp+X+1");
            idle();
            ea = u16(lo | (hi << 8));
            sym = "(zp,X)";
        }
        else {   // izy, zpi
            idle();
            const u8 lo = rd(zp(b1), "R zp"), hi = rd(zp(u8(b1 + 1)), "R zp+1");
            // ORA (zp),Y reads PC+2 in the sixth cycle
            if (op == 0x11 && !tx) { rd(u16(pc + 2), "R PC+2"); ++stat.rdpc; }
            else idle();
            ea = u16((lo | (hi << 8)) + (md == "izy" ? y : 0));
            sym = md == "izy" ? "(zp)+Y" : "(zp)";
        }
        pc = u16(pc + r.bytes);
        if (w) { data(mn, md, 0, o); commit(o); wr(ea, mn == "STZ" ? 0 : mn == "STA" ? a : mn == "STX" ? x : y, "W " + sym); return; }
        const u8 v = rd(ea, "R " + sym);
        if (rmw) {
            data(mn, md, v, o);
            idle();
            if (bits_op(mn)) idle();
            wr(ea, o.mem, "W " + sym);
            commit(o);
            return;
        }
        if (top) { tmode(mn, v); return; }
        data(mn, md, v, o);
        commit(o);
        if (in(mn, "ADC SBC") && (o.p & PD)) {
            ++stat.dec;
            if (op == 0x61) { rd(pc, "R PC+2"); ++stat.rdpc; }
            else idle();
        }
    }

    void branch(const HRow& r, int op) {
        const std::string& mn = r.mn;
        u8 off;
        bool tk;
        u16 next;
        if (r.mode == "bb") {
            const u8 z = rd(u16(pc + 1), "R PC+1");
            idle(); idle();
            const u8 v = rd(zp(z), "R zp");
            off = rd(u16(pc + 2), "R PC+2");
            next = u16(pc + 3);
            tk = (((v >> (mn[3] - '0')) & 1) != 0) == (mn[2] == 'S');
            if (tk) { idle(); idle(); }
        }
        else {
            off = rd(u16(pc + 1), "R PC+1");
            next = u16(pc + 2);
            tk = mn == "BRA" ? true : mn == "BPL" ? !(p & PN) : mn == "BMI" ? (p & PN) != 0 : mn == "BVC" ? !(p & PV)
               : mn == "BVS" ? (p & PV) != 0 : mn == "BCC" ? !(p & PC) : mn == "BCS" ? (p & PC) != 0
               : mn == "BNE" ? !(p & PZ) : (p & PZ) != 0;
            if (tk) {
                if (op == 0xD0 || op == 0x80) idle();
                else { pc = next; rd(next, "R PC+2"); ++stat.rdpc; }
                idle();
            }
        }
        pc = tk ? u16(next + int8_t(off)) : next;
    }

    void step() {
        if (take) { interrupt(); return; }
        ends.clear();
        cur = mem[phys(pc)];
        const u8 op = rd(pc, "R PC", true);
        cur = op;   // in 6280 mode the opcode can come from an internal register
        exp.back().op = op;
        tx = t != 0;
        t = 0;
        const HRow& r = tab[op];
        const std::string& mn = r.mn;
        const u8 oldp = p;
        bool oldmask = false;
        Out o;
        if (mn == "-") { idle(); pc = u16(pc + 1); }
        else if (mn == "BRK") {
            rd(u16(pc + 1), "R PC+1");
            idle();
            const u16 ret = u16(pc + 2);
            // BRK is an instruction: its read has already cleared T, as for PHP
            // (docs/03-huc6280.md §1)
            push(u8(ret >> 8), 0); push(u8(ret), 1); push(u8((p & PALL) | 0x10), 2);
            vectors(true);
            return;
        }
        else if (r.mode == "rel" && mn == "BSR") {
            idle();
            const u16 ret = u16(pc + 1);
            push(u8(ret >> 8), 0); push(u8(ret), 1);
            const u8 off = rd(u16(pc + 1), "R PC+1");
            idle(); idle(); idle();
            pc = u16(pc + 2 + int8_t(off));
        }
        else if (r.mode == "rel" || r.mode == "bb") branch(r, op);
        else if (mn == "JSR") {
            const u8 lo = rd(u16(pc + 1), "R PC+1");
            const u8 hi = rd(u16(pc + 2), "R PC+2");
            idle();
            const u16 ret = u16(pc + 2);
            push(u8(ret >> 8), 0); push(u8(ret), 1);
            idle();
            pc = u16(lo | (hi << 8));
        }
        else if (mn == "RTS" || mn == "RTI") {
            idle(); idle(); idle();
            if (mn == "RTI") { const u8 v = rd(sp(u8(s + 1)), "R S+1"); ++s; p = v & PALL; t = (v >> 5) & 1; }
            const int k = mn == "RTI" ? 2 : 1;
            const u8 lo = rd(sp(u8(s + 1)), "R S+" + std::to_string(k));
            const u8 hi = rd(sp(u8(s + 2)), "R S+" + std::to_string(k + 1));
            s = u8(s + 2);
            pc = u16(lo | (hi << 8));
            if (mn == "RTS") { idle(); pc = u16(pc + 1); }
        }
        else if (mn == "JMP") {
            const u8 lo = rd(u16(pc + 1), "R PC+1");
            const u8 hi = rd(u16(pc + 2), "R PC+2");
            idle();
            u16 w = u16(lo | (hi << 8));
            if (r.mode == "abs") pc = w;
            else {
                const bool ix = r.mode == "abxi";
                if (ix) w = u16(w + x);
                const u8 l2 = rd(w, ix ? "R abs+X" : "R abs");
                idle();
                const u8 h2 = rd(u16(w + 1), ix ? "R abs+X+1" : "R abs+1");
                pc = u16(l2 | (h2 << 8));
            }
        }
        else if (in(mn, "PHA PHP PHX PHY")) {
            rd(u16(pc + 1), "R PC+1");
            push(mn == "PHA" ? a : mn == "PHX" ? x : mn == "PHY" ? y : u8((p & PALL) | 0x10), 0);
            pc = u16(pc + 1);
        }
        else if (in(mn, "PLA PLP PLX PLY")) {
            idle(); idle();
            const u8 v = rd(sp(u8(s + 1)), "R S+1");
            ++s;
            data(mn, "imp", v, o);
            commit(o);
            if (mn == "PLP") { t = (v >> 5) & 1; oldmask = true; }
            pc = u16(pc + 1);
        }
        else if (blk_op(mn)) {
            const u16 p0 = pc;
            push(y, 0); push(a, 1); push(x, 2);
            s = u8(s + 3);   // S does not change
            u8 bb[6];
            for (int k = 0; k < 6; ++k) bb[k] = rd(u16(p0 + 1 + k), "R PC+" + std::to_string(k + 1));
            idle(); idle(); idle(); idle();
            u16 src = u16(bb[0] | (bb[1] << 8)), dst = u16(bb[2] | (bb[3] << 8)), len = u16(bb[4] | (bb[5] << 8));
            int alt = 0, ks = 0, kd = 0;
            do {
                const u16 sa = u16(src + (mn == "TAI" ? alt : 0));
                const u8 v = rd(sa, "R src" + std::string(ks < 0 ? "" : "+") + std::to_string(ks));
                idle();
                const u16 da = u16(dst + (mn == "TIA" ? alt : 0));
                wr(da, v, "W dst" + std::string(kd < 0 ? "" : "+") + std::to_string(kd));
                idle(); idle(); idle();
                if (mn == "TDD") { --src; --dst; --ks; --kd; }
                else if (mn == "TII") { ++src; ++dst; ++ks; ++kd; }
                else if (mn == "TIN") { ++src; ++ks; }
                else if (mn == "TIA") { ++src; ++ks; alt ^= 1; kd = alt; }
                else { ++dst; ++kd; alt ^= 1; ks = alt; }
                --len;
            } while (len != 0);
            x = rd(sp(u8(s - 2)), "R S-2");
            a = rd(sp(u8(s - 1)), "R S-1");
            y = rd(sp(s), "R S+0");
            pc = u16(p0 + 7);
            ++stat.blk;
        }
        else if (in(mn, "SXY SAX SAY")) { rd(u16(pc + 1), "R PC+1"); idle(); data(mn, "imp", 0, o); commit(o); pc = u16(pc + 1); }
        else if (in(mn, "CSL CSH")) {
            hs_after = mn == "CSH";
            rd(u16(pc + 1), "R PC+1");
            idle();
            pc = u16(pc + 1);
        }
        else if (mn == "SET") { rd(u16(pc + 1), "R PC+1"); t = 1; pc = u16(pc + 1); }
        else if (mn == "TAM") {
            const u8 v = rd(u16(pc + 1), "R PC+1");
            idle(); idle(); idle();
            for (int k = 0; k < 8; ++k) if (v & (1 << k)) mpr[k] = a;
            pc = u16(pc + 2);
        }
        else if (mn == "TMA") {
            const u8 v = rd(u16(pc + 1), "R PC+1");
            idle(); idle();
            u8 r8 = 0;
            for (int k = 7; k >= 0; --k) if (v & (1 << k)) r8 = mpr[k];
            a = r8;
            pc = u16(pc + 2);
        }
        else if (in(mn, "ST0 ST1 ST2")) {
            const u8 v = rd(u16(pc + 1), "R PC+1");
            idle();
            static const u32 sta[3] = {0x1FE000, 0x1FE002, 0x1FE003};
            wrp(sta[mn[2] - '0'], v, "W " + mn);
            pc = u16(pc + 2);
        }
        else if (mn == "TST") {
            const u8 im = rd(u16(pc + 1), "R PC+1");
            const u8 b2 = rd(u16(pc + 2), "R PC+2");
            u16 ea;
            std::string sym;
            if (r.mode == "zp" || r.mode == "zpx") {
                ea = zp(u8(b2 + (r.mode == "zpx" ? x : 0)));
                sym = r.mode == "zp" ? "R zp" : "R zp+X";
            }
            else {
                const u8 b3 = rd(u16(pc + 3), "R PC+3");
                ea = u16((b2 | (b3 << 8)) + (r.mode == "abx" ? x : 0));
                sym = r.mode == "abs" ? "R abs" : "R abs+X";
            }
            idle(); idle(); idle();
            const u8 m = rd(ea, sym);
            setf(p, PN, (m & 0x80) != 0); setf(p, PV, (m & 0x40) != 0); setf(p, PZ, (im & m) == 0);
            pc = u16(pc + r.bytes);
        }
        else if (r.mode == "imp" || r.mode == "acc") {
            rd(u16(pc + 1), "R PC+1");
            data(mn, r.mode, 0, o);
            commit(o);
            pc = u16(pc + 1);
            oldmask = mn == "CLI" || mn == "SEI";
        }
        else mem_op(r, op);
        take = poll(oldmask ? oldp : p);
    }
};

// ----------------------------------------------------------------------------
// Opcode modes: from the 65C02 where the mnemonic is the same, otherwise from docs/03-huc6280.md §3
// ----------------------------------------------------------------------------
static bool load_tables(const char* hpath, const char* cpath, const char* bpath) {
    std::ifstream fh(hpath), fc(cpath), fb;
    if (bpath) fb.open(bpath);
    if (!fh || !fc || (bpath && !fb)) { std::printf("ERROR: tables\n"); return false; }
    std::string l;
    std::getline(fh, l);
    std::getline(fc, l);
    std::vector<std::vector<std::string>> cm;
    while (std::getline(fc, l)) cm.push_back(split(l));
    int n = 0;
    while (std::getline(fh, l)) {
        const auto c = split(l);
        if (c.size() < 4 || std::stoi(c[0], nullptr, 16) != n) { std::printf("ERROR: line %d\n", n); return false; }
        HRow& r = tab[n];
        r.mn = c[1];
        r.bytes = c[2] == "-" ? 1 : std::stoi(c[2]);
        r.cyc = (c[3] == "-" || c[3].find('x') != std::string::npos) ? 0 : std::stoi(c[3]);
        if (r.mn == cm[n][1]) r.mode = cm[n][2];
        else if (r.mn == "-" || in(r.mn, "SXY SAX SAY CLA CLX CLY SET CSL CSH TII TDD TIN TIA TAI")) r.mode = "imp";
        else if (in(r.mn, "ST0 ST1 ST2 TAM TMA")) r.mode = "imm";
        else if (r.mn == "BSR") r.mode = "rel";
        else if (r.mn == "TST") r.mode = n == 0x83 ? "zp" : n == 0xA3 ? "zpx" : n == 0x93 ? "abs" : "abx";
        else { std::printf("ERROR: mode of %02X %s\n", n, r.mn.c_str()); return false; }
        ++n;
    }
    if (bpath) {
        std::getline(fb, l);
        while (std::getline(fb, l)) {
            const auto c = split(l);
            busrow[c[0] + "|" + c[2]] = c[4];
        }
    }
    return n == 256;
}

// ----------------------------------------------------------------------------
// DUT
// ----------------------------------------------------------------------------
static int fail = 0;
static const int MAXMSG = 60;
struct SS { u32 w[10]; };

struct Dut {
    VerilatedContext ctx;
    Vrm6502_huc_tb top;
    bool idle = false;
    Dut() : top(&ctx) {
        top.clk = 0; top.cen = 0; top.rst = 0; top.ss_load = 0; top.data_in = 0;
        top.irq_n = 1; top.irq1_n = 1; top.tiq_n = 1; top.nmi_n = 1; top.k_in = 0;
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
    template <class M> void boot(const M& m) {
        top.b_pc = m.pc; top.b_a = m.a; top.b_x = m.x; top.b_y = m.y; top.b_s = m.s;
        top.b_p = u8((m.p & PALL) | (m.t ? 0x20 : 0));
        uint64_t mp = 0;
        for (int i = 0; i < 8; ++i) mp |= uint64_t(m.mpr[i]) << (8 * i);
        top.b_mpr = mp;
        top.b_hsm = m.hs;
        top.eval();
        SS s;
        for (int i = 0; i < 10; ++i) s.w[i] = top.ss_boot[i];
        // in 6280 mode the tail (timer, ports) starts from the model's
        if (TOP) {
            const int cw = 126 + 135;   // CPU chain: rm6502_ss_t + rm6502_ssh_t
            if (int(top.ss_width) != cw + 39) { if (++fail < MAXMSG) std::printf("FAIL: width %u\n", top.ss_width); }
            auto put = [&](int pos, int nb, u32 v) { for (int b = 0; b < nb; ++b) { const int k = pos + b; if ((v >> b) & 1) s.w[k / 32] |= 1u << (k % 32); else s.w[k / 32] &= ~(1u << (k % 32)); } };
            // fields of rm6280_ss_t from the low bit: o, dis, tiq, run, pre, count, reload, tcnt
            int q = cw;
            put(q, 8, m.dev.o); q += 8;
            put(q, 3, m.dev.dis); q += 3;
            put(q, 1, m.dev.tiq); q += 1;
            put(q, 1, m.dev.run); q += 1;
            put(q, 10, u32(m.dev.pre)); q += 10;
            put(q, 7, m.dev.count); q += 7;
            put(q, 7, m.dev.reload); q += 7;
            put(q, 2, 0);
        }
        load(s);
    }
    void step(u8 d, int i2, int i1, int ti, int nm) {
        if (idle) {
            const int n = int(rnd() % 3);
            for (int k = 0; k < n; ++k) {
                const SS q0 = get();
                const u32 a0 = top.paddr; const u8 v0 = top.vma, r0 = top.rw, s0 = top.sync;
                top.cen = 0;
                top.data_in = rnd8(); top.irq_n = rnd() & 1; top.irq1_n = rnd() & 1; top.tiq_n = rnd() & 1; top.nmi_n = rnd() & 1;
                clock();
                const SS q1 = get();
                if (memcmp(&q0, &q1, sizeof q0) || a0 != top.paddr || v0 != top.vma || r0 != top.rw || s0 != top.sync) {
                    if (++fail < MAXMSG) std::printf("FAIL C: state changed with cen low\n");
                }
            }
        }
        top.data_in = d; top.irq_n = i2; top.irq1_n = i1; top.tiq_n = ti; top.nmi_n = nm;
        top.cen = 1;
        clock();
        top.cen = 0;
        top.eval();
    }
};
static Dut* dut;

static bool same(const Cyc& e, const char* what, int op, int cyc) {
    const Vrm6502_huc_tb& p = dut->top;
    const bool indw = !TOP && e.vma && (e.op == 0xB1 || e.op == 0x91) && (e.sym == "R (zp)+Y" || e.sym == "W (zp)+Y");
    const char* kind = (p.vma != 0) != e.vma ? "vma" : (!TOP && (p.ind != 0) != indw) ? "ind" : (p.sync != 0) != e.sync ? "SYNC" : (p.hsm != 0) != e.hs ? "speed"
                     : (e.vma && (p.rw != 0) != e.rw) ? "R/W" : (e.vma && p.paddr != e.a) ? "address"
                     : (e.vma && !e.rw && p.data_out != e.d) ? "data" : nullptr;
    if (!kind && TOP && e.vma) {
        const u32 a = e.a;
        const bool ff = (a >> 13) == 0xFF;
        const int sub = (a >> 10) & 7;
        const u8 want = u8(((ff && sub == 0) ? 0 : 1) | ((ff && sub == 1) ? 0 : 2) | ((ff && sub == 2) ? 0 : 4) | (!ff ? 0 : 8));
        if ((p.ce_n & 15) != want) kind = "chip enable";
    }
    if (!kind) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X cycle %d (%02X %s): %s, got %06X v%d %c %02X s%d h%d, expected %06X v%d %c %02X s%d h%d\n", what, op, cyc,
                    e.op & 0xFF, e.sym.c_str(), kind, p.paddr, p.vma, p.rw ? 'R' : 'W', p.data_out, p.sync, p.hsm, e.a, e.vma, e.rw ? 'R' : 'W', e.d, e.sync, e.hs);
    return false;
}

static bool regs(const Model& m, const char* what, int op) {
    const Vrm6502_huc_tb& p = dut->top;
    uint64_t mp = 0;
    for (int i = 0; i < 8; ++i) mp |= uint64_t(m.mpr[i]) << (8 * i);
    const u8 pp = u8((m.p & PALL) | (m.t ? 0x20 : 0));
    if (p.q_a == m.a && p.q_x == m.x && p.q_y == m.y && p.q_s == m.s && p.q_p == pp && p.q_mpr == mp) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X registers: A %02X/%02X X %02X/%02X Y %02X/%02X S %02X/%02X P %02X/%02X MPR %d\n", what, op,
                    p.q_a, m.a, p.q_x, m.x, p.q_y, m.y, p.q_s, m.s, p.q_p, pp, p.q_mpr == mp);
    return false;
}

// Drives the DUT over [t0, t1); in 6280 mode each cycle lasts 1 or 4 periods and cyc must be seen
// only in the last one
static bool drive(const Model& m, const Lines& L, int t0, int t1, const char* what, int op) {
    for (int t = t0; t < t1; ++t) {
        const Cyc& e = m.exp[t];
        if (!same(e, what, op, t)) {
            if (fail < 8)
                for (int j = (t > 30 ? t - 30 : 0); j < t; ++j)
                    std::printf("    %d: %02X %-12s %06X v%d\n", j, m.exp[j].op & 0xFF, m.exp[j].sym.c_str(), m.exp[j].a, m.exp[j].vma);
            return false;
        }
        const u8 d = (e.vma && e.rw) ? (TOP && m.devsel(e.a) ? rnd8() : e.d) : rnd8();
        if (TOP) {
            const int tempi = e.hs ? 1 : 4;
            for (int k = 0; k < tempi; ++k) {
                dut->top.cen = 1;
                dut->top.eval();
                const bool cy = dut->top.cyc != 0;
                dut->top.cen = 0;
                dut->top.eval();
                if (cy != (k == tempi - 1)) { if (++fail < MAXMSG) std::printf("FAIL G: cyc at the wrong time, op %02X cycle %d\n", op, t); return false; }
                dut->step(k == tempi - 1 ? d : rnd8(), li(L.irq2, t), li(L.irq1, t), 1, li(L.nmi, t));
                if (k < tempi - 1 && !same(e, what, op, t)) return false;
            }
        }
        else dut->step(d, li(L.irq2, t), li(L.irq1, t), li(L.tiq, t), li(L.nmi, t));
    }
    return true;
}

static void rnd_state(Model& m) {
    m.a = edge8(); m.x = edge8(); m.y = edge8(); m.s = edge8(); m.p = rnd8() & PALL; m.t = 0;
    m.pc = u16(0x4000 + (rnd() & 0x1FFF));
    for (int i = 0; i < 8; ++i) m.mpr[i] = u8(rnd() & 0x7F);    // memory (blocks 00-7F)
    m.mpr[1] = u8(0xF8 + (rnd() & 3));                         // zero page and stack
    m.mpr[2] = u8(rnd() & 0x7F);                               // code
    m.hs = true;
    m.dev = Dev();
    m.vsel = 0;
}

// ----------------------------------------------------------------------------
// T (optional). The model against a table of bus symbols, row by row; decoding against the opcode table
// ----------------------------------------------------------------------------
static std::string norm(std::string b) {
    // TDD: the table lists the addresses of its test (src 3000, dst 3080)
    const char* from[] = {"R 002FFF", "W 00307F", "R 002FFE", "W 00307E"};
    const char* to[] = {"R src-1", "W dst-1", "R src-2", "W dst-2"};
    for (int i = 0; i < 4; ++i) { size_t k = b.find(from[i]); if (k != std::string::npos) b.replace(k, std::strlen(from[i]), to[i]); }
    // the strings " (lento, 4 tempi)" (slow, 4 periods) and "preso" (taken) are words of the optional table
    size_t k = b.find(" (lento, 4 tempi)");
    if (k != std::string::npos) b.erase(k, 17);
    return b;
}

static void test_t() {
    if (busrow.empty()) { std::printf("T  no table of bus symbols given: skipped\n"); return; }
    const int f0 = fail;
    Lines L;
    L.init(2000);
    L.seal();
    Model m;
    int rows = 0, good = 0;
    for (const auto& kv : busrow) {
        const int op = std::stoi(kv.first.substr(0, 2), nullptr, 16);
        const std::string var = kv.first.substr(3);
        std::string want = norm(kv.second);
        // docs/03-huc6280.md §7: decimal SBC abs is 6 cycles (the manual; the black box is wrong)
        if (op == 0xED && var == "D=1") want = "R PC | R PC+1 | R PC+2 | i | R abs | i";
        for (int pass = 0; pass < (bb_op(tab[op].mn) ? 2 : 1); ++pass) {
            std::string w = want, v = var;
            if (pass == 1) {   // BBR/BBS: the other variant from the first
                if (var == "preso") { w = want.substr(0, want.size() - 8); v = "not taken"; }
                else { w = want + " | i | i"; v = "preso"; }
            }
            for (u8& b : m.mem) b = 0;
            rnd_state(m);
            m.mpr[2] = 0x10;
            m.pc = 0x4400;
            m.x = 0x10; m.y = 0x20; m.s = 0xF0;
            m.p = 0;
            if (v == "D=1") m.p |= PD;
            if (v == "T=1") m.t = 1;
            const HRow& r = tab[op];
            const u32 pc = m.phys(m.pc);
            m.mem[pc] = u8(op);
            m.mem[pc + 1] = 0x40; m.mem[pc + 2] = 0x60; m.mem[pc + 3] = 0x60;
            if (blk_op(r.mn)) { m.mem[pc + 1] = 0x00; m.mem[pc + 2] = 0x30; m.mem[pc + 3] = 0x80; m.mem[pc + 4] = 0x30; m.mem[pc + 5] = 3; m.mem[pc + 6] = 0; }
            if (r.mode == "rel" && r.mn != "BSR") {
                const bool tk = v == "preso";
                const std::string& mn = r.mn;
                if (mn == "BPL" || mn == "BMI") setf(m.p, PN, (mn == "BMI") == tk);
                if (mn == "BVC" || mn == "BVS") setf(m.p, PV, (mn == "BVS") == tk);
                if (mn == "BCC" || mn == "BCS") setf(m.p, PC, (mn == "BCS") == tk);
                if (mn == "BNE" || mn == "BEQ") setf(m.p, PZ, (mn == "BEQ") == tk);
            }
            if (bb_op(r.mn)) {
                const bool tk = v == "preso";
                const u32 zp = m.phys(u16(0x2040));
                m.mem[zp] = u8(((r.mn[2] == 'S') == tk) ? 0xFF : 0x00);
            }
            m.L = &L;
            m.n = 0; m.exp.clear(); m.nmi_from = -1; m.take = false;
            m.step();
            std::string got;
            for (size_t i = 0; i < m.exp.size(); ++i) got += (i ? " | " : "") + m.exp[i].sym;
            ++rows;
            if (got == w) ++good;
            else if (++fail < MAXMSG) std::printf("FAIL T: %02X %s %s\n  table %s\n  model %s\n", op, r.mn.c_str(), v.c_str(), w.c_str(), got.c_str());
        }
    }
    // cycles from the opcode table (without D, T, taken branches, transfers)
    for (int op = 0; op < 256; ++op) {
        const HRow& r = tab[op];
        if (r.cyc == 0 || r.mode == "rel" || bb_op(r.mn) || r.mn == "CSL") continue;
        char b[8];
        std::snprintf(b, sizeof b, "%02X|", op);
        auto j = busrow.find(b);
        if (j == busrow.end()) continue;
        const std::string bus = norm(j->second);
        int c = 1;
        for (char ch : bus) if (ch == '|') ++c;
        const int want = in(r.mn, "ST0 ST1 ST2") ? r.cyc + 1 : r.cyc;   // + the VDC wait
        if (c != want) { if (++fail < MAXMSG) std::printf("FAIL T: %02X %s: %d cycles on the bus, %d in the table\n", op, r.mn.c_str(), c, want); }
    }
    std::printf("T  bus rows %d, equal %d: %s\n", rows, good, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// State without memory, to start the DUT where the model starts
// ----------------------------------------------------------------------------
struct Snap { u8 a, x, y, s, p, t; u16 pc; u8 mpr[8]; bool hs; Dev dev; };
static Snap snap(const Model& m) {
    Snap q;
    q.a = m.a; q.x = m.x; q.y = m.y; q.s = m.s; q.p = m.p; q.t = m.t; q.pc = m.pc; q.hs = m.hs; q.dev = m.dev;
    std::memcpy(q.mpr, m.mpr, 8);
    return q;
}

static void begin(Model& m, const Lines* L) { m.L = L; m.n = 0; m.exp.clear(); m.ends.clear(); m.nmi_from = -1; m.take = false; m.tiqv.clear(); }

// operands that sometimes fall on block FF (VDC wait, 6280-mode registers)
static void prep(Model& m, int op, bool remap = true) {
    auto at = [&](int k) -> u8& { return m.mem[m.phys(u16(m.pc + k))]; };
    at(0) = u8(op);
    for (int k = 1; k < 7; ++k) at(k) = edge8();
    const HRow& r = tab[op];
    if ((rnd() & 3) == 0 && in(r.mode, "abs abx aby") && r.mn != "JMP" && r.mn != "JSR" && (remap || (m.mpr[3] == 0xFF && r.mode == "abs"))) {
        if (remap) m.mpr[3] = 0xFF;   // logical 6000-7FFF = physical 1FE000-1FFFFF
        static const u16 dv[] = {0x6000, 0x6002, 0x6400, 0x6800, 0x6C00, 0x6C01, 0x7000, 0x7402, 0x7403, 0x7800, 0x7401};
        const u16 a = dv[rnd() % 11];
        at(1) = u8(a);
        at(2) = u8(a >> 8);
        if (r.mode != "abs") { m.x = 0; m.y = 0; }
    }
    if (blk_op(r.mn)) { at(5) = u8(1 + rnd() % 6); at(6) = 0; }
}

// ----------------------------------------------------------------------------
// A. 256 opcodes: every opcode, random D and T, sometimes on block FF and with the code in the VDC
// ----------------------------------------------------------------------------
static void test_a(int ncases) {
    Lines L;
    L.init(1400);
    L.seal();
    Model m;
    for (u8& b : m.mem) b = rnd8();
    int okop = 0;
    long cases = 0;
    for (int op = 0; op < 256; ++op) {
        const int g0 = fail;
        for (int n = 0; n < ncases && fail - g0 < 3; ++n) {
            rnd_state(m);
            if (n & 1) m.t = 1;
            if ((n & 15) == 5) { m.mpr[2] = 0xFF; m.pc = u16(0x4000 + (rnd() & 0x7F0)); }   // code in VDC
            if (TOP && (n & 3) == 2) m.hs = false;
            prep(m, op);
            const Snap q = snap(m);
            begin(m, &L);
            m.step();
            if (!m.take) { m.mem[m.phys(m.pc)] = 0xEA; m.step(); }
            dut->boot(q);
            // registers are checked if the last execution already happened (not after a BRK or a vector)
            if (drive(m, L, 0, int(m.exp.size()), "A", op) && !m.take && m.exp.back().op != 0x00 && m.exp.back().op != -1) regs(m, "A", op);
            ++cases;
        }
        if (fail == g0) ++okop;
    }
    std::printf("A  correct opcodes %d/256, cases %ld (VDC waits %ld, T %ld, decimal %ld, PC reads %ld, transfers %ld)\n",
                okop, cases, stat.vdc, stat.tmode, stat.dec, stat.rdpc, stat.blk);
}

// ----------------------------------------------------------------------------
// B. Arithmetic: all pairs, C, D and V; ADC, AND, EOR, ORA with T = 1 on M(X)
// ----------------------------------------------------------------------------
static void test_b() {
    Lines L;
    L.init(64);
    L.seal();
    Model m;
    for (u8& b : m.mem) b = rnd8();
    struct K { int op; bool t; } ks[] = {{0x69, false}, {0xE9, false}, {0x69, true}, {0x29, true}, {0x49, true}, {0x09, true}};
    for (const K& k : ks) {
        const int f0 = fail;
        long n = 0;
        const int stepn = k.op == 0x69 ? 1 : (k.op == 0xE9 ? 1 : 7);
        for (int dm = 0; dm < 2; ++dm)
            for (int cv = 0; cv < 4; ++cv)
                for (int am = 0; am < 65536 && fail - f0 < 3; am += stepn) {
                    rnd_state(m);
                    m.p = u8((rnd8() & (PN | PZ | PI)) | (dm ? PD : 0) | ((cv & 1) ? PC : 0) | ((cv & 2) ? PV : 0));
                    m.t = k.t;
                    m.x = rnd8();
                    m.a = u8(am >> 8);
                    if (k.t) { m.mem[m.phys(m.zp(m.x))] = u8(am >> 8); m.a = rnd8(); }
                    m.mem[m.phys(m.pc)] = u8(k.op);
                    m.mem[m.phys(u16(m.pc + 1))] = u8(am);
                    m.mem[m.phys(u16(m.pc + 2))] = 0xEA;
                    const Snap q = snap(m);
                    begin(m, &L);
                    m.step();
                    m.step();
                    dut->boot(q);
                    if (drive(m, L, 0, int(m.exp.size()), "B", k.op)) regs(m, "B", k.op);
                    ++n;
                }
        std::printf("B  %s %02X%s: %ld cases, %s\n", tab[k.op].mn.c_str(), k.op, k.t ? " T=1" : "", n, fail == f0 ? "zero differences" : "FAIL");
    }
}

// ----------------------------------------------------------------------------
// Random instruction chains
// ----------------------------------------------------------------------------
static void wave(std::vector<u8>& v, int lo_max, int hi_max) {
    size_t t = rnd() % hi_max;
    while (t < v.size()) {
        const int lo = 1 + int(rnd() % lo_max), hi = 1 + int(rnd() % hi_max);
        for (int k = 0; k < lo && t < v.size(); ++k) v[t++] = 0;
        t += hi;
    }
}

static void chain(Model& m, const Lines& L, bool dev) {
    begin(m, &L);
    while (!m.full()) {
        if (!m.take) {
            int op;
            const u32 r = rnd() % 32;
            if (r == 0) op = 0x00;                 // BRK
            else if (r == 1) op = 0x58;            // CLI
            else if (r == 2) op = 0xF4;            // SET
            else if (r == 3 && dev) op = 0x8D;     // STA abs: registers
            else if (r == 4 && dev) op = 0xAD;     // LDA abs: registers
            else if (r == 5) op = (rnd() & 1) ? 0x54 : 0xD4;   // CSL, CSH
            else op = rnd8();
            prep(m, op, false);   // mid-chain, only the program changes the map
            // TAM does not touch MPR1 (zero page and stack), MPR3 (block FF) or MPR7 (vectors)
            if (tab[op].mn == "TAM") m.mem[m.phys(u16(m.pc + 1))] &= 0x75;
            if (op == 0x8D || op == 0xAD) {
                static const u16 dv[] = {0x6C00, 0x6C01, 0x7000, 0x7402, 0x7403, 0x7403, 0x6000, 0x6800, 0x7800};
                const u16 a = dv[rnd() % 9];
                m.mem[m.phys(u16(m.pc + 1))] = u8(a);
                m.mem[m.phys(u16(m.pc + 2))] = u8(a >> 8);
            }
        }
        m.step();
    }
}

// ----------------------------------------------------------------------------
// C. Chains with IRQ1, IRQ2, TIMER, NMI, VDC wait, transfers, speed
// ----------------------------------------------------------------------------
static void test_c(int nseg) {
    const char* name[] = {"instructions only", "IRQ1 and IRQ2", "TIMER", "NMI", "all, with idle clocks"};
    Model m;
    for (int kind = 0; kind < 5; ++kind) {
        const int f0 = fail;
        const Stat s0 = stat;
        long cyc = 0;
        for (int seg = 0; seg < nseg && fail - f0 < 3; ++seg) {
            for (u8& b : m.mem) b = rnd8();
            Lines L;
            L.init(3000);
            if (kind == 1 || kind == 4) { wave(L.irq1, 6, 80); wave(L.irq2, 6, 80); }
            if ((kind == 2 || kind == 4) && !TOP) wave(L.tiq, 6, 80);
            if (kind == 3 || kind == 4) wave(L.nmi, 5, 60);
            L.seal();
            rnd_state(m);
            m.p &= u8(~PI);
            m.mpr[3] = 0xFF;
            if (TOP) { m.dev.reload = u8(rnd() & 3); m.dev.run = kind >= 2; m.dev.pre = int(rnd() % 1024); }
            const Snap q = snap(m);
            chain(m, L, TOP);
            dut->idle = kind == 4;
            dut->boot(q);
            drive(m, L, 0, int(m.exp.size()), "C", 0);
            dut->idle = false;
            cyc += long(m.exp.size());
        }
        std::printf("C  %s: %ld cycles, %s (IRQ2 %ld, IRQ1 %ld, TIMER %ld, NMI %ld, BRK %ld, VDC %ld, transfers %ld, registers read %ld written %ld)\n",
                    name[kind], cyc, fail == f0 ? "zero differences" : "FAIL", stat.irq2 - s0.irq2, stat.irq1 - s0.irq1, stat.tim - s0.tim,
                    stat.nmi - s0.nmi, stat.brk - s0.brk, stat.vdc - s0.vdc, stat.blk - s0.blk, stat.devrd - s0.devrd, stat.devwr - s0.devwr);
        if (kind == 4 && fail == f0) {
            const bool tim = stat.tim > 0;
            if (!stat.irq1 || !stat.irq2 || !tim || !stat.nmi || !stat.vdc || !stat.blk || (TOP && (!stat.devrd || !stat.devwr))) {
                ++fail;
                std::printf("FAIL C: coverage\n");
            }
        }
    }
}

// ----------------------------------------------------------------------------
// D. Interrupts in every cycle: expected results from docs/03-huc6280.md §4, not from the model
// ----------------------------------------------------------------------------
static bool int_at(const Model& m, int at, u16 pc) {
    return at + 3 < int(m.exp.size()) && m.exp[at].sync && m.exp[at].vma && m.exp[at + 1].vma && m.exp[at + 1].a == m.exp[at].a &&
           !m.exp[at + 2].vma && m.exp[at].a == m.phys(pc);
}

static void test_d() {
    const int f0 = fail;
    Model m;
    for (u8& b : m.mem) b = rnd8();
    long np = 0;
    int bad = 0;
    for (int op = 0; op < 256; ++op) {
        const HRow& r = tab[op];
        if (r.mn == "BRK") continue;
        for (int rep = 0; rep < (blk_op(r.mn) ? 3 : 8); ++rep) {
            Lines L0;
            L0.init(800);
            L0.seal();
            rnd_state(m);
            m.p &= u8(~PI);
            if (r.mn == "CLI") m.p |= PI;
            if (r.mn == "RTI" || r.mn == "PLP") m.mem[m.phys(m.sp(u8(m.s + 1)))] &= u8(~PI);
            prep(m, op, false);   // no registers: a mask write would change the expected result
            if (tab[op].mn == "TAM") m.mem[m.phys(u16(m.pc + 1))] &= 0x7D;
            const Snap q = snap(m);
            const std::vector<u8> keep = m.mem;
            begin(m, &L0);
            m.step();
            const int n = int(m.exp.size());
            const u16 npc = m.pc;
            for (int kind = 0; kind < 2; ++kind)
                for (int k = 0; k < n; ++k) {
                    m.mem = keep;
                    m.a = q.a; m.x = q.x; m.y = q.y; m.s = q.s; m.p = q.p; m.t = q.t; m.pc = q.pc; m.hs = q.hs; m.dev = q.dev;
                    std::memcpy(m.mpr, q.mpr, 8);
                    Lines L;
                    L.init(800);
                    if (kind == 0) L.irq1[k] = 0;                    // IRQ1 low for one cycle only
                    else { L.nmi[k] = 0; L.nmi[k + 1] = 0; }        // NMI low for two cycles
                    L.seal();
                    begin(m, &L);
                    m.step();
                    for (int j = 0; j < 3 && !m.full(); ++j) { if (!m.take) m.mem[m.phys(m.pc)] = 0xEA; m.step(); }
                    // docs/03-huc6280.md §4: IRQ low in the last cycle, NMI edge by the second-to-last
                    bool want = kind == 0 ? k == n - 1 : k <= n - 2;
                    if (kind == 0 && r.mn == "CLI") want = false;   // the old mask
                    const bool got = int_at(m, n, npc);
                    if (got != want) { ++bad; if (bad < 10) std::printf("FAIL D: model, op %02X %s cycle %d\n", op, kind ? "NMI" : "IRQ1", k); }
                    dut->boot(q);
                    drive(m, L, 0, int(m.exp.size()), kind ? "D NMI" : "D IRQ1", op);
                    ++np;
                }
        }
    }
    fail += bad;
    // priority TIMER > IRQ1 > IRQ2 (docs/03-huc6280.md): lines low together, expected result written
    // here. CPU mode: the lines are core inputs (in 6280 mode TIQ comes from the timer)
    long npr = 0;
    if (!TOP)
        for (int c = 1; c < 8; ++c)
            for (int rep = 0; rep < 4; ++rep) {
                for (u8& b : m.mem) b = 0xEA;
                Lines L;
                L.init(400);
                for (int k = 0; k < 400; ++k) {
                    if (c & 1) L.tiq[k] = 0;
                    if (c & 2) L.irq1[k] = 0;
                    if (c & 4) L.irq2[k] = 0;
                }
                L.seal();
                rnd_state(m);
                m.p &= u8(~PI);
                m.hs = (rep & 1) == 0;
                const Snap q = snap(m);
                begin(m, &L);
                m.step();
                const int want = (c & 1) ? 1 : ((c & 2) ? 2 : 3);
                if (!m.take || m.vsel != want) { if (++fail < MAXMSG) std::printf("FAIL D: model, line priority %d vector %d expected %d\n", c, m.vsel, want); }
                m.step();
                m.step();
                dut->boot(q);
                drive(m, L, 0, int(m.exp.size()), "D priority", 0xEA);
                ++npr;
            }
    std::printf("D  pulses %ld, priority %ld: %s\n", np, npr, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// E. Savestate in every cycle, and every bit loaded and read back
// ----------------------------------------------------------------------------
static void test_e(int nseg) {
    const int f0 = fail;
    const int width = int(dut->top.ss_width);
    long nb = 0, saves = 0;
    for (int b = 0; b < width; ++b) {
        SS z, o;
        for (int i = 0; i < 10; ++i) { z.w[i] = 0; o.w[i] = ~0u; }
        z.w[b / 32] |= 1u << (b % 32);
        o.w[b / 32] &= ~(1u << (b % 32));
        for (const SS* s : {&z, &o}) {
            dut->load(*s);
            SS g = dut->get(), w = *s;
            for (int k = width; k < 320; ++k) w.w[k / 32] &= ~(1u << (k % 32));
            if (memcmp(&g, &w, sizeof g)) { if (++fail < MAXMSG) std::printf("FAIL E: bit %d does not read back\n", b); }
            ++nb;
        }
    }
    Model m;
    for (int seg = 0; seg < nseg && fail - f0 < 3; ++seg) {
        for (u8& b : m.mem) b = rnd8();
        Lines L;
        L.init(1500);
        wave(L.irq1, 8, 60); wave(L.irq2, 8, 60); wave(L.nmi, 6, 80);
        if (!TOP) wave(L.tiq, 8, 60);
        L.seal();
        rnd_state(m);
        m.p &= u8(~PI);
        m.mpr[3] = 0xFF;
        if (TOP) { m.dev.run = true; m.dev.reload = 1; }
        const Snap q = snap(m);
        chain(m, L, TOP);
        dut->boot(q);
        const int n = int(m.exp.size());
        for (int t = 0; t < n - 20 && fail - f0 < 3; ++t) {
            const SS s = dut->get();
            drive(m, L, t, t + 1 + int(rnd() % 10), "E forward", 0);
            SS g;
            for (int i = 0; i < 10; ++i) g.w[i] = rnd();
            dut->load(g);
            for (int k = int(rnd() % 3); k > 0; --k) dut->step(rnd8(), rnd() & 1, rnd() & 1, rnd() & 1, rnd() & 1);
            dut->load(s);
            if (!drive(m, L, t, t + 1, "E restore", 0)) break;
            ++saves;
        }
    }
    std::printf("E  width %d, bits loaded %ld, saves in every cycle %ld: %s\n", width, nb, saves, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// F. Reset (docs/03-huc6280.md §1, §5): expected results written here
// ----------------------------------------------------------------------------
static void test_f() {
    const int f0 = fail;
    long n = 0;
    Model m;
    for (u8& b : m.mem) b = rnd8();
    int jj = -1;
    auto bad = [&](const char* w) {
        const auto& p = dut->top;
        if (++fail < MAXMSG) std::printf("FAIL F: %s (cycle %d: %06X v%d %c s%d h%d)\n", w, jj, p.paddr, p.vma, p.rw ? 'R' : 'W', p.sync, p.hsm);
    };
    for (int rep = 0; rep < 300; ++rep) {
        Lines L;
        L.init(1400);
        L.seal();
        rnd_state(m);
        if (TOP && (rep & 1)) m.hs = false;
        prep(m, rnd8());
        const Snap q = snap(m);
        begin(m, &L);
        m.step();
        dut->boot(q);
        const int top = int(m.exp.size()) < 12 ? int(m.exp.size()) : 12;
        drive(m, L, 0, int(rnd() % u32(top)), "F before", 0);
        const u8 a0 = dut->top.q_a, x0 = dut->top.q_x, y0 = dut->top.q_y;
        dut->top.rst = 1;
        const int du = 1 + int(rnd() % 6);
        for (int j = 0; j < du; ++j) { dut->top.cen = 1; dut->clock(); }
        dut->top.rst = 0;
        dut->top.cen = 0;
        dut->top.eval();
        // R 000000 | R 000000 | i | R 000100 | R 0001FF | R 0001FE | R 001FFE | R 001FFF, at low speed
        static const u32 ad[8] = {0x000000, 0x000000, 0, 0x000100, 0x0001FF, 0x0001FE, 0x001FFE, 0x001FFF};
        for (int j = 0; j < 8; ++j) {
            jj = j;
            const auto& p = dut->top;
            const bool v = j != 2;
            if ((p.vma != 0) != v || (v && (p.paddr != ad[j] || !p.rw)) || p.hsm) bad("RESET sequence");
            if ((p.sync != 0) != (j == 1)) bad("SYNC in the RESET sequence");
            const int tempi = TOP ? 4 : 1;
            for (int k = 0; k < tempi; ++k) dut->step(j == 6 ? 0x23 : j == 7 ? 0xE1 : rnd8(), 1, 1, 1, 1);
        }
        const auto& p = dut->top;
        if (p.paddr != 0x000123 || !p.sync) bad("first opcode after RESET");   // E123 with MPR7 = 00
        for (int k = 0; k < (TOP ? 4 : 1); ++k) dut->step(0xEA, 1, 1, 1, 1);
        if (p.q_s != 0xFD || p.q_mpr != 0 || (p.q_p & (PI | PD | 0x20)) != PI || p.hsm) bad("state after RESET");
        if (p.q_a != a0 || p.q_x != x0 || p.q_y != y0) bad("A, X, Y changed by RESET");
        if (TOP && p.o_out != 0xFF) bad("O port after RESET");
        ++n;
    }
    std::printf("F  reset %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// H. Timer and registers (6280 mode): counter reads against the formula of docs/03-huc6280.md §6
// written here; then TIQ, masks, a write that clears the mask in the last cycle, ports
// ----------------------------------------------------------------------------
static void test_h() {
    const int f0 = fail;
    Model m;
    long reads = 0, scen = 0, edge = 0;
    for (int rep = 0; rep < 16; ++rep) {
        for (u8& b : m.mem) b = 0xEA;
        Lines L;
        L.init(24000);
        L.seal();
        rnd_state(m);
        m.p |= PI;
        m.hs = (rep & 1) == 0;
        m.mpr[3] = 0xFF;
        m.pc = 0x4000;
        const u8 R = u8(rep % 4);
        m.dev.reload = R;
        m.dev.pre = int(rnd() % 1024);
        u16 lpc = m.pc;
        auto put = [&](u8 v) { m.mem[m.phys(lpc++)] = v; };
        m.a = 1;
        put(0x8D); put(0x01); put(0x6C);                        // STA 6C01: start
        // 2-cycle NOPs: the reads fall on every alignment relative to multiples of 1024 periods
        for (int k = 0; k < rep % 5; ++k) put(0xEA);
        // LDA 6C00, then STA 10: the value read goes out on the bus in the write, and the
        // comparison with the device sees it (with LDA alone it stayed in A)
        for (int k = 0; k < 1500; ++k) { put(0xAD); put(0x00); put(0x6C); put(0x85); put(0x10); }
        const Snap q = snap(m);
        begin(m, &L);
        int t_start = -1;
        while (m.n < 12000) {
            const size_t before = m.exp.size();
            m.step();
            for (size_t i = before; i < m.exp.size(); ++i) {
                const Cyc& e = m.exp[i];
                if (e.vma && !e.rw && e.a == 0x1FEC01) t_start = int(i);
                if (e.vma && e.rw && e.a == 0x1FEC00 && t_start >= 0) {
                    long tempi = 0;   // periods from the close of the start write to the close of the read
                    for (int j = t_start + 1; j <= int(i); ++j) tempi += m.exp[j].hs ? 1 : 4;
                    const long d = tempi / 1024;
                    if (tempi % 1024 == 0) ++edge;   // read in the first period after a decrement
                    const int want = int(R - (d % (R + 1)));
                    if (e.d != want) { if (++fail < MAXMSG) std::printf("FAIL H: model, timer at %ld clocks got %d expected %d\n", tempi, e.d, want); }
                    ++reads;
                }
            }
        }
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "H timer", 0xAD);
        ++scen;
    }
    // reload write and borrow close together (docs/03-huc6280.md §6: the new reload takes effect from
    // the period after the write): STA 6C00 with the borrow in each of the 48 periods from the start, high
    // and low speed; then LDA 6C00 and STA 10 put the counter (new or old reload) on the bus
    long nrl = 0;
    for (int rep = 0; rep < 96; ++rep) {
        for (u8& b : m.mem) b = 0xEA;
        Lines L;
        L.init(600);
        L.seal();
        rnd_state(m);
        m.p |= PI;
        m.hs = (rep & 1) == 0;
        m.mpr[3] = 0xFF;
        m.pc = 0x4000;
        m.dev.run = true;
        m.dev.count = 0;
        m.dev.reload = u8(rnd() & 0x7F);
        m.dev.pre = 1023 - (rep >> 1);
        m.a = u8((m.dev.reload ^ 0x55) & 0x7F);
        u16 lpc = m.pc;
        auto put = [&](u8 v) { m.mem[m.phys(lpc++)] = v; };
        put(0x8D); put(0x00); put(0x6C);                                       // STA 6C00: reload
        for (int k = 0; k < 4; ++k) { put(0xAD); put(0x00); put(0x6C); put(0x85); put(0x10); }   // LDA 6C00, STA 10
        const Snap q = snap(m);
        begin(m, &L);
        while (m.n < 60) m.step();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "H reload", 0x8D);
        ++nrl;
    }
    // mask cleared in the last cycle of STA: the interrupt right after that STA
    for (int rep = 0; rep < 40; ++rep) {
        for (u8& b : m.mem) b = 0xEA;
        Lines L;
        L.init(400);
        for (int k = 0; k < 400; ++k) L.irq1[k] = 0;
        L.seal();
        rnd_state(m);
        m.p &= u8(~PI);
        m.mpr[3] = 0xFF;
        m.pc = 0x4000;
        m.dev.dis = 2;                                    // IRQ1D
        m.mem[m.phys(m.pc)] = 0x8D; m.mem[m.phys(u16(m.pc + 1))] = 0x02; m.mem[m.phys(u16(m.pc + 2))] = 0x74;   // STA 7402
        m.a = u8(rnd() & 5);                             // IRQ1D = 0
        const Snap q = snap(m);
        begin(m, &L);
        m.step();
        if (!m.take || m.vsel != 2) { if (++fail < MAXMSG) std::printf("FAIL H: model, IRQ1 after the mask was cleared\n"); }
        m.step();
        dut->boot(q);
        drive(m, L, 0, int(m.exp.size()), "H mask", 0x8D);
        ++scen;
    }
    std::printf("H  timer and registers: counter reads %ld (at the 1024-clock boundary %ld), reload and borrow %ld, scenarios %ld: %s\n", reads, edge, nrl, scen, fail == f0 ? "zero differences" : "FAIL");
}

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: %s huc6280_opcode.tsv cmos_opcode.tsv CPU|6280 [cases [bus_table]]\n", argv[0]); return 2; }
    if (!load_tables(argv[1], argv[2], argc > 5 ? argv[5] : nullptr)) return 2;
    TOP = std::string(argv[3]) == "6280";
    const int cases = argc > 4 ? std::atoi(argv[4]) : 2000;
    Dut d;
    dut = &d;
    std::printf("mode %s, savestate %u bit\n", TOP ? "6280" : "CPU", d.top.ss_width);
    test_t();
    test_a(cases);
    test_b();
    test_c(cases / 40 + 1);
    test_d();
    test_e(cases / 400 + 1);
    test_f();
    if (TOP) test_h();
    d.top.final();
    std::printf("%s (%d errors)\n", fail ? "FAIL" : "PASS", fail);
    return fail ? 1 : 0;
}
