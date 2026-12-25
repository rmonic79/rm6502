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

// Bench of the 65CE02: rm6502 with CMOS = HAS_BITS = CE02 = 1 (docs/06-integration.md §7), 65C02
// ports brought out. MAP = 1: 4510, CPU side (docs/05-65ce02-4510.md §7), with A19-A16 on addr_hi
// and MAP/ on map_n.
// The savestate goes in and out in full: the C++ program builds it and reads it field by field.
module rm6502_ce02_tb #(
  parameter bit MAP = 1'b0
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  input  logic        rdy,
  input  logic [7:0]  data_in,
  input  logic        irq_n,
  input  logic        nmi_n,
  input  logic        so_n,
  input  logic        ss_load,
  input  logic [rm6502_pkg::rm6502_ss_width_z(4'd0, 1'b0, 1'b0, 1'b1, 1'b0, MAP)-1:0] ss_din,
  output logic [rm6502_pkg::rm6502_ss_width_z(4'd0, 1'b0, 1'b0, 1'b1, 1'b0, MAP)-1:0] ss_dout,
  output logic [15:0] addr,
  output logic        rw,
  output logic        sync,
  output logic [7:0]  data_out,
  output logic [7:0]  addr_hi,
  output logic        vma,
  output logic        hsm,
  output logic        vda,
  output logic        vpa,
  output logic        vpb,
  output logic        mlb,
  output logic        emu,
  output logic [1:0]  mx,
  output logic        ind,
  output logic        map_n,
  output logic [31:0] ss_width
);
  rm6502 #(.CMOS(1'b1), .HAS_BITS(1'b1), .CE02(1'b1), .MAP(MAP)) u_dut (
    .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
    .data_in(data_in), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(ss_load), .ss_din(ss_din), .ss_dout(ss_dout),
    .addr_hi(addr_hi), .vma(vma), .hsm(hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(vda), .vpa(vpa), .vpb(vpb), .mlb(mlb), .emu(emu), .mx(mx), .abort_n(1'b1), .ind(ind), .map_n(map_n),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));
  assign ss_width = rm6502_pkg::rm6502_ss_width_z(4'd0, 1'b0, 1'b0, 1'b1, 1'b0, MAP);
endmodule
