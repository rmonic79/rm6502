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

// rm6502 core bench.
//
// The model (struct Model) is written from docs/01-nmos.md (§4 bus, §6 and §5 interrupts and
// reset, §7 illegal opcodes and JAM) and doc_model.h (semantics): it generates, cycle by cycle,
// the expected address, R/W, data and SYNC, with arbitrary IRQ, NMI and RDY. The DUT is
// compared at EVERY cen. Data is delivered only in the cen that closes a read: during writes,
// in stopped cycles and on clocks without cen the inputs carry noise.
//
// Tests:
//   A  256 opcodes, random cases: bus, registers, flags, table cycles
//   B  decimal and binary: all 65,536 pairs, C = 0 and 1, D = 0 and 1
//   C  chains of random instructions with IRQ, NMI, RDY, idle clocks
//   D  one-cycle IRQ, NMI and hijack in every cycle, against docs/01-nmos.md §6
//   E  savestate in every cycle, and every loaded bit read back
//   F  reset at any time, with every duration of docs/01-nmos.md §5
//   G  S.O.
//   H  JAM
// Exit: 0 = PASS, 1 = FAIL, 2 = malformed inputs.

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "Vrm6502_core_tb.h"
#include "doc_model.h"
#include "verilated.h"

double sc_time_stamp() { return 0; }

typedef uint16_t u16;

// docs/01-nmos.md §6: branch with page cross, T0 counts too ([V65]). Open divergence.
static const bool BR_POLL_T0 = true;

// DUT DECIMAL: applies to every model of every test
static bool g_bcd = true;

// ----------------------------------------------------------------------------
// Random
// ----------------------------------------------------------------------------
static uint64_t rs = 0x6502C0DE12345678ULL;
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
static std::vector<Row> tab;

static bool in(const std::string& s, const char* list) {
    const std::string l = std::string(" ") + list + " ";
    return l.find(" " + s + " ") != std::string::npos;
}
static bool is_store(const std::string& m) { return in(m, "STA STX STY SAX SHA SHS SHX SHY"); }
static bool is_sh(const std::string& m) { return in(m, "SHA SHS SHX SHY"); }
static bool is_rmw(const std::string& m) { return in(m, "ASL LSR ROL ROR INC DEC SLO RLA SRE RRA DCP ISB"); }

// ----------------------------------------------------------------------------
// Lines, one per cen
// ----------------------------------------------------------------------------
struct Lines {
    std::vector<u8> irq, nmi, rdy;   // 1 = high
    std::vector<int> edges;          // NMI edges up to and including t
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

struct Exp { u16 addr; bool rw; u8 data; bool sync; bool close; bool ind; };   // ind: docs/06-integration.md §6
struct Cpu { u8 a, x, y, s, p; u16 pc; };

struct Stat { long irq, nmi, brk, hij_irq, hij_brk, lost, br_no, br_same, br_cross, idx_same, idx_cross, stall, t0only; };
static Stat stat;

// ----------------------------------------------------------------------------
// Model
// ----------------------------------------------------------------------------
struct Model {
    Cpu c;
    std::vector<u8> mem;
    std::vector<Exp> exp;
    std::vector<int> ends;   // cen closing each cycle of the last instruction
    const Lines* L = nullptr;
    int t = 0;
    int nmi_from = -1;       // NMI edges up to here already consumed or lost
    const bool bcd = g_bcd;
    bool take = false;       // the next one is an interrupt sequence
    bool crossed = false;
    bool indf = false;       // data cycle of B1, 91

    Model() : mem(65536) {}
    void start(const Cpu& k, const Lines* l) { c = k; L = l; t = 0; nmi_from = -1; take = false; exp.clear(); }
    bool full() const { return t + 64 > int(L->rdy.size()); }

    void emit(u16 ad, bool rw, u8 d, bool sy) {
        for (;;) {
            const bool stalled = rw && !L->rdy[t];
            exp.push_back(Exp{ad, rw, d, sy, !stalled, indf});
            ++t;
            if (!stalled) break;
            ++stat.stall;
        }
        ends.push_back(t - 1);
    }
    u8 rd(u16 ad, bool sy = false) { const u8 d = mem[ad]; emit(ad, true, d, sy); return d; }
    void wr(u16 ad, u8 d) { emit(ad, false, d, false); mem[ad] = d; }
    void push(u8 d) { wr(u16(0x100 | c.s), d); --c.s; }

