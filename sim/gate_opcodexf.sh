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

# Gate: opcode transformation at fetch (docs/06-integration.md §9). Builds: no
# option (reference), rule A, rule B (parameters from opcode_xf.py par). Per rule: 200 random programs of 4000
# cycles with IRQ, NMI and RDY. Reference: core without the option, plain memory. Test: core with the option,
# the bench transforms the opcode fetches on the bus: same bus on every cycle. Negative controls (must fail):
# option on with plain memory; option off with transformed fetches. Exit code 0 = PASS.
. "$(dirname "$0")/common.sh"
P=$WORK/packs; mkdir -p "$P"
RTL="$RTLDIR/rm6502_pkg.sv $RTLDIR/rm6502_decode.sv $RTLDIR/rm6502.sv"
PY="$PYTHON $SIM/opcode_xf.py"
export VWARN=-Wno-fatal
vbuild "$WORK/obj_xf_plain" rm6502 $RTL "$SIM/tb_opcode_xf.cpp" || exit 1
rc=0
for r in A B; do
  set -- $($PY par $r); PERM=$1; COND=$2; AM=$3
  vbuild "$WORK/obj_xf_$r" rm6502 -GOPC_XF=1 -GOPC_PERM=$PERM -GOPC_COND=$COND -GOPC_AMASK=$AM $RTL "$SIM/tb_opcode_xf.cpp" || exit 1
  seed=1; [ $r = B ] && seed=2
  $PY gen $r "$P/xf_${r}_plain.bin" 200 4000 $seed || { echo "FAIL: programs"; exit 1; }
  "$WORK/obj_xf_plain/Vrm6502" "$P/xf_${r}_plain.bin" "$P/xf_${r}_ref.bin" plain > /dev/null
  echo "rule $r, coverage:"; $PY cov $r "$P/xf_${r}_ref.bin"
  "$WORK/obj_xf_$r/Vrm6502" "$P/xf_${r}_plain.bin" "$P/xf_${r}_xf.bin" enc $PERM $COND $AM > /dev/null
  echo "rule $r:"; $PY cmp $r "$P/xf_${r}_ref.bin" "$P/xf_${r}_xf.bin" | tail -1 | tee "$WORK/xf_$r.txt"
  grep -q PASS "$WORK/xf_$r.txt" || rc=1
  "$WORK/obj_xf_$r/Vrm6502" "$P/xf_${r}_plain.bin" "$P/xf_${r}_neg1.bin" plain > /dev/null
  $PY cmp $r "$P/xf_${r}_ref.bin" "$P/xf_${r}_neg1.bin" | tail -1 > "$WORK/xf_${r}_neg1.txt"
  grep -q FAIL "$WORK/xf_${r}_neg1.txt" && echo "rule $r, negative 1 (option on, plain memory): FAIL as expected" \
    || { echo "rule $r, negative 1: NOT as expected"; rc=1; }
  "$WORK/obj_xf_plain/Vrm6502" "$P/xf_${r}_plain.bin" "$P/xf_${r}_neg2.bin" enc $PERM $COND $AM > /dev/null
  $PY cmp $r "$P/xf_${r}_ref.bin" "$P/xf_${r}_neg2.bin" | tail -1 > "$WORK/xf_${r}_neg2.txt"
  grep -q FAIL "$WORK/xf_${r}_neg2.txt" && echo "rule $r, negative 2 (option off, transformed fetches): FAIL as expected" \
    || { echo "rule $r, negative 2: NOT as expected"; rc=1; }
done
[ $rc = 0 ] && echo "ALL PASS (rules A and B)" || echo "FAIL"
exit $rc
