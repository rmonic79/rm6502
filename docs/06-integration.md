# 06 — Integration

How to put rm6502 in a design: the ports, the parameters, the savestate, and the modules that wrap the CPU for the
chips that have more than a CPU on the die (`rm6280`, `rm6510`, `rm6508`, `rm6509`, `rm4510`).

---

## 1. Ports of `rm6502`

| Port | Dir | Meaning |
|---|---|---|
| `clk` | in | the only clock domain |
| `cen` | in | one pulse = **one bus cycle** (phase 1 + phase 2). No pulse = everything holds |
| `rst` | in | active high, synchronous; acts also without `cen`. Equivalent to RES low on the pin: on release the reset sequence runs |
| `addr[15:0]`, `rw`, `sync` | out | registered, valid for the whole cycle; `rw` 1 = read |
| `addr_hi[7:0]` | out | bits 23-16 of the physical address: the bank of the 65816, A20-A16 of the HuC6280 after the MPRs, A19-A16 of the 4510 after the mapper; 0 otherwise |
| `data_out[7:0]` | out | valid in cycles with `rw` = 0 |
| `data_in[7:0]` | in | read on the `cen` that closes the cycle; not used in write cycles |
| `irq_n`, `nmi_n`, `so_n` | in | as the pins, sampled on the `cen` that closes the cycle |
| `rdy` | in | 1 = run. 0 stops read cycles (NMOS) or all cycles (CMOS, 65816, 65CE02) |
| `vma` | out | 1 = the cycle accesses memory; 0 = internal cycle (HuC6280; on the other variants as `vda` ∨ `vpa`) |
| `hsm` | out | HuC6280 speed of the current cycle (1 = high) |
| `irq1_n`, `tiq_n` | in | HuC6280 IRQ1 and timer requests, already masked by `rm6280`; `irq_n` is IRQ2 |
| `vda`, `vpa`, `vpb`, `mlb`, `emu`, `mx[1:0]`, `abort_n` | | 65816: valid data / program address, vector pull, memory lock, E, the M and X flags, ABORT |
| `ind` | out | 1 in the data cycle of `LDA (zp),Y` (`B1`) and `STA (zp),Y` (`91`); used by `rm6509` |
| `map_n` | out | 4510: MAP/, 0 in accesses to a mapped block; 1 otherwise |
| `ss_load`, `ss_din`, `ss_dout` | | savestate (§3) |

Inputs a variant does not have are ignored; outputs it does not have take the value of the column "otherwise" of the
documents (for example `vpb` = 1, `mlb` = 1, `emu` = 1, `mx` = `11` when the 65816 is not selected). Members with fewer
pins (6503-6507, 6506, 6512) need no RTL of their own: tie the missing inputs inactive and use the address bits needed.

## 2. Parameters

Differences between silicon parts are parameter bits; a part is a combination of them.

| Parameter | Values | Effect |
|---|---|---|
| `DECIMAL` | 1 / 0 | 0 = 2A03: `ADC` and `SBC` always binary; D is still a bit of P |
| `ANE_MAGIC`, `LXA_MAGIC` | 8 bits | the constant of the unstable opcodes `8B` and `AB`, default `EE` (`01-nmos.md` §7) |
| `HAS_ROR` | 1 / 0 | default 1; 0 = chips before June 1976 (a placeholder, outside the tests) |
| `CMOS` | 0 / 1 | 65C02 core (`02-cmos.md`) |
| `HAS_BITS` | 0 / 1 | `BBR`, `BBS`, `RMB`, `SMB` (WDC, Rockwell) |
| `HAS_WAI_STP` | 0 / 1 | `WAI`, `STP` (WDC) |
| `HUC` | 0 / 1 | HuC6280 CPU (used inside `rm6280`) |
| `VDC_WAIT` | 0 / 1 | HuC6280: one extra internal cycle after accesses to physical `1FE000-1FE7FF`, default 1 |
| `C816` | 0 / 1 | 65816 |
| `CE02` | 0 / 1 | 65CE02; requires `CMOS` = 1, `HAS_BITS` = 1, `HAS_WAI_STP` = 0 |
| `MAP` | 0 / 1 | 4510 CPU: `5C` = `MAP` and the mapper; requires `CE02` = 1 |
| `OPC_XF`, `OPC_PERM`, `OPC_COND`, `OPC_AMASK` | | transformation of the opcode fetch (§9) |

Combinations are checked at elaboration: an invalid one is an elaboration error.

