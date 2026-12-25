# 02 — CMOS 65C02: WDC, Rockwell, GTE and Synertek

What changes from the NMOS part (`01-nmos.md`, which holds for everything not said here). Sources and tags:
`00-sources.md`; [SST] = the SingleStepTests vectors `wdc65c02` and `rockwell65c02`. Opcode table:
`data/cmos_opcode.tsv`.

---

## 1. Variant per silicon

| | WDC W65C02S | Rockwell R65C02 | 65SC02 (GTE, Synertek) |
|---|---|---|---|
| `BBR`, `BBS`, `RMB`, `SMB` | yes | yes | **no** |
| `WAI`, `STP` | yes (`CB`, `DB`) | no | no |
| the other 27 new opcodes | yes | yes | yes |

In rm6502 these are parameter bits (`CMOS`, `HAS_BITS`, `HAS_WAI_STP`), not hard-wired variants.

## 2. Differences from the NMOS part

| Point | CMOS | Source |
|---|---|---|
| read-modify-write | reads, **reads again** the same address, writes once | [WDC02] Table 7-1; [SST] |
| RMW abs,X | `ASL`/`LSR`/`ROL`/`ROR`: 6 cycles (7 on page crossing); `INC`/`DEC` always 7 | [SST]; [WDC02] says "six" for all (§6) |
| indexed read, page crossed | the extra cycle re-reads the last operand byte, not the wrong address | [WDC02]; [SST] |
| indexed write | the same extra cycle, always | [SST] |
| `JMP (ind)` | 6 cycles, no page defect; with the pointer at `xxFF` an extra cycle reads in the old page | [WDC02]; [SST] |
| `ADC`, `SBC` decimal | **+1 cycle**, N, V, Z valid | [WDC02] |
| D after reset and interrupts | 0 | [WDC02] |
| interrupt during `BRK` | `BRK` completes, then the interrupt is taken (on the NMOS part the `BRK` vector is lost) | [WDC02] |
| RDY during a write | stops writes too | [WDC02] |
| reset | 7 cycles; RES low for at least 2 | [WDC02] |
| `WAI` | `CB`, 3 cycles; waits for IRQ, NMI or RES; with I = 1 continues with the next instruction | [WDC02] |
| `STP` | `DB`, stops until RES | [WDC02] |

**Decimal `ADC`**: result, C and V as on the NMOS part; **N and Z from the result**. **Decimal `SBC`**:
t = A − M − (1 − C); if t < 0, t − 60h; if the low digit difference is negative, t − 6; N and Z from t; C and V from
the binary subtraction. Both match [SST].

## 3. New opcodes

| Instruction | Modes (opcodes) |
|---|---|
| `BRA` | rel (`80`) |
| `PHX`, `PHY`, `PLX`, `PLY` | `DA`, `5A`, `FA`, `7A` |
| `STZ` | zp `64`, zp,X `74`, abs `9C`, abs,X `9E` |
| `TSB`, `TRB` | zp `04`, `14`; abs `0C`, `1C`: Z from A ∧ M; `TSB` writes A ∨ M, `TRB` writes M ∧ ¬A |
| `INC A`, `DEC A` | `1A`, `3A` |
| `BIT` | # `89` (Z only), zp,X `34`, abs,X `3C` |
| (zp) | `12 32 52 72 92 B2 D2 F2`: `ORA`, `AND`, `EOR`, `ADC`, `STA`, `LDA`, `CMP`, `SBC`; 5 cycles |
| `JMP (abs,X)` | `7C`, 6 cycles |
| `RMB0-7`, `SMB0-7` zp | `07 17 … 77`, `87 … F7`, 5 cycles: read, read again, write |
| `BBR0-7`, `BBS0-7` zp,rel | `0F …`, `8F …`: 5 cycles; +1 if taken, +1 more on page crossing |

Bus: `BBR`/`BBS`: `PC, PC+1, zp, zp, PC+2`; taken `+ PC+3`; on page crossing `PC+3` is read again.
`JMP (abs,X)`: `PC, PC+1, PC+2, PC+1, abs+X, abs+X+1` (the fourth cycle is an extra read). Both match [SST].

## 4. Undefined opcodes: NOPs

| Opcodes | Bytes | Cycles | Source |
|---|---|---|---|
| `02 22 42 62 82 C2 E2` | 2 | 2 | [WDC02], [GTE] |
| `44` | 2 | 3 | as above |
| `54 D4 F4` | 2 | 4 | as above |
| `5C` | 3 | 8 | [WDC02], [GTE] (§6) |
| `DC FC` | 3 | 4; bus `PC, PC+1, PC+2, PC+2` | [WDC02], [GTE] for the cycles; [SST] for the bus |
| `X3`, `XB` (and `X7`, `XF` without the bit instructions) | 1 | 1 | [WDC02], [GTE] |

## 5. Where the sources are silent or disagree

| Point | Situation | rm6502 |
|---|---|---|
| `5C` | 8 cycles in [WDC02] and [GTE], 4 in [SST] | 8 cycles (the manufacturers); the five cycles after `PC, PC+1, PC+2` are chosen and outside the tests |
| address of the extra cycle of decimal `ADC`/`SBC` # | [SST] uses an arbitrary constant | chosen, outside the tests |
| RMW abs,X, same page | [WDC02] "six"; the 2000 edition of the data sheet "7"; [SST] 6 for shifts and rotates, 7 for `INC`/`DEC` | as [SST] |
| `WAI`, `STP` | no test vectors | from [WDC02]; checked by the benches written from this document |