    int nedges(int ts) const { return ts < 0 ? 0 : L->edges[ts]; }
    bool pend(int ts) const { return nedges(ts) > nedges(nmi_from); }
    bool poll(int e, u8 p) const {
        const int ts = e - 1;
        return pend(ts) || (ts >= 0 && !L->irq[ts] && !(p & PI));
    }

    // Vector and end of the sequence, from T4 inclusive (docs/01-nmos.md §4, §6)
    void vectors(u8 pushed, bool brk) {
        push(pushed);
        const int e4 = ends.back();
        const bool nmi = pend(e4 - 1);  // docs/01-nmos.md §6: by the end of T3
        if (nmi) { nmi_from = e4 - 1; }
        const u16 v = nmi ? 0xFFFA : 0xFFFE;
        const u8 lo = rd(v), hi = rd(u16(v + 1));
        const int e6 = ends.back();
        if (L->nmi[e6] && pend(e6)) { ++stat.lost; nmi_from = e6; }  // docs/01-nmos.md §6: lost
        c.pc = u16(lo | (hi << 8));
        c.p |= PI;
        if (brk) { ++stat.brk; if (nmi) ++stat.hij_brk; }
        take = false;
        last_nmi = nmi;
    }
    bool last_nmi = false;

    void interrupt() {
        ends.clear();
        const int before = t;
        const bool nmi0 = pend(before - 1);
        rd(c.pc, true);
        rd(c.pc);
        push(u8(c.pc >> 8));
        push(u8(c.pc));
        vectors(u8(c.p | 0x20), false);
        if (last_nmi && !nmi0) ++stat.hij_irq;
        if (last_nmi) ++stat.nmi; else ++stat.irq;
    }

    void data(const Row& r, u8 m, u8 h, Out& o) {
        In i = {c.a, c.x, c.y, c.s, c.p, m, h};
        doc_exec(r.mn, r.mode == "acc", i, o, bcd);
    }
    void commit(const Out& o) { c.a = o.a; c.x = o.x; c.y = o.y; c.s = o.s; c.p = o.p; }

    void mem_op(const Row& r) {
        const std::string& md = r.mode;
        const bool w = is_store(r.mn), rmw = is_rmw(r.mn);
        u16 ea = 0, un = 0;
        u8 h = 0;
        bool indexed = false;
        crossed = false;
        Out o;
        if (md == "imm") {
            const u8 v = rd(u16(c.pc + 1));
            c.pc = u16(c.pc + 2);
            data(r, v, 0, o);
            commit(o);
            return;
        }
        const u8 b1 = rd(u16(c.pc + 1));
        if (md == "zp") { ea = b1; c.pc = u16(c.pc + 2); }
        else if (md == "zpx" || md == "zpy") {
            rd(b1);
            ea = u8(b1 + (md == "zpx" ? c.x : c.y));
            c.pc = u16(c.pc + 2);
        }
        else if (md == "abs" || md == "abx" || md == "aby") {
            const u8 hi = rd(u16(c.pc + 2));
            c.pc = u16(c.pc + 3);
            const u8 i = md == "abs" ? 0 : md == "abx" ? c.x : c.y;
            ea = u16((b1 | (hi << 8)) + i);
            un = u16((hi << 8) | u8(b1 + i));
            h = hi;
            indexed = md != "abs";
        }
        else if (md == "izx") {
            rd(b1);
            const u8 lo = rd(u8(b1 + c.x)), hi = rd(u8(b1 + c.x + 1));
            ea = u16(lo | (hi << 8));
            c.pc = u16(c.pc + 2);
        }
        else if (md == "izy") {
            const u8 lo = rd(b1), hi = rd(u8(b1 + 1));
            ea = u16((lo | (hi << 8)) + c.y);
            un = u16((hi << 8) | u8(lo + c.y));
            h = hi;
            indexed = true;
            c.pc = u16(c.pc + 2);
        }
        if (indexed) {
            crossed = un != ea;
            if (crossed) ++stat.idx_cross; else ++stat.idx_same;
            if (w || rmw || crossed) rd(un);
        }
        const bool ix = (r.mn == "LDA" || r.mn == "STA") && md == "izy";   // B1, 91
        if (w) {
            data(r, 0, h, o);
            commit(o);
            if (is_sh(r.mn) && crossed) ea = u16((ea & 0xFF) | (o.mem << 8));
            indf = ix;
            wr(ea, o.mem);
            indf = false;
            return;
        }
        indf = ix;
        const u8 v = rd(ea);
        indf = false;
        data(r, v, h, o);
        if (rmw) { wr(ea, v); wr(ea, o.mem); }
        commit(o);
    }

