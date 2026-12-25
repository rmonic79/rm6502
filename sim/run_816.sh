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

# 65816 bench (rm6502 with C816 = 1): lint with zero warnings, build, run. Exit code 0 = PASS.
#   RM6502_CASES: cases per opcode
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
TB=$SIM/rm6502_816_tb.sv
lint_sv --top-module rm6502 -GC816=1\'b1 $RTL || { echo "FAIL: lint RTL"; exit 1; }
lint_sv --top-module rm6502_816_tb $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
echo "lint RTL and bench: zero warnings"
vbuild "$WORK/obj_816" rm6502_816_tb $RTL $TB "$SIM/main_816.cpp" || exit 1
"$WORK/obj_816/Vrm6502_816_tb" "$DATA/65816_opcode.tsv" "$DATA/65816_bus.tsv" ${RM6502_CASES:-400}
rc=$?
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
