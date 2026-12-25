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

# Gate: NMOS variants with on-chip registers (tb_nmosvar.cpp): rm6510 with 6, 7 and 8 port lines, rm6508,
# rm6509. Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
export VWARN=-Wno-fatal
vbuild "$WORK/obj_nv_p6" rm6510 -CFLAGS -DT6510 -GPORT_BITS=6 $RTL "$RTLDIR/rm6510.sv" "$SIM/tb_nmosvar.cpp" || exit 1
vbuild "$WORK/obj_nv_p7" rm6510 -CFLAGS -DT6510 -GPORT_BITS=7 $RTL "$RTLDIR/rm6510.sv" "$SIM/tb_nmosvar.cpp" || exit 1
vbuild "$WORK/obj_nv_p8" rm6510 -CFLAGS -DT6510 -GPORT_BITS=8 $RTL "$RTLDIR/rm6510.sv" "$SIM/tb_nmosvar.cpp" || exit 1
vbuild "$WORK/obj_nv_6508" rm6508 -CFLAGS -DT6508 $RTL "$RTLDIR/rm6508.sv" "$SIM/tb_nmosvar.cpp" || exit 1
vbuild "$WORK/obj_nv_6509" rm6509 -CFLAGS -DT6509 $RTL "$RTLDIR/rm6509.sv" "$SIM/tb_nmosvar.cpp" || exit 1
rc=0
echo "6510, 6 lines:"; "$WORK/obj_nv_p6/Vrm6510" 6 || rc=1
echo "8502, 7 lines:"; "$WORK/obj_nv_p7/Vrm6510" 7 || rc=1
echo "6510, 8 lines:"; "$WORK/obj_nv_p8/Vrm6510" 8 || rc=1
echo "6508:"; "$WORK/obj_nv_6508/Vrm6508" 8 || rc=1
echo "6509:"; "$WORK/obj_nv_6509/Vrm6509" || rc=1
[ $rc = 0 ] && echo "ALL PASS (5 variants)" || echo "FAIL"
exit $rc