| Part | Module and parameters |
|---|---|
| NMOS 6502, 6507, … | `rm6502` with defaults |
| 2A03, 2A07 | `rm6502`, `DECIMAL` = 0 |
| 6510, 8500, 8502 | `rm6510` (§6) |
| 6508 | `rm6508` (§6) |
| 6509 | `rm6509` (§6) |
| W65C02S | `rm6502`, `CMOS` = 1, `HAS_BITS` = 1, `HAS_WAI_STP` = 1 |
| R65C02 | `rm6502`, `CMOS` = 1, `HAS_BITS` = 1 |
| G65SC02, SY65C02 | `rm6502`, `CMOS` = 1 |
| HuC6280 | `rm6280` (§4) |
| W65C816S | `rm6502`, `C816` = 1 |
| 65CE02 | `rm6502`, `CE02` = 1, `CMOS` = 1, `HAS_BITS` = 1 |
| 4510 | `rm4510` (§8) |

## 3. Savestate

`ss_dout` is the state (wires on the registers), readable at any time. `ss_load` = 1 for **one** clock with `cen` = 0
loads `ss_din`; `ss_load` wins over `cen`, `rst` wins over everything. **Every** flip-flop of the chip is in the chain.
The width depends on the parameters and is given by functions of the package `rm6502_pkg`; the chip checks it at
elaboration. Each wrapper module chains the CPU and its own registers (the 6508 RAM included). The format is this
core's own.

## 4. HuC6280: `rm6280`

`rm6280` wraps `rm6502` (`HUC` = 1) and adds the timer, the interrupt controller and the ports K and O: the HuC6280
without the PSG (`03-huc6280.md`).

| Port | Dir | Meaning |
|---|---|---|
| `clk`, `rst` | in | as `rm6502` |
| `cen` | in | one pulse = one period of OSC1/3 (7.16 MHz with OSC1 at 21.48 MHz). A CPU cycle lasts 1 period at high speed, 4 at low speed; the timer counts periods |
| `cyc` | out | 1 in the period that closes a CPU cycle (when `data_in` is read) |
| `addr[20:0]`, `rw`, `vma`, `sync`, `data_out[7:0]`, `hsm` | out | from the CPU, registered, valid for the whole cycle |
| `data_in[7:0]` | in | external data, read when `cyc` = 1; for the internal registers `rm6280` provides it |
| `ce7_n`, `cek_n`, `cep_n`, `cer_n` | out | chip enables: video display controller `1FE000-1FE3FF`, video colour encoder `1FE400-1FE7FF`, PSG `1FE800-1FEBFF`, memory `000000-1FDFFF`; valid with `vma` = 1 |
| `irq1_n`, `irq2_n`, `nmi_n` | in | pins |
| `k_in[7:0]`, `o_out[7:0]` | in / out | ports K and O (O high after reset) |
| `ss_load`, `ss_din`, `ss_dout` | | savestate of the CPU and of `rm6280` together |

## 5. 65816

`rm6502` with `C816` = 1 (`04-65816.md`). `sync` = `vda` ∧ `vpa`; `vma` = `vda` ∨ `vpa`. `mx[1:0]` = `{M, X}`
as two outputs (the chip multiplexes them on one pin within the cycle). `irq_n`, `nmi_n`, `rdy` as above (RDY also
stops writes); `so_n` is ignored (the 65816 has no S.O.).

## 6. NMOS parts with on-chip registers: `rm6510`, `rm6508`, `rm6509`

- **`rm6510`** (parameter `PORT_BITS` = 6, 7 or 8; the parameters of `rm6502` pass through): the ports of `rm6502`
  plus `aec` (in) and `addr_en` (out, = `aec`), `p_out[7:0]` (output register), `p_dir[7:0]` (direction register, 1
  = output), `p_in[7:0]` (pins). Bits beyond `PORT_BITS` have no pin. Reads of `0000`/`0001` return internal data; the
  bus cycle takes place anyway.
- **`rm6508`**: as `rm6510` with `PORT_BITS` = 8, plus 256 bytes of internal RAM in page 0 and page 1 (`xx00`/`xx01`
  of those pages remain the port registers).
- **`rm6509`**: the ports of `rm6502` plus `p_bank[3:0]` (P0-P3): the execution bank, or the indirect bank in the
  cycle with `ind` = 1. Registers at `0000` (execution) and `0001` (indirect), 4 bits, `F` after reset; their upper
  bits read 0.

Behaviour: `01-nmos.md` §8.

## 7. 65CE02

`rm6502` with `CE02` = 1 (and `CMOS` = 1, `HAS_BITS` = 1). No extra port: the ports of the 65C02. `rdy` stops writes
too, `so_n` sets V. `5C` is `AUG`.

## 8. 4510: `MAP` and `rm4510`

