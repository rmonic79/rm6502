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

// 65C02 bench (rm6502 with CMOS = 1), three configurations: WDC, Rockwell, 65SC02.
//
// The model is written from docs/02-cmos.md and, where docs/02-cmos.md does not say otherwise,
// from docs/01-nmos.md. The DUT is compared at EVERY cen: address, R/W, written data, SYNC.
// Where the document says that the address is free or unknown (docs/02-cmos.md §5) the address
// is not compared, the rest is.
//
// Tests: T table; A 256 opcodes; B exhaustive arithmetic; C chains with IRQ, NMI, RDY;
// D interrupts in every cycle; E savestate in every cycle; F reset; G S.O.; H WAI and STP.
// Exit: 0 = PASS, 1 = FAIL, 2 = malformed inputs.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Vrm6502_cmos_tb.h"
#include "doc_model.h"
#include "verilated.h"

double sc_time_stamp() { return 0; }

typedef uint16_t u16;

static const bool BR_POLL_T0 = true;   // docs/01-nmos.md §6, as in the NMOS bench
static bool g_bcd = true;

// ----------------------------------------------------------------------------
// Random
// ----------------------------------------------------------------------------
static uint64_t rs = 0x65C02C0DE1234567ULL;
static uint32_t rnd() {
    rs ^= rs << 13; rs ^= rs >> 7; rs ^= rs << 17;
    return uint32_t(rs >> 24);
}
static u8 rnd8() { return u8(rnd()); }
static u8 edge8() {
    static const u8 e[] = {0x00, 0x01, 0x7F, 0x80, 0xFE, 0xFF};
    return (rnd() & 3) ? rnd8() : e[rnd() % 6];
}

// ----------------------------------------------------------------------------
// Table
// ----------------------------------------------------------------------------
struct CRow { std::string mn, mode; int bytes, cyc, cyp, cyd; bool valid; };
static std::vector<CRow> tab;

static bool in(const std::string& s, const char* list) {
    const std::string l = std::string(" ") + list + " ";
    return l.find(" " + s + " ") != std::string::npos;
}
static bool is_store(const std::string& m) { return in(m, "STA STX STY STZ"); }
static bool is_bits(const std::string& m) { return m.size() == 4 && (m.compare(0, 3, "RMB") == 0 || m.compare(0, 3, "SMB") == 0); }
static bool is_bb(const std::string& m) { return m.size() == 4 && (m.compare(0, 3, "BBR") == 0 || m.compare(0, 3, "BBS") == 0); }
static bool is_rmw(const std::string& m) { return in(m, "ASL LSR ROL ROR INC DEC TSB TRB") || is_bits(m); }
static bool is_arith(const std::string& m) { return in(m, "ADC SBC"); }

// ----------------------------------------------------------------------------
// Semantics of docs/02-cmos.md §2 and §3
// ----------------------------------------------------------------------------
static Ar adc7(u8 a, u8 m, bool c, bool d) {
    Ar o = adc(a, m, c, d);
    if (d) { o.n = (o.r & 0x80) != 0; o.z = o.r == 0; }
    return o;
}
static Ar sbc7(u8 a, u8 m, bool c, bool d) {
    Ar o = adc(a, u8(~m), c, false);   // binary C and V
    if (d) {
        int t = a - m - (c ? 0 : 1);
        const int lo = (a & 0x0F) - (m & 0x0F) - (c ? 0 : 1);
        if (t < 0) t -= 0x60;
        if (lo < 0) t -= 6;
        o.r = u8(t);
        o.n = (o.r & 0x80) != 0;
        o.z = o.r == 0;
    }
    return o;
}

static bool exec7(const std::string& mn, const std::string& mode, const In& i, Out& o) {
    o.a = i.a; o.x = i.x; o.y = i.y; o.s = i.s; o.p = i.p; o.w = false; o.mem = 0;
    const bool c = (i.p & PC) != 0, d = g_bcd && (i.p & PD) != 0;
    auto ar = [&](const Ar& q) {
        o.a = q.r; setf(o.p, PN, q.n); setf(o.p, PV, q.v); setf(o.p, PZ, q.z); setf(o.p, PC, q.c);
    };
    if (mn == "ADC") { ar(adc7(i.a, i.m, c, d)); return true; }
    if (mn == "SBC") { ar(sbc7(i.a, i.m, c, d)); return true; }
    if (mode == "acc" && mn == "INC") { o.a = u8(i.a + 1); nz(o.p, o.a); return true; }
    if (mode == "acc" && mn == "DEC") { o.a = u8(i.a - 1); nz(o.p, o.a); return true; }
    if (mn == "BIT" && mode == "imm") { setf(o.p, PZ, (i.a & i.m) == 0); return true; }
    if (mn == "STZ") { o.w = true; o.mem = 0; return true; }
    if (mn == "TSB") { setf(o.p, PZ, (i.a & i.m) == 0); o.w = true; o.mem = i.m | i.a; return true; }
    if (mn == "TRB") { setf(o.p, PZ, (i.a & i.m) == 0); o.w = true; o.mem = u8(i.m & ~i.a); return true; }
    if (mn == "PLX") { o.x = i.m; nz(o.p, i.m); return true; }
    if (mn == "PLY") { o.y = i.m; nz(o.p, i.m); return true; }
    if (is_bits(mn)) {
        const u8 b = u8(1 << (mn[3] - '0'));
        o.w = true;
        o.mem = mn[0] == 'R' ? u8(i.m & ~b) : u8(i.m | b);
        return true;
    }
    return doc_exec(mn, mode == "acc", i, o);
}

// ----------------------------------------------------------------------------
// Lines, one per cen
// ----------------------------------------------------------------------------
struct Lines {
    std::vector<u8> irq, nmi, rdy;   // 1 = high
    std::vector<int> edges;
    void init(int n) { irq.assign(n, 1); nmi.assign(n, 1); rdy.assign(n, 1); }
    void seal() {
        edges.assign(nmi.size(), 0);
        int c = 0;
        for (size_t t = 0; t < nmi.size(); ++t) {
            const u8 prev = t ? nmi[t - 1] : 1;
            if (prev && !nmi[t]) ++c;
            edges[t] = c;
        }
    }
};

struct Exp { u16 addr; bool rw; u8 data; bool sync; bool close; bool free; bool ind; };   // ind: docs/06-integration.md §6
struct Cpu { u8 a, x, y, s, p; u16 pc; };

