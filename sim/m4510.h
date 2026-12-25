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

// Model of the 4510 peripherals, written from the rules of docs/05-65ce02-4510.md §9 (P1-P24) and
// from the facts of §8, for the benches of rm4526, rm4511 and rm4510. One step = one clk edge: first
// the counter events, computed from the state before the edge, then the CPU access, which wins on the
// fields it touches (P19). Reads are requested before the step (state before the edge).
#pragma once
#include <cstdint>
#include <cstring>

namespace m4510 {

typedef uint8_t  u8;
typedef uint16_t u16;
typedef uint32_t u32;

static inline int pop8(u8 v) { int n = 0; while (v) { n += v & 1; v >>= 1; } return n; }
static inline u8 bcd_inc(u8 x) { return ((x & 0x0F) == 9) ? u8((x & 0xF0) + 0x10) : u8(x + 1); }

// ---------------------------------------------------------------------------------------------------
// 4526 core (A: ports A, B, timers A, B, TODA, SDRA, ICRA; B: ports C, D, timers C, D, ...)
// ---------------------------------------------------------------------------------------------------
struct Core {
    u8 pr1, ddr1, pr2, ddr2;
    u16 ta, la, tb, lb;
    u8 cra, crb;                       // register images (LOAD, bit 4, always 0)
    bool tga, tgb, pla, plb;           // toggle and pulse outputs
    u8 icd, icm;                       // ICR: data and mask
    u8 tod[4], alm[4], ltc[4];         // [0] tenths [1] seconds [2] minutes [3] hours (bit 7 PM)
    bool lat, run;
    u8 sdr, sr;
    bool pend, act;
    int ucnt, incnt;
    bool cnto, spo;
    u32 t10, m60, m50;
    struct Cov {
        long uf_os, uf_cont, ufb_mode[4], tgl, pulse_c1, carry_s, carry_m, h11, h12, h0, alarm, latch, unlatch,
             sdr_out, sdr_gapless, sdr_in, spmode_abort, icr_keep, mask_set, mask_clr, load, hi_stopped,
             start_tgl, cnt_src;
    } cov;

    Core(u32 d60, u32 d50) : m60(d60), m50(d50) { std::memset(&cov, 0, sizeof cov); reset(); }
    void reset() {
        pr1 = ddr1 = pr2 = ddr2 = 0;
        ta = la = tb = lb = 0xFFFF;
        cra = crb = 0;
        tga = tgb = pla = plb = false;
        icd = icm = 0;
        std::memset(tod, 0, 4); std::memset(alm, 0, 4); std::memset(ltc, 0, 4);
        lat = false; run = true;
        sdr = sr = 0; pend = act = false; ucnt = incnt = 0; cnto = spo = true;
        t10 = 0;
    }
    struct In { bool c1, cnt_rise, cnt_lv, sp_lv, flg_fall, rd, wr; int ra; u8 wd; };

    u8 rdval(int ra, u8 p1, u8 p2) const {
        const u8* t = lat ? ltc : tod;
        switch (ra & 15) {
            case 0x0: return p1;
            case 0x1: return p2;
            case 0x2: return ddr1;
            case 0x3: return ddr2;
            case 0x4: return u8(ta);
            case 0x5: return u8(ta >> 8);
            case 0x6: return u8(tb);
            case 0x7: return u8(tb >> 8);
            case 0x8: return t[0];
            case 0x9: return t[1];
            case 0xA: return t[2];
            case 0xB: return t[3];
            case 0xC: return sdr;
            case 0xD: return u8(((icd & icm) ? 0x80 : 0) | icd);
            case 0xE: return cra;
            default:  return crb;
        }
    }
    bool t1_on() const { return cra & 2; }
    bool t2_on() const { return crb & 2; }
    bool t1_out() const { return (cra & 4) ? tga : pla; }
    bool t2_out() const { return (crb & 4) ? tgb : plb; }
    bool ir() const { return (icd & icm) != 0; }
    bool spmode() const { return cra & 0x40; }

    void hour_inc(u8& h) {
        const u8 v = h & 0x1F, pm = h & 0x80;
        if (v == 0x11) { h = u8(0x12 | (pm ^ 0x80)); ++cov.h11; }
        else if (v == 0x12) { h = u8(0x01 | pm); ++cov.h12; }
        else if (v == 0x00) { h = u8(0x01 | pm); ++cov.h0; }
        else h = u8(bcd_inc(v) | pm);
    }
    void tod_inc() {
        if (tod[0] != 9) { tod[0] = u8((tod[0] + 1) & 0x0F); return; }
        tod[0] = 0;
        if (tod[1] != 0x59) { tod[1] = bcd_inc(tod[1]); return; }
        tod[1] = 0; ++cov.carry_s;
        if (tod[2] != 0x59) { tod[2] = bcd_inc(tod[2]); return; }
        tod[2] = 0; ++cov.carry_m;
        hour_inc(tod[3]);
    }

