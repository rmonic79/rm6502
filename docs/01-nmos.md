# 01 — NMOS 6502 and its variants

Registers, instructions, the bus cycle by cycle, reset and interrupts, the undocumented opcodes, and the variants
(6507, 6510/8500/8502, 6508, 6509, 2A03/2A07). Sources and tags: `00-sources.md`. "Chosen" marks behaviour the
sources do not fix; it is what rm6502 does.

Opcode table: `data/nmos_opcode.tsv` (151 documented opcodes: mnemonic, mode, bytes, cycles, flags) and
`data/nmos_opcode_256.tsv` (all 256 positions).

---

## 1. Registers

| Register | Bits | Notes | Source |
|---|---|---|---|
| A, X, Y | 8 | | [PM] 91-92 |
| S | 8 | stack at `0100`-`01FF`; points to the next free location: write then decrement, increment then read | [PM] 119, 122, 138 |
| PC | 16 | | [PM] 17 |
| P | 8 | bits 7..0 = `N V - B D I Z C` | [PM] 35 |

- **Bit 5** is not used; it is pushed as 1.
- **B is not a stored bit.** `PLP` and `RTI` ignore bits 4 and 5 of the byte they pull. In the pushed byte B is 1 for
  `BRK` and `PHP`, 0 for IRQ and NMI ([PM] 160; [V65]).
- **I** is set by reset, IRQ, NMI and `BRK` ([PM] 36, 144, 147, App. B).
- **D** is changed only by `SED`, `CLD`, `PLP`, `RTI`; an interrupt does not change it; after reset it is undefined in
  the documents ([PM] 37; [WDC02] Table 7-1). Chosen: reset leaves it unchanged.

## 2. Instructions and flags

The opcode table was transcribed three times from [PM] (App. B, C and D) and compared: the three agree on all 151
opcodes except for printing details, resolved as follows.

| Opcode | Point | Value used | Reason |
|---|---|---|---|
| `11`, `31`, `51` | (zp),Y read: page-crossing cycle | 5, +1 on page crossing | [HM] A.2.7 |
| `00` BRK | cycles missing in App. C | 7 | [HM] A.5.4 |
| branches | legends differ | 2, +1 if taken, +1 more on page crossing | [PM] 80 |

`BRK` is one byte but pushes `PC + 2` ([PM] 160-161). `ROR` exists only on chips made after June 1976 ([PM] 167,
220; [HM] 174).

| Group | N | Z | C | V |
|---|---|---|---|---|
| loads, transfers (not `TXS`), `INC`/`DEC`, `AND`/`ORA`/`EOR`, `PLA` | bit 7 | = 0 | | |
| `ASL`, `ROL` | bit 7 | = 0 | input bit 7 | |
| `LSR` | **0** | = 0 | input bit 0 | |
| `ROR` | input C | = 0 | input bit 0 | |
| `CMP`, `CPX`, `CPY` | bit 7 of R − M | R = M | R ≥ M | |
| `BIT` | bit 7 of M | (A ∧ M) = 0 | | bit 6 of M |
| `ADC`, `SBC` binary | bit 7 | = 0 | carry / no borrow | signed overflow |

Sources: [PM] 18-31, 36-40, 56-60, 165-167, App. B. The pin S.O. can also set V ([HM] 57).

**Decimal mode** (D = 1) affects only `ADC` and `SBC` ([PM] 37); there are no extra cycles. N, V and Z are called
"invalid" by [WDC02]; rm6502 defines them as below, which is what the SingleStepTests vectors show on all 65,536
operand pairs, non-BCD digits included:

- **ADC**: L = (A ∧ 0F) + (M ∧ 0F) + C; if L ≥ 10, L = ((L + 6) ∧ 0F) + 10h. T = (A ∧ F0) + (M ∧ F0) + L.
  N = bit 7 of T; V = bit 7 of ¬(A ⊕ M) ∧ (A ⊕ T); **Z from the binary sum**. If T ≥ A0h, T = T + 60h. Result
  = T ∧ FF; C = (T ≥ 100h).
