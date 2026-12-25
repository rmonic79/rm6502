# rm6502 — the MOS 6502 family in SystemVerilog

![version](https://img.shields.io/badge/version-1.0-blue) [![license](https://img.shields.io/badge/license-GPL--3.0--or--later-green)](LICENSE)

A from-scratch FPGA implementation of the whole 6502 family, written from the manufacturers' documentation and from
published observations of the chips, and verified cycle by cycle in simulation:

- **NMOS 6502** with every undocumented opcode, and its variants: **2A03/2A07** (no decimal mode), **6510/8500/8502**
  (on-chip port), **6508** (on-chip RAM and port), **6509** (bank registers), 6507 and the other reduced-pin parts;
- **CMOS 65C02**: WDC W65C02S, Rockwell R65C02, GTE/Synertek 65SC02;
- **HuC6280** with its timer, interrupt controller and ports (without the PSG);
- **W65C816S**, native and emulation mode, with VDA, VPA, VPB, MLB and ABORT;
- **65CE02** and **4510**, the latter with its memory mapper, its two I/O cores and its UART;
- an option for the encrypted opcode fetch of some early-1980s Data East boards, fixed by parameters or chosen at run
  time by ports.

It reproduces each part **cycle for cycle**: every instruction, interrupt and reset sequence takes the same number of
cycles as the chip, with the same address, data and read/write on the bus in each cycle. It is one parametric module:
a part is a combination of parameter bits, not a separate core. It is not a translation of an existing core.

---

## Table of contents

- [Status](#status) · [Design goals](#design-goals) · [How it is built](#how-it-is-built)
- [Using the core](#using-the-core) · [Repository layout](#repository-layout)
- [How this was written](#how-this-was-written) · [Verification](#verification) · [Reproducing the tests](#reproducing-the-tests)
- [What is not here](#what-is-not-here) · [Documentation](#documentation) · [License](#license)

---

## Status

Working and in use. The NMOS 6502, with and without the opcode-fetch option, runs on real hardware in the author's
MiSTer arcade core rmBurgerTime, as the main and the sound CPU of the Data East boards of 1981-83 (25 games on 14
boards), tested on 2026-12-25. Every other variant is complete and verified in simulation, including save and
restore of the full state.
`STATUS.md` has the details and the results of the benches on this tree.

## Design goals

rm6502 was written to be **cycle accurate** — the bus of the silicon, cycle by cycle, including the dummy accesses —
and at the same time to **run at high clock frequencies** on mid-range FPGAs (the Cyclone V class found in MiSTer and in
the Analogue Pocket), with every variant closing timing at the system clocks of the cores that use it, and to stay
**small** next to the rest of a system. It is a single clock domain with clock enables, and it carries a **savestate**
of every flip-flop from the first day, not added afterwards.

No figures are given here: size and maximum clock depend on the design around the core and on the tools, and each
variant has a Quartus project of its own in `quartus/` to measure it.

## How it is built

- **One module, parameter bits.** `rm6502` covers every CPU of the family; the differences between parts are bits
  (`DECIMAL`, `CMOS`, `HAS_BITS`, `HAS_WAI_STP`, `HUC`, `C816`, `CE02`, `MAP`, …), checked at elaboration. The
  HuC6280, the 65816 and the 65CE02 have their own datapath blocks inside the same module, elaborated only when
  selected, so the other variants do not pay for them.
- **Decode from tables.** The opcode tables of `docs/data/` are the specification of bytes, cycles and modes; the
  benches read them directly.
- **Wrappers for what sits around the CPU on the die**: `rm6280` (HuC6280), `rm6510`, `rm6508`, `rm6509` and `rm4510`.
- **Parallel savestate**: the state is readable at any time and loaded in one clock.
- **Defined values at reset** for every state flip-flop.

## Using the core

The CPU is `rm6502` (`rtl/rm6502.sv`, with `rtl/rm6502_pkg.sv` and `rtl/rm6502_decode.sv`). It presents the 6502 bus —
`addr`, `addr_hi`, `rw`, `sync`, `data_in`, `data_out`, `irq_n`, `nmi_n`, `so_n`, `rdy` — the signals of the parts that
have them (`vda`, `vpa`, `vpb`, `mlb`, `emu`, `mx`, `abort_n` for the 65816; `vma`, `hsm` for the HuC6280; `map_n` for the
4510), the savestate ports `ss_dout`, `ss_din`, `ss_load`, and:

- `cen`, the clock enable: **one pulse per bus cycle**;
- `rst`, **active high** (the pin of the parts is active low).

`docs/06-integration.md` has the ports, the parameters, the combination for each part, the wrappers and the savestate
contract. `rm4510` asks for a CPU cycle of at least two clocks.

## Repository layout

```
rtl/              the CPU (rm6502, its package and decode table) and the wrappers rm6280, rm6510, rm6508, rm6509, rm4510
docs/             one document per subject, with the source of every claim noted
docs/data/        the opcode and bus tables, read by the benches
sim/              Verilator benches, models and test scripts
quartus/          Quartus projects of each variant on its own
reference/        created by `sim/get_sst.sh` for the SingleStepTests vectors; not versioned
```

## How this was written

The method was fixed before the first line of RTL.

### Which sources were allowed

Four classes, and nothing else (`docs/00-sources.md` is the full register):

1. **Manufacturer documentation** — MOS, Rockwell, WDC, GTE, Hudson, Commodore Semiconductor Group data sheets and
   manuals.
2. **Published observations of the chips** — the Visual6502 wiki, on the behaviour of the NMOS die.
3. **Books and articles**, for a few points the manufacturers do not cover.
4. **Test data** — SingleStepTests, the bus cycle by cycle of every opcode, produced by software models of the CPUs.
   Used as test vectors and, where the documents are silent, as the behaviour to follow; never as code.

And what was deliberately **not** used: **no source code of any existing core or emulator of these CPUs**, under any
licence; no opcode maps or wikis without traceable provenance.

### Document first, RTL second

No block was written before a document in `docs/` described its behaviour from the allowed sources, each claim with
its source inline. The RTL was then written from the documents, by an author who worked only from them.

### Where the sources are silent, it says so

Some behaviour is in no document: the bus cycle by cycle of the HuC6280, the 65CE02 and the 4510, the timing at clock
level of the 4510 peripherals, the corner cases of interrupt recognition. The documents state, in place, what rm6502
does there, marked as a choice.

### The encrypted opcode fetch

The transformation used by some Data East boards was derived from the program data of the games, with tools written for
the purpose, by someone who had not read any other implementation of it (the rules: `docs/06-integration.md` §9).

## Verification

The benches in `sim/`, re-run on this tree before publishing:

1. **SingleStepTests** — the opcodes of the 6502, the 2A03, the W65C02S, the R65C02 and the W65C816S (native and
   emulation), compared cycle by cycle (address, data, read/write, and the 65816 bus signals), registers and memory:
   - 6502: 488,000 cases, 2,000 per opcode, without the 12 opcodes that halt the chip;
   - 2A03: 96,000 cases, 3,000 for each of the 32 opcodes whose result depends on decimal mode (the others are the 6502's);
   - W65C02S: 506,000 cases, 2,000 per opcode (`CB` and `DB` have no vectors at the pinned revision);
   - R65C02: 506,000 cases, 2,000 per opcode, without `CB` and `DB`, which the part does not have;
   - on both, `5C` is left out: 8 cycles in the manufacturers' data sheets, which rm6502 follows, 4 in the vectors;
   - W65C816S: 254,400 cases.

   No case differs.
2. **Models written from the documents** — for the 65CE02 and the 4510, which have no test vectors: a model of the
   CPU from `docs/05-65ce02-4510.md`, on random states and every opcode, compared cycle by cycle, the 20-bit address
   and the mapper state included; a model of the 4510 peripherals, compared clock by clock on random programs and
   random external inputs, every output and every register read included. Each check has a negative control that must
   fail. 65CE02 and 4510 CPU side: 76,800 cases each, no difference. 4510 peripherals: 30 programs, 3,041 register reads
   compared clock by clock, no difference. The negative controls fail as required.
3. **The opcode-fetch option** — random programs run with and without encryption, with interrupts and RDY, must give
   the same bus on every cycle: for each of the two transformations 200 programs of 4,000 cycles, 800,000 cycles
   compared, no difference; both negative controls of each fail. Chosen at run time (`OPC_RT`): 2,000,000 cycles in
   each of 4 configurations with the ports switching between none, rule A, rule B and random values; with the ports
   at the parameters' rule the core is identical to the parameters.
4. **Savestate** — for every family: a running core is photographed at a random cycle, a second core in another state
   loads the image, and the two must stay identical: 1,950 restores on NMOS, WDC, 65816, HuC6280, 65CE02, 4510 and
   `rm4510`, none differs. Altered images: 643 of 650 diverge; the other 7 alter bits that are overwritten or not read
   before the run ends.
5. **Block and execution benches** of each family, written from the documents, with directed tests of interrupts,
   RDY, reset, the HuC6280 timer and block transfers, the 65816 `WAI`, `STP` and ABORT, the 4510 peripherals; the
   decode bench also alters every decoded field and must see each change. Every bench runs on another copy of the RTL
   when `RM6502_RTL` points to it: that is how deliberately broken copies were used to check that the benches fail.

## Reproducing the tests

You need **Verilator** (5.x), a C++ toolchain and **Python 3**; the scripts were run in the MSYS2 mingw64 shell.

```sh
cd sim
sh get_sst.sh      # once: the SingleStepTests vectors
make test
```

```
decode       PASS       11s   PASS (0 errors)
core         PASS       30s   ALL PASS
cmos         PASS       71s   ALL PASS
huc          PASS       72s   ALL PASS
816          PASS       27s   ALL PASS
nv           PASS       64s   ALL PASS
xf           PASS       46s   ALL PASS
xr           PASS       52s   ALL PASS
ce02         PASS       24s   ALL PASS (MAP 0 1)
4510         PASS       58s   ALL PASS (4526 4511 4510 4510n 4510i)
sst65x02     PASS      189s   ALL PASS (NMOS, 2A03, WDC, Rockwell)
sst65816     PASS      123s   tests 254400 mismatched 0 (opcode/mode pairs with mismatches 0) PASS
model65ce02  PASS       35s   ALL PASS (65CE02, 4510)
rm4510       PASS       73s   ALL PASS (rm4510)
opcodexf     PASS       26s   ALL PASS (rules A and B)
savestate    PASS       76s   ALL PASS (7 modules)
nmosvar      PASS       31s   ALL PASS (5 variants)
total 1010s
RESULT: ALL PASS
```

About 17 minutes in all, plus the download of the vectors (about 8 GB) the first time.

`sim/README.md` describes each bench.

## What is not here

- **No system.** These are CPUs and the on-chip logic of their parts: no memory, no video, no PSG of the HuC6280, no
  DMA or arithmetic units of the SNES 5A22.
- **No high impedance.** Inside an FPGA a released bus becomes an enable output (`addr_en`) for the system.
- **Not proven on silicon**: the constants of ANE and LXA (a parameter, they differ between chips), the unstable
  stores that depend on the high byte of the address, `WAI` and `STP` of the W65C02S (no test vectors), and the bus
  cycle by cycle of the HuC6280, the 65CE02 and the 4510, which no document gives: there rm6502 follows the choices
  written in `docs/`. `HAS_ROR` = 0, for the parts made before June 1976 without `ROR`, is a placeholder outside the
  tests: what those parts do with the `ROR` opcodes is not documented.

## Documentation

`docs/` describes the core as built, one file per subject:

| File | What it covers |
|---|---|
| `00-sources.md` | the sources, how each is classified, what was not used |
| `01-nmos.md` | NMOS 6502: registers, instructions, the bus cycle by cycle, reset, interrupts, undocumented opcodes, variants |
| `02-cmos.md` | the 65C02 parts and their differences |
| `03-huc6280.md` | HuC6280: MPR, own instructions, interrupts, timer, the bus |
| `04-65816.md` | W65C816S: modes, bus signals, interrupts, reset, ABORT |
| `05-65ce02-4510.md` | 65CE02 and 4510: the bus chosen, `MAP` and the mapper, the peripherals and their timing rules |
| `06-integration.md` | ports, parameters, savestate, wrappers |

The code and its comments are the normative description; the documents explain the reasoning.

## License

rm6502 is Copyright (c) 2026 Umberto Parisi (rmonic79). It is released under the **GNU General Public License, version
3 or (at your option) any later version**: the full text is in [LICENSE](LICENSE), and every source file carries the same
notice.

For use without the obligations of the GPL — for example in a closed-source product — a **commercial license** is
available from the author, who can also be contacted for other licensing needs: rmonic79 on GitHub.
