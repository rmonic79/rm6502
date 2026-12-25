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

// Bench wrapper of the core: savestate on 128 bits, start state at an
// instruction boundary (rm6502_ss_boot) and registers in clear.

module rm6502_core_tb #(
  parameter bit         DECIMAL   = 1'b1,
  parameter logic [7:0] ANE_MAGIC = 8'hEE,
  parameter logic [7:0] LXA_MAGIC = 8'hEE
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
  // start state
  input  logic [15:0]  b_pc,
  input  logic [7:0]   b_a,
  input  logic [7:0]   b_x,
  input  logic [7:0]   b_y,
  input  logic [7:0]   b_s,
  input  logic [7:0]   b_p,
  output logic [127:0] ss_boot,
  // registers
  output logic [7:0]   q_a,
  output logic [7:0]   q_x,
  output logic [7:0]   q_y,
  output logic [7:0]   q_s,
  output logic [7:0]   q_p,
  output logic [15:0]  q_pc
);

  import rm6502_pkg::*;

  localparam int unsigned SSW = rm6502_ss_width(4'd0);

  logic [SSW-1:0] dout;
  logic [7:0]     hu_addr_hi;
  logic           hu_vma, hu_hsm;
  logic           hu_vda, hu_vpa, hu_vpb, hu_mlb, hu_emu;   // 65816 ports (C816 = 0)
  logic [1:0]     hu_mx;
  rm6502_ss_t     st;

  /* verilator lint_off UNUSEDSIGNAL */
  logic hu_mapn;   // MAP/ (MAP = 0: always 1)
  /* verilator lint_on UNUSEDSIGNAL */
  rm6502 #(.DECIMAL(DECIMAL), .ANE_MAGIC(ANE_MAGIC), .LXA_MAGIC(LXA_MAGIC)) u_dut (
    .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync),
    .data_out(data_out), .data_in(data_in), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n),
    .rdy(rdy), .ss_load(ss_load), .ss_din(ss_din[SSW-1:0]), .ss_dout(dout),
    // HuC6280 ports (docs/06-integration.md §4): with HUC = 0 they do not matter
    .addr_hi(hu_addr_hi), .vma(hu_vma), .hsm(hu_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(hu_vda), .vpa(hu_vpa), .vpb(hu_vpb), .mlb(hu_mlb), .emu(hu_emu), .mx(hu_mx), .abort_n(1'b1), .ind(ind), .map_n(hu_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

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
  end

  /* verilator lint_off UNUSEDSIGNAL */
  logic unused;
  assign unused = &{1'b0, hu_addr_hi, hu_vma, hu_hsm, hu_vda, hu_vpa, hu_vpb, hu_mlb, hu_emu, hu_mx, ss_din, st};
  /* verilator lint_on UNUSEDSIGNAL */

endmodule
