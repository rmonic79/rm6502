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

// Bench of the 65816: rm6502 with C816 = 1, contract ports (docs/06-integration.md §5) brought out.
// The savestate goes in and out in full: the C++ program builds it and reads it field by field.
module rm6502_816_tb (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  input  logic        rdy,
  input  logic [7:0]  data_in,
  input  logic        irq_n,
  input  logic        nmi_n,
  input  logic        abort_n,
  input  logic        ss_load,
  input  logic [rm6502_pkg::rm6502_ss_width_x(4'd0, 1'b0, 1'b1)-1:0] ss_din,
  output logic [rm6502_pkg::rm6502_ss_width_x(4'd0, 1'b0, 1'b1)-1:0] ss_dout,
  output logic [23:0] a24,
  output logic        rw,
  output logic        sync,
  output logic        vda,
  output logic        vpa,
  output logic        vpb,
  output logic        mlb,
  output logic        vma,
  output logic        emu,
  output logic        hsm,
  output logic [1:0]  mx,
  output logic [7:0]  data_out,
  output logic [31:0] ss_width,
  output logic        ind
);
  logic [15:0] a16;
  logic [7:0]  bank;
  /* verilator lint_off UNUSEDSIGNAL */
  logic mapn_u;   // MAP/ (MAP = 0: always 1)
  /* verilator lint_on UNUSEDSIGNAL */
  rm6502 #(.C816(1'b1)) u_dut (
    .clk(clk), .cen(cen), .rst(rst), .addr(a16), .rw(rw), .sync(sync), .data_out(data_out),
    .data_in(data_in), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(1'b1), .rdy(rdy),
    .ss_load(ss_load), .ss_din(ss_din), .ss_dout(ss_dout),
    .addr_hi(bank), .vma(vma), .hsm(hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(vda), .vpa(vpa), .vpb(vpb), .mlb(mlb), .emu(emu), .mx(mx), .abort_n(abort_n), .ind(ind), .map_n(mapn_u),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));
  assign a24      = {bank, a16};
  assign ss_width = rm6502_pkg::rm6502_ss_width_x(4'd0, 1'b0, 1'b1);
endmodule
