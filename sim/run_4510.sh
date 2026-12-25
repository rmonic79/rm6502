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

# 4510 peripheral benches (rm4510): I/O core (rm4526), UART (rm4511), whole module with ICRB on IRQ (4510),
# on NMI (4510n), and without NMI sources (4510i: the IRQ must be taken at the end). Exit code 0 = PASS.
#   RM6502_B4510: benches to run ("4526 4511 4510 4510n 4510i" by default); RM6502_CYC: cycles
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv $RTLDIR/rm4510.sv"
rc=0
for B in ${RM6502_B4510:-4526 4511 4510 4510n 4510i}; do
  echo "=== $B"
  M=$B; G=""; X=""
  [ "$B" = 4510n ] && { M=4510; G="-GICRB_NMI=1'b1"; }
  [ "$B" = 4510i ] && { M=4510; X="i"; }
  TB=$SIM/rm${M}_tb.sv
  # the block benches do not use the CPU constants of the package: -Wno-UNUSEDPARAM only there
  WB=""; [ "$M" = 4510 ] || WB="-Wno-UNUSEDPARAM"
  lint_sv $WB --top-module rm${M}_tb $G $RTL $TB || { echo "FAIL: lint bench $B"; exit 1; }
  vbuild "$WORK/obj_$B" rm${M}_tb $WB $G $RTL $TB "$SIM/main_$M.cpp" || exit 1
  "$WORK/obj_$B/Vrm${M}_tb" ${RM6502_CYC:-2000000} $X
  r=$?
  [ $r = 0 ] || rc=$r
done
[ $rc = 0 ] && echo "ALL PASS (${RM6502_B4510:-4526 4511 4510 4510n 4510i})" || echo "FAIL"
exit $rc