    // One instruction (or the interrupt sequence if it has been decided)
    void step() {
        if (take) { interrupt(); return; }
        ends.clear();
        crossed = false;
        const u8 old_p = c.p;
        const int op = mem[c.pc];
        const Row& r = tab[op];
        const std::string& mn = r.mn;
        rd(c.pc, true);
        Out o;
        if (mn == "JAM") {
            rd(u16(c.pc + 1)); rd(0xFFFF); rd(0xFFFE); rd(0xFFFE);
            while (!full()) rd(0xFFFF);
            return;
        }
        if (r.mode == "rel") {
            const u8 off = rd(u16(c.pc + 1));
            const int e1 = ends.back();
            const u16 next = u16(c.pc + 2);
            const bool tk = mn == "BPL" ? !(c.p & PN) : mn == "BMI" ? (c.p & PN) != 0 : mn == "BVC" ? !(c.p & PV)
                          : mn == "BVS" ? (c.p & PV) != 0 : mn == "BCC" ? !(c.p & PC) : mn == "BCS" ? (c.p & PC) != 0
                          : mn == "BNE" ? !(c.p & PZ) : (c.p & PZ) != 0;
            if (!tk) { c.pc = next; take = poll(e1, c.p); ++stat.br_no; return; }
            const u16 tgt = u16(next + int8_t(off));
            const bool p0 = poll(e1, c.p);       // docs/01-nmos.md §6: the T0 sample
            rd(next);
            if ((tgt ^ next) & 0xFF00) {
                rd(u16((next & 0xFF00) | (tgt & 0xFF)));
                const bool p2 = poll(ends.back(), c.p);
                take = p2 || (BR_POLL_T0 && p0);
                if (p0 && !p2) ++stat.t0only;
                ++stat.br_cross;
                crossed = true;
            }
            else { take = p0; ++stat.br_same; }
            c.pc = tgt;
            return;
        }
        u8 pmask = 0;   // mask seen by the IRQ: the old one for CLI, SEI, PLP (docs/01-nmos.md §6)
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
            const u8 lo = rd(u16(c.pc + 1));
            const u8 hi = rd(u16(c.pc + 2));
            if (r.mode == "abs") c.pc = u16(lo | (hi << 8));
            else {
                const u8 l2 = rd(u16(lo | (hi << 8)));
                const u8 h2 = rd(u16(u8(lo + 1) | (hi << 8)));
                c.pc = u16(l2 | (h2 << 8));
            }
        }
        else if (mn == "PHA" || mn == "PHP") {
            rd(u16(c.pc + 1));
            push(mn == "PHA" ? c.a : u8(c.p | 0x30));
            c.pc = u16(c.pc + 1);
        }
        else if (mn == "PLA" || mn == "PLP") {
            rd(u16(c.pc + 1));
            rd(u16(0x100 | c.s));
            const u8 v = rd(u16(0x100 | ++c.s));
            data(r, v, 0, o);
            commit(o);
            c.pc = u16(c.pc + 1);
            oldmask = mn == "PLP";
        }
        else if (r.mode == "imp" || r.mode == "acc") {
            rd(u16(c.pc + 1));
            data(r, 0, 0, o);
            commit(o);
            c.pc = u16(c.pc + 1);
            oldmask = mn == "CLI" || mn == "SEI";
        }
        else mem_op(r);
        pmask = oldmask ? old_p : c.p;
        take = poll(ends.back(), pmask);
    }
};

// ----------------------------------------------------------------------------
// DUT
// ----------------------------------------------------------------------------
static int fail = 0;
static const int MAXMSG = 40;

struct SS { uint32_t w[4]; };

