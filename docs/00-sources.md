# 00 — Sources

Where every fact in these documents comes from, for the whole family: NMOS (6502, 6507, 6510/8500/8502, 6508,
6509, 2A03/2A07), CMOS 65C02 (WDC, Rockwell, GTE, Synertek), HuC6280, 65CE02/4510 and 65816.

The documents themselves are copyrighted by their publishers and are not redistributed here; this register is.

---

## 1. Classes of sources

Four classes, in decreasing weight, and nothing else:

1. **Manufacturer documentation** — data sheets, hardware and programming manuals (§2).
2. **Published observations of the chip** — descriptions of behaviour observed on silicon or on a transistor-level
   simulation of the die, with declared provenance (§3).
3. **Books and articles** (§4).
4. **Test data** — SingleStepTests (§5). Used as test vectors and, where the documents above are silent, as the
   behaviour to follow; never as code.

Where the sources contradict each other the stronger class wins, and the document says so. Where they are silent, the
document says that too, and states what rm6502 does there: those choices are marked in the text (see §7).

## 2. Manufacturer documentation

Tags used in the other documents are in brackets.

### NMOS

| Tag | Document | What it is used for |
|---|---|---|
| [HM] | MOS Technology, *MCS6500 Microcomputer Family Hardware Manual*, publication 6500-10A, January 1976 | **The bus, cycle by cycle**: Appendix A, *Summary of Single Cycle Execution* — address, data and R/W for every addressing mode; SYNC, S.O., RDY, reset and interrupt timing |
| [PM] | MOS Technology, *MCS6500 Microcomputer Family Programming Manual*, publication 6500-50A, second edition, rev. A, January 1976 | **The instruction set**: Appendix B (instructions, bytes, cycles), D (opcode matrix), E (addressing modes with bus examples), H (binary and decimal arithmetic) |
| [MOS] | MOS Technology data sheets of the 6500 series (1975, 1976, 1980, 1985 editions) | pins and timing of each member, 6507 |
| [6510] | MOS Technology, *6510 Microprocessor with I/O*, November 1982 and an undated edition | the on-chip port at `0000`/`0001` |
| [6508], [6509] | MOS Technology data sheets of the 6508 and 6509 | on-chip RAM and port (6508), bank registers (6509) |

Second-source NMOS documents (Synertek, Rockwell) were used only as cross-checks. No manufacturer document of the
Ricoh 2A03/2A07 was found.

### CMOS

| Tag | Document | What it is used for |
|---|---|---|
| [WDC02] | Western Design Center, *W65C02S 8-bit Microprocessor*, data sheet of 8 April 2022 | Table 7-1, the differences from the NMOS part (undefined opcodes as NOPs with bytes and cycles, read-modify-write, `JMP (ind)`, decimal mode, reset, RDY, BRK); `WAI`, `STP`; bit instructions |
| [R65C02] | Rockwell, *R65C02, R65C102 and R65C112 Microprocessors*, document 29651N52, rev. 6, June 1987 | new opcodes (Table 2-3), differences (Table 4), the opcode matrix with bytes and cycles |
| [GTE] | GTE/CMD, *G65SCxxx Microprocessor Family* data sheet | Table V, NOPs with bytes and cycles; reset writing PC and P |

### HuC6280

| Tag | Document | What it is used for |
|---|---|---|
| [HuS] | Hudson Soft / NEC, *HuC6280 Software Manual* | the 89 instructions, flags, bytes and cycles; block transfers `17 + 6n`; `ST0`-`ST2`, `TAM`, `TMA` |
| [HuH] | Hudson Soft / NEC, *HuC6280 Hardware Manual* | block transfer registers, interrupt sampling in the last cycle, `BRK` and IRQ2 on vector `FFF6`, timer, interrupt controller, ports, `CSL`/`CSH` |

### 65CE02 and 4510

