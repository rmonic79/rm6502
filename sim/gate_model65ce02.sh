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

# Gate: 65CE02 (MAP = 0) and 4510 CPU side (MAP = 1, random mapper) against the behavioural model model_ce02.py
# (300 cases per opcode). Negative control on each: the bench alters the expected A of the 300 cases of LDA #
# (A9); exactly those 300 must mismatch. Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
P=$WORK/packs; mkdir -p "$P"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
export VWARN=-Wno-fatal
$PYTHON "$SIM/model_ce02.py" "$DATA/65ce02_opcode.tsv" "$P/ce02.bin" 0 300 6502 || { echo "FAIL: model 65CE02"; exit 1; }
$PYTHON "$SIM/model_ce02.py" "$DATA/65ce02_opcode.tsv" "$P/4510.bin" 1 300 6502 || { echo "FAIL: model 4510"; exit 1; }
vbuild "$WORK/obj_model_ce02" rm6502 -GCE02=1 -GCMOS=1 -GHAS_BITS=1 $RTL "$SIM/tb_ssce02.cpp" || exit 1
vbuild "$WORK/obj_model_4510" rm6502 -GCE02=1 -GCMOS=1 -GHAS_BITS=1 -GMAP=1 $RTL "$SIM/tb_ssce02.cpp" || exit 1
rc=0
neg() {          # neg LOG: the control must fail with exactly the 300 cases of A9
  grep -q '^  A9: 300/300 mismatched' "$1" && grep -q 'mismatched 300 (opcodes with mismatches 1) FAIL' "$1" \
    && echo "negative control: FAIL as expected (A9 300/300)" || { echo "negative control: NOT as expected"; rc=1; }
}
echo "65CE02:"; "$WORK/obj_model_ce02/Vrm6502" "$P/ce02.bin" ce02 | tail -3 || rc=1
"$WORK/obj_model_ce02/Vrm6502" "$P/ce02.bin" ce02 neg > "$WORK/model_ce02_neg.log"; neg "$WORK/model_ce02_neg.log"
echo "4510 (MAP = 1):"; "$WORK/obj_model_4510/Vrm6502" "$P/4510.bin" map | tail -3 || rc=1
"$WORK/obj_model_4510/Vrm6502" "$P/4510.bin" map neg > "$WORK/model_4510_neg.log"; neg "$WORK/model_4510_neg.log"
[ $rc = 0 ] && echo "ALL PASS (65CE02, 4510)" || echo "FAIL"
exit $rc
