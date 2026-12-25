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

# NMOS modules bench (docs/06-integration.md §6): rm6510 with 6, 7 and 8 port lines, rm6508, rm6509, each in
# lockstep with a reference NMOS rm6502 (main_nv.cpp). Exit code 0 = PASS.
#   RM6502_NV: configurations "VAR:PORT_BITS" (0 = rm6510, 1 = rm6508, 2 = rm6509), all five by default
#   RM6502_CYC: cycles; RM6502_SEED: seed
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv $RTLDIR/rm6510.sv $RTLDIR/rm6508.sv $RTLDIR/rm6509.sv"
TB=$SIM/rm6502_nv_tb.sv
rc=0
for cfg in ${RM6502_NV:-0:6 0:7 0:8 1:8 2:8}; do
  v=${cfg%%:*}; pb=${cfg##*:}
  G="-GVAR=$v -GPORT_BITS=$pb"
  lint_sv --top-module rm6502_nv_tb $G $RTL $TB || { echo "FAIL: lint $cfg"; exit 1; }
  vbuild "$WORK/obj_nv_${v}_$pb" rm6502_nv_tb -CFLAGS -DNV_VAR=$v -CFLAGS -DNV_PB=$pb $G $RTL $TB "$SIM/main_nv.cpp" || exit 1
  echo "lint $cfg: zero warnings"
  "$WORK/obj_nv_${v}_$pb/Vrm6502_nv_tb" ${RM6502_CYC:-3000000} ${RM6502_SEED:-1} || rc=1
done
[ $rc = 0 ] && echo "ALL PASS" || echo "FAIL"
exit $rc