| Tag | Document | What it is used for |
|---|---|---|
| [CE] | Commodore Semiconductor Group, *65CE02 Microprocessor*, "Preliminary", 11/88 | registers, addressing modes, new instructions, the opcode matrix with bytes and cycles, fixed cycle counts, interrupts after one-cycle instructions, reset |
| [45] | Commodore Semiconductor Group, *4510 Microprocessor*, drawing 390490, rev. 1, "Advance Engineering Release" | `MAP` and the memory mapper, the two I/O cores (ports, timers, time-of-day clocks, serial ports, interrupt control), the UART, port E, the fast serial mode, power-on reset, RESTORE |
| [6526] | Commodore Semiconductor Group, *6526 Complex Interface Adapter* data sheet (2001 retyped edition) | two details of the I/O cores that [45] leaves open, each marked where used |

### 65816

| Tag | Document | What it is used for |
|---|---|---|
| [816] | Western Design Center, *W65C816S 8/16-bit Microprocessor*, data sheet of 13 March 2024 | **the primary source**: Table 5-7, the bus cycle by cycle with VPB, MLB, VDA and VPA, and its notes; the caveats of chapter 7 (stack and direct page in emulation mode, ABORT, M and X outputs, `MVN`/`MVP`, `WAI`, `STP`, interrupt priority) |
| [G816] | GTE/CMD, *G65SC802/G65SC816* data sheet, and the 1987 GTE Microcircuits Data Book | cross-check of emulation and native mode, interrupt sequence |

## 3. Published observations of the chip

| Tag | Source | What it is used for |
|---|---|---|
| [V65] | The Visual6502 wiki: pages on interrupt recognition and its timing, on unsupported opcodes, and on opcode `8B` | behaviour of the NMOS part observed in a transistor-level simulation built from photographs of the die: the cycle in which interrupts are recognised, the hijacking of `BRK`, the values of the unstable opcodes on different chips |

## 4. Books, articles and other texts

| Tag | Source | What it is used for |
|---|---|---|
| [BT] | Brad Taylor, *2A03 technical reference* | the 2A03 is an NMOS 6502 without decimal mode |
| [C65] | Commodore, *System Specification for C65*, F. Bowen, 1 March 1991, section 2.3 | what the 4510 contains |
| [BYTE] | S. Hendrix, *The CMOS 6502*, BYTE, December 1983 | the NMOS defects corrected in the CMOS parts |

## 5. Test data

| Suite | Covers | Licence | Use |
|---|---|---|---|
| SingleStepTests 65x02 | 6502, nes6502 (2A03), wdc65c02, rockwell65c02, synertek65c02: 10,000 cases per opcode, with every bus cycle | MIT | test vectors (`sim/get_sst.sh` downloads them); where the documents are silent, the behaviour followed |
| SingleStepTests 65816 | native and emulation mode, every opcode, every bus cycle | MIT | as above |

The vectors are produced by software models of the CPUs, not by silicon; they are used as behaviour (state before,
state after, the bus in between), never as code, and are not redistributed in this repository.

## 6. What was not used

- **No source code of any existing core or emulator of these CPUs**, under any licence, and no listing or comment
  taken from one.
- No opcode maps, wikis or summaries without traceable provenance.
- No binaries read as a behavioural reference. The transformation of the opcode fetch (`06-integration.md` §9)
  was derived by analysing program data, with tools written for the purpose.

## 7. Where the sources are silent

Every document states, in place, what the sources do not say and what rm6502 does there. The main cases:

- the NMOS bus in the extra cycles of taken branches and the cycle in which interrupts are recognised
  (`01-nmos.md`);
- the bus of the HuC6280 cycle by cycle, which neither Hudson manual gives (`03-huc6280.md`);
- the 65CE02 and 4510 bus cycle by cycle, absent from both documents, and the timing details of the 4510
  peripherals (`05-65ce02-4510.md`);
- the behaviour of the 2A03 beyond the absence of decimal mode (`01-nmos.md`).

Where behaviour was settled during development by comparison rather than by a document, the documents state the
behaviour adopted, not the comparison.
