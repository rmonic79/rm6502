// This file is part of rm6502, a MOS 6502 family core in SystemVerilog.
// Copyright (c) 2026 Umberto Parisi (rmonic79)
//
// rm6502 is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
// License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any
// later version. It is distributed in the hope that it will be useful, but WITHOUT ANY WARRANTY; without even the
// implied warranty of MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
// more details: LICENSE in the root of the repository, or <https://www.gnu.org/licenses/>.
//
// A commercial license, for use without the obligations of the GPL (for example in closed-source products), is
// available from the author, who can also be contacted for other licensing needs.

// Bench wrapper of the decoder: translates the enums into 8-character
// text, so the bench does not depend on the binary encodings of the package.
// u_dec: HAS_ROR = 1. u_nor: HAS_ROR = 0, to see what the parameter changes.

module rm6502_decode_tb (
  input  logic [7:0]  opcode,
  output logic [63:0] t_grp,
  output logic [63:0] t_cls,
  output logic [63:0] t_mode,
  output logic [63:0] t_alu,
  output logic [63:0] t_rmw,
  output logic [63:0] t_fk,
  output logic [63:0] t_br,
  output logic [1:0]  bytes,
  output logic [4:0]  q_rd,
  output logic [4:0]  q_wr,
  output logic [5:0]  q_fl,
  output logic [3:0]  cyc,
  output logic [3:0]  cyc_page,
  output logic        nor_equal,
  output logic        nor_equal_but_rmw,
  output logic        nor_rmw_noror,
  output logic [31:0] ss_bits,
  output logic [31:0] ss_width,
  output logic [31:0] ss_total
);

  import rm6502_pkg::*;

  rm6502_row_t row;
  rm6502_row_t row_nor;
  rm6502_row_t row_nor_fix;

  rm6502_decode #(.HAS_ROR(1'b1)) u_dec (.opcode(opcode), .row(row));
  rm6502_decode #(.HAS_ROR(1'b0)) u_nor (.opcode(opcode), .row(row_nor));

  // The published width must be legal at elaboration as an index
  localparam int unsigned SSW = rm6502_ss_width(RM6502_CFG_6502.port);
  localparam int unsigned SSB = rm6502_ss_bits(RM6502_CFG_2A03.port);
  logic [SSW-1:0] ss_probe;

  always_comb begin
    ss_probe = '0;
    ss_width = $bits(ss_probe) + {31'd0, |ss_probe};
    ss_bits  = RM6502_SS_DECODE;
    ss_total = SSB;

    bytes    = row.bytes;
    q_rd     = row.rd;
    q_wr     = row.wr;
    q_fl     = row.fl;
    cyc      = rm6502_cycles(row.cls, row.mode);
    cyc_page = rm6502_cycles(row.cls, row.mode) + {3'd0, rm6502_page(row.cls, row.mode)};

    row_nor_fix       = row_nor;
    row_nor_fix.rmw   = row.rmw;
    nor_equal         = (row_nor == row);
    nor_equal_but_rmw = (row_nor_fix == row);
    nor_rmw_noror     = (row_nor.rmw == RM_RMW_NOROR) && (row.rmw == RM_RMW_ROR);

    case (row.grp)
      RM_G_DOC: t_grp = "document";
      RM_G_ILL: t_grp = "undocume";
      RM_G_UNS: t_grp = "unstable";
      RM_G_JAM: t_grp = "jam     ";
      default:  t_grp = "????????";
    endcase

    case (row.cls)
      RM_CL_READ:   t_cls = "READ    ";
      RM_CL_WRITE:  t_cls = "WRITE   ";
      RM_CL_RMW:    t_cls = "RMW     ";
      RM_CL_IMP:    t_cls = "IMP     ";
      RM_CL_BRANCH: t_cls = "BRANCH  ";
      RM_CL_JMP:    t_cls = "JMP     ";
      RM_CL_JAM:    t_cls = "JAM     ";
      RM_CL_PUSH:   t_cls = "PUSH    ";
      RM_CL_PULL:   t_cls = "PULL    ";
      RM_CL_JSR:    t_cls = "JSR     ";
      RM_CL_RTS:    t_cls = "RTS     ";
      RM_CL_RTI:    t_cls = "RTI     ";
      RM_CL_BRK:    t_cls = "BRK     ";
      default:      t_cls = "????????";
    endcase

    case (row.mode)
      RM_M_IMP: t_mode = "imp     ";
      RM_M_ACC: t_mode = "acc     ";
      RM_M_IMM: t_mode = "imm     ";
      RM_M_REL: t_mode = "rel     ";
      RM_M_ZP:  t_mode = "zp      ";
      RM_M_ZPX: t_mode = "zpx     ";
      RM_M_ZPY: t_mode = "zpy     ";
      RM_M_JAM: t_mode = "jam     ";
      RM_M_ABS: t_mode = "abs     ";
      RM_M_ABX: t_mode = "abx     ";
      RM_M_ABY: t_mode = "aby     ";
      RM_M_IND: t_mode = "ind     ";
      RM_M_IZX: t_mode = "izx     ";
      RM_M_IZY: t_mode = "izy     ";
      default:  t_mode = "????????";
    endcase

    case (row.alu)
      RM_ALU_OR:  t_alu = "OR      ";
      RM_ALU_AND: t_alu = "AND     ";
      RM_ALU_EOR: t_alu = "EOR     ";
      RM_ALU_ADC: t_alu = "ADC     ";
      RM_ALU_R:   t_alu = "R       ";
      RM_ALU_M:   t_alu = "M       ";
      RM_ALU_CMP: t_alu = "CMP     ";
      RM_ALU_SBC: t_alu = "SBC     ";
      RM_ALU_MAG: t_alu = "MAG     ";
      RM_ALU_SH:  t_alu = "SH      ";
      default:    t_alu = "????????";
    endcase

    case (row.rmw)
      RM_RMW_ASL:   t_rmw = "ASL     ";
      RM_RMW_ROL:   t_rmw = "ROL     ";
      RM_RMW_LSR:   t_rmw = "LSR     ";
      RM_RMW_ROR:   t_rmw = "ROR     ";
      RM_RMW_NONE:  t_rmw = "NONE    ";
      RM_RMW_NOROR: t_rmw = "NOROR   ";
      RM_RMW_DEC:   t_rmw = "DEC     ";
      RM_RMW_INC:   t_rmw = "INC     ";
      default:      t_rmw = "????????";
    endcase

    case (row.fk)
      RM_FK_RES: t_fk = "RES     ";
      RM_FK_BIT: t_fk = "BIT     ";
      RM_FK_ANC: t_fk = "ANC     ";
      RM_FK_ARR: t_fk = "ARR     ";
      RM_FK_CLR: t_fk = "CLR     ";
      RM_FK_SET: t_fk = "SET     ";
      default:   t_fk = "????????";
    endcase

    case (row.br)
      RM_BR_BPL: t_br = "BPL     ";
      RM_BR_BMI: t_br = "BMI     ";
      RM_BR_BVC: t_br = "BVC     ";
      RM_BR_BVS: t_br = "BVS     ";
      RM_BR_BCC: t_br = "BCC     ";
      RM_BR_BCS: t_br = "BCS     ";
      RM_BR_BNE: t_br = "BNE     ";
      RM_BR_BEQ: t_br = "BEQ     ";
      default:   t_br = "????????";
    endcase
  end

endmodule