- **SBC**: N, V, Z, C **from the binary subtraction**. Result: L = (A ∧ 0F) − (M ∧ 0F) + C − 1; if L < 0,
  L = ((L − 6) ∧ 0F) − 10h. T = (A ∧ F0) − (M ∧ F0) + L; if T < 0, T = T − 60h.

## 3. Addressing rules

- zp,X, zp,Y and (zp,X) stay in page zero, including the second pointer byte of (zp,X) ([PM] 96, 99).
- (zp),Y with the pointer at `FF` reads its high byte from `0000` ([HM] 172).
- `JMP (ind)` does not carry into the high byte of the pointer: `xxFF` reads `xx00` ([PM] 157; [WDC02]).
- Branch offsets are signed and added to the address of the next instruction ([PM] 49-50, App. H).

## 4. The bus, cycle by cycle

Source: [HM] Appendix A; examples from [PM]. T0 is the opcode fetch (SYNC = 1); every instruction ends by fetching
the next opcode, which is not listed. "dummy" = the read happens on the bus and the data is ignored.

Three places where Appendix A is ambiguous, and how rm6502 reads them:

1. **High byte in the dummy cycle** of indexed accesses: [HM] writes "BAH + C"; it is **BAH without carry** ([PM]
   93, 240, example 6.7; [PM] 243, example 6.12; [HM] A.3.6; [PM] 168, example 10.3).
2. **Taken branches**: [HM] A.5.8 shows the already-added address in T2 and no read of PC + 2. rm6502 follows the
   numbered sequences of [PM] 5.7-5.9, which the [V65] state-machine notes and the SingleStepTests vectors agree
   with.
3. **Page zero**: the high byte `00` of indexed page-zero cycles is implied by the mode ([PM] 96).

### Read

| Mode | T1 | T2 | T3 | T4 | T5 | Cycles |
|---|---|---|---|---|---|---|
| implied, accumulator | R PC+1 dummy | | | | | 2 |
| # | R PC+1 | | | | | 2 |
| zp | R PC+1 | R 00,ADL | | | | 3 |
| zp,X / zp,Y | R PC+1 | R 00,BAL dummy | R 00,BAL+i | | | 4 |
| abs | R PC+1 | R PC+2 | R ADH,ADL | | | 4 |
| abs,X / abs,Y | R PC+1 | R PC+2 | R BAH,BAL+i | (page crossed) R BAH+1,BAL+i | | 4, 5 |
| (zp,X) | R PC+1 | R 00,BAL dummy | R 00,BAL+X | R 00,BAL+X+1 | R ADH,ADL | 6 |
| (zp),Y | R PC+1 | R 00,IAL | R 00,IAL+1 | R BAH,BAL+Y | (page crossed) R BAH+1,BAL+Y | 5, 6 |

### Write (`STA`, `STX`, `STY`)

| Mode | T1 | T2 | T3 | T4 | T5 | Cycles |
|---|---|---|---|---|---|---|
| zp | R PC+1 | W 00,ADL | | | | 3 |
| zp,X / zp,Y | R PC+1 | R 00,BAL dummy | W 00,BAL+i | | | 4 |
| abs | R PC+1 | R PC+2 | W ADH,ADL | | | 4 |
| abs,X / abs,Y | R PC+1 | R PC+2 | R BAH,BAL+i dummy | W ADH,ADL | | 5 |
| (zp,X) | R PC+1 | R 00,BAL dummy | R 00,BAL+X | R 00,BAL+X+1 | W ADH,ADL | 6 |
| (zp),Y | R PC+1 | R 00,IAL | R 00,IAL+1 | R BAH,BAL+Y dummy | W ADH,ADL | 6 |

The dummy cycle of indexed writes is always there, page crossing or not ([HM] 172-174).

### Read-modify-write (`ASL`, `LSR`, `ROL`, `ROR`, `INC`, `DEC`)

