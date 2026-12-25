#!/bin/sh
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

# Gate: SingleStepTests 65x02 (MIT, downloaded by get_sst.sh) on four builds of rm6502: NMOS (6502/v1, 2000
# cases per opcode, JAM opcodes excluded), 2A03 (DECIMAL = 0, nes6502/v1: the 32 opcodes whose result depends on
# the decimal mode, odd columns of rows 6, 7, E, F, 3000 cases each; the others are the NMOS ones),
# WDC 65C02 (wdc65c02/v1, 2000 per opcode; 5C skipped) and Rockwell 65C02 (rockwell65c02/v1, 2000 per opcode;
# CB, DB, 5C skipped). Every cycle of every case is compared (tb_ss.cpp). Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
S=$SST_DIR/SingleStepTests-65x02
[ -d "$S/6502/v1" ] || { echo "MISSING: SingleStepTests 65x02 vectors in $S (sh get_sst.sh)"; exit 2; }
P=$WORK/packs; mkdir -p "$P"
JAM=02,12,22,32,42,52,62,72,92,B2,D2,F2
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
export VWARN=-Wno-fatal
pack() {        # pack NAME FOLDER CASES [SKIP]: written to a temporary file, kept only if complete
  [ -f "$P/$1.bin" ] && return 0
  $PYTHON "$SIM/sst_pack.py" "$S/$2/v1" "$P/$1.tmp" $3 $4 && mv "$P/$1.tmp" "$P/$1.bin" || { echo "FAIL: pack $1"; exit 1; }
}
pack nmos 6502 2000 $JAM
DEC32=$($PYTHON -c "print(','.join('%02X' % o for o in range(256) if not ((o >> 4) in (6, 7, 14, 15) and o & 1)))")
pack 2a03 nes6502 3000 $DEC32
pack wdc wdc65c02 2000
pack rockwell rockwell65c02 2000
vbuild "$WORK/obj_sst_nmos" rm6502 $RTL "$SIM/tb_ss.cpp" || exit 1
vbuild "$WORK/obj_sst_2a03" rm6502 -GDECIMAL=0 $RTL "$SIM/tb_ss.cpp" || exit 1
vbuild "$WORK/obj_sst_wdc" rm6502 -GCMOS=1 -GHAS_BITS=1 -GHAS_WAI_STP=1 $RTL "$SIM/tb_ss.cpp" || exit 1
vbuild "$WORK/obj_sst_rockwell" rm6502 -GCMOS=1 -GHAS_BITS=1 $RTL "$SIM/tb_ss.cpp" || exit 1
rc=0
echo "NMOS:";     "$WORK/obj_sst_nmos/Vrm6502" "$P/nmos.bin" 488000 || rc=1
echo "2A03:";     "$WORK/obj_sst_2a03/Vrm6502" "$P/2a03.bin" 96000 || rc=1
echo "WDC:";      "$WORK/obj_sst_wdc/Vrm6502" "$P/wdc.bin" 506000 5C || rc=1
echo "Rockwell:"; "$WORK/obj_sst_rockwell/Vrm6502" "$P/rockwell.bin" 506000 CB,DB,5C || rc=1
[ $rc = 0 ] && echo "ALL PASS (NMOS, 2A03, WDC, Rockwell)" || echo "FAIL"
exit $rc
