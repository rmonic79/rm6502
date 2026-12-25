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

"""SingleStepTests 65x02 (JSON, local files) -> compact binary for the core testbench.
   Usage:  python sst_pack.py DIR OUT NT [SKIP]
     DIR   folder with the test files DIR/00.json .. DIR/ff.json (opcode in lower-case hex); a missing or empty file is skipped
           and counted.
     OUT   output file.
     NT    cases kept per file (the first NT).
     SKIP  optional comma-separated hex list of opcodes to leave out, e.g. 02,12,22,32,42,52,62,72,92,B2,D2,F2 (the
           NMOS jam opcodes).
   Records in ascending opcode order, little endian: u16 length; u8 opcode; initial state (u16 pc, u8 s, a, x, y, p;
   u8 n, n x (u16 address, u8 value)); final state (same layout); u8 cycles, per cycle u16 address, u8 data,
   u8 direction (1 read, 0 write)."""
import json, os, struct, sys

def pack_case(op, t):
    i, e = t['initial'], t['final']; b = bytearray([op])
    b += struct.pack('<HBBBBB', i['pc'], i['s'], i['a'], i['x'], i['y'], i['p'])
    b += struct.pack('<B', len(i['ram'])) + b''.join(struct.pack('<HB', a, v) for a, v in i['ram'])
    b += struct.pack('<HBBBBB', e['pc'], e['s'], e['a'], e['x'], e['y'], e['p'])
    b += struct.pack('<B', len(e['ram'])) + b''.join(struct.pack('<HB', a, v) for a, v in e['ram'])
    b += struct.pack('<B', len(t['cycles'])) + b''.join(struct.pack('<HBB', a, v, 0 if w == 'write' else 1) for a, v, w in t['cycles'])
    return struct.pack('<H', len(b)) + b

def main():
    if len(sys.argv) not in (4, 5): sys.exit('usage: sst_pack.py DIR OUT NT [SKIP]')
    src, out, nt = sys.argv[1], sys.argv[2], int(sys.argv[3])
    skip = {int(x, 16) for x in sys.argv[4].split(',') if x.strip()} if len(sys.argv) > 4 else set()
    n = nfile = 0; miss = []
    with open(out, 'wb') as f:
        for op in range(256):
            if op in skip: continue
            fn = os.path.join(src, '%02x.json' % op)
            if not os.path.isfile(fn) or os.path.getsize(fn) == 0: miss.append(op); continue   # empty file = no tests
            with open(fn, 'rb') as fp: cases = json.load(fp)
            for t in cases[:nt]: f.write(pack_case(op, t)); n += 1
            nfile += 1
    print('opcodes', nfile, 'cases', n, 'bytes', os.path.getsize(out), 'skipped', len(skip), 'missing', len(miss),
          ' '.join('%02X' % op for op in miss[:5]))

if __name__ == '__main__':
    main()
