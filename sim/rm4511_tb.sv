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

// Bench of the 4510 UART (rm4511) alone: ports brought out, plus the chain width.
module rm4511_tb (
  input  logic        clk,
  input  logic        rst,
  input  logic        ld,
  input  logic        bcen,
  input  logic        rxd_lv,
  input  logic        pc2_rise,
  input  logic        rd,
  input  logic        wr,
  input  logic [2:0]  ra,
  input  logic [7:0]  wd,
  output logic [7:0]  rdat,
  input  logic [2:0]  ra_nx,
  output logic [7:0]  rdat_nx,
  output logic        txd,
  output logic        pc2o,
  output logic        pc2_ovr,
  output logic        irq,
  output logic        nmi,
  input  logic [$bits(rm6502_pkg::rm4511_ss_t)-1:0] ss_din,
  output logic [$bits(rm6502_pkg::rm4511_ss_t)-1:0] ss_dout,
  output logic [31:0] ss_width
);
  rm4511 u_dut (.*);
  assign ss_width = $bits(rm6502_pkg::rm4511_ss_t);
endmodule