The 4510's CPU is `rm6502` with `CE02` = 1 and `MAP` = 1: outputs `addr_hi[3:0]` (A19-A16 after the mapper) and
`map_n` (`05-65ce02-4510.md` §7). `rm4510` wraps it and adds the two I/O cores, the UART, port E, the fast serial
logic, RESTORE, power-on reset, AEC and DMA/ (`05-65ce02-4510.md` §8-9).

Parameters of `rm4510`: `ICRB_NMI` (0: ICRB on IRQ), `POR_TICKS` (6443181, 0.9 s at 7.15909 MHz; 0 = none),
`RESTORE_TICKS` (30068, 4.2 ms), `C1_DIV` (7), `TOD_DIV60` (102273), `TOD_DIV50` (101339). The dividers are parameters
so that timers and clocks can be tested in simulation; the defaults are those of the chip.

**Use constraint**: with `rm4510` a CPU cycle lasts at least **2 `clk` ticks** — `cen` is never 1 on two consecutive
edges (`bcen` is free) — and so does the cycle that resumes after a savestate load: the tick after the one with
`ss_load` = 1 has `cen` = 0. `io_n` must be valid in the tick before the one that closes the cycle, as it is with a
combinational decoder of the address. The extra tick is used to prepare the register read. `rm6502` and the other
modules have no such constraint.

| Port | Dir | Meaning |
|---|---|---|
| `clk`, `cen`, `bcen` | in | one domain; `cen` = CPU cycle; `bcen` = one pulse of BAUDCLK |
| `rst` | in | RESET/ from outside, active high |
| `extrst_n`, `rst_drv_n` | out | EXTRST/ and RESET/ driven by the power-on reset |
| `addr[15:0]`, `addr_hi[3:0]`, `rw`, `sync`, `map_n`, `data_out` | out | the CPU bus, 20-bit physical address |
| `addr_en` | out | 0 with AEC or DMA/ low (the bus of the 4510 released) |
| `data_in` | in | external memory data |
| `io_n` | in | IO/ from the external decoder |
| `ireg` | out | 1 in cycles that access an internal register |
| `aec`, `dma_n` | in | AEC, DMA/ |
| `irq_n`, `nmi_n` | in | external lines (shared) |
| `irq_drv_n`, `nmi_drv_n` | out | the 4510 pulls the lines low |
| `restr_n` | in | RESTORE/ |
| `pa_*`, `pb_*`, `pd_*` (`_in[7:0]`, `_out[7:0]`, `_dir[7:0]`), `pe_*` (2 bits) | | ports A, B, D, E |
| `pc2_in`, `pc2_out`, `pc2_dir`; `prc3_drv`; `prc46_in`, `prc46_drv`; `prc57_in`, `prc57_drv` | | port C (`_drv` = 1: line pulled low) |
| `pc_n` | out | strobe PC/ |
| `cnta_in`, `cnta_out`, `cnta_oe`, `spa_*`, `cntb_*`, `spb_*` | | serial ports (open drain: `_oe` = drive) |
| `flaga_n_in`, `flaga_out`, `flaga_oe`, `flagb_n_in` | | FLAG (FLAGA/ is an output in fast serial mode) |
| `fs_dmode`, `fs_dir` | out | FSREG |
| `txd` (out), `rxd` (in) | | UART |
| `ss_load`, `ss_din`, `ss_dout` | | savestate of the whole module |

## 9. Transformation of the opcode fetch

Parameters of `rm6502`, off by default, for the Data East boards whose CPU reads its opcodes through a transformation.
They are available on the NMOS and CMOS core; with `HUC`, `C816` or `CE02` = 1, `OPC_XF` = 1 is an elaboration error.

| Parameter | Values | Effect |
|---|---|---|
| `OPC_XF` | 0 / 1 | 1 = in the opcode fetch cycle the byte read goes through `OPC_PERM` when the condition holds |
| `OPC_PERM` | 24 bits | `OPC_PERM[3k+2:3k]` = index of the input bit that goes to output bit k; default identity `{7,6,5,4,3,2,1,0}` |
| `OPC_COND` | 0 / 1 | 0 = every opcode fetch; 1 = only if F = 1 and `(addr & OPC_AMASK) == OPC_AMASK` |
| `OPC_AMASK` | 16 bits | address mask of the condition |

Rule A (§9.1): `OPC_XF` = 1, `OPC_PERM` = `{6,5,3,4,2,7,1,0}`, `OPC_COND` = 1, `OPC_AMASK` = `16'h0104`.
Rule B (§9.1): `OPC_XF` = 1, `OPC_PERM` = `{7,5,6,4,3,2,1,0}`, `OPC_COND` = 0.

