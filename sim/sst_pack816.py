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

"""SingleStepTests 65816 (JSON, local files) -> compact binary for the core testbench.
   Usage:  python sst_pack816.py DIR OUT NT
     DIR   folder with the test files DIR/%02x.n.json (native mode) and DIR/%02x.e.json (emulation mode), opcode in
           lower-case hex; a missing file is skipped and counted.
     OUT   output file.
     NT    cases kept per file (the first NT).
   File order: opcode 00..FF, for each opcode native then emulation.
   Record (little endian): u32 length; u8 opcode, u8 emu (1 = emulation file); initial and final state (u16 pc, u16 s,
   u8 p, u16 a, u16 x, u16 y, u8 dbr, u16 d, u8 pbr, u8 e, u16 n_ram, n_ram x (u24 address, u8 value)); u16 n_cycles,
   per cycle u24 address (FFFFFF = no address: WAI/STP stopped), u16 data (FFFF = no data), u8 pins.
   Pins: 8-character string; bit i = 1 if character i is not '-', except bit 3 = 1 only if it is 'r'."""
import json, os, struct, sys

def st(s):
    b = struct.pack('<HHBHHHBHBB', s['pc'], s['s'], s['p'], s['a'], s['x'], s['y'], s['dbr'], s['d'], s['pbr'], s['e'])
    b += struct.pack('<H', len(s['ram'])) + b''.join(struct.pack('<I', a)[:3] + bytes([v]) for a, v in s['ram'])
    return b

def pins(p):
    v = 0
    for i, c in enumerate(p[:8]):
        if i == 3: v |= (1 << 3) if c == 'r' else 0
        elif c != '-': v |= 1 << i
    return v

def pack_file(op, m, cases, nt):
    out = bytearray(); n = 0
    for t in cases[:nt]:
        b = bytes([op, 1 if m == 'e' else 0]) + st(t['initial']) + st(t['final'])
        cy = t['cycles']; b += struct.pack('<H', len(cy))
        for a, v, p in cy: b += struct.pack('<I', 0xFFFFFF if a is None else a)[:3] + struct.pack('<HB', 0xFFFF if v is None else v, pins(p))
        out += struct.pack('<I', len(b)) + b; n += 1
    return bytes(out), n

def main():
    if len(sys.argv) != 4: sys.exit('usage: sst_pack816.py DIR OUT NT')
    src, out, nt = sys.argv[1], sys.argv[2], int(sys.argv[3])
    jobs = [(op, m) for op in range(256) for m in ('n', 'e')]
    n = nfile = 0; miss = []
    with open(out, 'wb') as f:
        for op, m in jobs:
            fn = os.path.join(src, '%02x.%s.json' % (op, m))
            if not os.path.isfile(fn) or os.path.getsize(fn) == 0: miss.append('%02x.%s' % (op, m)); continue   # empty file = no tests
            with open(fn, 'rb') as fp: cases = json.load(fp)
            b, k = pack_file(op, m, cases, nt)
            f.write(b); n += k; nfile += 1
    print('files', nfile, 'cases', n, 'bytes', os.path.getsize(out), 'missing', len(miss), ' '.join(miss[:5]))

if __name__ == '__main__':
    main()