struct Stat { long irq, nmi, brk, hij_irq, brk_nmi, lost, br_no, br_same, br_cross, stall, stall_w, t0only, wai, nop1int; };
static Stat stat;

// ----------------------------------------------------------------------------
// Model
// ----------------------------------------------------------------------------
struct Model {
    Cpu c;
    std::vector<u8> mem;
    std::vector<Exp> exp;
    std::vector<int> ends;
    const Lines* L = nullptr;
    int t = 0;
    int nmi_from = -1;
    bool take = false;
    bool crossed = false;
    bool last_nmi = false;

    Model() : mem(65536) {}
    void start(const Cpu& k, const Lines* l) { c = k; L = l; t = 0; nmi_from = -1; take = false; exp.clear(); }
    bool full() const { return t + 64 > int(L->rdy.size()); }

    // docs/02-cmos.md §2: RDY also stops writes
    bool indf = false;       // data cycle of B1, 91 (docs/06-integration.md §6)
    void emit(u16 ad, bool rw, u8 d, bool sy, bool fr = false) {
        for (;;) {
            const bool stalled = !L->rdy[t];
            exp.push_back(Exp{ad, rw, d, sy, !stalled, fr, indf});
            ++t;
            if (!stalled) break;
            ++stat.stall;
            if (!rw) ++stat.stall_w;
        }
        ends.push_back(t - 1);
    }
    u8 rd(u16 ad, bool sy = false) { const u8 d = mem[ad]; emit(ad, true, d, sy); return d; }
    void idle() { emit(0, true, rnd8(), false, true); }   // free address (docs/02-cmos.md §5)
    void wr(u16 ad, u8 d) { emit(ad, false, d, false); mem[ad] = d; }
    void push(u8 d) { wr(u16(0x100 | c.s), d); --c.s; }

    int nedges(int ts) const { return ts < 0 ? 0 : L->edges[ts]; }
    bool pend(int ts) const { return nedges(ts) > nedges(nmi_from); }
    bool low(int ts) const { return ts >= 0 && !L->irq[ts]; }
    bool poll(int e, u8 p) const { return pend(e - 1) || (low(e - 1) && !(p & PI)); }

    void vectors(u8 pushed, bool brk) {
        push(pushed);
        const int e4 = ends.back();
        // docs/02-cmos.md §2: the BRK executes, then the interrupt (no hijack)
        const bool nmi = !brk && pend(e4 - 1);
        if (brk && pend(e4 - 1)) ++stat.brk_nmi;
        if (nmi) nmi_from = e4 - 1;
        const u16 v = nmi ? 0xFFFA : 0xFFFE;
        const u8 lo = rd(v), hi = rd(u16(v + 1));
        const int e6 = ends.back();
        if (!brk && L->nmi[e6] && pend(e6)) { ++stat.lost; nmi_from = e6; }   // docs/01-nmos.md §6
        c.pc = u16(lo | (hi << 8));
        c.p |= PI;
        c.p &= u8(~PD);                                                      // docs/02-cmos.md §2
        if (brk) ++stat.brk;
        take = false;
        last_nmi = nmi;
    }

    void interrupt() {
        ends.clear();
        const bool nmi0 = pend(t - 1);
        rd(c.pc, true);
        rd(c.pc);
        push(u8(c.pc >> 8));
        push(u8(c.pc));
        vectors(u8(c.p | 0x20), false);
        if (last_nmi && !nmi0) ++stat.hij_irq;
        if (last_nmi) ++stat.nmi; else ++stat.irq;
    }

    void data(const CRow& r, u8 m, Out& o) {
        In i = {c.a, c.x, c.y, c.s, c.p, m, 0};
        exec7(r.mn, r.mode, i, o);
    }
    void commit(const Out& o) { c.a = o.a; c.x = o.x; c.y = o.y; c.s = o.s; c.p = o.p; }

    void mem_op(const CRow& r) {
        const std::string& md = r.mode;
        const bool w = is_store(r.mn), rmw = is_rmw(r.mn);
        const bool dec = is_arith(r.mn) && g_bcd && (c.p & PD);
        u16 ea = 0;
        u16 ghost = 0;      // last byte of the operand
        bool indexed = false;
        crossed = false;
        Out o;
        if (md == "imm") {
            const u8 v = rd(u16(c.pc + 1));
            c.pc = u16(c.pc + 2);
            if (dec) idle();                       // docs/02-cmos.md §5
            data(r, v, o);
            commit(o);
            return;
        }
        const u8 b1 = rd(u16(c.pc + 1));
        ghost = u16(c.pc + 1);
        if (md == "zp") ea = b1;
        else if (md == "zpx" || md == "zpy") { rd(b1); ea = u8(b1 + (md == "zpx" ? c.x : c.y)); }
        else if (md == "abs" || md == "abx" || md == "aby") {
            const u8 hi = rd(u16(c.pc + 2));
            ghost = u16(c.pc + 2);
            const u16 base = u16(b1 | (hi << 8));
            ea = u16(base + (md == "abs" ? 0 : md == "abx" ? c.x : c.y));
            indexed = md != "abs";
            crossed = ((ea ^ base) & 0xFF00) != 0;
        }
        else if (md == "izx") {
            rd(b1);
            const u8 lo = rd(u8(b1 + c.x)), hi = rd(u8(b1 + c.x + 1));
            ea = u16(lo | (hi << 8));
        }
        else if (md == "izy" || md == "zpi") {
            const u8 lo = rd(b1), hi = rd(u8(b1 + 1));
            const u16 base = u16(lo | (hi << 8));
            ea = u16(base + (md == "izy" ? c.y : 0));
            indexed = md == "izy";
            crossed = ((ea ^ base) & 0xFF00) != 0;
        }
        c.pc = u16(c.pc + r.bytes);
        // dummy cycle: page cross, writes, INC and DEC abs,X
        if (indexed && (crossed || w || in(r.mn, "INC DEC"))) rd(ghost);
        const bool ix = (r.mn == "LDA" || r.mn == "STA") && md == "izy";   // B1, 91: data cycle
        if (w) { data(r, 0, o); commit(o); indf = ix; wr(ea, o.mem); indf = false; return; }
        indf = ix;
        const u8 v = rd(ea);
        indf = false;
        data(r, v, o);
        if (rmw) { rd(ea); wr(ea, o.mem); }        // re-reads, writes once
        else if (dec) rd(ea);                      // extra cycle: the data is re-read
        commit(o);
    }

