# This file is part of rm6502, a MOS 6502 family core in SystemVerilog.
# Copyright (c) 2026 Umberto Parisi (rmonic79)
#
# rm6502 is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
# License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
# later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
# implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
# more details: LICENSE in the root of the repository, or <https://www.gnu.org/licenses/>.
#
# A commercial license, for use without the obligations of the GPL (for example in closed-source products), is
# available from the author, who can also be contacted for other licensing needs.

"""Gate of rm4510. Reference model of the peripherals, written from docs/05-65ce02-4510.md.
   gen OUT N SEED     -> OUT: u32 N; per case u32 testbench seed, u8 mode of the external inputs and a 64 KB image with
                         the program (random writes and reads of the registers at D000-D3FF, with random A7-A4 bits;
                         read results stored at 1000-1FFF).
   chk PROG TRACE     -> reads the testbench trace (20 bytes per clock) and compares, clock by clock, the peripheral
                         outputs with the model; the values the CPU read from the registers are compared through the
                         program's writes to 1000-1FFF; ireg against the expected decode.
   Environment MUT=1: altered model (timer period = latch instead of latch+1) for the negative control: FAIL expected.
   Declared limits: asynchronous UART only (the program keeps UM = 00); TOD with valid BCD values only; CRA7/CRC7 fixed
   per case; CNT/SP/FLAGA outputs compared only with _oe = 1; ICRB_NMI = 0; POR_TICKS = 0.
   Model parameters (equal to those of the gate build): C1_DIV 7, TOD_DIV60 20, TOD_DIV50 13, RESTORE_TICKS 40."""
import sys, struct, random, os
MUT = os.environ.get('MUT') == '1'
C1_DIV, TOD60, TOD50, RT = 7, 20, 13, 40
REC = 20

