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

"""Reference model of the 65CE02 and of the 4510 (CPU side), written from the documents: docs/05-65ce02-4510.md (facts,
   chosen bus behaviour, design choices; for the 4510 the MAP instruction, the mapper and the 20-bit translation) and
   docs/02-cmos.md (CMOS decimal mode). Executes ONE instruction cycle by cycle from a given state.
   Internal check: for every opcode, cycles and bytes equal the opcode table, except for the documented choices:
   ROW 3 bytes 7 cycles, CLI 2 cycles, and with MAP=1 `5C` = MAP 1 byte 4 cycles.
   Usage:  python model_ce02.py TSV OUT [MAP [N [SEED]]]
     TSV   opcode table (docs/data/65ce02_opcode.tsv: columns opcode, mnemonic, mode, bytes, cycles, source).
     OUT   output file.
     MAP   0 = 65CE02 (default), 1 = 4510 (MAP instruction, random mapper state).
     N     cases per opcode (default 300).   SEED  random seed (default 6502).
   Format v2 (little endian), per case: u32 length; u8 opcode; initial state; final state; u16 cycles, per cycle
   u24 physical address, u8 data, u8 flags (bit0 write, bit1 SYNC, bit2 MAP/, active low).
   State: u16 pc, u16 sp, u8 p, a, x, y, z, b; u16 low offset (OFF 19-8), u16 high offset, u8 blocks; u16 n;
   n x (u24 physical address, u8 value)  [initial: memory read; final: memory written]."""
import csv, random, struct, sys, collections
TAB0 = {}
TAB = {}

def load_table(tsv):
    TAB0.clear()
    for r in csv.DictReader(open(tsv, encoding='utf-8'), delimiter='\t'):
        TAB0[int(r['opcode'], 16)] = (r['mnemonic'], r['mode'], int(r['bytes']), int(r['cycles']))
    TAB0[0xEB] = ('ROW', 'ABS', 3, 7)                 # documented choice: 3 bytes, 7 cycles
    TAB0[0x58] = ('CLI', 'IMPL', 1, 2)                # documented choice: 2 cycles
    assert len(TAB0) == 256

N_, V_, E_, B_, D_, I_, Z_, C_ = 0x80, 0x40, 0x20, 0x10, 0x08, 0x04, 0x02, 0x01
READ = {'ORA', 'AND', 'EOR', 'ADC', 'SBC', 'CMP', 'LDA', 'LDX', 'LDY', 'LDZ', 'CPX', 'CPY', 'CPZ', 'BIT'}
STORE = {'STA', 'STX', 'STY', 'STZ'}
RMW = {'ASL', 'LSR', 'ROL', 'ROR', 'ASR', 'INC', 'DEC', 'TSB', 'TRB'} | {'RMB%d' % i for i in range(8)} | {'SMB%d' % i for i in range(8)}
BR = {'BPL': (N_, 0), 'BMI': (N_, 1), 'BVC': (V_, 0), 'BVS': (V_, 1), 'BCC': (C_, 0), 'BCS': (C_, 1), 'BNE': (Z_, 0), 'BEQ': (Z_, 1), 'BRU': None}
def sx8(v): return v - 256 if v & 0x80 else v
def sx16(v): return v - 65536 if v & 0x8000 else v
def translate(ad, lo, hi, blk):
    """Mapper: block = A15-A13; if mapped, out[19:8] = (A15..A8 + OFF) mod 2^12 and MAP/ = 0."""
    n = (ad >> 13) & 7
    if not (blk >> n) & 1: return ad & 0xFFFF, 1
    off = lo if n < 4 else hi
    return ((((ad >> 8) & 0xFF) + off) & 0xFFF) << 8 | (ad & 0xFF), 0