    void step() {
        if (take) { interrupt(); return; }
        ends.clear();
        crossed = false;
        const u8 old_p = c.p;
        const CRow& r = tab[mem[c.pc]];
        const std::string& mn = r.mn;
        rd(c.pc, true);
        Out o;
        if (mn == "NOP" && r.cyc == 1) {           // docs/02-cmos.md §4
            c.pc = u16(c.pc + 1);
            take = poll(ends.back(), c.p);
            if (take) ++stat.nop1int;
            return;
        }
        if (mn == "WAI" || mn == "STP") {
            rd(u16(c.pc + 1));
            c.pc = u16(c.pc + 1);
            for (;;) {
                rd(c.pc);
                const int e = ends.back();
                if (mn == "WAI" && (low(e - 1) || pend(e - 1))) { take = poll(e, c.p); ++stat.wai; return; }
                if (full()) return;
            }
        }
        if (mn == "NOP" && r.mode == "abs") {      // docs/02-cmos.md §4; 5C: five free cycles (§5)
            rd(u16(c.pc + 1));
            rd(u16(c.pc + 2));
            if (r.cyc == 4) rd(u16(c.pc + 2));
            else for (int k = 0; k < 5; ++k) idle();
            c.pc = u16(c.pc + 3);
            take = poll(ends.back(), c.p);
            return;
        }
        if (r.mode == "rel" || r.mode == "bb") {
            const u8 b1 = rd(u16(c.pc + 1));
            u8 off = b1;
            u16 next = u16(c.pc + 2);
            bool tk;
            if (r.mode == "bb") {
                const u8 v = rd(b1);
                rd(b1);
                off = rd(u16(c.pc + 2));
                next = u16(c.pc + 3);
                tk = (((v >> (mn[3] - '0')) & 1) != 0) == (mn[2] == 'S');
            }
            else tk = mn == "BRA" ? true : mn == "BPL" ? !(c.p & PN) : mn == "BMI" ? (c.p & PN) != 0 : mn == "BVC" ? !(c.p & PV)
                    : mn == "BVS" ? (c.p & PV) != 0 : mn == "BCC" ? !(c.p & PC) : mn == "BCS" ? (c.p & PC) != 0
                    : mn == "BNE" ? !(c.p & PZ) : (c.p & PZ) != 0;
            const bool rel = r.mode == "rel";
            const bool p0 = poll(ends.back(), c.p);
            if (!tk) { c.pc = next; take = p0; ++stat.br_no; return; }
            const u16 tgt = u16(next + int8_t(off));
            rd(next);
            const bool p1 = poll(ends.back(), c.p);
            if ((tgt ^ next) & 0xFF00) {
                // BBR, BBS: re-read PC+3 (docs/02-cmos.md §3); the others as docs/01-nmos.md §4
                rd(rel ? u16((next & 0xFF00) | (tgt & 0xFF)) : next);
                const bool p2 = poll(ends.back(), c.p);
                take = p2 || (rel && BR_POLL_T0 && p0);
                if (rel && p0 && !p2) ++stat.t0only;
                ++stat.br_cross;
                crossed = true;
            }
            else { take = rel ? p0 : p1; ++stat.br_same; }
            c.pc = tgt;
            return;
        }
        bool oldmask = false;
        if (mn == "BRK") {
            rd(u16(c.pc + 1));
            c.pc = u16(c.pc + 2);
            push(u8(c.pc >> 8));
            push(u8(c.pc));
            vectors(u8(c.p | 0x30), true);
            return;
        }
        else if (mn == "JSR") {
            const u8 lo = rd(u16(c.pc + 1));
            c.pc = u16(c.pc + 2);
            rd(u16(0x100 | c.s));
            push(u8(c.pc >> 8));
            push(u8(c.pc));
            const u8 hi = rd(c.pc);
            c.pc = u16(lo | (hi << 8));
        }
        else if (mn == "RTS") {
            rd(u16(c.pc + 1));
            rd(u16(0x100 | c.s));
            const u8 lo = rd(u16(0x100 | ++c.s));
            const u8 hi = rd(u16(0x100 | ++c.s));
            c.pc = u16(lo | (hi << 8));
            rd(c.pc);
            c.pc = u16(c.pc + 1);
        }
        else if (mn == "RTI") {
            rd(u16(c.pc + 1));
            rd(u16(0x100 | c.s));
            c.p = rd(u16(0x100 | ++c.s)) & PALL;
            const u8 lo = rd(u16(0x100 | ++c.s));
            const u8 hi = rd(u16(0x100 | ++c.s));
            c.pc = u16(lo | (hi << 8));
        }
        else if (mn == "JMP") {
            const u16 pc0 = c.pc;
            const u8 lo = rd(u16(c.pc + 1));
            const u8 hi = rd(u16(c.pc + 2));
            const u16 w = u16(lo | (hi << 8));
            if (r.mode == "abs") c.pc = w;
            else if (r.mode == "ind") {
                const u8 l2 = rd(w);
                rd(u16(u8(lo + 1) | (hi << 8)));   // wrong page if the pointer is xxFF
                const u8 h2 = rd(u16(w + 1));
                c.pc = u16(l2 | (h2 << 8));
            }
            else {
                rd(u16(pc0 + 1));                  // dummy
                const u16 p = u16(w + c.x);
                const u8 l2 = rd(p);
                const u8 h2 = rd(u16(p + 1));
                c.pc = u16(l2 | (h2 << 8));
            }
        }
        else if (in(mn, "PHA PHP PHX PHY")) {
            rd(u16(c.pc + 1));
            push(mn == "PHA" ? c.a : mn == "PHX" ? c.x : mn == "PHY" ? c.y : u8(c.p | 0x30));
            c.pc = u16(c.pc + 1);
        }
        else if (in(mn, "PLA PLP PLX PLY")) {
            rd(u16(c.pc + 1));
            rd(u16(0x100 | c.s));
            const u8 v = rd(u16(0x100 | ++c.s));
            data(r, v, o);
            commit(o);
            c.pc = u16(c.pc + 1);
            oldmask = mn == "PLP";
        }
        else if (r.mode == "imp" || r.mode == "acc") {
            rd(u16(c.pc + 1));
            data(r, 0, o);
            commit(o);
            c.pc = u16(c.pc + 1);
            oldmask = mn == "CLI" || mn == "SEI";
        }
        else mem_op(r);
        take = poll(ends.back(), oldmask ? old_p : c.p);
    }
};

