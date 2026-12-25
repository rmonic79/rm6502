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

// rm6509 -- 6509 (docs/01-nmos.md §8, docs/06-integration.md §6): NMOS rm6502 with the bank registers
// at 0000 (execution bank) and 0001 (indirect bank), 4 bits each, and the P0-P3 output (p_bank).
//
// p_bank = indirect bank in the data cycle of LDA (zp),Y and STA (zp),Y (ind of rm6502), otherwise the
// execution bank: fetch, pointer and the dummy cycle of STA stay in the execution bank (choice of
// docs/01-nmos.md for the dummy cycle). After reset both registers are F; on a read the upper 4 bits
// are 0. The access to 0000/0001 still appears on the external bus (the address is the CPU one), on
// a read the data comes from the internal register. Savestate: CPU chain in the low bits, then
// rm6509_ss_t.

module rm6509 #(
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
  input  logic [rm6502_pkg::rm6509_ss_width()-1:0] ss_din,
  output logic [rm6502_pkg::rm6509_ss_width()-1:0] ss_dout,
  output logic        ind,          // docs/06-integration.md §6: 1 in the data cycle of B1, 91
  output logic [3:0]  p_bank
);

  import rm6502_pkg::*;

  localparam int unsigned CW = rm6502_ss_width(4'd0);   // CPU chain

  /* verilator lint_off UNUSEDPARAM */
  localparam logic CHECK = {((rm6509_ss_width() == CW + $bits(rm6509_ss_t)) ? 1 : 0){1'b1}};
  /* verilator lint_on UNUSEDPARAM */

  logic [3:0] exe, indb;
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

  logic hit0, hit1, wr_go;
  assign hit0  = (addr == 16'h0000);
  assign hit1  = (addr == 16'h0001);
  assign c_din = hit0 ? {4'h0, exe} : (hit1 ? {4'h0, indb} : data_in);
  assign wr_go = cen & ~rst & ~ss_load & ~rw;     // the NMOS closes writes on every cen

  rm6509_ss_t si, so;
  assign si = rm6509_ss_t'(ss_din[CW +: $bits(rm6509_ss_t)]);
  assign so.exe  = exe;
  assign so.indb = indb;
  assign ss_dout = {so, c_ss};

  always_ff @(posedge clk) begin
    if (rst) begin
      exe  <= 4'hF;
      indb <= 4'hF;
    end
    else if (ss_load) begin
      exe  <= si.exe;
      indb <= si.indb;
    end
    else if (wr_go) begin
      if (hit0) exe  <= data_out[3:0];
      if (hit1) indb <= data_out[3:0];
    end
  end

  assign p_bank = ind ? indb : exe;

endmodule