| Mode | T1 | T2 | T3 | T4 | T5 | T6 | Cycles |
|---|---|---|---|---|---|---|---|
| zp | R PC+1 | R 00,ADL | W old | W new | | | 5 |
| zp,X | R PC+1 | R 00,BAL dummy | R 00,BAL+X | W old | W new | | 6 |
| abs | R PC+1 | R PC+2 | R ADH,ADL | W old | W new | | 6 |
| abs,X | R PC+1 | R PC+2 | R BAH,BAL+X dummy | R ADH,ADL | W old | W new | 7 |

Two writes: the first writes back the value read ([HM] 175-176; [V65]). abs,X always takes 7 cycles ([HM] A.4.4).

### Stack and jumps

| Instruction | T1 | T2 | T3 | T4 | T5 | T6 | Cycles |
|---|---|---|---|---|---|---|---|
| `PHA`, `PHP` | R PC+1 dummy | W S | | | | | 3 |
| `PLA`, `PLP` | R PC+1 dummy | R S dummy | R S+1 | | | | 4 |
| `JSR` | R PC+1 (ADL) | R S dummy | W S ← PCH | W S−1 ← PCL | R PC+2 (ADH) | | 6 |
| `RTS` | R PC+1 dummy | R S dummy | R S+1 (PCL) | R S+2 (PCH) | R PCH,PCL dummy | | 6 |
| `RTI` | R PC+1 dummy | R S dummy | R S+1 (P) | R S+2 (PCL) | R S+3 (PCH) | | 6 |
| `BRK` | R PC+1 dummy | W S ← PCH | W S−1 ← PCL | W S−2 ← P | R vector | R vector+1 | 7 |
| `JMP abs` | R PC+1 | R PC+2 | | | | | 3 |
| `JMP (ind)` | R PC+1 | R PC+2 | R IAH,IAL | R IAH,IAL+1 | | | 5 |

`S` = `01,S`. `JSR` pushes the address of its **last** byte; `RTS` puts it on the bus and increments it ([PM] 122,
124; [HM] 177, 179). Branches ([PM] 75-80):

| Case | T0 | T1 | T2 | T3 | then |
|---|---|---|---|---|---|
| not taken (2) | opcode | offset | — | — | opcode at PC+2 |
| taken, same page (3) | opcode | offset | R PC+2 dummy | — | opcode at target |
| taken, page crossed (4) | opcode | offset | R PC+2 dummy | R PCH, PCL+offset dummy | opcode at target |

In the third case the high byte of T3 is the one **before** the carry ([PM] example 5.9).

### SYNC and RDY

- SYNC is high for the whole opcode fetch cycle, never during writes ([HM] 57-58).
- RDY low stops the processor in the current read cycle; a write cycle completes and the stop happens at the **next
  read** ([HM] 50; [WDC02]). While RDY is low the address is held and the read repeats.

## 5. Reset

Seven cycles, then the opcode fetch ([PM] 143, example 9.1): two reads, three reads of the stack at `01,S`,
`01,S−1`, `01,S−2` (the writes of an interrupt sequence, suppressed), then `FFFC`, `FFFD`. S ends 3 lower ([PM]
143; [GTE]; [V65]). I is set ([PM] 144); the other registers are "any random condition" in the documents ([PM] 142;
[HM] 53). Chosen: A, X, Y and D unchanged.

The documents disagree on how long after the release of RES the vector is fetched ("one cycle", "seven cycles",
"delay 6 cycles": [PM] 142-143; [HM] 53). Chosen: `FFFC` is read in the sixth cycle after the first cycle with RES
high, whatever the length of the reset pulse. While RES is low, writes are suppressed ([PM] 142).

## 6. Interrupts

| Event | Vector | |
|---|---|---|
| NMI | `FFFA`, `FFFB` | falling edge; one recognition per edge ([HM] 40, 51; [PM] 158-159) |
| RES | `FFFC`, `FFFD` | |
| IRQ, `BRK` | `FFFE`, `FFFF` | IRQ: low level, enabled by I = 0 ([HM] 38, 51) |

Priority: RES, NMI, IRQ ([PM] 159). The IRQ and NMI sequences take 7 cycles like `BRK`, but the PC is not
incremented: the first two cycles both read PC, and PC is pushed ([PM] 147). B = 0 in the pushed byte; I is set in
the cycle that reads the vector ([PM] 147).

