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

# NMOS core bench: DECIMAL = 1 with the default ANE and LXA constants, DECIMAL = 0 with constants that differ
# in every bit. Exit code 0 = PASS.
#   RM6502_DEC: "1 0" or one value; RM6502_CASES: cases per opcode
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
TB=$SIM/rm6502_core_tb.sv
lint_sv --top-module rm6502 $RTL || { echo "FAIL: lint RTL"; exit 1; }
echo "lint RTL: zero warnings"
rc=0
for dec in ${RM6502_DEC:-1 0}; do
  ane=EE; lxa=EE; [ $dec = 0 ] && { ane=11; lxa=F0; }
  G="-GDECIMAL=1'b$dec -GANE_MAGIC=8'h$ane -GLXA_MAGIC=8'h$lxa"
  lint_sv --top-module rm6502_core_tb $G $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
  vbuild "$WORK/obj_core_$dec" rm6502_core_tb $G $RTL $TB "$SIM/main_core.cpp" || exit 1
  echo "lint bench: zero warnings"
  "$WORK/obj_core_$dec/Vrm6502_core_tb" "$DATA/nmos_opcode_256.tsv" $dec $ane $lxa ${RM6502_CASES:-3000} || rc=1
done
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