// ----------------------------------------------------------------------------
// DUT
// ----------------------------------------------------------------------------
static int fail = 0;
static const int MAXMSG = 60;

struct SS { uint32_t w[4]; };

struct Dut {
    VerilatedContext ctx;
    Vrm6502_cmos_tb top;
    bool idle = false;
    Dut() : top(&ctx) {
        top.clk = 0; top.cen = 0; top.rst = 0; top.ss_load = 0; top.d_op = 0;
        top.irq_n = 1; top.nmi_n = 1; top.so_n = 1; top.rdy = 1; top.data_in = 0;
        for (int i = 0; i < 4; ++i) top.ss_din[i] = 0;
        top.eval();
    }
    void clock() { top.eval(); top.clk = 1; top.eval(); top.clk = 0; top.eval(); }
    SS get() { SS s; for (int i = 0; i < 4; ++i) s.w[i] = top.ss_dout[i]; return s; }
    void load(const SS& s) {
        for (int i = 0; i < 4; ++i) top.ss_din[i] = s.w[i];
        top.ss_load = 1; top.cen = 0;
        clock();
        top.ss_load = 0;
        for (int i = 0; i < 4; ++i) top.ss_din[i] = rnd();
        top.eval();
    }
    void boot(const Cpu& c) {
        top.b_pc = c.pc; top.b_a = c.a; top.b_x = c.x; top.b_y = c.y; top.b_s = c.s; top.b_p = c.p;
        top.eval();
        SS s;
        for (int i = 0; i < 4; ++i) s.w[i] = top.ss_boot[i];
        load(s);
    }
    void cen(u8 d, int irq, int nmi, int rdy, int so = 1) {
        if (idle) {
            const int n = int(rnd() % 3);
            for (int k = 0; k < n; ++k) {
                const u16 a0 = top.addr; const u8 r0 = top.rw, s0 = top.sync, d0 = top.data_out;
                const SS q0 = get();
                top.cen = 0;
                top.data_in = rnd8(); top.irq_n = rnd() & 1; top.nmi_n = rnd() & 1; top.rdy = rnd() & 1; top.so_n = rnd() & 1;
                clock();
                const SS q1 = get();
                if (a0 != top.addr || r0 != top.rw || s0 != top.sync || d0 != top.data_out || memcmp(&q0, &q1, sizeof q0)) {
                    if (++fail < MAXMSG) std::printf("FAIL C: state changes with cen low\n");
                }
            }
        }
        top.data_in = d; top.irq_n = irq; top.nmi_n = nmi; top.rdy = rdy; top.so_n = so;
        top.cen = 1;
        clock();
        top.cen = 0;
        top.eval();
    }
};

static Dut* dut;

static bool same(const Exp& e, const char* what, int op, int cyc) {
    const Vrm6502_cmos_tb& p = dut->top;
    const char* kind = (!e.free && p.addr != e.addr) ? "address" : (p.rw != 0) != e.rw ? "R/W" : (p.sync != 0) != e.sync ? "SYNC"
                     : (!e.rw && p.data_out != e.data) ? "data" : ((p.ind != 0) != e.ind) ? "ind" : nullptr;
    if (!kind) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X cycle %d: %s, got %04X %c %02X s%d, expected %04X %c %02X s%d\n", what, op, cyc, kind,
                    p.addr, p.rw ? 'R' : 'W', p.data_out, p.sync, e.addr, e.rw ? 'R' : 'W', e.data, e.sync);
    return false;
}

static bool regs(const Cpu& c, const char* what, int op) {
    const Vrm6502_cmos_tb& p = dut->top;
    if (p.q_a == c.a && p.q_x == c.x && p.q_y == c.y && p.q_s == c.s && p.q_p == c.p) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X registers: A %02X/%02X X %02X/%02X Y %02X/%02X S %02X/%02X P %02X/%02X (got/expected)\n", what, op,
                    p.q_a, c.a, p.q_x, c.x, p.q_y, c.y, p.q_s, c.s, p.q_p, c.p);
    return false;
}

static bool drive(const Model& m, const Lines& L, int t0, int t1, const char* what, int op) {
    for (int t = t0; t < t1; ++t) {
        const Exp& e = m.exp[t];
        if (!same(e, what, op, t)) return false;
        dut->cen((e.rw && e.close) ? e.data : rnd8(), L.irq[t], L.nmi[t], L.rdy[t]);
    }
    return true;
}

static Cpu rnd_cpu() {
    Cpu c;
    c.a = edge8(); c.x = edge8(); c.y = edge8(); c.s = edge8(); c.p = rnd8() & PALL;
    c.pc = u16(rnd());
    if ((rnd() & 3) == 0) c.pc = u16((c.pc & 0xFF00) | (0xFA + rnd() % 6));
    return c;
}

// ----------------------------------------------------------------------------
// T. Decoder against the table
// ----------------------------------------------------------------------------
static void test_t() {
    int good = 0;
    for (int op = 0; op < 256; ++op) {
        const CRow& r = tab[op];
        dut->top.d_op = u8(op);
        dut->top.eval();
        std::string md;
        for (int i = 3; i >= 0; --i) { const char ch = char(dut->top.d_mode >> (8 * i)); if (ch != ' ') md += ch; }
        const bool nop1 = r.mn == "NOP" && r.cyc == 1;
        const bool nopx = nop1 || (r.mn == "NOP" && r.mode == "abs");
        const bool ok = md == r.mode && dut->top.d_bytes == r.bytes && (dut->top.d_nopx != 0) == nopx && (dut->top.d_nop1 != 0) == nop1;
        if (ok) ++good;
        else if (++fail < MAXMSG) std::printf("FAIL T: op %02X %s: mode %s/%s byte %d/%d nopx %d/%d nop1 %d/%d\n", op, r.mn.c_str(), md.c_str(),
                                              r.mode.c_str(), dut->top.d_bytes, r.bytes, dut->top.d_nopx, nopx, dut->top.d_nop1, nop1);
    }
    std::printf("T  correct rows %d/256\n", good);
}

