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

# rm6502 benches: `make test` runs the whole suite (run_tests.sh); every other target runs one bench.
# To be run in the MSYS2 mingw64 shell or in any shell with verilator, make, g++ and python3.
# Builds, packs and logs go to sim/obj/ and sim/log/ (ignored by git).

BENCHES = decode core cmos huc 816 nv xf xr ce02 4510
GATES   = sst65x02 sst65816 model65ce02 rm4510 opcodexf savestate nmosvar

.PHONY: test clean $(BENCHES) $(GATES)

test:
	sh run_tests.sh

$(BENCHES):
	sh run_$@.sh

$(GATES):
	sh gate_$@.sh

clean:
	rm -rf obj log
