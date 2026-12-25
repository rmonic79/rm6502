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

// rm6510 -- 6510, 8500, 8502 (docs/01-nmos.md §8, docs/06-integration.md §6): NMOS rm6502 with the
// I/O port at 0000 (direction, 1 = output) and 0001 (output), and AEC.
//
// PORT_BITS: 6 = 6510, 8500 (P0-P5); 7 = 8502 (P0-P6); 8 = 6510-1, 6510-2 (P0-P7). Bits beyond
// PORT_BITS have no pin. Declared choices (docs/01-nmos.md §8, the datasheet does not state them):
// after reset direction 00 and output 00; a read of 0000 gives the direction register; a bit of 0001
// is read from the output register if it is an output, from the pin if it is an input, and is 1 if
// it is an input without a pin; the access to 0000/0001 still appears on the external bus, and on a
// read the data comes from the internal register. AEC: an FPGA has no high impedance, addr_en = aec
// tells the system when the bus belongs to the CPU (docs/01-nmos.md §8). Savestate: CPU chain in the
// low bits, then rm6510_ss_t.

module rm6510 #(
  parameter int         PORT_BITS = 6,
  parameter bit         DECIMAL   = 1'b1,
  parameter bit         HAS_ROR   = 1'b1,
  parameter logic [7:0] ANE_MAGIC = 8'hEE,
  parameter logic [7:0] LXA_MAGIC = 8'hEE
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  output logic [15:0] addr,
  output logic        rw,
  output logic        sync,
  output logic [7:0]  data_out,
  input  logic [7:0]  data_in,
  input  logic        irq_n,
  input  logic        nmi_n,
  input  logic        so_n,
  input  logic        rdy,
  input  logic        ss_load,
  input  logic [rm6502_pkg::rm6510_ss_width()-1:0] ss_din,
  output logic [rm6502_pkg::rm6510_ss_width()-1:0] ss_dout,
  output logic        ind,          // docs/06-integration.md §6: 1 in the data cycle of B1, 91
  input  logic        aec,
  output logic        addr_en,
  output logic [7:0]  p_out,
  output logic [7:0]  p_dir,
  input  logic [7:0]  p_in
);

  import rm6502_pkg::*;

  localparam int unsigned CW = rm6502_ss_width(4'd0);   // CPU chain

  // PORT_BITS outside 6..8, or a different published width: zero-bit replication, elaboration stops
  /* verilator lint_off UNUSEDPARAM */
  localparam logic CHECK = {(((PORT_BITS >= 6) && (PORT_BITS <= 8) &&
                              (rm6510_ss_width() == CW + $bits(rm6510_ss_t))) ? 1 : 0){1'b1}};
  /* verilator lint_on UNUSEDPARAM */

  logic [7:0] dir, out;
  logic [7:0] c_din;
  logic [CW-1:0] c_ss;
  /* verilator lint_off UNUSEDSIGNAL */
  logic [7:0] c_ahi;
  logic       c_vma, c_hsm, c_vda, c_vpa, c_vpb, c_mlb, c_emu, c_mapn;
  logic [1:0] c_mx;
  /* verilator lint_on UNUSEDSIGNAL */

  rm6502 #(.DECIMAL(DECIMAL), .HAS_ROR(HAS_ROR), .ANE_MAGIC(ANE_MAGIC), .LXA_MAGIC(LXA_MAGIC)) u_cpu (
    .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
    .data_in(c_din), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(ss_load), .ss_din(ss_din[CW-1:0]), .ss_dout(c_ss),
    .addr_hi(c_ahi), .vma(c_vma), .hsm(c_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(c_vda), .vpa(c_vpa), .vpb(c_vpb), .mlb(c_mlb), .emu(c_emu), .mx(c_mx), .abort_n(1'b1), .ind(ind), .map_n(c_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  // port: read of 0001 bit by bit
  logic [7:0] prd;
  always_comb
    for (int b = 0; b < 8; b++)
      prd[b] = dir[b] ? out[b] : ((b < PORT_BITS) ? p_in[b] : 1'b1);

  logic hit0, hit1, wr_go;
  assign hit0  = (addr == 16'h0000);
  assign hit1  = (addr == 16'h0001);
  assign c_din = hit0 ? dir : (hit1 ? prd : data_in);
  // write: at the close of the write cycle (the NMOS closes writes on every cen)
  assign wr_go = cen & ~rst & ~ss_load & ~rw;

  rm6510_ss_t si, so;
  assign si = rm6510_ss_t'(ss_din[CW +: $bits(rm6510_ss_t)]);
  assign so.dir = dir;
  assign so.out = out;
  assign ss_dout = {so, c_ss};

  always_ff @(posedge clk) begin
    if (rst) begin
      dir <= 8'h00;
      out <= 8'h00;
    end
    else if (ss_load) begin
      dir <= si.dir;
      out <= si.out;
    end
    else if (wr_go) begin
      if (hit0) dir <= data_out;
      if (hit1) out <= data_out;
    end
  end

  assign p_out   = out;
  assign p_dir   = dir;
  assign addr_en = aec;

endmodule