// ----------------------------------------------------------------------------
// A. 256 opcodes
// ----------------------------------------------------------------------------
static void test_a(int ncases) {
    Lines L;
    L.init(256);
    L.seal();
    Model m;
    for (u8& b : m.mem) b = rnd8();
    int okop = 0;
    long cases = 0;
    for (int op = 0; op < 256; ++op) {
        const CRow& r = tab[op];
        const int f0 = fail;
        int seen[4] = {0, 0, 0, 0};
        if (r.mn == "WAI" || r.mn == "STP") { ++okop; continue; }   // test H
        for (int n = 0; n < ncases && fail - f0 < 3; ++n) {
            Cpu c = rnd_cpu();
            m.mem[c.pc] = u8(op);
            m.mem[u16(c.pc + 1)] = edge8();
            m.mem[u16(c.pc + 2)] = edge8();
            m.start(c, &L);
            const Stat s0 = stat;
            const bool dec = is_arith(r.mn) && g_bcd && (c.p & PD);
            m.step();
            const int cyc = int(m.ends.size());
            int want = (m.crossed ? r.cyp : r.cyc) + (dec ? r.cyd - r.cyc : 0);
            if (r.mode == "rel" || r.mode == "bb") {
                const int kind = stat.br_no != s0.br_no ? 0 : stat.br_same != s0.br_same ? 1 : 2;
                ++seen[kind];
                want = (r.mn == "BRA" ? r.cyc - 1 : r.cyc) + kind;
            }
            else if (in(r.mode, "abx aby izy")) ++seen[(m.crossed ? 1 : 0) + (dec ? 2 : 0)];
            if (cyc != want) { if (++fail < MAXMSG) std::printf("FAIL A: op %02X %d cycles in the model, %d in the table\n", op, cyc, want); }
            m.mem[m.c.pc] = 0xEA;
            const Cpu after = m.c;
            m.step();
            dut->boot(c);
            if (drive(m, L, 0, int(m.exp.size()), "A", op)) regs(after, "A", op);
            ++cases;
        }
        bool cov = true;
        if (r.mode == "rel" || r.mode == "bb") cov = (seen[0] || r.mn == "BRA") && seen[1] && seen[2];
        else if (in(r.mode, "abx aby izy")) cov = seen[0] && seen[1] && (!is_arith(r.mn) || !g_bcd || (seen[2] && seen[3]));
        if (!cov) { ++fail; std::printf("FAIL A: op %02X coverage\n", op); }
        if (fail == f0) ++okop;
    }
    std::printf("A  correct opcodes %d/256, cases %ld\n", okop, cases);
}

// ----------------------------------------------------------------------------
// B. Exhaustive arithmetic
// ----------------------------------------------------------------------------
static void test_b() {
    Lines L;
    L.init(128);
    L.seal();
    Model m;
    for (u8& b : m.mem) b = rnd8();
    for (int op : {0x69, 0xE9, 0x65, 0xE5, 0xC9, 0x04, 0x14, 0x89}) {
        const int f0 = fail;
        long n = 0;
        for (int dm = 0; dm < 2; ++dm)
            for (int cf = 0; cf < 2; ++cf)
                for (int am = 0; am < 65536 && fail - f0 < 3; ++am) {
                    Cpu c = {u8(am >> 8), rnd8(), rnd8(), rnd8(), u8((rnd8() & (PN | PV | PZ | PI)) | (dm ? PD : 0) | (cf ? PC : 0)), 0x4000};
                    m.mem[0x4000] = u8(op);
                    if (tab[op].mode == "imm") m.mem[0x4001] = u8(am);
                    else { m.mem[0x4001] = 0x33; m.mem[0x33] = u8(am); }
                    m.mem[0x4002] = 0xEA;
                    m.start(c, &L);
                    m.step();
                    const Cpu after = m.c;
                    m.step();
                    dut->boot(c);
                    if (drive(m, L, 0, int(m.exp.size()), "B", op)) regs(after, "B", op);
                    ++n;
                }
        std::printf("B  %s %02X: %ld cases, %s\n", tab[op].mn.c_str(), op, n, fail == f0 ? "zero differences" : "FAIL");
    }
}

// ----------------------------------------------------------------------------
static void wave(std::vector<u8>& v, int lo_max, int hi_max) {
    size_t t = rnd() % hi_max;
    while (t < v.size()) {
        const int lo = 1 + int(rnd() % lo_max), hi = 1 + int(rnd() % hi_max);
        for (int k = 0; k < lo && t < v.size(); ++k) v[t++] = 0;
        t += hi;
    }
}

static int rnd_op(bool wai) {
    for (;;) {
        const int op = rnd() & 0xFF;
        if (tab[op].mn == "STP" || (tab[op].mn == "WAI" && !wai)) continue;
        return op;
    }
}

static void chain(Model& m, const Lines& L, const Cpu& c, bool wai) {
    m.start(c, &L);
    while (!m.full()) {
        if (!m.take) m.mem[m.c.pc] = u8((rnd() % 24) == 0 ? 0x00 : (rnd() % 24) == 0 ? 0x58 : rnd_op(wai));
        m.step();
    }
}

