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

"""Gate of the opcode-transform option (OPC_XF). Rule: docs/06-integration.md §9.1.
   par R                    -> "PERM COND AMASK": parameters for the RTL and for the testbench in enc mode.
   gen R OUT N CYCLES SEED  -> OUT: N cases of random memory (no jam opcodes), random vectors (half of the handlers at
                               addresses with A2 = A8 = 1), random IRQ/NMI/RDY events, CYCLES cycles each.
   cov R PLAIN              -> from the reference trace PLAIN: fetches, transformed fetches and how many of them follow
                               a JSR, follow an interrupt, or have RDY low in the fetch (coverage only, decides nothing).
   cmp R TRACE_A TRACE_B    -> compares two traces (TRACE_A = reference) on all cycles: address, read/write, SYNC,
                               written data.
   The transform of the fetched opcodes is applied on the bus by the testbench (enc mode).
   Rules: A = PERM {6,5,3,4,2,7,1,0}, COND 1, AMASK 0104; B = PERM {7,5,6,4,3,2,1,0}, COND 0."""
import sys, struct, random
RULES = {'A': ([6, 5, 3, 4, 2, 7, 1, 0], 1, 0x0104), 'B': ([7, 5, 6, 4, 3, 2, 1, 0], 0, 0)}
JAM = {0x02, 0x12, 0x22, 0x32, 0x42, 0x52, 0x62, 0x72, 0x92, 0xB2, 0xD2, 0xF2}
NOJAM = bytes(0xEA if x in JAM else x for x in range(256))       # jam opcodes become NOP
def perm_fns(perm):                               # perm[i], i = 0..7 for output bits 7..0 -> input bit
    src = {7 - i: perm[i] for i in range(8)}
    P = [sum(((x >> src[k]) & 1) << k for k in range(8)) for x in range(256)]
    Pi = [0] * 256
    for x in range(256): Pi[P[x]] = x
    return P, Pi
def params(r):
    perm, cond, am = RULES[r]; v = 0
    for i, b in enumerate(perm): v |= b << (3 * (7 - i))
    return v, cond, am

def gen(r, outfn, n, ncyc, seed):
    rnd = random.Random(seed); out = bytearray(struct.pack('<I', n))
    for k in range(n):
        mem = bytearray(rnd.randbytes(65536).translate(NOJAM))
        for vec in (0xFFFA, 0xFFFC, 0xFFFE):
            a = rnd.randrange(0x0200, 0xFF00)
            if rnd.randrange(2): a |= 0x0104
            mem[vec] = a & 255; mem[vec + 1] = a >> 8
        ev = []
        c = rnd.randrange(50, 400)
        while c < ncyc:
            w = rnd.randrange(1, 30); ev += [(c, 0, 0), (c + w, 0, 1)]; c += w + rnd.randrange(30, 600)
        c = rnd.randrange(50, 600)
        while c < ncyc:
            w = rnd.randrange(2, 20); ev += [(c, 1, 0), (c + w, 1, 1)]; c += w + rnd.randrange(100, 900)
        c = rnd.randrange(10, 100)
        while c < ncyc:
            w = rnd.randrange(1, 6); ev += [(c, 2, 0), (c + w, 2, 1)]; c += w + rnd.randrange(5, 120)
        ev = [e for e in ev if e[0] < ncyc]; ev.sort()
        out += struct.pack('<IH', ncyc, len(ev)) + b''.join(struct.pack('<IBB', *e) for e in ev) + mem
    with open(outfn, 'wb') as f: f.write(out)
    print('rule', r, 'cases', n, 'cycles', ncyc, '->', outfn)

def read_trace(fn):
    b = open(fn, 'rb').read(); o = 0; out = []
    while o < len(b):
        nc = struct.unpack_from('<I', b, o)[0]; o += 4
        out.append([(b[o + 4 * i] | b[o + 4 * i + 1] << 8, b[o + 4 * i + 2], b[o + 4 * i + 3]) for i in range(nc)]); o += 4 * nc
    return out

def cov(r, fn):
    perm, cond_on, am = RULES[r]; P, Pi = perm_fns(perm)
    st = dict(fetch=0, xf=0, xf_jsr=0, xf_int=0, xf_rdy=0, ints=0)
    for tr in read_trace(fn):
        F = 0; prev = None; ints = False; stall = False
        comp = [i for i, (a, fl, d) in enumerate(tr) if not (fl & 1) or (fl & 4)]
        nxt = {comp[j]: comp[j + 1] for j in range(len(comp) - 1)}
        for i, (a, fl, d) in enumerate(tr):
            rd, sy, ry = fl & 1, fl & 2, fl & 4
            if not rd: F = 1; continue
            if not sy: continue
            if not ry: stall = True; continue
            j = nxt.get(i)
            if j is not None and (tr[j][1] & 1) and not (tr[j][1] & 2) and tr[j][0] == a:
                F = 0; ints = True; st['ints'] += 1; stall = False; continue
            st['fetch'] += 1
            if ((not cond_on) or (F and (a & am) == am)) and Pi[d] != d:
                st['xf'] += 1; st['xf_jsr'] += prev == 0x20; st['xf_int'] += ints; st['xf_rdy'] += stall
            prev = d; ints = False; stall = False; F = 0
    print('fetches', st['fetch'], 'transformed', st['xf'], 'after JSR', st['xf_jsr'], 'after interrupt', st['xf_int'],
          'with RDY low in the fetch', st['xf_rdy'], 'interrupts', st['ints'])

def cmp(fa, fb):
    A, B = read_trace(fa), read_trace(fb); bad = 0; shown = 0; cyc = 0
    for k, (a, b) in enumerate(zip(A, B)):
        cyc += len(a)
        for i in range(len(a)):
            x, y = a[i], b[i]
            if x[0] != y[0] or (x[1] & 3) != (y[1] & 3) or (not (x[1] & 1) and x[2] != y[2]):
                bad += 1
                if shown < 5:
                    shown += 1; print('case %d cycle %d: ref %04X fl%d d%02X / other %04X fl%d d%02X' % (k, i, x[0], x[1], x[2], y[0], y[1], y[2]))
                break
    print('cases', len(A), 'cycles compared', cyc, 'mismatching cases', bad, 'FAIL' if bad else 'PASS')

if __name__ == '__main__':
    cmd = sys.argv[1] if len(sys.argv) > 1 else ''
    if cmd == 'gen' and len(sys.argv) == 7: gen(sys.argv[2], sys.argv[3], int(sys.argv[4]), int(sys.argv[5]), int(sys.argv[6]))
    elif cmd == 'par' and len(sys.argv) == 3: print('%d %d %d' % params(sys.argv[2]))
    elif cmd == 'cov' and len(sys.argv) == 4: cov(sys.argv[2], sys.argv[3])
    elif cmd == 'cmp' and len(sys.argv) == 5: cmp(sys.argv[3], sys.argv[4])
    else: sys.exit('usage: opcode_xf.py par R | gen R OUT N CYCLES SEED | cov R PLAIN | cmp R TRACE_A TRACE_B')
