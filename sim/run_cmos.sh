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

# 65C02 bench in the three configurations (WDC, Rockwell, 65SC02) with DECIMAL = 1, and WDC with DECIMAL = 0.
# Exit code 0 = PASS.   RM6502_CFG: only some configurations; RM6502_CASES: cases per opcode
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
TB=$SIM/rm6502_cmos_tb.sv
rc=0
for cfg in ${RM6502_CFG:-WDC:1:1:1 Rockwell:1:0:1 65SC02:0:0:1 WDC:1:1:0}; do
  IFS=: read -r name bits wai dec <<EOC
$cfg
EOC
  G="-GHAS_BITS=1'b$bits -GHAS_WAI_STP=1'b$wai -GDECIMAL=1'b$dec"
  lint_sv --top-module rm6502 -GCMOS=1\'b1 $G $RTL || { echo "FAIL: lint RTL"; exit 1; }
  lint_sv --top-module rm6502_cmos_tb $G $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
  echo "lint RTL and bench: zero warnings"
  vbuild "$WORK/obj_cmos_${name}_$dec" rm6502_cmos_tb $G $RTL $TB "$SIM/main_cmos.cpp" || exit 1
  "$WORK/obj_cmos_${name}_$dec/Vrm6502_cmos_tb" "$DATA/cmos_opcode.tsv" $name $dec ${RM6502_CASES:-3000} || rc=1
done
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
