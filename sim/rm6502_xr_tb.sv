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

// Bench of the opcode transformation set at run time (OPC_RT = 1, docs/06-integration.md §9). Three rm6502
// with the same inputs: u_rt (OPC_RT = 1, configuration from the opc_*_i ports, changed only during reset),
// u_dut (OPC_XF = 1 with the rule of the build in the parameters) and u_ref (plain). The C++ program serves
// each core the program encrypted for its own configuration; all three must give the same bus, u_rt and
// u_dut the same chain when the ports hold the rule of the parameters. Chains on 128 bits.
module rm6502_xr_tb #(
  parameter bit          CMOS  = 1'b0,
  parameter logic [23:0] PERM  = {3'd7, 3'd6, 3'd5, 3'd4, 3'd3, 3'd2, 3'd1, 3'd0},
  parameter bit          COND  = 1'b0,
  parameter logic [15:0] AMASK = 16'h0000
) (
  input  logic         clk,
  input  logic         cen,
  input  logic         rst,
  input  logic         rdy,
  input  logic         irq_n,
  input  logic         nmi_n,
  input  logic         so_n,
  input  logic [7:0]   d_ref,
  input  logic [7:0]   d_dut,
  input  logic [7:0]   d_rt,
  input  logic         opc_xf,
  input  logic [23:0]  opc_perm,
  input  logic         opc_cond,
  input  logic [15:0]  opc_amask,
  input  logic         ss_load,
  input  logic [127:0] ss_din,
  output logic [127:0] ss_dout,
  output logic [127:0] p_ss,
  output logic [127:0] r_ss,
  output logic [31:0]  ss_width,
  output logic [31:0]  dut_width,
  output logic [31:0]  cpu_width,
  output logic [15:0]  addr,
  output logic         rw,
  output logic         sync,
  output logic [7:0]   data_out,
  output logic [15:0]  p_addr,
  output logic         p_rw,
  output logic         p_sync,
  output logic [7:0]   p_data_out,
  output logic [15:0]  r_addr,
  output logic         r_rw,
  output logic         r_sync,
  output logic [7:0]   r_data_out
);
  import rm6502_pkg::*;
  localparam int unsigned CW = rm6502_ss_width(4'd0);
  localparam int unsigned W  = rm6502_ss_width_w(4'd0, 1'b0, 1'b0, 1'b0, 1'b1);

  logic [W-1:0]  so, ps;
  logic [CW-1:0] rs;
  /* verilator lint_off UNUSEDSIGNAL */
  logic [7:0]    t_ahi, d_ahi, r_ahi;
  logic          t_vma, t_hsm, t_vda, t_vpa, t_vpb, t_mlb, t_emu, t_ind, t_mapn;
  logic          d_vma, d_hsm, d_vda, d_vpa, d_vpb, d_mlb, d_emu, d_ind, d_mapn;
  logic          r_vma, r_hsm, r_vda, r_vpa, r_vpb, r_mlb, r_emu, r_ind, r_mapn;
  logic [1:0]    t_mx, d_mx, r_mx;
  /* verilator lint_on UNUSEDSIGNAL */

  rm6502 #(.CMOS(CMOS), .HAS_BITS(CMOS), .HAS_WAI_STP(CMOS), .OPC_RT(1'b1)) u_rt (
    .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
    .data_in(d_rt), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(ss_load), .ss_din(ss_din[W-1:0]), .ss_dout(so),
    .addr_hi(t_ahi), .vma(t_vma), .hsm(t_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(t_vda), .vpa(t_vpa), .vpb(t_vpb), .mlb(t_mlb), .emu(t_emu), .mx(t_mx), .abort_n(1'b1), .ind(t_ind), .map_n(t_mapn),
    .opc_xf_i(opc_xf), .opc_perm_i(opc_perm), .opc_cond_i(opc_cond), .opc_amask_i(opc_amask));

  rm6502 #(.CMOS(CMOS), .HAS_BITS(CMOS), .HAS_WAI_STP(CMOS),
           .OPC_XF(1'b1), .OPC_PERM(PERM), .OPC_COND(COND), .OPC_AMASK(AMASK)) u_dut (
    .clk(clk), .cen(cen), .rst(rst), .addr(p_addr), .rw(p_rw), .sync(p_sync), .data_out(p_data_out),
    .data_in(d_dut), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(1'b0), .ss_din('0), .ss_dout(ps),
    .addr_hi(d_ahi), .vma(d_vma), .hsm(d_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(d_vda), .vpa(d_vpa), .vpb(d_vpb), .mlb(d_mlb), .emu(d_emu), .mx(d_mx), .abort_n(1'b1), .ind(d_ind), .map_n(d_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  rm6502 #(.CMOS(CMOS), .HAS_BITS(CMOS), .HAS_WAI_STP(CMOS)) u_ref (
    .clk(clk), .cen(cen), .rst(rst), .addr(r_addr), .rw(r_rw), .sync(r_sync), .data_out(r_data_out),
    .data_in(d_ref), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(1'b0), .ss_din('0), .ss_dout(rs),
    .addr_hi(r_ahi), .vma(r_vma), .hsm(r_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(r_vda), .vpa(r_vpa), .vpb(r_vpb), .mlb(r_mlb), .emu(r_emu), .mx(r_mx), .abort_n(1'b1), .ind(r_ind), .map_n(r_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  assign ss_dout   = 128'(so);
  assign p_ss      = 128'(ps);
  assign r_ss      = 128'(rs);
  assign ss_width  = W;
  assign dut_width = W;
  assign cpu_width = CW;

  /* verilator lint_off UNUSEDSIGNAL */
  logic unused;
  assign unused = &{1'b0, ss_din};
  /* verilator lint_on UNUSEDSIGNAL */
endmodule