# ------------------------------------------------------------------ program generator
def gen(outfn, n, seed):
    rnd = random.Random(seed); out = bytearray(struct.pack('<I', n))
    for t in range(n):
        mem = bytearray(rnd.randbytes(65536))
        code = []; res = 0x1000
        def reg(g, r): return 0xD000 | (g << 8) | (rnd.randrange(16) << 4) | r
        todin = (rnd.randrange(2) << 7, rnd.randrange(2) << 7)
        def bcd(v): return ((v // 10) << 4) | (v % 10)
        def wr(addr, v): code.extend([0xA9, v & 255, 0x8D, addr & 255, addr >> 8])
        def rdr(addr):
            nonlocal res
            code.extend([0xAD, addr & 255, addr >> 8, 0x8D, res & 255, res >> 8]); res += 1
        def idle(): code.extend([0xA2, rnd.randrange(1, 60), 0xCA, 0xD0, 0xFD])        # LDX #n ; DEX ; BNE -3
        # start: UART at a fast baud rate, receiver and transmitter enabled at times
        wr(reg(2, 3), rnd.randrange(4)); wr(reg(2, 4), 0)
        for _ in range(rnd.randrange(250, 400)):
            if res >= 0x1F00: break
            c = rnd.randrange(100)
            if c < 30:                                          # read of any register (also 2XA-2XF and 3XX)
                g = rnd.choice([0, 0, 1, 1, 2, 2, 3]); r = rnd.randrange(16) if g < 2 else rnd.randrange(16 if g == 2 and rnd.randrange(4) == 0 else 10)
                rdr(reg(g, r))
            elif c < 75:                                        # write
                g = rnd.choice([0, 1, 2]); r = rnd.randrange(16) if g < 2 else rnd.randrange(10)
                v = rnd.randrange(256)
                if g < 2:
                    if r in (4, 6): v = rnd.randrange(0, 40) if rnd.randrange(3) else v
                    if r in (5, 7): v = 0 if rnd.randrange(3) else rnd.randrange(4)
                    if r == 0xE: v = (v & 0x7F) | todin[g]
                    if r == 8: v = rnd.randrange(10)
                    if r in (9, 0xA): v = bcd(rnd.randrange(60))
                    if r == 0xB: v = bcd(rnd.randrange(1, 13)) | (rnd.randrange(2) << 7)
                else:
                    if r == 2: v = v & 0xCF                     # UM = 00: asynchronous only
                    if r == 3: v = rnd.randrange(4)
                    if r == 4: v = 0
                wr(reg(g, r), v)
            else:
                idle()
        code.extend([0x4C, (0x0400 + len(code)) & 255, (0x0400 + len(code)) >> 8])   # JMP to itself
        mem[0x0400:0x0400 + len(code)] = bytes(code)
        mem[0x0300] = 0x40; mem[0x0310] = 0x40                  # NMI and IRQ handlers: RTI
        mem[0xFFFA], mem[0xFFFB] = 0x00, 0x03; mem[0xFFFC], mem[0xFFFD] = 0x00, 0x04; mem[0xFFFE], mem[0xFFFF] = 0x10, 0x03
        for a in range(0x1000, 0x2000): mem[a] = 0
        mode = rnd.randrange(3)                                 # 0 RXD = TXD, 1 slow random RXD, 2 mixed
        out += struct.pack('<IB', rnd.randrange(1 << 31), mode) + mem
    with open(outfn, 'wb') as f: f.write(out)
    print('cases', n, '->', outfn)

# ------------------------------------------------------------------ model
def pop(v): return bin(v).count('1')
class Core:
    def __init__(s, idx):
        s.idx = idx; s.pr = [0, 0]; s.ddr = [0, 0]; s.cnt = [0xFFFF] * 2; s.lat = [0xFFFF] * 2; s.cr = [0, 0]
        s.tog = [0, 0]; s.pul = [0, 0]; s.t = [0, 0, 0, 0]; s.al = [0, 0, 0, 0]; s.run = 1; s.latched = 0; s.lt = [0] * 4
        s.tdiv = 0; s.sdr = 0; s.pend = 0; s.act = 0; s.k = 0; s.sh = 0; s.cntl = 1; s.spo = 1; s.insh = 0; s.inc = 0
        s.icr = 0; s.mask = 0; s.ev = 0
    def tout(s, i): return s.tog[i] if s.cr[i] & 4 else s.pul[i]
    def ir(s): return 1 if (s.icr & s.mask) & 0x1F else 0
    def inc_tod(s):
        t = s.t
        def incd(v, mx):                                        # BCD increment, wraps above mx (valid values only)
            d = (v >> 4) * 10 + (v & 15) + 1
            return (0, 1) if d > mx else ((d // 10) << 4 | d % 10, 0)
        t[0] = (t[0] + 1) % 10
        if t[0] == 0:
            t[1], c = incd(t[1], 59)
            if c:
                t[2], c = incd(t[2], 59)
                if c:
                    h = (t[3] >> 4) * 10 + (t[3] & 15); pm = t[3] & 0x80
                    if h == 11: h = 12; pm ^= 0x80
                    elif h == 12: h = 1
                    else: h = h + 1
                    t[3] = pm | ((h // 10) << 4) | (h % 10)
    def alarm(s):
        if s.t == s.al: s.icr |= 4; s.ev |= 4

class M:
    def __init__(s, mem):
        s.mem = mem; s.c = [Core(0), Core(1)]; s.c1div = 0
        s.smp = dict(cnta=1, spa=1, cntb=1, spb=1, flaga=1, flagb=1, rxd=1, prc2=1, prc57=1, restr=1)
        s.pre = 0; s.ddre = 0; s.fs = 0; s.pcs = 0; s.rt = 0
        s.rx = 0; s.rfull = s.ovr = s.prty = s.frme = 0; s.idle = 0; s.endt = 0; s.dfull = 0; s.txdata = 0; s.tdone = 0
        s.txact = 0; s.frame = []; s.txpos = 0; s.txsub = 0; s.txd = 1; s.urcr = 0; s.brlo = 0; s.brhi = 0; s.urien = 0; s.ucnt = 0
        s.rxst = 0; s.rxcnt = 0; s.rxbits = []; s.idlecnt = 0; s.rxfmt = 0; s.uev = [0, 0, 0, 0]
    # --- UART
    def tempty(s): return int((not s.dfull) and ((not s.endt) or s.tdone))
    def rcvflg(s): return int(bool(s.rfull or s.ovr or s.prty or s.frme))
    def nbits(s): return 8 - ((s.urcr >> 2) & 3)
    def build(s, v):
        nb = s.nbits(); d = v & ((1 << nb) - 1); f = [0] + [(d >> i) & 1 for i in range(nb)]
        if s.urcr & 2:
            f.append(pop(d) & 1 if s.urcr & 1 else 1 - (pop(d) & 1)); f += [1] if nb == 8 else [1, 1]
        else: f += [1, 1]
        return f
    def uart_tick(s, rxs):
        if s.txact:
            s.txsub += 1
            if s.txsub == 16:
                s.txsub = 0; s.txpos += 1
                if s.txpos >= len(s.frame): s.txact = 0; s.txd = 1; fin = True
                else: s.txd = s.frame[s.txpos]; fin = False
            else: fin = False
        else: fin = False
        if not s.txact and s.dfull and (s.urcr & 0x80):
            s.frame = s.build(s.txdata); s.txact = 1; s.txpos = 0; s.txsub = 0; s.dfull = 0; s.tdone = 0; s.txd = s.frame[0]
        elif fin and not s.dfull: s.tdone = 1
        # receive (IDLE counts also with the receiver off; frame format latched when the start bit opens)
        if s.idle:
            s.idlecnt = s.idlecnt + 1 if rxs else 0
            if s.idlecnt >= 160: s.idle = 0
            s.rxst = 0; return
        if not (s.urcr & 0x40): s.rxst = 0; return
        if s.rxst == 0:
            if rxs == 0: s.rxst = 1; s.rxcnt = 0; s.rxfmt = s.urcr   # s0; check at s0+8, samples at s0+8+16k
        elif s.rxst == 1:
            s.rxcnt += 1
            if s.rxcnt == 8:
                if rxs == 0: s.rxst = 2; s.rxcnt = 0; s.rxbits = []
                else: s.rxst = 0
        else:
            s.rxcnt += 1
            if s.rxcnt % 16 == 0:
                f = s.rxfmt; s.rxbits.append(rxs); nb = 8 - ((f >> 2) & 3); need = nb + (1 if f & 2 else 0) + 1
                if len(s.rxbits) == need:
                    d = sum(b << i for i, b in enumerate(s.rxbits[:nb])); stop = s.rxbits[-1]
                    fr = int(stop == 0); pe = 0
                    if f & 2:
                        p = s.rxbits[nb]; exp = pop(d) & 1 if f & 1 else 1 - (pop(d) & 1); pe = int(p != exp)
                    if fr: s.frme = 1; s.uev[3] = 1
                    if pe: s.prty = 1; s.uev[2] = 1
                    if not fr and not pe:                       # OVR only for a complete character (without errors)
                        if s.rfull: s.ovr = 1; s.uev[1] = 1
                        else: s.rx = (d | (0xFF << nb)) & 0xFF; s.rfull = 1; s.uev[0] = 1
                    s.rxst = 0
    # --- reads (state before the edge)
    def read(s, g, r, pins):
        if g == 2:
            if r == 0: return s.rx
            if r == 1: return (s.tdone << 7) | (s.tempty() << 6) | (s.endt << 5) | (s.idle << 4) | (s.frme << 3) | (s.prty << 2) | (s.ovr << 1) | s.rfull
            if r == 2: return s.urcr
            if r == 3: return s.brlo
            if r == 4: return s.brhi
            if r == 5: return s.urien & 0xF0
            if r == 6: return (s.xmt() << 7) | (s.rcvflg() << 6)
            if r == 7: return pins['pe'] & 3
            if r == 8: return s.ddre & 3
            if r == 9: return s.fs & 0xC0
            return 0
        c = s.c[g]
        if r == 0:
            if g == 0: return pins['pa']
            pr, dd = c.pr[0], c.ddr[0]
            v = pr & 3 | (pins['pc2'] << 2)
            for b in (3, 4, 5): v |= (((pr >> b) & 1) if (dd >> b) & 1 else 1) << b
            return v | (pins['prc46'] << 6) | (pins['prc57'] << 7)
        if r == 1: return pins['pb'] if g == 0 else pins['pd']
        if r in (2, 3): return c.ddr[r - 2]
        if r in (4, 5, 6, 7): i = (r - 4) >> 1; return (c.cnt[i] >> (8 * (r & 1))) & 255
        if r in (8, 9, 10, 11): return (c.lt if c.latched else c.t)[r - 8]
        if r == 12: return c.sdr
        if r == 13: return (c.ir() << 7) | (c.icr & 0x1F)
        if r in (14, 15): return c.cr[r - 14] & 0xEF
    def xmt(s): return s.tempty()
    def fsin(s): return (s.fs & 0xC0) == 0x80
    def fsout(s): return (s.fs & 0xC0) == 0xC0
    # --- outputs (state after the edge)
    def outputs(s):
        A, B = s.c
        o = {}
        o['pa_out'] = A.pr[0]; o['pa_dir'] = A.ddr[0]
        def pbd(c):
            v, d = c.pr[1], c.ddr[1]
            for i, b in ((0, 6), (1, 7)):
                if c.cr[i] & 2: v = (v & ~(1 << b)) | (c.tout(i) << b); d |= 1 << b
            return v & 255, d & 255
        o['pb_out'], o['pb_dir'] = pbd(A); o['pd_out'], o['pd_dir'] = pbd(B)
        o['pe_out'] = s.pre & 3; o['pe_dir'] = s.ddre & 3
        pr, dd = B.pr[0], B.ddr[0]
        o['pc2_out'] = (pr >> 2) & 1; o['pc2_dir'] = (dd >> 2) & 1
        o['prc3_drv'] = int(not (dd >> 3) & 1 or (pr >> 3) & 1)
        o['prc46_drv'] = int(not (dd >> 4) & 1 or (pr >> 4) & 1)
        o['prc57_drv'] = int(not (dd >> 5) & 1 or (pr >> 5) & 1 or (s.fsout() and s.smp['spa'] == 0))
        o['pc_n'] = int(not ((s.pcs >> 1) & 1 or (s.pcs >> 2) & 1))
        if s.fsin(): o['cnta_oe'], o['cnta_out'], o['spa_oe'], o['spa_out'] = 1, s.smp['flaga'], 1, s.smp['prc57']
        elif A.cr[0] & 0x40: o['cnta_oe'], o['cnta_out'], o['spa_oe'], o['spa_out'] = 1, A.cntl, 1, A.spo
        else: o['cnta_oe'], o['cnta_out'], o['spa_oe'], o['spa_out'] = 0, None, 0, None
        if B.cr[0] & 0x40: o['cntb_oe'], o['cntb_out'], o['spb_oe'], o['spb_out'] = 1, B.cntl, 1, B.spo
        else: o['cntb_oe'], o['cntb_out'], o['spb_oe'], o['spb_out'] = 0, None, 0, None
        if s.fsout(): o['flaga_oe'], o['flaga_out'] = 1, s.smp['cnta']
        else: o['flaga_oe'], o['flaga_out'] = 0, None
        o['fs_dmode'] = (s.fs >> 7) & 1; o['fs_dir'] = (s.fs >> 6) & 1; o['txd'] = s.txd
        uirq = ((s.urien >> 7) & s.xmt()) | ((s.urien >> 6) & s.rcvflg())
        unmi = ((s.urien >> 5) & s.xmt()) | ((s.urien >> 4) & s.rcvflg())
        o['irq_drv_n'] = int(not (A.ir() or B.ir() or uirq)); o['nmi_drv_n'] = int(not (s.rt > 0 or unmi))
        return o
    # --- one clock edge
    def edge(s, cen, bcen, pins, acc):
        A, B = s.c
        rv = None
        if acc is not None:
            g, r, rd, wd = acc
            if rd and g < 3: rv = s.read(g, r, pins)
            pre_t = [list(A.t), list(B.t)]
        for c in s.c: c.ev = 0
        c1 = False; rise = dict(cnta=0, cntb=0); fall = dict(flaga=0, flagb=0, restr=0); t16 = False
        if bcen:
            new = dict(cnta=pins['cnta'], spa=pins['spa'], cntb=pins['cntb'], spb=pins['spb'], flaga=pins['flaga'], flagb=pins['flagb'],
                       rxd=pins['rxd'], prc2=pins['pc2'], prc57=pins['prc57'], restr=pins['restr'])
            for k in ('cnta', 'cntb'): rise[k] = int(s.smp[k] == 0 and new[k] == 1)
            for k in ('flaga', 'flagb', 'restr'): fall[k] = int(s.smp[k] == 1 and new[k] == 0)
            s.smp = new
            c1 = s.c1div == C1_DIV - 1; s.c1div = (s.c1div + 1) % C1_DIV
            if s.ucnt == 0: t16 = True; s.ucnt = (s.brhi << 8) | s.brlo
            else: s.ucnt -= 1
            if s.rt > 0: s.rt -= 1
            elif fall['restr']: s.rt = RT
        fsm = s.fs & 0x80
        for gi, c in enumerate(s.c):
            cname = 'cnta' if gi == 0 else 'cntb'
            crise = rise[cname] if not (gi == 0 and fsm) else 0
            chigh = s.smp[cname]
            if c1:
                mod = TOD50 if c.cr[0] & 0x80 else TOD60
                c.tdiv += 1
                tenth = c.tdiv >= mod
                if tenth: c.tdiv = 0
                c.pul = [0, 0]
            else: tenth = False
            ufl = [False, False]
            for i in (0, 1):
                cr = c.cr[i]
                if i == 0: src = (crise if cr & 0x20 else c1)
                else:
                    m = (cr >> 5) & 3
                    src = c1 if m == 0 else crise if m == 1 else ufl[0] if m == 2 else (ufl[0] and chigh)
                if (cr & 1) and src:
                    if MUT and c.cnt[i] > 0: c.cnt[i] -= 1              # negative control: period = latch
                    if c.cnt[i] == 0:
                        ufl[i] = True; c.cnt[i] = c.lat[i]; c.icr |= 1 << i; c.ev |= 1 << i
                        if cr & 8: c.cr[i] &= ~1
                        c.tog[i] ^= 1; c.pul[i] = 1             # toggle flip-flop always updated; the output selects
                    elif not MUT: c.cnt[i] -= 1
            # SDR
            spname = 'spa' if gi == 0 else 'spb'
            if c.cr[0] & 0x40:
                if ufl[0]:
                    if not c.act and c.pend:
                        c.sh = c.sdr; c.pend = 0; c.act = 1; c.k = 1; c.cntl = 0; c.spo = (c.sh >> 7) & 1
                    elif c.act:
                        c.k += 1
                        if c.k % 2: c.cntl = 0; c.spo = (c.sh >> (7 - (c.k - 1) // 2)) & 1
                        else: c.cntl = 1
                        if c.k == 16: c.icr |= 8; c.ev |= 8; c.act = 0
            else:
                if crise:
                    c.insh = ((c.insh << 1) | s.smp[spname]) & 255; c.inc += 1
                    if c.inc == 8: c.sdr = c.insh; c.icr |= 8; c.ev |= 8; c.inc = 0
            fl = fall['flaga' if gi == 0 else 'flagb'] if not (gi == 0 and fsm) else 0
            if fl: c.icr |= 0x10; c.ev |= 0x10
            if tenth and c.run: c.inc_tod(); c.alarm()
        s.uev = [0, 0, 0, 0]                                    # RFULL, OVR, PRTY, FRME events of this edge
        if t16: s.uart_tick(s.smp['rxd'])
        if cen: s.pcs = ((s.pcs << 1) | int(acc is not None and acc[0] == 1 and acc[1] == 1)) & 0xF
        # CPU access
        if acc is not None:
            g, r, rd, wd = acc
            if g < 2:
                c = s.c[g]
                if rd:
                    if r == 13: c.icr = c.ev
                    if r == 11 and not c.latched: c.latched = 1; c.lt = list(pre_t[g])
                    if r == 8 and c.latched: c.latched = 0
                else:
                    if r == 0: c.pr[0] = wd & (0x3F if g == 1 else 0xFF)
                    elif r == 1: c.pr[1] = wd
                    elif r in (2, 3): c.ddr[r - 2] = wd
                    elif r in (4, 5, 6, 7):
                        i = (r - 4) >> 1
                        if r & 1: c.lat[i] = (c.lat[i] & 0xFF) | (wd << 8)
                        else: c.lat[i] = (c.lat[i] & 0xFF00) | wd
                        if (r & 1) and not (c.cr[i] & 1): c.cnt[i] = c.lat[i]
                    elif r in (8, 9, 10, 11):
                        msk = (0x0F, 0x7F, 0x7F, 0x9F)[r - 8]
                        if c.cr[1] & 0x80: c.al[r - 8] = wd & msk
                        else:
                            c.t[r - 8] = wd & msk
                            if r == 11: c.run = 0
                            if r == 8: c.run = 1
                            c.alarm()
                    elif r == 12:
                        c.sdr = wd
                        if c.cr[0] & 0x40: c.pend = 1
                    elif r == 13:
                        if wd & 0x80: c.mask |= wd & 0x1F
                        else: c.mask &= ~wd & 0x1F
                    elif r in (14, 15):
                        i = r - 14; old = c.cr[i]
                        if (wd & 1) and not (old & 1): c.tog[i] = 1
                        if wd & 0x10: c.cnt[i] = c.lat[i]
                        c.cr[i] = wd & 0xEF
                        if i == 0 and ((old ^ wd) & 0x40): c.k = 0; c.act = 0; c.inc = 0; c.cntl = 1
            elif g == 2:
                if rd:                                          # like ICR: only the events of this edge remain
                    if r == 0: s.rfull, s.ovr, s.prty, s.frme = s.uev
                else:
                    if r == 0: s.txdata = wd; s.dfull = 1; s.endt = 0
                    elif r == 1:
                        s.endt = (wd >> 5) & 1; ni = (wd >> 4) & 1
                        if ni: s.idlecnt = 0                    # every write with IDLE = 1 restarts the count
                        s.idle = ni
                    elif r == 2: s.urcr = wd
                    elif r == 3: s.brlo = wd
                    elif r == 4: s.brhi = wd
                    elif r == 5: s.urien = wd & 0xF0
                    elif r == 7: s.pre = wd & 3
                    elif r == 8: s.ddre = wd & 3
                    elif r == 9: s.fs = wd & 0xC0
        return rv

# ------------------------------------------------------------------ comparison with the trace
NAMES = ['pa_out', 'pa_dir', 'pb_out', 'pb_dir', 'pd_out', 'pd_dir', 'pe_out', 'pe_dir', 'pc2_out', 'pc2_dir', 'prc3_drv', 'prc46_drv',
         'prc57_drv', 'pc_n', 'cnta_out', 'cnta_oe', 'spa_out', 'spa_oe', 'cntb_out', 'cntb_oe', 'spb_out', 'spb_oe', 'flaga_out',
         'flaga_oe', 'fs_dmode', 'fs_dir', 'txd', 'irq_drv_n', 'nmi_drv_n']
def unpack(r):
    b = r
    ins = dict(cen=b[0] & 1, bcen=(b[0] >> 1) & 1, restr=(b[0] >> 2) & 1, pc2=(b[0] >> 3) & 1, prc46=(b[0] >> 4) & 1, prc57=(b[0] >> 5) & 1,
               rxd=(b[0] >> 6) & 1, ireg=(b[0] >> 7) & 1, cnta=b[1] & 1, spa=(b[1] >> 1) & 1, cntb=(b[1] >> 2) & 1, spb=(b[1] >> 3) & 1,
               flaga=(b[1] >> 4) & 1, flagb=(b[1] >> 5) & 1, pe=(b[1] >> 6) & 3, pa=b[2], pb=b[3], pd=b[4])
    addr = b[5] | b[6] << 8; ah = b[7] & 15; rw = (b[7] >> 4) & 1; mapn = (b[7] >> 6) & 1; dout = b[8]
    o = dict(pa_out=b[9], pa_dir=b[10], pb_out=b[11], pb_dir=b[12], pd_out=b[13], pd_dir=b[14], pe_out=b[15] & 3, pe_dir=(b[15] >> 2) & 3,
             pc2_out=(b[15] >> 4) & 1, pc2_dir=(b[15] >> 5) & 1, prc3_drv=(b[15] >> 6) & 1, prc46_drv=(b[15] >> 7) & 1,
             prc57_drv=b[16] & 1, pc_n=(b[16] >> 1) & 1, cnta_out=(b[16] >> 2) & 1, cnta_oe=(b[16] >> 3) & 1, spa_out=(b[16] >> 4) & 1,
             spa_oe=(b[16] >> 5) & 1, cntb_out=(b[16] >> 6) & 1, cntb_oe=(b[16] >> 7) & 1, spb_out=b[17] & 1, spb_oe=(b[17] >> 1) & 1,
             flaga_out=(b[17] >> 2) & 1, flaga_oe=(b[17] >> 3) & 1, fs_dmode=(b[17] >> 4) & 1, fs_dir=(b[17] >> 5) & 1,
             txd=(b[17] >> 6) & 1, irq_drv_n=(b[17] >> 7) & 1, nmi_drv_n=b[18] & 1)
    return ins, addr, ah, rw, mapn, dout, o

def chk(progfn, fn):
    P = open(progfn, 'rb').read(); nt = struct.unpack_from('<I', P, 0)[0]
    L = open(fn, 'rb').read(); o = 0; bad = 0; tot = 0; reads_tot = 0; stats = dict(ufl=0, tenth=0, rxok=0, tx=0, sdr=0)
    for t in range(nt):
        mem = P[4 + t * 65541 + 5: 4 + (t + 1) * 65541]
        nc = struct.unpack_from('<I', L, o)[0]; o += 4
        m = M(mem); expreads = []; gotreads = []; first = None
        for k in range(nc):
            rec = L[o + REC * k: o + REC * (k + 1)]
            ins, addr, ah, rw, mapn, dout, got = unpack(rec)
            exp = m.outputs()
            for nm in NAMES:
                e = exp[nm]
                if e is None: continue
                if got[nm] != e:
                    if first is None: first = 'clock %d: %s RTL %s model %s' % (k, nm, got[nm], e)
            g = (addr >> 8) & 3
            io_n = 0 if (mapn and ah == 0 and (addr & 0xFC00) == 0xD000) else 1
            eireg = int(io_n == 0 and mapn == 1 and g != 3)
            if ins['ireg'] != eireg and first is None: first = 'clock %d: ireg RTL %d expected %d (address %04X)' % (k, ins['ireg'], eireg, addr)
            acc = None
            if ins['cen'] and ins['ireg']: acc = (g, addr & 15, rw, dout)
            if ins['cen'] and rw and io_n == 0 and g == 3: expreads.append(mem[addr])          # 3XX: data_in
            rv = m.edge(ins['cen'], ins['bcen'], ins, acc)
            if rv is not None: expreads.append(rv)
            if ins['cen'] and not rw and not ins['ireg'] and 0x1000 <= addr < 0x2000: gotreads.append(dout)
            if first is not None: break
        o += REC * nc; tot += 1
        n = min(len(expreads), len(gotreads)); reads_tot += n
        if first is None:
            j = next((i for i in range(n) if expreads[i] != gotreads[i]), None)
            if j is not None: first = 'read #%d: RTL %02X model %02X' % (j, gotreads[j], expreads[j])
        if first is not None:
            bad += 1
            if bad <= 6: print('case %d: %s' % (t, first))
    print('cases', tot, 'reads compared', reads_tot, 'mismatching cases', bad, 'FAIL' if bad else 'PASS')

if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'gen' and len(sys.argv) == 5: gen(sys.argv[2], int(sys.argv[3]), int(sys.argv[4]))
    elif cmd == 'chk' and len(sys.argv) == 4: chk(sys.argv[2], sys.argv[3])
    else: sys.exit('usage: gate4510.py gen OUT N SEED | chk PROG TRACE   (environment MUT=1: altered model)')
