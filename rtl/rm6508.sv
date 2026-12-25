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

// rm6508 -- 6508 (docs/01-nmos.md §8, docs/06-integration.md §6): NMOS rm6502 with the 8-line port
// of the 6510 (0000 direction, 0001 output) and 256 bytes of internal RAM present both in page 0 and
// in page 1.
//
// Declared choices (docs/01-nmos.md §8): in both pages the addresses xx00 and xx01 are the port
// registers (0000/0100 direction, 0001/0101 output); accesses to the port and to the internal RAM
// still appear on the external bus, and on a read the data is the internal one. Port as in rm6510
// with 8 pins: after reset direction 00 and output 00; the RAM is not cleared.
// The RAM is made of registers (0 M10K, 0 MLAB): the savestate chain reads and writes all of it
// at once. Savestate: CPU chain in the low bits, then rm6508_ss_t.

(* ramstyle = "logic", altera_attribute = "-name AUTO_RAM_RECOGNITION OFF" *)   // registers even if no savestate
module rm6508 #(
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
  input  logic [rm6502_pkg::rm6508_ss_width()-1:0] ss_din,
  output logic [rm6502_pkg::rm6508_ss_width()-1:0] ss_dout,
  output logic        ind,          // docs/06-integration.md §6: 1 in the data cycle of B1, 91
  input  logic        aec,
  output logic        addr_en,
  output logic [7:0]  p_out,
  output logic [7:0]  p_dir,
  input  logic [7:0]  p_in
);

  import rm6502_pkg::*;

  localparam int unsigned CW = rm6502_ss_width(4'd0);   // CPU chain

  /* verilator lint_off UNUSEDPARAM */
  localparam logic CHECK = {((rm6508_ss_width() == CW + $bits(rm6508_ss_t)) ? 1 : 0){1'b1}};
  /* verilator lint_on UNUSEDPARAM */

  logic [7:0]  dir, out;
  logic [7:0]  ram [256];
  logic [7:0]  c_din;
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

  // pages 0 and 1: xx00 direction, xx01 output, the rest is RAM
  logic pg, hit0, hit1, hitr, wr_go;
  assign pg    = (addr[15:9] == 7'd0);
  assign hit0  = pg & (addr[7:0] == 8'h00);
  assign hit1  = pg & (addr[7:0] == 8'h01);
  assign hitr  = pg & (addr[7:1] != 7'd0);
  assign c_din = hit0 ? dir : (hit1 ? out & dir | p_in & ~dir : (hitr ? ram[addr[7:0]] : data_in));
  assign wr_go = cen & ~rst & ~ss_load & ~rw;

  rm6508_ss_t si, so;
  assign si = rm6508_ss_t'(ss_din[CW +: $bits(rm6508_ss_t)]);
  always_comb begin
    so.dir = dir;
    so.out = out;
    for (int i = 0; i < 256; i++) so.ram[8*i +: 8] = ram[i];
  end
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

  // RAM: reset does not touch it; the savestate loads all of it
  logic ld_ram;
  assign ld_ram = ss_load & ~rst;
  always_ff @(posedge clk) begin
    if (ld_ram) begin
      for (int i = 0; i < 256; i++) ram[i] <= si.ram[8*i +: 8];
    end
    else if (wr_go & hitr) ram[addr[7:0]] <= data_out;
  end

  assign p_out   = out;
  assign p_dir   = dir;
  assign addr_en = aec;

endmodule
