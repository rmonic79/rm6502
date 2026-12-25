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

# 65CE02 bench (rm6502 with CE02 = 1), for MAP = 0 (65CE02) and MAP = 1 (4510, CPU side). Exit code 0 = PASS.
#   RM6502_MAPS: variants ("0 1" by default); RM6502_CASES: cases per opcode
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
TB=$SIM/rm6502_ce02_tb.sv
rc=0
for MV in ${RM6502_MAPS:-0 1}; do
  echo "=== MAP = $MV"
  lint_sv --top-module rm6502 -GCMOS=1\'b1 -GHAS_BITS=1\'b1 -GCE02=1\'b1 -GMAP=1\'b$MV $RTL || { echo "FAIL: lint RTL"; exit 1; }
  lint_sv --top-module rm6502_ce02_tb -GMAP=1\'b$MV $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
  echo "lint RTL and bench: zero warnings"
  vbuild "$WORK/obj_ce02_m$MV" rm6502_ce02_tb -CFLAGS -DMAPV=$MV -GMAP=1\'b$MV $RTL $TB "$SIM/main_ce02.cpp" || exit 1
  "$WORK/obj_ce02_m$MV/Vrm6502_ce02_tb" "$DATA/65ce02_opcode.tsv" ${RM6502_CASES:-40}
  r=$?
  [ $r = 0 ] || rc=$r
done
[ $rc = 0 ] && echo "ALL PASS (MAP ${RM6502_MAPS:-0 1})" || echo "FAIL"
exit $rc