// ----------------------------------------------------------------------------
// C. Chains
// ----------------------------------------------------------------------------
static void test_c(int nseg) {
    const char* name[] = {"instructions only", "IRQ", "NMI", "IRQ and NMI", "RDY", "all, with idle clocks"};
    Model m;
    for (int kind = 0; kind < 6; ++kind) {
        const int f0 = fail;
        const Stat s0 = stat;
        long cens = 0;
        for (int seg = 0; seg < nseg && fail - f0 < 3; ++seg) {
            for (u8& b : m.mem) b = rnd8();
            Lines L;
            L.init(3000);
            if (kind == 1 || kind == 3 || kind == 5) wave(L.irq, 1 + int(rnd() % 12), 1 + int(rnd() % 60));
            if (kind == 2 || kind == 3 || kind == 5) wave(L.nmi, 1 + int(rnd() % 10), 1 + int(rnd() % 40));
            if (kind == 4 || kind == 5) wave(L.rdy, 1 + int(rnd() % 4), 1 + int(rnd() % 8));
            L.seal();
            const Cpu c = rnd_cpu();
            chain(m, L, c, kind == 1 || kind == 2 || kind == 3 || kind == 5);
            dut->idle = kind == 5;
            dut->boot(c);
            drive(m, L, 0, int(m.exp.size()), "C", 0);
            dut->idle = false;
            cens += long(m.exp.size());
        }
        std::printf("C  %s: %ld cycles, %s (IRQ %ld, NMI %ld, BRK %ld, IRQ hijacked %ld, NMI during BRK %ld, NMI lost %ld, T0 only %ld, WAI %ld, after 1-cycle NOP %ld, stalled %ld of which writes %ld)\n",
                    name[kind], cens, fail == f0 ? "zero differences" : "FAIL", stat.irq - s0.irq, stat.nmi - s0.nmi, stat.brk - s0.brk,
                    stat.hij_irq - s0.hij_irq, stat.brk_nmi - s0.brk_nmi, stat.lost - s0.lost, stat.t0only - s0.t0only,
                    stat.wai - s0.wai, stat.nop1int - s0.nop1int, stat.stall - s0.stall, stat.stall_w - s0.stall_w);
        if (kind == 5 && fail == f0) {
            const Stat& s = stat;
            const bool haswai = tab[0xCB].mn == "WAI";
            if (!s.irq || !s.nmi || !s.hij_irq || !s.brk_nmi || !s.lost || !s.nop1int || !s.stall_w || (haswai && !s.wai)) { ++fail; std::printf("FAIL C: coverage\n"); }
        }
    }
}

// ----------------------------------------------------------------------------
// D. Interrupts in every cycle: expectations written from the documents, not from the model
// ----------------------------------------------------------------------------
static bool int_taken(const Model& m, int at) {
    return at + 2 < int(m.exp.size()) && m.exp[at].sync && m.exp[at + 1].addr == m.exp[at].addr && !m.exp[at + 1].sync && !m.exp[at + 2].rw;
}

