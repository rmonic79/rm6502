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

// Decoder measurement bench: every input and every output goes through a register.

module rm6502_decbench (
  input  logic                                        clk,
  input  logic [7:0]                                  opcode,
  output logic [$bits(rm6502_pkg::rm6502_row_t)-1:0] row
);

  logic [7:0]              opcode_q;
  rm6502_pkg::rm6502_row_t row_d;

  rm6502_decode #(.HAS_ROR(1'b1)) u_dec (.opcode(opcode_q), .row(row_d));

  always_ff @(posedge clk) begin
    opcode_q <= opcode;
    row      <= row_d;
  end

endmodule