**When the line is looked at** ([V65], *Interrupt Recognition*): the line must be low in phase 2 of the **second to
last** cycle of the instruction; low only in the last cycle is too late, and the interrupt follows the next
instruction. Branches:

| Branch | Line low in phase 2 of |
|---|---|
| not taken (2 cycles) | T0, the opcode fetch |
| taken, same page (3 cycles) | **T0 only**: so the interrupt can come one instruction later |
| taken, page crossed (4 cycles) | T2 or T0 |

`CLI`, `SEI` and `PLP` change the mask as seen by the next instruction's recognition; `RTI` changes it at once
([V65], *Timing of Interrupt Handling*).

**NMI during an IRQ or `BRK` sequence** ([PM] 158-159; [WDC02]; [V65], *Hijacking*):

| When the NMI line falls | Effect |
|---|---|
| by the end of T3, the push of PCL | the NMI vector is fetched (both bytes) |
| from T4 on | the IRQ/`BRK` vector; the NMI is served after the first instruction of the handler, if the line is still low |
| as above, but the line is high again before the handler's first opcode fetch | the NMI is lost |

If the NMI hijacks a `BRK`, B in the pushed byte stays 1. The vector is never split between NMI and IRQ.

Pulses outside the specification: [HM] 51 asks for NMI low for at least two cycles; rm6502 also recognises a
one-cycle pulse. An S.O. falling edge in the cycle in which `CLV` clears V: chosen, V = 1.

## 7. Undocumented opcodes

The manufacturer calls the 105 unassigned opcodes "Future Expansion" ([PM] 231-234). rm6502 implements all of them;
their effects and bus cycles below match the SingleStepTests vectors on every opcode.

**Read-modify-write plus ALU** (bus as the RMW above; (zp,X) and (zp),Y take 8 cycles, abs,X and abs,Y 7):

| Name | Opcodes | Effect | Flags |
|---|---|---|---|
| SLO | `03 07 0F 13 17 1B 1F` | ASL M; A = A ∨ M | N, Z from A; C from ASL |
| RLA | `23 27 2F 33 37 3B 3F` | ROL M; A = A ∧ M | N, Z from A; C from ROL |
| SRE | `43 47 4F 53 57 5B 5F` | LSR M; A = A ⊕ M | N, Z from A; C from LSR |
| RRA | `63 67 6F 73 77 7B 7F` | ROR M; then ADC M (C from ROR) | as ADC, decimal too |
| DCP | `C3 C7 CF D3 D7 DB DF` | DEC M; CMP M | as CMP |
| ISB | `E3 E7 EF F3 F7 FB FF` | INC M; SBC M | as SBC, decimal too |

**Other stable opcodes:**

| Name | Opcodes | Effect | Flags |
|---|---|---|---|
| SAX | `83 87 8F 97` | writes A ∧ X (`97`: zp,Y) | none |
| LAX | `A3 A7 AF B3 B7 BF` | A = X = M (`B7`: zp,Y; `BF`: abs,Y) | N, Z |
| LAS | `BB` abs,Y | A = X = S = M ∧ S | N, Z |
| ANC | `0B 2B` # | A = A ∧ imm | N, Z; C = N |
| ALR | `4B` # | A = (A ∧ imm) >> 1 | as LSR |
| ARR | `6B` # | t = A ∧ imm; A = ROR t. D = 0: N = input C, Z from A, C = bit 6, V = bit 6 ⊕ bit 5 of A | |
| SBX | `CB` # | X = (A ∧ X) − imm, no carry in | N, Z from X; C = no borrow |
| SBC | `EB` # | as `E9` | as SBC |
| NOP | `1A 3A 5A 7A DA FA` | implied, 2 cycles | none |
| NOP | `80 82 89 C2 E2` # | 2 cycles | none |
| NOP | `04 44 64` zp; `14 34 54 74 D4 F4` zp,X; `0C` abs; `1C 3C 5C 7C DC FC` abs,X | reads as §4, data ignored | none |

