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

# Decoder bench (rm6502_decode against the NMOS tables): lint with zero warnings, build, run.
# Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv"
TB=$SIM/rm6502_decode_tb.sv
lint_sv --top-module rm6502_decode $RTL || { echo "FAIL: lint RTL"; exit 1; }
lint_sv --top-module rm6502_decode_tb $RTL $TB || { echo "FAIL: lint bench"; exit 1; }
echo "lint RTL and bench: zero warnings"
vbuild "$WORK/obj_decode" rm6502_decode_tb $RTL $TB "$SIM/main_decode.cpp" || exit 1
"$WORK/obj_decode/Vrm6502_decode_tb" "$DATA/nmos_opcode_256.tsv" "$DATA/nmos_opcode.tsv"