static void test_d() {
    const int f0 = fail;
    Model m;
    for (u8& b : m.mem) b = rnd8();
    long np = 0, nh = 0;
    int bad = 0;
    for (int op = 0; op < 256; ++op) {
        const CRow& r = tab[op];
        if (in(r.mn, "BRK WAI STP")) continue;
        for (int rep = 0; rep < 24; ++rep) {
            Lines L0;
            L0.init(200);
            L0.seal();
            Cpu c = rnd_cpu();
            c.p &= u8(~PI);
            if (r.mn == "CLI") c.p |= PI;
            c.pc = u16(0x2000 + (rnd() & 0x1FFF));
            m.mem[c.pc] = u8(op);
            m.mem[u16(c.pc + 1)] = edge8();
            m.mem[u16(c.pc + 2)] = r.mode == "bb" ? edge8() : u8(0x40 + (rnd() & 0x3F));
            if (r.mn == "RTI" || r.mn == "PLP") m.mem[u16(0x100 | u8(c.s + 1))] &= u8(~PI);
            const std::vector<u8> keep = m.mem;
            m.start(c, &L0);
            m.step();
            const int n = int(m.ends.size());
            const bool rel = r.mode == "rel";
            const u16 npc = m.c.pc;
            m.mem = keep;
            for (int kind = 0; kind < 2; ++kind)
                for (int k = 0; k < n; ++k) {
                    Lines L;
                    L.init(200);
                    if (kind == 0) L.irq[k] = 0;
                    else { L.nmi[k] = 0; L.nmi[k + 1] = 0; }
                    L.seal();
                    m.start(c, &L);
                    m.step();
                    for (int j = 0; j < 4 && !m.full(); ++j) {
                        if (!m.take) m.mem[m.c.pc] = 0xEA;
                        m.step();
                    }
                    bool want;
                    if (rel && n == 3) want = k == 0;
                    else if (rel && n == 4) want = kind == 0 ? (k == 2 || (BR_POLL_T0 && k == 0)) : k <= 2;
                    else want = kind == 0 ? k == n - 2 : k <= n - 2;
                    if (kind == 0 && r.mn == "CLI") want = false;
                    const bool got = int_taken(m, n) && m.exp[n].addr == npc;
                    if (got != want) { ++bad; if (bad < 10) std::printf("FAIL D: model, op %02X %s cycle %d\n", op, kind ? "NMI" : "IRQ", k); }
                    dut->boot(c);
                    drive(m, L, 0, int(m.exp.size()), kind ? "D NMI" : "D IRQ", op);
                    m.mem = keep;
                    ++np;
                }
        }
    }
    // Hijack: only the IRQ (docs/02-cmos.md §2). D at 0 in the handler, old value in the saved byte
    for (int brk = 0; brk < 2; ++brk)
        for (int k = 0; k < 7; ++k)
            for (int len = 1; len <= 12; ++len) {
                Cpu c = rnd_cpu();
                c.pc = 0x3000;
                c.p = u8((brk ? PI : 0) | PD);
                m.mem[0x3000] = brk ? 0x00 : 0xEA;
                m.mem[0xFFFA] = 0x00; m.mem[0xFFFB] = 0x50;
                m.mem[0xFFFE] = 0x00; m.mem[0xFFFF] = 0x60;
                for (int a = 0; a < 16; ++a) { m.mem[0x5000 + a] = 0xEA; m.mem[0x6000 + a] = 0xEA; m.mem[0x3002 + a] = 0xEA; }
                Lines L;
                L.init(200);
                const int base = brk ? 0 : 2;
                if (!brk) L.irq[0] = 0;
                for (int j = 0; j < len; ++j) L.nmi[base + k + j] = 0;
                L.seal();
                m.start(c, &L);
                for (int j = 0; j < 6; ++j) m.step();
                const u16 v = m.exp[base + 5].addr;
                if (v != ((!brk && k <= 3) ? 0xFFFA : 0xFFFE) || m.exp[base + 6].addr != v + 1) { ++bad; std::printf("FAIL D: model, vector %d cycle %d\n", brk, k); }
                const u8 p = m.exp[base + 4].data;
                if (((p & 0x10) != 0) != (brk != 0) || !(p & PD)) { ++bad; std::printf("FAIL D: model, status byte\n"); }
                // the NMI not taken is served after the first handler instruction; for BRK always
                if (brk || k > 3) {
                    const bool late = int_taken(m, base + 9) && m.exp[base + 9 + 5].addr == 0xFFFA;
                    if (late != (brk || k + len > 6)) { ++bad; std::printf("FAIL D: model, late NMI %d cycle %d length %d\n", brk, k, len); }
                }
                dut->boot(c);
                drive(m, L, 0, base + 8, "D vector", brk ? 0 : 0xEA);
                if (dut->top.q_p & PD) { if (++fail < MAXMSG) std::printf("FAIL D: D not 0 in the handler\n"); }
                drive(m, L, base + 8, int(m.exp.size()), "D vector", brk ? 0 : 0xEA);
                ++nh;
            }
    fail += bad;
    std::printf("D  pulses %ld, vectors %ld: %s\n", np, nh, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// E. Savestate
// ----------------------------------------------------------------------------
static void test_e(int nseg) {
    const int f0 = fail;
    const int width = int(dut->top.ss_width);
    long nbit = 0, saves = 0;
    auto roundtrip = [&](const SS& s) {
        dut->load(s);
        const SS g = dut->get();
        SS w = s;
        for (int b = width; b < 128; ++b) w.w[b / 32] &= ~(1u << (b % 32));
        if (memcmp(&g, &w, sizeof g)) { if (++fail < MAXMSG) std::printf("FAIL E: load differs from readback\n"); }
        ++nbit;
    };
    for (int b = 0; b < width; ++b) {
        SS z = {{0, 0, 0, 0}}, o = {{~0u, ~0u, ~0u, ~0u}};
        z.w[b / 32] |= 1u << (b % 32);
        o.w[b / 32] &= ~(1u << (b % 32));
        roundtrip(z);
        roundtrip(o);
    }
    for (int n = 0; n < 2000; ++n) { SS s; for (int i = 0; i < 4; ++i) s.w[i] = rnd(); roundtrip(s); }
    Model m;
    for (int seg = 0; seg < nseg && fail - f0 < 3; ++seg) {
        for (u8& b : m.mem) b = rnd8();
        Lines L;
        L.init(2000);
        wave(L.irq, 10, 50); wave(L.nmi, 8, 60); wave(L.rdy, 3, 12);
        L.seal();
        const Cpu c = rnd_cpu();
        chain(m, L, c, true);
        dut->boot(c);
        const int n = int(m.exp.size());
        for (int t = 0; t < n - 20 && fail - f0 < 3; ++t) {
            const SS s = dut->get();
            drive(m, L, t, t + 1 + int(rnd() % 14), "E forward", 0);
            SS g;
            for (int i = 0; i < 4; ++i) g.w[i] = rnd();
            dut->load(g);
            for (int k = int(rnd() % 3); k > 0; --k) dut->cen(rnd8(), rnd() & 1, rnd() & 1, rnd() & 1, rnd() & 1);
            dut->load(s);
            const SS g2 = dut->get();
            if (memcmp(&g2, &s, sizeof s)) { if (++fail < MAXMSG) std::printf("FAIL E: restored state differs\n"); }
            if (!drive(m, L, t, t + 1, "E restore", 0)) break;
            ++saves;
        }
    }
    std::printf("E  width %d, loads %ld, saves in every cycle %ld: %s\n", width, nbit, saves, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// F. Reset
// ----------------------------------------------------------------------------
static void test_f() {
    const int f0 = fail;
    const int durs[] = {1, 2, 3, 4, 6, 8};
    long n = 0;
    Model m;
    auto bad = [&](const char* w) { if (++fail < MAXMSG) std::printf("FAIL F: %s\n", w); };
    const bool ws = tab[0xCB].mn == "WAI";
    for (int rep = 0; rep < 400; ++rep)
        for (int du : durs)
            for (int cenless = 0; cenless < 2; ++cenless) {
                for (int k = 0; k < 64; ++k) m.mem[0x2000 + k] = rnd8();
                Lines L;
                L.init(200);
                L.seal();
                Cpu c = rnd_cpu();
                m.start(c, &L);
                m.mem[c.pc] = (ws && (rep & 7) == 0) ? 0xDB : (ws && (rep & 7) == 1) ? 0xCB : u8(rnd_op(true));
                m.step();
                if (!m.full()) { m.mem[m.c.pc] = u8(rnd_op(true)); m.step(); }
                dut->boot(c);
                const int top = int(m.exp.size()) > 14 ? 14 : int(m.exp.size()) - 1;
                const int stop = 1 + int(rnd() % (top > 0 ? top : 1));
                drive(m, L, 0, stop, "F before", m.mem[c.pc]);
                Cpu k = {dut->top.q_a, dut->top.q_x, dut->top.q_y, dut->top.q_s, dut->top.q_p, 0};
                dut->top.rst = 1;
                if (cenless) {
                    dut->top.cen = 0;
                    for (int j = 0; j < du; ++j) dut->clock();
                }
                else for (int j = 0; j < du; ++j) {
                    dut->cen(rnd8(), rnd() & 1, 1, rnd() & 1);
                    if (!dut->top.rw || dut->top.sync) bad("write or SYNC during RES");
                }
                dut->top.rst = 0;
                dut->top.eval();
                for (int j = 0; j < 8; ++j) {
                    const u16 a = dut->top.addr;
                    if (!dut->top.rw) bad("write in the RES sequence");
                    if (j >= 3 && j <= 5 && a != u16(0x100 | u8(k.s - (j - 3)))) bad("stack in the RES sequence");
                    if (j == 6 && a != 0xFFFC) bad("FFFC at the wrong cycle");
                    if (j == 7 && a != 0xFFFD) bad("FFFD at the wrong cycle");
                    dut->cen(j == 6 ? 0x34 : j == 7 ? 0x12 : rnd8(), rnd() & 1, 1, 1);
                }
                if (dut->top.addr != 0x1234 || !dut->top.sync || !dut->top.rw) bad("first opcode after RES");
                dut->cen(0xEA, 0, 1, 1);
                if (dut->top.q_a != k.a || dut->top.q_x != k.x || dut->top.q_y != k.y) bad("A, X or Y changed by RES");
                if (dut->top.q_s != u8(k.s - 3)) bad("S after RES");
                if (!(dut->top.q_p & PI)) bad("I after RES");
                if (dut->top.q_p & PD) bad("D after RES");
                dut->cen(0xEA, 0, 1, 1);
                if (dut->top.addr != 0x1235 || !dut->top.sync) bad("after the first NOP");
                dut->cen(0xEA, 0, 1, 1);
                if (dut->top.addr != 0x1236) bad("IRQ not masked after RES");
                ++n;
            }
    std::printf("F  reset %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// G. S.O.
// ----------------------------------------------------------------------------
static void test_g() {
    const int f0 = fail;
    auto bad = [&](const char* w, int k) { if (++fail < MAXMSG) std::printf("FAIL G: %s, cycle %d\n", w, k); };
    for (int k = 0; k < 3; ++k) {
        Cpu c = {0, 0, 0, 0xFF, 0, 0x2000};
        dut->boot(c);
        u8 pushed = 0;
        for (int t = 0; t < 3; ++t) {
            if (t == 2) pushed = dut->top.data_out;
            dut->cen(t == 0 ? 0x08 : rnd8(), 1, 1, 1, t == k ? 0 : 1);
        }
        if (((pushed & PV) != 0) != (k < 2)) bad("V in the PHP byte", k);
        if (!(dut->top.q_p & PV)) bad("V not set to 1", k);
    }
    std::printf("G  S.O.: %s\n", fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// H. WAI and STP: expectations written from docs/02-cmos.md §2
// ----------------------------------------------------------------------------
static void test_h() {
    if (tab[0xCB].mn != "WAI") { std::printf("H  WAI and STP are not present in this configuration\n"); return; }
    const int f0 = fail;
    long n = 0;
    Model m;
    auto bad = [&](const char* w) { if (++fail < MAXMSG) std::printf("FAIL H: %s\n", w); };
    for (u8& b : m.mem) b = 0xEA;
    m.mem[0xFFFA] = 0x00; m.mem[0xFFFB] = 0x50;
    m.mem[0xFFFE] = 0x00; m.mem[0xFFFF] = 0x60;
    for (int kind = 0; kind < 3; ++kind)       // 0 IRQ with I=0, 1 IRQ with I=1, 2 NMI
        for (int k = 0; k < 30; ++k)
            for (int stall = 0; stall < 2; ++stall) {
                Cpu c = rnd_cpu();
                c.pc = 0x3000;
                c.p = u8((c.p & ~PI) | (kind == 1 || (rnd() & 1 && kind == 2) ? PI : 0));
                m.mem[0x3000] = 0xCB;
                Lines L;
                L.init(200);
                for (int j = k; j < 200; ++j) (kind == 2 ? L.nmi : L.irq)[j] = 0;
                if (stall) wave(L.rdy, 3, 6);
                L.seal();
                m.start(c, &L);
                for (int j = 0; j < 4; ++j) m.step();
                if (!stall) {
                    const int s = k <= 1 ? 3 : k + 2;   // 3 cycles if the line is already low
                    const bool irq = int_taken(m, s);
                    if (m.exp[s].addr != 0x3001 || !m.exp[s].sync) bad("model, exit from WAI");
                    if (irq != (kind != 1)) bad("model, interrupt after WAI");
                    if (irq && m.exp[s + 5].addr != (kind == 2 ? 0xFFFA : 0xFFFE)) bad("model, vector after WAI");
                }
                dut->boot(c);
                drive(m, L, 0, int(m.exp.size()), "H WAI", 0xCB);
                ++n;
            }
    for (int rep = 0; rep < 40; ++rep) {
        Cpu c = rnd_cpu();
        c.pc = 0x3000;
        c.p &= u8(~PI);
        m.mem[0x3000] = 0xDB;
        Lines L;
        L.init(300);
        wave(L.irq, 10, 10); wave(L.nmi, 5, 10);
        if (rep & 1) wave(L.rdy, 3, 5);
        L.seal();
        m.start(c, &L);
        m.step();
        dut->boot(c);
        const int sz = int(m.exp.size());
        drive(m, L, 0, sz, "H STP", 0xDB);
        // savestate while stopped
        const SS s = dut->get();
        SS g;
        for (int i = 0; i < 4; ++i) g.w[i] = rnd();
        dut->load(g);
        dut->cen(rnd8(), 0, 0, 1);
        dut->load(s);
        for (int k = 0; k < 20; ++k) {
            if (dut->top.addr != 0x3001 || !dut->top.rw || dut->top.sync) bad("STP restored");
            dut->cen(rnd8(), rnd() & 1, rnd() & 1, 1);
        }
        ++n;
    }
    std::printf("H  WAI e STP %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: %s cmos_opcode.tsv WDC|Rockwell|65SC02 DECIMAL(0|1) [cases]\n", argv[0]); return 2; }
    const std::string cfg = argv[2];
    std::ifstream fi(argv[1]);
    if (!fi) { std::printf("ERROR: missing %s\n", argv[1]); return 2; }
    std::string l;
    std::getline(fi, l);
    while (std::getline(fi, l)) {
        const std::vector<std::string> c = split(l);
        if (c.size() != 8 || std::stoi(c[0], nullptr, 16) != int(tab.size())) { std::printf("ERROR: line %d\n", int(tab.size()) + 2); return 2; }
        CRow r;
        r.mn = c[1]; r.mode = c[2]; r.bytes = std::stoi(c[3]); r.cyc = std::stoi(c[4]); r.cyp = std::stoi(c[5]); r.cyd = std::stoi(c[6]);
        r.valid = ("," + c[7] + ",").find("," + cfg + ",") != std::string::npos;
        if (!r.valid) { r.mn = "NOP"; r.mode = "imp"; r.bytes = r.cyc = r.cyp = r.cyd = 1; }   // docs/02-cmos.md §4
        tab.push_back(r);
    }
    if (tab.size() != 256) { std::printf("ERROR: %d lines\n", int(tab.size())); return 2; }
    g_bcd = std::atoi(argv[3]) != 0;
    const int cases = argc > 4 ? std::atoi(argv[4]) : 3000;
    Dut d;
    dut = &d;
    dut->top.rst = 1;
    dut->clock();
    dut->clock();
    dut->top.rst = 0;
    dut->top.eval();
    std::printf("%s, DECIMAL = %d, savestate %u bit\n", cfg.c_str(), g_bcd ? 1 : 0, dut->top.ss_width);
    test_t();
    test_a(cases);
    test_b();
    test_c(cases / 30);
    test_d();
    test_e(cases / 300 + 1);
    test_f();
    test_g();
    test_h();
    d.top.final();
    std::printf("%s (%d errors)\n", fail ? "FAIL" : "PASS", fail);
    return fail ? 1 : 0;
}