    void step(const In& in) {
        u8 tod0[4];
        std::memcpy(tod0, tod, 4);
        // --- timers (P7, P21)
        const bool stA = cra & 1, stB = crb & 1;
        const bool tkA = stA && ((cra & 0x20) ? in.cnt_rise : in.c1);
        const bool ufA = tkA && ta == 0;
        const int mB = (crb >> 5) & 3;
        const bool sB = mB == 0 ? in.c1 : mB == 1 ? in.cnt_rise : mB == 2 ? ufA : (ufA && in.cnt_lv);
        const bool tkB = stB && sB;
        const bool ufB = tkB && tb == 0;
        if ((cra & 0x20) && tkA) ++cov.cnt_src;
        if (ufA) {
            ta = la; tga = !tga; pla = true; ++cov.tgl;
            if (cra & 8) { cra &= u8(~1); ++cov.uf_os; } else ++cov.uf_cont;
        }
        else { if (tkA) --ta; if (in.c1) { if (pla) ++cov.pulse_c1; pla = false; } }
        if (ufB) {
            tb = lb; tgb = !tgb; plb = true; ++cov.ufb_mode[mB];
            if (crb & 8) crb &= u8(~1);
        }
        else { if (tkB) --tb; if (in.c1) plb = false; }
        // --- TOD (P8, P20, P22)
        bool tick = false;
        if (in.c1) {
            const u32 d = t10 + 1;
            if (d >= ((cra & 0x80) ? m50 : m60)) { t10 = 0; tick = true; } else t10 = d;
        }
        const bool inc = tick && run;
        if (inc) tod_inc();
        // --- SDR (P9, P22, P24 e)
        bool spev = false;
        if (cra & 0x40) {
            if (ufA) {
                if (!act) {
                    if (pend) {
                        sr = sdr; act = true; pend = false; ucnt = 1; cnto = false; spo = sdr >> 7;
                    }
                }
                else {
                    ++ucnt;
                    if (ucnt == 16) {
                        cnto = true; act = false; ucnt = 0; spev = true; ++cov.sdr_out;
                        if (pend) ++cov.sdr_gapless;
                    }
                    else if (ucnt & 1) { cnto = false; sr = u8(sr << 1); spo = sr >> 7; }
                    else cnto = true;
                }
            }
        }
        else if (in.cnt_rise) {
            sr = u8((sr << 1) | (in.sp_lv ? 1 : 0));
            if (++incnt == 8) { sdr = sr; spev = true; incnt = 0; ++cov.sdr_in; }
        }
        // --- CPU: read (TOD latch, P8, P24 c)
        if (in.rd) {
            if ((in.ra & 15) == 0xB && !lat) { lat = true; std::memcpy(ltc, tod0, 4); ++cov.latch; }
            if ((in.ra & 15) == 0x8) { if (lat) ++cov.unlatch; lat = false; }
        }
        // --- CPU: write
        bool twr = false;
        if (in.wr) {
            const u8 d = in.wd;
            switch (in.ra & 15) {
                case 0x0: pr1 = d; break;
                case 0x1: pr2 = d; break;
                case 0x2: ddr1 = d; break;
                case 0x3: ddr2 = d; break;
                case 0x4: la = u16((la & 0xFF00) | d); break;
                case 0x5: la = u16((la & 0x00FF) | (d << 8)); if (!(cra & 1)) { ta = la; ++cov.hi_stopped; } break;
                case 0x6: lb = u16((lb & 0xFF00) | d); break;
                case 0x7: lb = u16((lb & 0x00FF) | (d << 8)); if (!(crb & 1)) tb = lb; break;
                case 0x8: case 0x9: case 0xA: case 0xB: {
                    static const u8 MASK[4] = {0x0F, 0x7F, 0x7F, 0x9F};
                    const int k = (in.ra & 15) - 8;
                    if (crb & 0x80) alm[k] = d & MASK[k];
                    else {
                        tod[k] = d & MASK[k]; twr = true;
                        if (k == 0) run = true;
                        if (k == 3) run = false;
                    }
                    break;
                }
                case 0xC: sdr = d; if (cra & 0x40) pend = true; break;
                case 0xD:
                    if (d & 0x80) { icm = u8(icm | (d & 0x1F)); ++cov.mask_set; }
                    else { icm = u8(icm & ~(d & 0x1F)); ++cov.mask_clr; }
                    break;
                case 0xE:
                    if ((d & 1) && !(cra & 1)) { tga = true; ++cov.start_tgl; }
                    if (d & 0x10) { ta = la; ++cov.load; }
                    if ((d ^ cra) & 0x40) { if (act) ++cov.spmode_abort; act = false; ucnt = 0; incnt = 0; cnto = true; }
                    cra = u8(d & ~0x10);
                    break;
                default:
                    if ((d & 1) && !(crb & 1)) tgb = true;
                    if (d & 0x10) tb = lb;
                    crb = u8(d & ~0x10);
                    break;
            }
        }
        // --- alarm (P22) and ICR (P11, P19, P24 b)
        const bool alev = (inc || twr) && std::memcmp(tod, alm, 4) == 0;
        if (alev) ++cov.alarm;
        const u8 ev = u8((in.flg_fall ? 0x10 : 0) | (spev ? 0x08 : 0) | (alev ? 0x04 : 0) | (ufB ? 0x02 : 0) | (ufA ? 0x01 : 0));
        if (in.rd && (in.ra & 15) == 0xD) { if (ev) ++cov.icr_keep; icd = ev; }
        else icd = u8(icd | ev);
    }
};

// ---------------------------------------------------------------------------------------------------
// UART 4511 (P12, P23, P24 d, i)
// ---------------------------------------------------------------------------------------------------
struct Uart {
    u8 xmt, rcv, urcr, brlo, brhi, urien;   // urien: bits 7-4
    bool txf, rfull, ovr, prty, frme, idle, endt, tdone;
    u16 bcnt;
    bool txa, tsync, tpen, tpev, txd, pc2o;
    u8 txsr;
    int tch, tslot, tsub;
    bool rxa, rpen, rpev, rpar;
    int rch, rcnt, rbit, icnt;
    u8 rsr;
    struct Cov {
        long tx_async[4], tx_par, tx_sync, tx_gapless, tdone, rx_ok, rx_sync, perr, ferr, ovr, idle_done, false_start,
             rx_mode_abort, read_keep, xmit_off_pending;
    } cov;