ARR with D = 1: t = A ∧ imm; r = (t >> 1) ∨ (C << 7); N = C, Z = (r = 0), V = bit 6 of (r ⊕ t). If (t ∧ 0F) + (t ∧ 1)
> 5, the low digit of r is increased by 6 (mod 16). If (t >> 4) + ((t >> 4) ∧ 1) > 5, r is increased by 60h and C = 1,
otherwise C = 0.

**Bus-dependent, unstable on silicon** ([V65]). H = high byte of the base address **before** indexing:

| Name | Opcodes | Bus | Data written |
|---|---|---|---|
| SHA | `93` (zp),Y; `9F` abs,Y | dummy read, then write | A ∧ X ∧ (H+1) |
| SHS | `9B` abs,Y | as above | S = A ∧ X; writes S ∧ (H+1) |
| SHY | `9C` abs,X | as above | Y ∧ (H+1) |
| SHX | `9E` abs,Y | as above | X ∧ (H+1) |

If the index crosses a page, the high byte of the address written is the data written.

**ANE (`8B`) and LXA (`AB`)**: ANE: A = (A ∨ magic) ∧ X ∧ imm; LXA: A = X = (A ∨ magic) ∧ imm; N and Z from the
result. The magic constant depends on the chip; [V65] (*Opcode 8B*) reports FF, EE, FE and 00 on different parts,
some of them unstable. In rm6502 it is a parameter, `ANE_MAGIC` and `LXA_MAGIC`, default `EE`.

**Jam**: `02 12 22 32 42 52 62 72 92 B2 D2 F2` stop the processor until reset.

## 8. Variants

| Member | Differences | Source |
|---|---|---|
| 6503-6505, 6507, 6506, 6512 | fewer pins (address lines, no SYNC, S.O., NMI or IRQ on some): the system ties the missing inputs inactive and uses the address bits it needs | [HM] 47, 59, 61; [MOS] 1985 |
| 2A03 | NMOS 6502 **without decimal mode** ([BT]): `DECIMAL` = 0. D is still a bit of P; with D = 1, `ADC`, `SBC`, `RRA`, `ISB`, `EB` and `ARR` are binary, as the nes6502 vectors of SingleStepTests show | [BT] |
| 2A07 | no source; treated as the 2A03 | chosen |
| 6510, 8500, 8502 | on-chip port: module `rm6510` (§8.1) | [6510] |
| 6508 | 256 bytes of on-chip RAM and the port: module `rm6508` (§8.2) | [6508] |
| 6509 | bank registers: module `rm6509` (§8.3) | [6509] |

Chips before June 1976 have no `ROR`; the parameter `HAS_ROR` = 0 is a placeholder, outside the tests.

### 8.1 6510, 8500, 8502 port

Output register at `0001`, direction register at `0000`, each bit programmable (1 = output). With a bit set as input,
a read of `0001` returns the pin ([6510] 1982). Lines: 6510 P0-P5; 6510-1, 6510-2 P0-P7; 8502 P0-P6 (parameter
`PORT_BITS` = 6, 7 or 8). AEC low puts the address bus in high impedance; inside an FPGA it becomes an enable
output for the system.

Chosen where the data sheet is silent: after reset direction `00` (all inputs) and output `00`; a read of `0000`
returns the direction register; a bit without a pin reads the output register if it is an output and 1 if it is an
input; an access to `0000`/`0001` also takes place on the external bus, and a read takes its data from the internal
register.

### 8.2 6508

A 6502 with **256 bytes of RAM** present in both page 0 and page 1, and the 8-line port of the 6510 ([6508]). Chosen:
in both pages `xx00`/`xx01` are the port registers; accesses to the internal RAM also appear on the external bus, with
the internal data.

### 8.3 6509

P0-P3 select one of 16 banks of 64 KB ([6509]). The execution bank register is at `0000`, the indirect bank register
at `0001`, 4 bits each, `F` after reset; their upper four bits read 0. Only `LDA (zp),Y` (`B1`) and `STA (zp),Y`
(`91`) use the indirect bank, and only in the cycle that transfers the data. Chosen: the dummy cycle of `STA (zp),Y`
stays in the execution bank ("until data transfer is to occur").
