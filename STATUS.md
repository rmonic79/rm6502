# Status — version 1.0

## What is in this repository

- **The CPU**: `rm6502` (`rtl/rm6502.sv`), its package `rm6502_pkg` (`rtl/rm6502_pkg.sv`: state structure, savestate
  widths, parameter checks) and its decode table `rm6502_decode` (`rtl/rm6502_decode.sv`).
- **The wrappers** for the logic that sits around the CPU on the die: `rm6280` (HuC6280), `rm6510`, `rm6508`,
  `rm6509`, `rm4510` (`rtl/`), and `rtl/rm6502.qip` for Quartus.
- **The documents** (`docs/`) and the opcode and bus tables (`docs/data/`), read by the benches.
- **The benches** (`sim/`), `make test` and `sim/get_sst.sh` for the SingleStepTests vectors.
- **Quartus projects** of each variant on its own (`quartus/`).

## On hardware

In use on real hardware (MiSTer, DE10-Nano) in the author's arcade core rmBurgerTime, which runs the Data East boards
of 1981-83 (25 games on 14 boards):

- main CPU: NMOS, with the transformation of the opcode fetch chosen at run time for each board (`OPC_RT`, rule A,
  rule B or none);
- sound CPU: NMOS, with rule B on the one board that has it.

Tested on 2026-12-25.

The other parts — 2A03/2A07, 6510/8500/8502, 6508, 6509, the 65C02 parts, HuC6280, W65C816S, 65CE02, 4510 — are
verified in simulation only.

## Verification of this tree

All of it re-run on the contents of this commit, from a clean copy of the published files (`cd sim && make test`):

| bench | what it checks | result |
|---|---|---|
| `decode` | the decode table against `docs/data/`; every decoded field altered in turn must be seen | PASS, 0 errors |
| `core` | NMOS block and execution bench: ALU, interrupts, reset, RDY, S.O. | ALL PASS |
| `cmos` | 65C02 parts, the same with their differences | ALL PASS |
| `huc` | HuC6280: MPR, own instructions, block transfers, timer, interrupts | ALL PASS |
| `816` | W65C816S: modes, bus signals, `WAI`, `STP`, ABORT | ALL PASS |
| `nv` | `rm6510` (6, 7 and 8 port lines), `rm6508`, `rm6509` in lockstep with a plain NMOS `rm6502` | ALL PASS |
| `xf` | transformation of the opcode fetch, rules A and B, NMOS and CMOS | ALL PASS |
| `xr` | the same chosen at run time by the ports (`OPC_RT`): 2,000,000 cycles in each of 4 configurations, the ports switching between none, rule A, rule B and random values; with the ports at the parameters' rule, identical to the parameters | ALL PASS |
| `ce02` | 65CE02 (`MAP` = 0) and the 4510 CPU side (`MAP` = 1) | ALL PASS |
| `4510` | `rm4510` peripherals: the two I/O cores, the UART, the whole module | ALL PASS |
| `sst65x02` | SingleStepTests, every cycle of every case: 6502 488,000 cases, 2A03 96,000, W65C02S 506,000, R65C02 506,000 | no case differs |
| `sst65816` | SingleStepTests W65C816S, native and emulation: 254,400 cases | no case differs |
| `model65ce02` | 65CE02 and 4510 CPU side against a model written from `docs/05-65ce02-4510.md`: 76,800 cases each | no difference; the negative control fails |
| `rm4510` | `rm4510` clock by clock against a model of its peripherals: 30 programs, 3,041 register reads | no difference; the negative control fails |
| `opcodexf` | rules A and B against a plain core on the bus: 200 programs of 4,000 cycles per rule, with interrupts and RDY | no difference; the two negative controls of each rule fail |
| `savestate` | 1,950 restores in mid-run on 7 top modules; 650 altered images | none differs; 643 altered images diverge, the other 7 alter bits overwritten before they are read |
| `nmosvar` | the 5 NMOS variants with on-chip registers | ALL PASS |

`make test` prints `RESULT: ALL PASS`. During development each bench was run on deliberately broken copies of the RTL
(`RM6502_RTL` points a bench to another copy) and found the error.

Limits:

- the bus cycle by cycle of the HuC6280, the 65CE02 and the 4510 and the clock-level timing of the 4510 peripherals
  are in no manufacturer document and have no third-party test vectors: the benches check rm6502 against models
  written from `docs/`, where each such point is marked as a choice;
- `WAI` and `STP` of the W65C02S have no test vectors at the pinned revision (`CB`, `DB`); they follow the WDC data
  sheet and are checked by the benches written from it;
- the constants of ANE (`8B`) and LXA (`AB`) differ between chips, and the stores that depend on the high byte of the
  address (`SHA`, `SHS`, `SHX`, `SHY`) are unstable on silicon: rm6502 has a parameter for the constants and follows
  the published observations for the stores (`docs/01-nmos.md`).
- `HAS_ROR` = 0, for the parts made before June 1976 without `ROR`, is a placeholder outside the tests: what those
  parts do with the `ROR` opcodes is not documented (`docs/06-integration.md` §2).

**Quartus** (`quartus/`, Quartus 17.0 Lite, 5CSEBA6U23I7, 96 MHz, no multicycle, one seed): each of the 36 revisions —
every variant, with and without savestate — closes timing with positive setup and hold slack. The variant used on
hardware, NMOS with `OPC_RT`: 337.5 ALMs with savestate (280.7 without), setup slack +0.841 ns, hold slack +0.159 ns.

## Interface notes

- `cen` is one pulse per **bus cycle**; it may come on every clock. `rm4510` needs a CPU cycle of at least two clocks.
- `rst` is active high (the pin of the parts is active low) and wins over everything.
- Savestate: `ss_dout` is the state, readable at any time; `ss_load` for one clock with `cen` = 0 loads `ss_din`.
  Every flip-flop is in the chain; the width comes from functions of `rm6502_pkg`. The format is this core's own.
- `OPC_RT` = 1: the ports `opc_xf_i`, `opc_perm_i`, `opc_cond_i`, `opc_amask_i` choose the transformation; a change takes
  effect at most 2 edges later, so the ports may be registered. The wrappers keep `OPC_RT` = 0.
- Released buses are enable outputs (`addr_en`), not high impedance.
- `docs/06-integration.md` has the ports, the parameters, the combination for each part and the wrappers.

## Before changing anything

- **Cycle timing is not negotiable**: `make test` must stay `ALL PASS`, the SingleStepTests gates with no case
  different.
- A part is a combination of parameter bits: a new difference between parts is a new bit, checked at elaboration, not a
  separate path.