struct Dut {
    VerilatedContext ctx;
    Vrm6502_core_tb top;
    bool idle = false;   // idle clocks between one cen and the next
    Dut() : top(&ctx) {
        top.clk = 0; top.cen = 0; top.rst = 0; top.ss_load = 0;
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
        // after loading, ss_din carries noise: it must no longer matter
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
    // one cen; before it, if requested, clocks without cen with random inputs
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
                    if (++fail < MAXMSG) std::printf("FAIL: state changes with cen low\n");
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

// Compares the current cycle with the expected one. true = equal
static bool same(const Exp& e, const char* what, int op, int cyc) {
    const Vrm6502_core_tb& p = dut->top;
    const char* kind = p.addr != e.addr ? "address" : (p.rw != 0) != e.rw ? "R/W" : (p.sync != 0) != e.sync ? "SYNC"
                     : (!e.rw && p.data_out != e.data) ? "data" : ((p.ind != 0) != e.ind) ? "ind" : nullptr;
    if (!kind) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X cycle %d: %s, got %04X %c %02X s%d, expected %04X %c %02X s%d\n", what, op, cyc, kind,
                    p.addr, p.rw ? 'R' : 'W', p.data_out, p.sync, e.addr, e.rw ? 'R' : 'W', e.data, e.sync);
    return false;
}

static bool regs(const Cpu& c, const char* what, int op) {
    const Vrm6502_core_tb& p = dut->top;
    if (p.q_a == c.a && p.q_x == c.x && p.q_y == c.y && p.q_s == c.s && p.q_p == c.p) return true;
    if (++fail < MAXMSG)
        std::printf("FAIL %s: op %02X registers: A %02X/%02X X %02X/%02X Y %02X/%02X S %02X/%02X P %02X/%02X (got/expected)\n", what, op,
                    p.q_a, c.a, p.q_x, c.x, p.q_y, c.y, p.q_s, c.s, p.q_p, c.p);
    return false;
}

// Drives the DUT over the span [t0, t1) of the expected sequence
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
// A. 256 opcodes
// ----------------------------------------------------------------------------
static int cov_bad = 0;

static void test_a(int ncases) {
    Lines L;
    L.init(256);
    L.seal();
    Model m;
    for (u8& b : m.mem) b = rnd8();
    int okop = 0;
    long cases = 0;
    for (int op = 0; op < 256; ++op) {
        const Row& r = tab[op];
        const int f0 = fail;
        int seen[3] = {0, 0, 0};
        for (int n = 0; n < ncases && fail - f0 < 3; ++n) {
            Cpu c = rnd_cpu();
            m.mem[c.pc] = u8(op);
            m.mem[u16(c.pc + 1)] = edge8();
            m.mem[u16(c.pc + 2)] = edge8();
            m.start(c, &L);
            if (r.mn == "JAM") {
                m.step();
                dut->boot(c);
                drive(m, L, 0, int(m.exp.size()), "A", op);
                ++cases;
                if (n > 20) break;
                continue;
            }
            const Stat s0 = stat;
            m.step();
            const int cyc = int(m.ends.size());
            // table cycles
            int want = m.crossed ? r.cyp : r.cyc;
            if (r.mode == "rel") {
                const int kind = stat.br_no != s0.br_no ? 0 : stat.br_same != s0.br_same ? 1 : 2;
                ++seen[kind];
                want = 2 + kind;
            }
            else if (r.mode == "abx" || r.mode == "aby" || r.mode == "izy") ++seen[m.crossed ? 1 : 0];
            if (cyc != want) { if (++fail < MAXMSG) std::printf("FAIL A: op %02X %d cycles in the model, %d in the table\n", op, cyc, want); }
            // one NOP after: closes the T0 in which the ALU writes
            m.mem[m.c.pc] = 0xEA;
            const Cpu after = m.c;
            m.step();
            dut->boot(c);
            if (drive(m, L, 0, int(m.exp.size()), "A", op)) regs(after, "A", op);
            ++cases;
        }
        if (r.mode == "rel" && (!seen[0] || !seen[1] || !seen[2])) { ++cov_bad; std::printf("FAIL A: op %02X branch coverage\n", op); }
        if ((r.mode == "abx" || r.mode == "aby" || r.mode == "izy") && (!seen[0] || !seen[1])) { ++cov_bad; std::printf("FAIL A: op %02X page-crossing coverage\n", op); }
        if (fail == f0) ++okop;
    }
    fail += cov_bad;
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
    const int ops[] = {0x69, 0xE9, 0xEB, 0x6B, 0xC9, 0x67, 0xE7};
    for (int op : ops) {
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
// Random waveforms
// ----------------------------------------------------------------------------
static void wave(std::vector<u8>& v, int lo_max, int hi_max) {
    size_t t = rnd() % hi_max;
    while (t < v.size()) {
        const int lo = 1 + int(rnd() % lo_max), hi = 1 + int(rnd() % hi_max);
        for (int k = 0; k < lo && t < v.size(); ++k) v[t++] = 0;
        t += hi;
    }
}

static int rnd_op() {
    for (;;) {
        const int op = rnd() & 0xFF;
        if (tab[op].mn != "JAM") return op;
    }
}

static void chain(Model& m, const Lines& L, const Cpu& c) {
    m.start(c, &L);
    while (!m.full()) {
        if (!m.take) m.mem[m.c.pc] = u8((rnd() % 24) == 0 ? 0x00 : (rnd() % 24) == 0 ? 0x58 : rnd_op());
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
            chain(m, L, c);
            dut->idle = kind == 5;
            dut->boot(c);
            drive(m, L, 0, int(m.exp.size()), "C", 0);
            dut->idle = false;
            cens += long(m.exp.size());
        }
        std::printf("C  %s: %ld cycles, %s (IRQ %ld, NMI %ld, BRK %ld, hijacked IRQ %ld BRK %ld, NMI lost %ld, T0 only %ld, stalled cycles %ld)\n",
                    name[kind], cens, fail == f0 ? "zero differences" : "FAIL", stat.irq - s0.irq, stat.nmi - s0.nmi, stat.brk - s0.brk,
                    stat.hij_irq - s0.hij_irq, stat.hij_brk - s0.hij_brk, stat.lost - s0.lost, stat.t0only - s0.t0only, stat.stall - s0.stall);
        if (kind == 5 && fail == f0) {
            const Stat& s = stat;
            if (!s.irq || !s.nmi || !s.hij_irq || !s.hij_brk || !s.lost || !s.t0only || !s.stall) { ++fail; std::printf("FAIL C: interrupt coverage\n"); }
        }
    }
}

// ----------------------------------------------------------------------------
// D. Interrupts in every cycle: expectations written from docs/01-nmos.md, not from the model
// ----------------------------------------------------------------------------
static bool int_taken(const Model& m, int at) {  // the sequence starts at cen `at`: two reads of the same PC
    return at + 2 < int(m.exp.size()) && m.exp[at].sync && m.exp[at + 1].addr == m.exp[at].addr && !m.exp[at + 2].rw;
}

static void test_d() {
    const int f0 = fail;
    Model m;
    for (u8& b : m.mem) b = rnd8();
    long np = 0, nh = 0;
    int bad_rule = 0;
    for (int op = 0; op < 256; ++op) {
        const Row& r = tab[op];
        if (r.mn == "JAM" || r.mn == "BRK") continue;
        for (int rep = 0; rep < 24; ++rep) {
            // the instruction alone, to know how many cycles it lasts
            Lines L0;
            L0.init(200);
            L0.seal();
            Cpu c = rnd_cpu();
            c.p &= u8(~PI);
            if (r.mn == "CLI") c.p |= PI;
            c.pc = u16(0x2000 + (rnd() & 0x1FFF));
            m.mem[c.pc] = u8(op);
            m.mem[u16(c.pc + 1)] = edge8();
            m.mem[u16(c.pc + 2)] = u8(0x40 + (rnd() & 0x3F));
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
                    if (kind == 0) L.irq[k] = 0;                      // IRQ low for one cycle only
                    else { L.nmi[k] = 0; L.nmi[k + 1] = 0; }          // NMI low for two cycles
                    L.seal();
                    m.start(c, &L);
                    m.step();
                    for (int j = 0; j < 4 && !m.full(); ++j) {
                        if (!m.take) m.mem[m.c.pc] = 0xEA;
                        m.step();
                    }
                    // docs/01-nmos.md §6
                    bool want;
                    if (rel && n == 3) want = k == 0;
                    else if (rel && n == 4) want = kind == 0 ? (k == 2 || (BR_POLL_T0 && k == 0)) : k <= 2;
                    else want = kind == 0 ? k == n - 2 : k <= n - 2;
                    if (kind == 0 && r.mn == "CLI") want = false;     // the old mask
                    const bool got = int_taken(m, n) && m.exp[n].addr == npc;
                    if (got != want) { ++bad_rule; if (bad_rule < 10) std::printf("FAIL D: model, op %02X %s cycle %d\n", op, kind ? "NMI" : "IRQ", k); }
                    dut->boot(c);
                    drive(m, L, 0, int(m.exp.size()), kind ? "D NMI" : "D IRQ", op);
                    m.mem = keep;
                    ++np;
                }
        }
    }
    // Hijack: NMI in every cycle of IRQ and BRK, line low for 1..12 cycles
    int badh = 0;
    for (int brk = 0; brk < 2; ++brk)
        for (int k = 0; k < 7; ++k)
            for (int len = 1; len <= 12; ++len) {
                Cpu c = rnd_cpu();
                c.pc = 0x3000;
                c.p = brk ? PI : 0;
                m.mem[0x3000] = brk ? 0x00 : 0xEA;
                m.mem[0xFFFA] = 0x00; m.mem[0xFFFB] = 0x50;
                m.mem[0xFFFE] = 0x00; m.mem[0xFFFF] = 0x60;
                for (int a = 0; a < 16; ++a) { m.mem[0x5000 + a] = 0xEA; m.mem[0x6000 + a] = 0xEA; m.mem[0x3002 + a] = 0xEA; }
                Lines L;
                L.init(200);
                const int base = brk ? 0 : 2;                        // the NOP lasts two cycles
                if (!brk) L.irq[0] = 0;
                for (int j = 0; j < len; ++j) L.nmi[base + k + j] = 0;
                L.seal();
                m.start(c, &L);
                for (int j = 0; j < 6; ++j) m.step();
                const u16 v = m.exp[base + 5].addr;                  // docs/01-nmos.md §6
                if (v != (k <= 3 ? 0xFFFA : 0xFFFE) || m.exp[base + 6].addr != v + 1) { ++badh; std::printf("FAIL D: model, hijack %d cycle %d\n", brk, k); }
                const bool b = (m.exp[base + 4].data & 0x10) != 0;
                if (b != (brk != 0)) { ++badh; std::printf("FAIL D: model, B\n"); }
                // late NMI: served after one instruction if the line stays low, lost if it goes back high
                // before the handler
                if (k > 3) {
                    const bool late = int_taken(m, base + 7 + 2) && m.exp[base + 7 + 2 + 5].addr == 0xFFFA;
                    if (late != (k + len > 6)) { ++badh; std::printf("FAIL D: model, late NMI cycle %d length %d\n", k, len); }
                }
                dut->boot(c);
                drive(m, L, 0, int(m.exp.size()), "D hijack", brk ? 0 : 0xEA);
                ++nh;
            }
    fail += bad_rule + badh;
    std::printf("D  pulses %ld, hijacks %ld: %s\n", np, nh, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// E. Savestate
// ----------------------------------------------------------------------------
static void test_e(int nseg) {
    const int f0 = fail;
    const int width = int(dut->top.ss_width);
    // every loaded bit reads back
    long nbit = 0;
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

    // in every cycle: save, continue, dirty everything, restore, redo
    long saves = 0;
    std::vector<u8> seen0(width, 0), seen1(width, 0);
    Model m;
    for (int seg = 0; seg < nseg && fail - f0 < 3; ++seg) {
        for (u8& b : m.mem) b = rnd8();
        Lines L;
        L.init(2000);
        wave(L.irq, 10, 50); wave(L.nmi, 8, 60); wave(L.rdy, 3, 12);
        L.seal();
        const Cpu c = rnd_cpu();
        chain(m, L, c);
        dut->boot(c);
        const int n = int(m.exp.size());
        for (int t = 0; t < n - 20 && fail - f0 < 3; ++t) {
            const SS s = dut->get();
            for (int b = 0; b < width; ++b) ((s.w[b / 32] >> (b % 32)) & 1 ? seen1 : seen0)[b] = 1;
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
    // RES sequence: save and restore in every cycle
    auto look = [&](const SS& s) { for (int b = 0; b < width; ++b) ((s.w[b / 32] >> (b % 32)) & 1 ? seen1 : seen0)[b] = 1; };
    auto dirt = [&](int so) {
        SS g;
        for (int i = 0; i < 4; ++i) g.w[i] = rnd();
        dut->load(g);
        for (int k = int(rnd() % 3); k > 0; --k) dut->cen(rnd8(), rnd() & 1, rnd() & 1, 1, so);
    };
    for (int at = 0; at < 8; ++at) {
        dut->boot(rnd_cpu());
        dut->top.rst = 1;
        dut->clock();
        dut->top.rst = 0;
        dut->top.eval();
        for (int j = 0; j < 8; ++j) {
            if (j == at) { const SS s = dut->get(); look(s); dirt(1); dut->load(s); ++saves; }
            if (!dut->top.rw || (j == 6 && dut->top.addr != 0xFFFC) || (j == 7 && dut->top.addr != 0xFFFD)) { if (++fail < MAXMSG) std::printf("FAIL E: restore in the RES sequence\n"); }
            dut->cen(j == 6 ? 0x34 : j == 7 ? 0x12 : rnd8(), 1, 1, 1);
        }
        if (dut->top.addr != 0x1234 || !dut->top.sync) { if (++fail < MAXMSG) std::printf("FAIL E: opcode after restored RES\n"); }
    }
    // S.O.: the previous sample is in the state
    for (int low = 0; low < 2; ++low) {
        Cpu c = {0, 0, 0, 0xFF, 0, 0x2000};
        dut->boot(c);
        // line low already seen (edge in the T0 of CLV, which then puts V back to 0), or still high
        for (int k = 0; low && k < 3; ++k) dut->cen(k ? 0xEA : 0xB8, 1, 1, 1, 0);
        if (dut->top.q_p & PV) { if (++fail < MAXMSG) std::printf("FAIL E: V before the save\n"); }
        const SS s = dut->get();
        look(s);
        dirt(low ? 1 : 0);
        dut->load(s);
        const u8 v0 = dut->top.q_p & PV;
        dut->cen(0xEA, 1, 1, 1, 0);
        const bool rise = (dut->top.q_p & PV) != 0 && !v0;
        if (rise != !low) { if (++fail < MAXMSG) std::printf("FAIL E: S.O. after the restore\n"); }
        ++saves;
    }
    int quiet = 0;
    for (int b = 0; b < width; ++b) if (!seen0[b] || !seen1[b]) ++quiet;
    if (quiet) { ++fail; std::printf("FAIL E: %d bits never changed\n", quiet); }
    std::printf("E  width %d, loads %ld, saves in every cycle %ld, bits never changed %d: %s\n", width, nbit, saves, quiet,
                fail == f0 ? "zero differences" : "FAIL");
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
    for (int rep = 0; rep < 400; ++rep)
        for (int du : durs)
            for (int cenless = 0; cenless < 2; ++cenless) {
                // brings the DUT into any cycle of any instruction (even jammed)
                for (int k = 0; k < 64; ++k) m.mem[0x2000 + k] = rnd8();
                Lines L;
                L.init(200);
                L.seal();
                Cpu c = rnd_cpu();
                m.start(c, &L);
                m.mem[c.pc] = (rep & 7) == 0 ? 0x02 : u8(rnd_op());
                m.step();
                if (!m.full()) { m.mem[m.c.pc] = u8(rnd_op()); m.step(); }
                dut->boot(c);
                const int stop = 1 + int(rnd() % (m.exp.size() > 14 ? 14 : m.exp.size() - 1));
                drive(m, L, 0, stop, "F before", m.mem[c.pc]);
                Cpu k = {dut->top.q_a, dut->top.q_x, dut->top.q_y, dut->top.q_s, dut->top.q_p, 0};
                // RES: with cen for `du` cycles, or with cen stopped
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
                // 6 cycles, then FFFC, FFFD, opcode; the stack read three times (docs/01-nmos.md §5,
                // docs/06-integration.md §1)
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
                if ((dut->top.q_p ^ k.p) & PD) bad("D changed by RES");
                // IRQ low: masked by I
                dut->cen(0xEA, 0, 1, 1);
                if (dut->top.addr != 0x1235 || !dut->top.sync) bad("after the first NOP");
                dut->cen(0xEA, 0, 1, 1);
                if (dut->top.addr != 0x1236) bad("IRQ not masked after RES");
                ++n;
            }
    // rst wins over ss_load
    SS g = {{~0u, ~0u, ~0u, ~0u}};
    for (int i = 0; i < 4; ++i) dut->top.ss_din[i] = g.w[i];
    dut->top.rst = 1; dut->top.ss_load = 1; dut->top.cen = 0;
    const u8 a0 = dut->top.q_a, x0 = dut->top.q_x;
    dut->clock();
    dut->top.rst = 0; dut->top.ss_load = 0;
    dut->top.eval();
    if (dut->top.q_a != a0 || dut->top.q_x != x0 || !dut->top.rw || dut->top.sync) bad("rst does not win over ss_load");
    std::printf("F  reset %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// G. S.O.
// ----------------------------------------------------------------------------
static void test_g() {
    const int f0 = fail;
    long n = 0;
    auto bad = [&](const char* w, int k) { if (++fail < MAXMSG) std::printf("FAIL G: %s, cycle %d\n", w, k); };
    for (int k = 0; k < 3; ++k) {
        Cpu c = {0, 0, 0, 0xFF, 0, 0x2000};
        dut->boot(c);
        u8 pushed = 0;
        for (int t = 0; t < 3; ++t) {       // NOP not needed: PHP alone
            if (t == 2) pushed = dut->top.data_out;
            dut->cen(t == 0 ? 0x08 : rnd8(), 1, 1, 1, t == k ? 0 : 1);
        }
        // docs/01-nmos.md §6, I4: V at 1 in the saved byte until the cycle before the write
        if (((pushed & PV) != 0) != (k < 2)) bad("V in the PHP byte", k);
        if (!(dut->top.q_p & PV)) bad("V not set to 1", k);
        ++n;
    }
    // only the falling edge: line held low, CLV stays
    Cpu c = {0, 0, 0, 0xFF, PV, 0x2000};
    dut->boot(c);
    dut->cen(0xB8, 1, 1, 1, 0);             // edge in T0 of CLV
    dut->cen(0xEA, 1, 1, 1, 0);
    dut->cen(0xEA, 1, 1, 1, 0);             // here CLV writes V = 0, line still low
    if (dut->top.q_p & PV) bad("low level mistaken for an edge", 2);
    dut->cen(0xEA, 1, 1, 1, 1);             // rising edge
    if (dut->top.q_p & PV) bad("rising edge", 3);
    dut->cen(0xEA, 1, 1, 1, 0);
    if (!(dut->top.q_p & PV)) bad("second falling edge", 4);
    ++n;
    std::printf("G  S.O. %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

// ----------------------------------------------------------------------------
// H. JAM: does not respond to interrupts, exits only with reset
// ----------------------------------------------------------------------------
static void test_h() {
    const int f0 = fail;
    long n = 0;
    Model m;
    for (u8& b : m.mem) b = rnd8();
    for (int op = 0; op < 256; ++op) {
        if (tab[op].mn != "JAM") continue;
        for (int rep = 0; rep < 8; ++rep) {
            Lines L;
            L.init(400);
            wave(L.irq, 10, 10); wave(L.nmi, 5, 10);
            if (rep & 1) wave(L.rdy, 3, 5);
            L.seal();
            Cpu c = rnd_cpu();
            c.p &= u8(~PI);
            m.start(c, &L);
            m.mem[c.pc] = u8(op);
            m.step();
            dut->boot(c);
            drive(m, L, 0, int(m.exp.size()), "H", op);
            ++n;
        }
    }
    std::printf("H  lockups %ld: %s\n", n, fail == f0 ? "zero differences" : "FAIL");
}

int main(int argc, char** argv) {
    if (argc < 5) { std::printf("usage: %s nmos_opcode_256.tsv DECIMAL(0|1) ANE LXA [cases]\n", argv[0]); return 2; }
    std::vector<std::vector<std::string>> t256;
    if (!load(argv[1], t256)) return 2;
    for (int op = 0; op < 256; ++op) {
        Row r;
        r.grp = t256[op][1]; r.mn = t256[op][2]; r.mode = t256[op][3];
        r.bytes = std::stoi(t256[op][4]); r.cyc = std::stoi(t256[op][5]); r.cyp = std::stoi(t256[op][6]);
        tab.push_back(r);
    }
    g_bcd = std::atoi(argv[2]) != 0;
    ANE_MAGIC = u8(std::stoi(argv[3], nullptr, 16));
    LXA_MAGIC = u8(std::stoi(argv[4], nullptr, 16));
    const int cases = argc > 5 ? std::atoi(argv[5]) : 3000;
    Dut d;
    dut = &d;
    dut->top.rst = 1;
    dut->clock();
    dut->clock();
    dut->top.rst = 0;
    dut->top.eval();
    std::printf("DECIMAL = %d, ANE %02X, LXA %02X, savestate %u bit\n", g_bcd ? 1 : 0, ANE_MAGIC, LXA_MAGIC, dut->top.ss_width);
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
