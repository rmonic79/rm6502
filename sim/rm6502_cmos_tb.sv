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

// Bench wrapper of the 65C02: like rm6502_core_tb, plus a decoder to compare
// with docs/data/cmos_opcode.tsv.

module rm6502_cmos_tb #(
  parameter bit HAS_BITS    = 1'b1,
  parameter bit HAS_WAI_STP = 1'b1,
  parameter bit DECIMAL     = 1'b1
) (
  input  logic         clk,
  input  logic         cen,
  input  logic         rst,
  output logic [15:0]  addr,
  output logic         rw,
  output logic         sync,
  output logic [7:0]   data_out,
  input  logic [7:0]   data_in,
  input  logic         irq_n,
  input  logic         nmi_n,
  input  logic         so_n,
  input  logic         rdy,
  input  logic         ss_load,
  input  logic [127:0] ss_din,
  output logic [127:0] ss_dout,
  output logic [31:0]  ss_width,
  output logic         ind,
  input  logic [15:0]  b_pc,
  input  logic [7:0]   b_a,
  input  logic [7:0]   b_x,
  input  logic [7:0]   b_y,
  input  logic [7:0]   b_s,
  input  logic [7:0]   b_p,
  output logic [127:0] ss_boot,
  output logic [7:0]   q_a,
  output logic [7:0]   q_x,
  output logic [7:0]   q_y,
  output logic [7:0]   q_s,
  output logic [7:0]   q_p,
  output logic [15:0]  q_pc,
  // decoder
  input  logic [7:0]   d_op,
  output logic [31:0]  d_mode,   // text
  output logic [1:0]   d_bytes,
  output logic         d_nopx,   // NOPX class
  output logic         d_nop1    // package function
);

  import rm6502_pkg::*;

  localparam int unsigned SSW = rm6502_ss_width(4'd0);

  logic [SSW-1:0] dout;
  logic [7:0]     hu_addr_hi;
  logic           hu_vma, hu_hsm;
  logic           hu_vda, hu_vpa, hu_vpb, hu_mlb, hu_emu;   // 65816 ports (C816 = 0)
  logic [1:0]     hu_mx;
  rm6502_ss_t     st;
  rm6502_row_t    row;

  /* verilator lint_off UNUSEDSIGNAL */
  logic hu_mapn;   // MAP/ (MAP = 0: always 1)
  /* verilator lint_on UNUSEDSIGNAL */
  rm6502 #(.DECIMAL(DECIMAL), .CMOS(1'b1), .HAS_BITS(HAS_BITS), .HAS_WAI_STP(HAS_WAI_STP)) u_dut (
    .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync),
    .data_out(data_out), .data_in(data_in), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n),
    .rdy(rdy), .ss_load(ss_load), .ss_din(ss_din[SSW-1:0]), .ss_dout(dout),
    // HuC6280 ports (docs/06-integration.md §4): with HUC = 0 they do not matter
    .addr_hi(hu_addr_hi), .vma(hu_vma), .hsm(hu_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(hu_vda), .vpa(hu_vpa), .vpb(hu_vpb), .mlb(hu_mlb), .emu(hu_emu), .mx(hu_mx), .abort_n(1'b1), .ind(ind), .map_n(hu_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  rm6502_decode #(.CMOS(1'b1), .HAS_BITS(HAS_BITS), .HAS_WAI_STP(HAS_WAI_STP)) u_dec (
    .opcode(d_op), .row(row));

  always_comb begin
    ss_width = SSW;
    ss_dout  = 128'(dout);
    ss_boot  = 128'(rm6502_ss_boot(b_pc, b_a, b_x, b_y, b_s, b_p));
    st       = rm6502_ss_t'(dout);
    q_a      = st.a;
    q_x      = st.x;
    q_y      = st.y;
    q_s      = st.s;
    q_p      = {st.p[5:4], 2'b00, st.p[3:0]};
    q_pc     = st.pc;
    d_bytes  = row.bytes;
    d_nopx   = (row.cls == RM_CL_NOPX);
    d_nop1   = rm6502_nop1(d_op, HAS_BITS, HAS_WAI_STP);
    case (row.mode)
      RM_M_IMP: d_mode = "imp ";
      RM_M_ACC: d_mode = "acc ";
      RM_M_IMM: d_mode = "imm ";
      RM_M_REL: d_mode = "rel ";
      RM_M_ZP:  d_mode = "zp  ";
      RM_M_ZPX: d_mode = "zpx ";
      RM_M_ZPY: d_mode = "zpy ";
      RM_M_ABS: d_mode = "abs ";
      RM_M_ABX: d_mode = (row.cls == RM_CL_JMP) ? "abxi" : "abx ";
      RM_M_ABY: d_mode = "aby ";
      RM_M_IND: d_mode = "ind ";
      RM_M_IZX: d_mode = "izx ";
      RM_M_IZY: d_mode = "izy ";
      RM_M_ZPI: d_mode = "zpi ";
      RM_M_BB:  d_mode = "bb  ";
      default:  d_mode = "????";
    endcase
  end

  /* verilator lint_off UNUSEDSIGNAL */
  logic unused;
  assign unused = &{1'b0, hu_addr_hi, hu_vma, hu_hsm, hu_vda, hu_vpa, hu_vpb, hu_mlb, hu_emu, hu_mx, ss_din, st, row};
  /* verilator lint_on UNUSEDSIGNAL */

endmodule
