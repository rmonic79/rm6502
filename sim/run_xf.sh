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

# Bench of the opcode transformation at fetch (docs/06-integration.md §9): NMOS and CMOS, rule A and rule B,
# each against a plain rm6502 in lockstep (main_xf.cpp). Exit code 0 = PASS.
#   RM6502_XF: configurations "CMOS:RULE" (RULE 1 = A, 2 = B), all four by default
#   RM6502_CYC: cycles; RM6502_SEED: seed
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
TB=$SIM/rm6502_xf_tb.sv
# rule A: OPC_PERM = {6,5,3,4,2,7,1,0}, OPC_COND = 1, OPC_AMASK = 0104; rule B: {7,5,6,4,3,2,1,0}, OPC_COND = 0
PA="-GPERM=24'b110101011100010111001000 -GCOND=1'b1 -GAMASK=16'h0104"
PB="-GPERM=24'b111101110100011010001000 -GCOND=1'b0"
rc=0
for cfg in ${RM6502_XF:-0:1 0:2 1:1 1:2}; do
  c=${cfg%%:*}; r=${cfg##*:}
  G="-GCMOS=1'b$c"; [ $r = 1 ] && G="$G $PA" || G="$G $PB"
  lint_sv --top-module rm6502_xf_tb $G $RTL $TB || { echo "FAIL: lint $cfg"; exit 1; }
  vbuild "$WORK/obj_xf_${c}_$r" rm6502_xf_tb -CFLAGS -DXF_CMOS=$c -CFLAGS -DXF_RULE=$r $G $RTL $TB "$SIM/main_xf.cpp" || exit 1
  echo "lint $cfg: zero warnings"
  "$WORK/obj_xf_${c}_$r/Vrm6502_xf_tb" ${RM6502_CYC:-2000000} ${RM6502_SEED:-1} || rc=1
done
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
