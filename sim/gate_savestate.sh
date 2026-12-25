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

# Gate: savestate of every top module. For each: restores at random points must continue exactly like the run
# that was saved, and altered images must diverge (tb_sst*.cpp). NMOS and WDC rm6502, 65816, rm6280, 65CE02,
# 4510 CPU side (MAP = 1), rm4510. Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
export VWARN=-Wno-fatal
vbuild "$WORK/obj_sst_s_nmos" rm6502 $RTL "$SIM/tb_sst.cpp" || exit 1
vbuild "$WORK/obj_sst_s_wdc" rm6502 -GCMOS=1 -GHAS_BITS=1 -GHAS_WAI_STP=1 $RTL "$SIM/tb_sst.cpp" || exit 1
vbuild "$WORK/obj_sst_s_816" rm6502 -GC816=1 $RTL "$SIM/tb_sst816.cpp" || exit 1
vbuild "$WORK/obj_sst_s_6280" rm6280 $RTL "$RTLDIR/rm6280.sv" "$SIM/tb_sst_huc.cpp" || exit 1
vbuild "$WORK/obj_sst_s_ce02" rm6502 -GCE02=1 -GCMOS=1 -GHAS_BITS=1 $RTL "$SIM/tb_sstce02.cpp" || exit 1
vbuild "$WORK/obj_sst_s_4510cpu" rm6502 -GCE02=1 -GCMOS=1 -GHAS_BITS=1 -GMAP=1 $RTL "$SIM/tb_sstce02.cpp" || exit 1
vbuild "$WORK/obj_sst_s_rm4510" rm4510 -GPOR_TICKS=0 -GRESTORE_TICKS=40 -GC1_DIV=7 -GTOD_DIV60=20 -GTOD_DIV50=13 \
  $RTL "$RTLDIR/rm4510.sv" "$SIM/tb_sst4510.cpp" || exit 1
rc=0
echo "NMOS:";        "$WORK/obj_sst_s_nmos/Vrm6502" | tail -2 || rc=1
echo "WDC:";         "$WORK/obj_sst_s_wdc/Vrm6502" | tail -2 || rc=1
echo "65816:";       "$WORK/obj_sst_s_816/Vrm6502" 302 | tail -2 || rc=1
echo "rm6280:";      "$WORK/obj_sst_s_6280/Vrm6280" | tail -2 || rc=1
echo "65CE02:";      "$WORK/obj_sst_s_ce02/Vrm6502" 189 | tail -2 || rc=1
echo "4510 CPU:";    "$WORK/obj_sst_s_4510cpu/Vrm6502" 0 | tail -2 || rc=1
echo "rm4510:";      "$WORK/obj_sst_s_rm4510/Vrm4510" 0 | tail -2 || rc=1
[ $rc = 0 ] && echo "ALL PASS (7 modules)" || echo "FAIL"
exit $rc
