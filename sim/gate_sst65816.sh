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

# Gate: SingleStepTests 65816 (MIT, downloaded by get_sst.sh), native and emulation mode, 500 cases per opcode
# and mode, every cycle compared with the bus of the W65C816S datasheet (tb_ss816.cpp). Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
S=$SST_DIR/SingleStepTests-65816
[ -d "$S/v1" ] || { echo "MISSING: SingleStepTests 65816 vectors in $S (sh get_sst.sh)"; exit 2; }
P=$WORK/packs; mkdir -p "$P"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
export VWARN=-Wno-fatal
[ -f "$P/65816.bin" ] || { $PYTHON "$SIM/sst_pack816.py" "$S/v1" "$P/65816.tmp" 500 && mv "$P/65816.tmp" "$P/65816.bin"; } \
  || { echo "FAIL: pack"; exit 1; }
vbuild "$WORK/obj_sst_816" rm6502 -GC816=1 $RTL "$SIM/tb_ss816.cpp" || exit 1
"$WORK/obj_sst_816/Vrm6502" "$P/65816.bin"