- **F**: set by every write cycle that completes (the pushes of `JSR`, `BRK`, IRQ and NMI included); cleared by every
  cycle with SYNC = 1 that completes (RDY high), including the one that starts an interrupt sequence; 0 at reset. The
  condition uses F as it was at the start of the fetch cycle. F is in the savestate chain.
- Only the decoded opcode changes: the bus, `data_in`, operands, data, stack and vectors are untouched.
- The boards may apply the rule only to fetches from ROM; rm6502 applies it to every fetch.

### 9.1 The two rules

The rules were derived from the program data, with tools written for the purpose, without reading any other
implementation.

**Rule A.** State: one bit F.
1. Every bus cycle with R/W = 0 (write) sets F <- 1.
2. On every opcode fetch (SYNC cycle), given the byte D read at address A:
   - if F = 1 and A2 = 1 and A8 = 1, i.e. `(A & 0x0104) == 0x0104`, the opcode is P(D);
   - otherwise the opcode is D;
   - then F <- 0.
3. At reset F = 0. On the NMOS part the reset sequence does not write: the three "pushes" are reads.
4. Never transformed: operand bytes, data reads, stack reads, vector fetches, and the read of the high address byte in
   `JSR`, even though it comes right after two writes.

P, wire by wire (bit of the decoded opcode <- bit of the byte on the bus):

| output bit | 7 | 6 | 5 | 4 | 3 | 2 | 1 | 0 |
|---|---|---|---|---|---|---|---|---|
| input bit | 6 | 5 | 3 | 4 | 2 | 7 | 1 | 0 |

Examples (byte read -> true opcode), checked by the benches: 6E -> EA (`NOP`), 08 -> 20 (`JSR`), CD -> AD (`LDA abs`),
C1 -> 85 (`STA zp`), C5 -> 8D (`STA abs`), 4D -> A9 (`LDA #`), 64 -> C8 (`INY`), 54 -> 98 (`TYA`), 66 -> CA (`DEX`),
74 -> D8 (`CLD`), 26 -> 4A (`LSR A`), C0 -> 84 (`STY zp`), EA -> E6 (`INC zp`).

Per-instruction formulation, equivalent for the documented opcodes: F = 1 at the fetch if the instruction executed
before it, or the interrupt sequence, contains at least one write cycle, that is after `STA`, `STX`, `STY` (all
modes), `PHA`, `PHP`, `ASL`, `LSR`, `ROL`, `ROR`, `INC`, `DEC` on memory, `JSR` (at the target), `BRK`, IRQ, NMI
(first instruction of the handler). After `RTS`, `RTI`, jumps and branches, F = 0.

**Rule B.** On every opcode fetch, bits 5 and 6 of the byte read are swapped. No dependence on address, context or
history.

### 9.2 The rule chosen at run time

For a core that covers boards with different rules and chooses the board at run time, the same transformation can be
driven by ports instead of parameters. Parameter `OPC_RT` (0 / 1, default 0), same families as `OPC_XF` (with
`HUC`, `C816` or `CE02` = 1, `OPC_RT` = 1 is an elaboration error); `OPC_XF` = 1 together with `OPC_RT` = 1 is an
elaboration error.

| Port | Dir | Meaning |
|---|---|---|
| `opc_xf_i` | in | as `OPC_XF` |
| `opc_perm_i[23:0]` | in | as `OPC_PERM` |
| `opc_cond_i` | in | as `OPC_COND` |
| `opc_amask_i[15:0]` | in | as `OPC_AMASK` |

- `OPC_RT` = 0: the ports are ignored (tie them to 0); behaviour and savestate chain as without them.
- `OPC_RT` = 1: the ports count, not the parameters. With the ports at a combination, the behaviour is identical,
  cycle by cycle, to `OPC_RT` = 0 with the same combination in the parameters (`opc_xf_i` = 0: identical to
  `OPC_XF` = 0).
- The ports are static configuration: change them only with `rst` = 1, and keep `rst` at 1 for at least 2 `clk` edges
  after the change. A change takes effect at most 2 edges later (the ports may be registered).
- With `OPC_RT` = 1, F is always in the chain, whatever `opc_xf_i`: the chain has the width of `OPC_XF` = 1.
- The wrappers around `rm6502` (`rm6510`, `rm6508`, `rm6509`, `rm6280`, `rm4510`) keep `OPC_RT` = 0.

## 10. Resources and clock

No block memory, no DSP blocks, no multicycle constraints. A single clock domain with clock enables; every variant was
built to close timing at the system clocks of the cores that use it. Figures depend on the design around the core and
on the tools; `quartus/` has a project of each variant on its own.
