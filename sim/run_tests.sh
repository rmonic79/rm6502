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

# rm6502 — the whole test suite, one command, one verdict.
#
#   make test                       (from sim/, in the MSYS2 mingw64 shell or any shell with the tools)
#   SST_DIR=/path/to/tests make test (SingleStepTests vectors elsewhere)
#   make test ONLY="core cmos"       (some benches only)
#
# Runs the benches of the core (decoder, NMOS, 65C02, HuC6280, 65816, NMOS modules, opcode transformation,
# 65CE02 and 4510 CPU side, 4510 peripherals) and the gates: SingleStepTests (6502, 2A03, WDC and Rockwell
# 65C02, 65816), the 65CE02/4510 model suite, rm4510 tick by tick, the opcode transformation against a plain
# core, savestate restore and alteration for every top module, the NMOS variants. Every gate with a negative
# control checks that the control fails. Prints one line per bench and a final verdict; exit code 0 only if
# every bench passes.
#
# The SingleStepTests vectors are third-party data and are not in this repository: `sh get_sst.sh` downloads
# them (into ../reference/tests). Without them the SingleStepTests gates are reported as MISSING and the suite
# fails.

cd "$(dirname "$0")" || exit 1
LOG=${LOG:-log}
mkdir -p "$LOG"
ALL="decode core cmos huc 816 nv xf xr ce02 4510 sst65x02 sst65816 model65ce02 rm4510 opcodexf savestate nmosvar"
fail=0
t00=$(date +%s)

script() {       # script NAME -> the script that runs it
  case $1 in
    sst65x02)    echo gate_sst65x02.sh ;;
    sst65816)    echo gate_sst65816.sh ;;
    model65ce02) echo gate_model65ce02.sh ;;
    rm4510)      echo gate_rm4510.sh ;;
    opcodexf)    echo gate_opcodexf.sh ;;
    savestate)   echo gate_savestate.sh ;;
    nmosvar)     echo gate_nmosvar.sh ;;
    *)           echo run_$1.sh ;;
  esac
}

for name in ${ONLY:-$ALL}; do
  t0=$(date +%s)
  sh "$(script $name)" > "$LOG/$name.log" 2>&1
  rc=$?
  t1=$(date +%s)
  if [ $rc -eq 0 ]; then v=PASS
  elif grep -q '^MISSING' "$LOG/$name.log"; then v=MISSING; fail=1
  else v=FAIL; fail=1; fi
  printf '%-12s %-7s %5ss   %s\n' "$name" "$v" "$((t1 - t0))" \
    "$(grep -E 'PASS|FAIL|MISSING' "$LOG/$name.log" | tail -1 | cut -c1-90)"
done

echo "total $(( $(date +%s) - t00 ))s"
if [ $fail -eq 0 ]; then echo "RESULT: ALL PASS"; else echo "RESULT: FAIL (see $LOG/)"; fi
exit $fail
