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

# HuC6280 bench: rm6502 with HUC = 1 (CPU mode) and rm6280 (6280 mode). Exit code 0 = PASS.
#   RM6502_HMODE: "CPU 6280" or one of them; RM6502_CASES: cases per opcode
#   RM6502_HUC_BUS: optional table of bus symbols, for the extra test T (not distributed)
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv $RTLDIR/rm6280.sv"
TB=$SIM/rm6502_huc_tb.sv
lint_sv --top-module rm6502 -GCMOS=1\'b1 -GHAS_BITS=1\'b1 -GHUC=1\'b1 $RTL || { echo "FAIL: lint RTL"; exit 1; }
lint_sv --top-module rm6280 $RTL || { echo "FAIL: lint RTL"; exit 1; }
rc=0
for md in ${RM6502_HMODE:-CPU 6280}; do
  top=0; [ $md = 6280 ] && top=1
  lint_sv --top-module rm6502_huc_tb -GTOP6280=1\'b$top $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
  echo "lint RTL and bench: zero warnings"
  vbuild "$WORK/obj_huc_$md" rm6502_huc_tb -GTOP6280=1\'b$top $RTL $TB "$SIM/main_huc.cpp" || exit 1
  "$WORK/obj_huc_$md/Vrm6502_huc_tb" "$DATA/huc6280_opcode.tsv" "$DATA/cmos_opcode.tsv" $md ${RM6502_CASES:-2000} \
    $RM6502_HUC_BUS || rc=1
done
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