class CPU:
    def __init__(s, rnd, pc, sp, p, a, x, y, z, b, lo=0, hi=0, blk=0):
        s.rnd, s.pc, s.sp, s.p, s.a, s.x, s.y, s.z, s.b = rnd, pc, sp, p, a, x, y, z, b
        s.lo, s.hi, s.blk, s.inh = lo, hi, blk, 0
        s.mem, s.init, s.wrt, s.cyc = {}, {}, set(), []
    def E(s): return s.p & E_
    def phys(s, ad): return translate(ad & 0xFFFF, s.lo, s.hi, s.blk)
    def rd(s, ad, sync=0):
        pa, mn = s.phys(ad)
        if pa not in s.mem: v = s.rnd.randrange(256); s.mem[pa] = v; s.init[pa] = v
        v = s.mem[pa]; s.cyc.append((pa, v, 0, sync, mn)); return v
    def wr(s, ad, v):
        pa, mn = s.phys(ad); v &= 0xFF
        s.mem[pa] = v; s.wrt.add(pa); s.cyc.append((pa, v, 1, 0, mn))
    def fetch(s): v = s.rd(s.pc); s.pc = (s.pc + 1) & 0xFFFF; return v
    def dead(s): s.rd(s.pc)
    def spadd(s, k):
        if s.E(): s.sp = (s.sp & 0xFF00) | ((s.sp + k) & 0xFF)
        else: s.sp = (s.sp + k) & 0xFFFF
    def push(s, v): s.wr(s.sp, v); s.spadd(-1)
    def pull(s): s.spadd(1); return s.rd(s.sp)
    def bp(s, n): return (s.b << 8) | (n & 0xFF)
    def nz(s, v): v &= 0xFF; s.p = (s.p & ~(N_ | Z_)) | (v & N_) | (Z_ if v == 0 else 0); return v
    def nz16(s, w): w &= 0xFFFF; s.p = (s.p & ~(N_ | Z_)) | (N_ if w & 0x8000 else 0) | (Z_ if w == 0 else 0); return w
    def setc(s, c): s.p = (s.p & ~C_) | (C_ if c else 0)
    def setv(s, v): s.p = (s.p & ~V_) | (V_ if v else 0)
    def adc(s, m):
        a, c = s.a, s.p & 1
        if s.p & D_:
            L = (a & 0x0F) + (m & 0x0F) + c
            if L >= 10: L = ((L + 6) & 0x0F) + 0x10
            T = (a & 0xF0) + (m & 0xF0) + L
            s.setv((~(a ^ m) & (a ^ T)) & 0x80)
            if T >= 0xA0: T += 0x60
            s.setc(T >= 0x100); s.a = s.nz(T)
        else:
            t = a + m + c; s.setv((~(a ^ m) & (a ^ t)) & 0x80); s.setc(t > 0xFF); s.a = s.nz(t)
    def sbc(s, m):
        a, c = s.a, s.p & 1
        t = a - m - (1 - c); r = t & 0xFF
        s.setv(((a ^ m) & (a ^ r)) & 0x80); s.setc(t >= 0)
        if s.p & D_:
            if t < 0: t -= 0x60
            if (a & 0x0F) - (m & 0x0F) - (1 - c) < 0: t -= 6
        s.a = s.nz(t)
    def cmp(s, r, m): s.setc(r >= m); s.nz(r - m)
    def readop(s, mn, m):
        if mn == 'ORA': s.a = s.nz(s.a | m)
        elif mn == 'AND': s.a = s.nz(s.a & m)
        elif mn == 'EOR': s.a = s.nz(s.a ^ m)
        elif mn == 'ADC': s.adc(m)
        elif mn == 'SBC': s.sbc(m)
        elif mn == 'CMP': s.cmp(s.a, m)
        elif mn == 'CPX': s.cmp(s.x, m)
        elif mn == 'CPY': s.cmp(s.y, m)
        elif mn == 'CPZ': s.cmp(s.z, m)
        elif mn == 'LDA': s.a = s.nz(m)
        elif mn == 'LDX': s.x = s.nz(m)
        elif mn == 'LDY': s.y = s.nz(m)
        elif mn == 'LDZ': s.z = s.nz(m)
        elif mn == 'BIT': s.p = (s.p & ~(N_ | V_ | Z_)) | (m & (N_ | V_)) | (Z_ if (s.a & m) == 0 else 0)
        else: raise ValueError(mn)
    def storev(s, mn): return {'STA': s.a, 'STX': s.x, 'STY': s.y, 'STZ': s.z}[mn]
    def rmwop(s, mn, m):
        c = s.p & 1
        if mn == 'ASL': s.setc(m & 0x80); return s.nz(m << 1)
        if mn == 'LSR': s.setc(m & 1); return s.nz(m >> 1)
        if mn == 'ROL': s.setc(m & 0x80); return s.nz((m << 1) | c)
        if mn == 'ROR': s.setc(m & 1); return s.nz((m >> 1) | (c << 7))
        if mn == 'ASR': s.setc(m & 1); return s.nz((m >> 1) | (m & 0x80))
        if mn == 'INC': return s.nz(m + 1)
        if mn == 'DEC': return s.nz(m - 1)
        if mn == 'TSB': s.p = (s.p & ~Z_) | (Z_ if (s.a & m) == 0 else 0); return m | s.a
        if mn == 'TRB': s.p = (s.p & ~Z_) | (Z_ if (s.a & m) == 0 else 0); return m & ~s.a & 0xFF
        if mn.startswith('RMB'): return m & ~(1 << int(mn[3])) & 0xFF
        if mn.startswith('SMB'): return m | (1 << int(mn[3]))
        raise ValueError(mn)
    def memop(s, mn, ea):
        if mn in READ:
            m = s.rd(ea); s.readop(mn, m)
            if mn == 'BIT': s.dead()
        elif mn in STORE: s.wr(ea, s.storev(mn))
        elif mn in RMW: m = s.rd(ea); s.wr(ea, s.rmwop(mn, m))
        else: raise ValueError(mn)
    def step(s):
        i0 = s.pc
        op = s.rd(s.pc, 1); s.pc = (s.pc + 1) & 0xFFFF
        mn, md, nb, nc = TAB[op]
        flow = False
        if md in ('IMPL', 'ACC'):
            if mn == 'BRK':
                s.fetch(); s.push(s.pc >> 8); s.push(s.pc & 0xFF); s.push(s.p | B_)
                s.p = (s.p | I_) & ~D_; lo = s.rd(0xFFFE); hi = s.rd(0xFFFF); s.pc = hi << 8 | lo; flow = True
            elif mn == 'RTI':
                s.dead(); v = s.pull(); lo = s.pull(); hi = s.pull()
                s.p = (v & ~(E_ | B_)) | (s.p & (E_ | B_)); s.pc = hi << 8 | lo; flow = True
            elif mn == 'RTS':
                lo = s.pull(); hi = s.pull(); s.pc = hi << 8 | lo; s.dead(); s.pc = (s.pc + 1) & 0xFFFF; flow = True
            elif mn in ('PHA', 'PHX', 'PHY', 'PHZ', 'PHP'):
                s.dead(); s.push({'PHA': s.a, 'PHX': s.x, 'PHY': s.y, 'PHZ': s.z, 'PHP': s.p | B_}[mn])
            elif mn in ('PLA', 'PLX', 'PLY', 'PLZ', 'PLP'):
                s.dead(); v = s.pull()
                if mn == 'PLA': s.a = s.nz(v)
                elif mn == 'PLX': s.x = s.nz(v)
                elif mn == 'PLY': s.y = s.nz(v)
                elif mn == 'PLZ': s.z = s.nz(v)
                else: s.p = (v & ~(E_ | B_)) | (s.p & (E_ | B_))
            elif mn == 'AUG': s.fetch(); s.fetch(); s.fetch()
            elif mn == 'MAP':                              # opcode, three dead cycles, then the mapper registers
                s.dead(); s.dead(); s.dead()
                s.lo = ((s.x & 0x0F) << 8) | s.a; s.hi = ((s.z & 0x0F) << 8) | s.y
                s.blk = (s.x >> 4) | ((s.z >> 4) << 4); s.inh = 1
            else:
                if nc == 2: s.dead()
                if md == 'ACC': s.a = s.rmwop(mn, s.a) if mn != 'NEG' else s.nz(-s.a)
                elif mn == 'TAX': s.x = s.nz(s.a)
                elif mn == 'TAY': s.y = s.nz(s.a)
                elif mn == 'TXA': s.a = s.nz(s.x)
                elif mn == 'TYA': s.a = s.nz(s.y)
                elif mn == 'TSX': s.x = s.nz(s.sp & 0xFF)
                elif mn == 'TXS': s.sp = (s.sp & 0xFF00) | s.x
                elif mn == 'TSY': s.y = s.nz(s.sp >> 8)
                elif mn == 'TYS': s.sp = (s.y << 8) | (s.sp & 0xFF)
                elif mn == 'TAZ': s.z = s.nz(s.a)
                elif mn == 'TZA': s.a = s.nz(s.z)
                elif mn == 'TAB': s.b = s.a
                elif mn == 'TBA': s.a = s.nz(s.b)
                elif mn == 'INX': s.x = s.nz(s.x + 1)
                elif mn == 'INY': s.y = s.nz(s.y + 1)
                elif mn == 'INZ': s.z = s.nz(s.z + 1)
                elif mn == 'DEX': s.x = s.nz(s.x - 1)
                elif mn == 'DEY': s.y = s.nz(s.y - 1)
                elif mn == 'DEZ': s.z = s.nz(s.z - 1)
                elif mn in ('CLC', 'SEC', 'CLI', 'SEI', 'CLD', 'SED', 'CLV', 'CLE', 'SEE'):
                    f = {'C': C_, 'I': I_, 'D': D_, 'V': V_, 'E': E_}[mn[2]]
                    s.p = (s.p | f) if mn[:2] == 'SE' else (s.p & ~f)
                elif mn == 'NEG': s.a = s.nz(-s.a)
                elif mn == 'ASR': s.a = s.rmwop('ASR', s.a)
                elif mn == 'NOP': s.inh = 0
                else: raise ValueError((hex(op), mn, md))
        elif md == 'IMM':
            if mn == 'RTN':
                n = s.fetch(); lo = s.pull(); hi = s.pull(); s.pc = hi << 8 | lo
                s.dead(); s.dead(); s.dead(); s.spadd(n); s.pc = (s.pc + 1) & 0xFFFF; flow = True
            else: s.readop(mn, s.fetch())
        elif md in ('BP', 'BP,X', 'BP,Y'):
            b1 = s.fetch()
            ea = s.bp(b1 + (s.x if md == 'BP,X' else s.y if md == 'BP,Y' else 0))
            if mn in ('INW', 'DEW'):
                lo = s.rd(s.bp(b1)); hi = s.rd(s.bp(b1 + 1))
                w = s.nz16((hi << 8 | lo) + (1 if mn == 'INW' else -1))
                s.wr(s.bp(b1), w & 0xFF); s.wr(s.bp(b1 + 1), w >> 8)
            else: s.memop(mn, ea)
        elif md == 'BPREL':
            b1 = s.fetch(); m = s.rd(s.bp(b1)); b2 = s.fetch(); bit = (m >> int(mn[3])) & 1
            if (mn[:3] == 'BBS') == bool(bit): s.pc = (s.pc + sx8(b2)) & 0xFFFF
            flow = True
        elif md in ('ABS', 'ABS,X', 'ABS,Y'):
            if mn == 'JSR':
                b1 = s.fetch(); s.push(s.pc >> 8); s.push(s.pc & 0xFF); b2 = s.fetch(); s.pc = b2 << 8 | b1; flow = True
            else:
                b1 = s.fetch(); b2 = s.fetch(); base = b2 << 8 | b1
                ea = (base + (s.x if md == 'ABS,X' else s.y if md == 'ABS,Y' else 0)) & 0xFFFF
                if mn == 'JMP': s.pc = ea; flow = True
                elif mn in ('ASW', 'ROW'):
                    lo = s.rd(ea); hi = s.rd(ea + 1); w = hi << 8 | lo; c = s.p & 1
                    s.setc(w & 0x8000); w = s.nz16((w << 1) | (c if mn == 'ROW' else 0))
                    s.wr(ea, w & 0xFF); s.wr(ea + 1, w >> 8)
                else: s.memop(mn, ea)
        elif md == '(BP,X)':
            b1 = s.fetch(); lo = s.rd(s.bp(b1 + s.x)); hi = s.rd(s.bp(b1 + s.x + 1)); s.memop(mn, hi << 8 | lo)
        elif md in ('(BP),Y', '(BP),Z'):
            b1 = s.fetch(); lo = s.rd(s.bp(b1)); hi = s.rd(s.bp(b1 + 1))
            s.memop(mn, ((hi << 8 | lo) + (s.y if md == '(BP),Y' else s.z)) & 0xFFFF)
        elif md == '(D,SP),Y':
            b1 = s.fetch()
            if s.E(): a1 = (s.sp & 0xFF00) | ((s.sp + b1) & 0xFF); a2 = (s.sp & 0xFF00) | ((s.sp + b1 + 1) & 0xFF)
            else: a1 = (s.sp + b1) & 0xFFFF; a2 = (s.sp + b1 + 1) & 0xFFFF
            lo = s.rd(a1); hi = s.rd(a2); s.dead(); s.memop(mn, ((hi << 8 | lo) + s.y) & 0xFFFF)
        elif md == 'REL':
            b1 = s.fetch(); c = BR[mn]
            if c is None or bool(s.p & c[0]) == bool(c[1]): s.pc = (s.pc + sx8(b1)) & 0xFFFF
            flow = True
        elif md == 'WREL':
            if mn == 'BSR':
                b1 = s.fetch(); ret = s.pc; s.push(ret >> 8); s.push(ret & 0xFF); b2 = s.fetch()
                s.pc = (ret + sx16(b2 << 8 | b1)) & 0xFFFF
            else:
                b1 = s.fetch(); b2 = s.fetch(); c = BR[mn]
                if c is None or bool(s.p & c[0]) == bool(c[1]): s.pc = (i0 + 2 + sx16(b2 << 8 | b1)) & 0xFFFF
            flow = True
        elif md in ('(ABS)', '(ABS,X)'):
            b1 = s.fetch(); b2 = s.fetch(); ptr = ((b2 << 8 | b1) + (s.x if md == '(ABS,X)' else 0)) & 0xFFFF
            if mn == 'JSR': ret = (s.pc - 1) & 0xFFFF; s.push(ret >> 8); s.push(ret & 0xFF)
            lo = s.rd(ptr); hi = s.rd(ptr + 1); s.pc = hi << 8 | lo; flow = True
        elif md == 'IMMW':
            b1 = s.fetch(); b2 = s.fetch(); s.push(b2); s.push(b1)
        elif md == 'ABSW':
            b1 = s.fetch(); b2 = s.fetch(); ea = b2 << 8 | b1; lo = s.rd(ea); hi = s.rd(ea + 1); s.push(hi); s.push(lo)
        else: raise ValueError((hex(op), mn, md))
        assert len(s.cyc) == nc, ('cycles', hex(op), mn, md, len(s.cyc), nc)
        if not flow: assert ((s.pc - i0) & 0xFFFF) == nb, ('bytes', hex(op), mn, md, (s.pc - i0) & 0xFFFF, nb)
        return op, flow

