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

# Downloads the SingleStepTests vectors (MIT licence) used by `make test` to the place where the suite looks
# for them: ../reference/tests (outside version control). Partial clone: only the folders the suite uses.
#   SingleStepTests-65x02: 6502/v1, nes6502/v1, wdc65c02/v1, rockwell65c02/v1
#   SingleStepTests-65816: v1
# The revisions are pinned to the ones the results in STATUS.md were obtained with. Needs git 2.25 or later.
#
#   sh get_sst.sh            (from sim/)
#   sh get_sst.sh DIR        (elsewhere; then run the suite with SST_DIR=DIR make test)

DEST=${1:-../reference/tests}

fetch() {        # fetch NAME URL REVISION FOLDER...
  name=$1; url=$2; rev=$3; shift 3
  d=$DEST/SingleStepTests-$name
  if [ -f "$d/.complete" ]; then echo "already present: $d"; return 0; fi
  mkdir -p "$d" || return 1
  git -C "$d" init -q || return 1
  git -C "$d" sparse-checkout set "$@" || return 1
  git -C "$d" fetch -q --depth 1 --filter=blob:none "$url" "$rev" || return 1
  git -C "$d" checkout -q FETCH_HEAD || return 1
  for f in "$@"; do [ -d "$d/$f" ] || { echo "no $f in $d"; return 1; }; done
  touch "$d/.complete"
  echo "$name: $d (revision $rev)"
}

fetch 65x02 https://github.com/SingleStepTests/65x02 2f6980a2d95757486c7bee24355c360e40e2a224 \
  6502/v1 nes6502/v1 wdc65c02/v1 rockwell65c02/v1 || exit 1
fetch 65816 https://github.com/SingleStepTests/65816 307c63f5673c8c6b861c52f71ddb89212a227480 v1 || exit 1
