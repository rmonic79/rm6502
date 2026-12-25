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

// Bench of one 4510 I/O core (rm4526) alone: core ports brought out, plus the chain width. Small 10 Hz
// dividers (parameters) to run the TOD in simulation.
module rm4526_tb #(
  parameter int unsigned TOD_DIV60 = 5,
  parameter int unsigned TOD_DIV50 = 3,
  parameter int unsigned TW        = 3
) (
  input  logic        clk,
  input  logic        rst,
  input  logic        ld,
  input  logic        c1,
  input  logic        cnt_rise,
  input  logic        cnt_lv,
  input  logic        sp_lv,
  input  logic        flg_fall,
  input  logic        rd,
  input  logic        wr,
  input  logic [3:0]  ra,
  input  logic [7:0]  wd,
  input  logic [7:0]  p1_rd,
  input  logic [7:0]  p2_rd,
  output logic [7:0]  rdat,
  input  logic [3:0]  ra_nx,
  output logic [7:0]  rdat_nx,
  output logic [7:0]  pr1_nx,
  output logic [7:0]  ddr1_nx,
  output logic [7:0]  pr1,
  output logic [7:0]  ddr1,
  output logic [7:0]  pr2,
  output logic [7:0]  ddr2,
  output logic        t1_on,
  output logic        t2_on,
  output logic        t1_out,
  output logic        t2_out,
  output logic        ir,
  output logic        cnt_oe,
  output logic        cnt_out,
  output logic        sp_oe,
  output logic        sp_out,
  input  logic [$bits(rm6502_pkg::rm4526_ss_t)+TW-1:0] ss_din,
  output logic [$bits(rm6502_pkg::rm4526_ss_t)+TW-1:0] ss_dout,
  output logic [31:0] ss_width
);
  rm4526 #(.TOD_DIV60(TOD_DIV60), .TOD_DIV50(TOD_DIV50), .TW(TW)) u_dut (.*);
  assign ss_width = $bits(rm6502_pkg::rm4526_ss_t) + TW;
endmodule
