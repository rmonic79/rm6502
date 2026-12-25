# rm6502 — benches

`make test` runs the whole suite and prints one line per bench and a final `RESULT: ALL PASS` (exit code 0) or
`RESULT: FAIL`. Every other target runs one bench: `make core`, `make sst65x02`, ...

## Requirements

Verilator 5 (the results in `STATUS.md` were obtained with 5.048), a C++ compiler, GNU make, Python 3 and, for
`get_sst.sh`, git 2.25 or later. On Windows: the MSYS2 mingw64 shell. Builds, packs and logs go to `sim/obj/` and
`sim/log/`, which git ignores.

## SingleStepTests

The SingleStepTests vectors (MIT licence) are third-party data and are not in this repository.
`sh get_sst.sh` downloads the folders the suite uses (6502, nes6502, wdc65c02, rockwell65c02 and 65816, about 8 GB,
partial clone at pinned revisions) into `../reference/tests`, outside version control. Without them the two
SingleStepTests gates report `MISSING` and the suite fails. Vectors elsewhere: `SST_DIR=/path make test`.

## Benches

Model benches: a cycle-by-cycle model written from the documents in `docs/` drives the RTL and checks every cycle
(address, R/W, data, status lines), with interrupts, RDY, reset and savestate at random points.

| target | what |
|---|---|
| `decode` | decoder of the NMOS core against `docs/data/nmos_opcode_256.tsv` and `nmos_opcode.tsv` |
| `core` | NMOS 6502, decimal on and off, all 256 opcodes |
| `cmos` | 65C02: WDC, Rockwell and 65SC02 configurations, decimal on and off |
| `huc` | HuC6280: rm6502 with `HUC = 1` and the rm6280 wrapper (timer, interrupt controller, port) |
| `816` | 65816, native and emulation mode, against the bus of the W65C816S datasheet |
| `nv` | rm6510 (6, 7, 8 port lines), rm6508, rm6509 in lockstep with a plain NMOS rm6502 |
| `xf` | opcode transformation at fetch, rules A and B, NMOS and CMOS |
| `xr` | the same transformation set at run time by ports (`OPC_RT = 1`), against the parameters and a plain core |
| `ce02` | 65CE02 (`MAP = 0`) and 4510 CPU side (`MAP = 1`) |
| `4510` | rm4510 peripherals: I/O cores, UART, whole module |

Gates:

| target | what |
|---|---|
| `sst65x02` | SingleStepTests 6502, 2A03, WDC and Rockwell 65C02: every cycle of every case |
| `sst65816` | SingleStepTests 65816, native and emulation, 500 cases per opcode and mode |
| `model65ce02` | 65CE02 and 4510 CPU side against the behavioural model `model_ce02.py`, with a negative control |
| `rm4510` | rm4510 tick by tick against the model of `gate4510.py`, with a negative control |
| `opcodexf` | opcode transformation against a plain core on the bus, rules A and B, two negative controls each |
| `savestate` | savestate restore and alteration for every top module |
| `nmosvar` | NMOS variants with on-chip registers |

## Variables

`RM6502_RTL` (another RTL folder, e.g. a modified copy to prove that a bench can fail), `RM6502_WORK` (build
folder), `RM6502_DATA` (tables), `SST_DIR`, `VERILATOR`, `MAKE`, `PYTHON`, `JOBS`, `ONLY` (benches to run with
`make test`), and the per-bench variables listed at the top of each `run_*.sh` / `gate_*.sh`.
