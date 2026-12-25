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

# Gate: rm4510 tick by tick against the model of gate4510.py. Build with small dividers (C1_DIV 7, TOD_DIV60 20,
# TOD_DIV50 13, RESTORE_TICKS 40, POR_TICKS 0); 30 programs of 100,000 clock ticks; every read compared.
# Negative control: the same check with an altered model (MUT=1: timer period = latch instead of latch + 1)
# must fail. Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
P=$WORK/packs; mkdir -p "$P"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv $RTLDIR/rm4510.sv"
export VWARN=-Wno-fatal
vbuild "$WORK/obj_gate4510" rm4510 -GPOR_TICKS=0 -GRESTORE_TICKS=40 -GC1_DIV=7 -GTOD_DIV60=20 -GTOD_DIV50=13 \
  $RTL "$SIM/tb_4510.cpp" || exit 1
$PYTHON "$SIM/gate4510.py" gen "$P/prog4510.bin" 30 4510 || { echo "FAIL: programs"; exit 1; }
"$WORK/obj_gate4510/Vrm4510" "$P/prog4510.bin" "$P/trace4510.bin" 100000 || { echo "FAIL: run"; exit 1; }
rc=0
$PYTHON "$SIM/gate4510.py" chk "$P/prog4510.bin" "$P/trace4510.bin" | tail -1 | tee "$WORK/gate4510.txt"
grep -q 'PASS' "$WORK/gate4510.txt" || rc=1
MUT=1 $PYTHON "$SIM/gate4510.py" chk "$P/prog4510.bin" "$P/trace4510.bin" | tail -1 > "$WORK/gate4510_neg.txt"
grep -q 'FAIL' "$WORK/gate4510_neg.txt" && echo "negative control: FAIL as expected" || { echo "negative control: NOT as expected"; rc=1; }
[ $rc = 0 ] && echo "ALL PASS (rm4510)" || echo "FAIL"
exit $rc
