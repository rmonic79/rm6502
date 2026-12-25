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

# Common settings of the bench scripts (sourced by run_*.sh and gate_*.sh). Every path is relative to the
# repository. Variables that can be set from outside:
#   RM6502_RTL    RTL folder (default ../rtl; a modified copy is used to prove that a bench can fail)
#   RM6502_WORK   builds, packs and logs (default sim/obj, ignored by git)
#   RM6502_DATA   opcode and bus tables (default ../docs/data)
#   RM6502_WNO    extra Verilator options for modified copies (a signal may be left without readers)
#   SST_DIR       SingleStepTests vectors (default ../reference/tests, filled by get_sst.sh)
#   VERILATOR, MAKE, PYTHON, JOBS

here() { (cd "$1" && { pwd -W 2>/dev/null || pwd; }); }      # Windows form under MSYS2, plain elsewhere
SIM=$(here "$(dirname "$0")")
ROOT=$(here "$SIM/..")
RTLDIR=${RM6502_RTL:-$ROOT/rtl}
WORK=${RM6502_WORK:-$SIM/obj}
if [ -n "$RM6502_DATA" ]; then DATA=$RM6502_DATA
elif [ -d "$ROOT/docs/data" ]; then DATA=$ROOT/docs/data
else DATA=$ROOT/docs/public/data; fi                        # layout of the development tree
SST_DIR=${SST_DIR:-$ROOT/reference/tests}
VERILATOR=${VERILATOR:-verilator}
MAKE=${MAKE:-make}
PYTHON=${PYTHON:-python3}
JOBS=${JOBS:-4}
mkdir -p "$WORK/tmp"
export TMPDIR="$WORK/tmp" TMP="$WORK/tmp" TEMP="$WORK/tmp"

# lint_sv OPTIONS... : Verilator lint with every warning on; must be silent
lint_sv() { $VERILATOR --lint-only -Wall $RM6502_WNO "$@"; }

# vbuild OBJ TOP OPTIONS... : verilate and compile one bench; the executable is $OBJ/V$TOP.
# VWARN selects the warning level of the C++ model (default -Wall: zero warnings).
vbuild() {
  _obj=$1; _top=$2; shift 2
  rm -rf "$_obj"
  $VERILATOR --cc --exe -O3 ${VWARN:--Wall} $RM6502_WNO -CFLAGS -D_GLIBCXX_ASSERTIONS -CFLAGS "-I$SIM" \
    --top-module "$_top" -Mdir "$_obj" "$@" > "$_obj.verilate.log" 2>&1 \
    || { cat "$_obj.verilate.log"; echo "FAIL: verilate $_top ($_obj)"; return 1; }
  $MAKE -C "$_obj" -f "V$_top.mk" -j"$JOBS" OPT_FAST=-O2 > "$_obj.make.log" 2>&1 \
    || { tail -20 "$_obj.make.log"; echo "FAIL: make $_top, see $_obj.make.log"; return 1; }
}