def rand_state(rnd, mapmode):
    e = rnd.randrange(2)
    p = (rnd.randrange(256) & ~(E_ | B_)) | (E_ if e else 0) | B_
    st = dict(pc=rnd.randrange(65536), sp=rnd.randrange(65536), p=p, a=rnd.randrange(256), x=rnd.randrange(256),
              y=rnd.randrange(256), z=rnd.randrange(256), b=rnd.randrange(256), lo=0, hi=0, blk=0)
    if mapmode: st.update(lo=rnd.randrange(4096), hi=rnd.randrange(4096), blk=rnd.randrange(256))
    return st

def pst(d, ram):
    b = struct.pack('<HHBBBBBBHHB', d['pc'], d['sp'], d['p'], d['a'], d['x'], d['y'], d['z'], d['b'], d['lo'], d['hi'], d['blk'])
    b += struct.pack('<H', len(ram)) + b''.join(struct.pack('<HBB', a & 0xFFFF, a >> 16, v) for a, v in sorted(ram.items()))
    return b

def run(outfn, mapmode, ntests, seed):
    TAB.clear(); TAB.update(TAB0)
    if mapmode: TAB[0x5C] = ('MAP', 'IMPL', 1, 4)
    rnd = random.Random(seed); out = bytearray(); cnt = collections.Counter()
    for op in range(256):
        for k in range(ntests):
            st = rand_state(rnd, mapmode)
            cpu = CPU(rnd, **st)
            pa, _ = cpu.phys(st['pc']); cpu.mem[pa] = op; cpu.init[pa] = op
            cpu.step()
            fin = dict(pc=cpu.pc, sp=cpu.sp, p=cpu.p, a=cpu.a, x=cpu.x, y=cpu.y, z=cpu.z, b=cpu.b, lo=cpu.lo, hi=cpu.hi, blk=cpu.blk)
            rec = bytes([op]) + pst(st, cpu.init) + pst(fin, {a: cpu.mem[a] for a in cpu.wrt})
            rec += struct.pack('<H', len(cpu.cyc)) + b''.join(struct.pack('<HBBB', a & 0xFFFF, a >> 16, v, w | (sy << 1) | (mn << 2))
                                                             for a, v, w, sy, mn in cpu.cyc)
            out += struct.pack('<I', len(rec)) + rec; cnt[op] += 1
    with open(outfn, 'wb') as f: f.write(out)
    return cnt

if __name__ == '__main__':
    if len(sys.argv) < 3: sys.exit('usage: model_ce02.py TSV OUT [MAP [N [SEED]]]')
    tsv, outfn = sys.argv[1], sys.argv[2]
    mapmode = int(sys.argv[3]) if len(sys.argv) > 3 else 0
    n = int(sys.argv[4]) if len(sys.argv) > 4 else 300
    seed = int(sys.argv[5]) if len(sys.argv) > 5 else 6502
    load_table(tsv)
    cnt = run(outfn, mapmode, n, seed)
    print('MAP', mapmode, 'opcodes', len(cnt), 'cases', sum(cnt.values()), '->', outfn)