    Uart() { std::memset(&cov, 0, sizeof cov); reset(); }
    void reset() {
        xmt = rcv = urcr = brlo = brhi = urien = 0;
        txf = rfull = ovr = prty = frme = idle = endt = tdone = false;
        bcnt = 0;
        txa = tsync = tpen = tpev = false; txd = pc2o = true; txsr = 0; tch = tslot = tsub = 0;
        rxa = rpen = rpev = rpar = false; rch = rcnt = rbit = icnt = 0; rsr = 0;
    }
    struct In { bool bcen, rxd, pc2_rise, rd, wr; int ra; u8 wd; };
    bool tempty() const { return !txf && (!endt || tdone); }
    bool rcvflg() const { return rfull || ovr || prty || frme; }
    bool pc2_ovr() const { return txa ? tsync : (urcr & 0x20) != 0; }
    bool irq() const { return (tempty() && (urien & 0x80)) || (rcvflg() && (urien & 0x40)); }
    bool nmi() const { return (tempty() && (urien & 0x20)) || (rcvflg() && (urien & 0x10)); }
    u8 rdval(int ra) const {
        switch (ra & 7) {
            case 0: return rcv;
            case 1: return u8((tdone << 7) | (tempty() << 6) | (endt << 5) | (idle << 4) | (frme << 3) | (prty << 2) | (ovr << 1) | rfull);
            case 2: return urcr;
            case 3: return brlo;
            case 4: return brhi;
            case 5: return urien;
            case 6: return u8((tempty() << 7) | (rcvflg() << 6));
            default: return 0;
        }
    }
    bool tslotval(int s) const {
        const int n = 8 - tch;
        if (s >= 1 && s <= n) return (txsr >> (s - 1)) & 1;
        if (tpen && s == n + 1) { const bool par = pop8(u8(txsr & (0xFF >> tch))) & 1; return tpev ? par : !par; }
        return true;
    }
    void step(const In& in) {
        const bool p16 = in.bcen && bcnt == 0;
        if (in.bcen) bcnt = bcnt == 0 ? u16((brhi << 8) | brlo) : u16(bcnt - 1);
        // --- transmission
        const bool txa0 = txa;
        bool tend = false;
        if (p16 && txa) {
            if (tsync) {
                if (tsub == 15) {
                    tsub = 0;
                    if (tslot == 7) tend = true;
                    else { ++tslot; txd = (txsr >> tslot) & 1; pc2o = false; }
                }
                else { if (tsub == 7) pc2o = true; ++tsub; }
            }
            else {
                const int n = 8 - tch, nstop = (tpen && tch == 0) ? 1 : 2, ns = 1 + n + (tpen ? 1 : 0) + nstop;
                if (tsub == 15) {
                    tsub = 0;
                    const int s = tslot + 1;
                    if (s == ns) tend = true;
                    else { tslot = s; txd = tslotval(s); }
                }
                else ++tsub;
            }
        }
        if (tend) {
            txa = false; txd = true; pc2o = true;
            if (!txf) { tdone = true; ++cov.tdone; }
            if (tsync) ++cov.tx_sync; else { ++cov.tx_async[tch]; if (tpen) ++cov.tx_par; }
        }
        if (p16 && txf && !(urcr & 0x80) && (!txa0 || tend)) ++cov.xmit_off_pending;
        if (p16 && (urcr & 0x80) && txf && (!txa0 || tend)) {
            if (tend) ++cov.tx_gapless;
            txa = true; txsr = xmt; txf = false; tdone = false;
            tsync = urcr & 0x20; tch = (urcr >> 2) & 3; tpen = urcr & 2; tpev = urcr & 1;
            tslot = 0; tsub = 0;
            if (tsync) { txd = xmt & 1; pc2o = false; } else txd = false;
        }
        // --- reception
        const bool rsync = (urcr & 0x30) == 0x10;
        bool erf = false, eov = false, epr = false, efr = false, dlv = false;
        u8 dv = 0;
        if (!(urcr & 0x40) || idle) { rxa = false; rbit = 0; }
        else if (rsync) {
            if (in.pc2_rise) {
                rsr = u8((rsr & ~(1 << rbit)) | ((in.rxd ? 1 : 0) << rbit));
                if (rbit == 7) { dlv = true; dv = rsr; rbit = 0; ++cov.rx_sync; } else ++rbit;
            }
        }
        else if (!rxa) {
            if (p16 && !in.rxd) { rxa = true; rcnt = 0; rch = (urcr >> 2) & 3; rpen = urcr & 2; rpev = urcr & 1; }
        }
        else if (p16) {
            ++rcnt;
            if (rcnt == 8) { if (in.rxd) { rxa = false; ++cov.false_start; } }
            else if (rcnt > 8 && ((rcnt - 8) % 16) == 0) {
                const int k = (rcnt - 8) / 16, n = 8 - rch;
                if (k <= n) rsr = u8((rsr & ~(1 << (k - 1))) | ((in.rxd ? 1 : 0) << (k - 1)));
                else if (rpen && k == n + 1) rpar = in.rxd;
                else {
                    const u8 mask = u8(0xFF >> rch);
                    const bool par = pop8(u8(rsr & mask)) & 1, ex = rpev ? par : !par;
                    efr = !in.rxd;
                    epr = rpen && (rpar != ex);
                    if (efr) ++cov.ferr;
                    if (epr) ++cov.perr;
                    if (!efr && !epr) { dlv = true; dv = u8((rsr & mask) | u8(~mask)); ++cov.rx_ok; }
                    rxa = false;
                }
            }
        }
        if (dlv) { if (rfull) { eov = true; ++cov.ovr; } else { rcv = dv; erf = true; } }
        // IDLE: 160 consecutive 16x pulses with RXD high
        if (p16 && idle) {
            if (in.rxd) { if (icnt == 159) { idle = false; icnt = 0; ++cov.idle_done; } else ++icnt; }
            else icnt = 0;
        }
        // flags: set; a read of DREG clears the earlier ones, the events of this edge remain
        if (in.rd && (in.ra & 7) == 0) {
            if ((erf || eov || epr || efr) && (rfull || ovr || prty || frme)) ++cov.read_keep;
            rfull = erf; ovr = eov; prty = epr; frme = efr;
        }
        else { rfull |= erf; ovr |= eov; prty |= epr; frme |= efr; }
        // --- write
        if (in.wr) {
            const u8 d = in.wd;
            switch (in.ra & 7) {
                case 0: xmt = d; txf = true; endt = false; break;
                case 1: endt = d & 0x20; idle = d & 0x10; if (d & 0x10) icnt = 0; break;
                case 2: {
                    const bool ns = (d & 0x30) == 0x10;
                    if (ns != rsync) { if (rxa || rbit) ++cov.rx_mode_abort; rxa = false; rbit = 0; }
                    urcr = d;
                    break;
                }
                case 3: brlo = d; break;
                case 4: brhi = d; break;
                case 5: urien = u8(d & 0xF0); break;
                default: break;
            }
        }
    }
};

}  // namespace m4510
