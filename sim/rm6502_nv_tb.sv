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

// Bench of the NMOS modules (docs/01-nmos.md §8, docs/06-integration.md §6). VAR: 0 = rm6510
// (PORT_BITS 6, 7, 8), 1 = rm6508, 2 = rm6509. Next to the module runs an NMOS reference rm6502
// with the same inputs; the reference receives as data the internal value that the C++ program
// derives from the documents (registers, RAM), the module the data of the external bus. Module
// savestate on SW bits, reference CPU chain on 128.

module rm6502_nv_tb #(
  parameter int VAR       = 0,
  parameter int PORT_BITS = 6
) (
  input  logic          clk,
  input  logic          cen,
  input  logic          rst,
  input  logic          rdy,
  input  logic          irq_n,
  input  logic          nmi_n,
  input  logic          so_n,
  input  logic [7:0]    d_ext,      // external bus data (to the module)
  input  logic [7:0]    d_int,      // expected data inside the chip (to the reference)
  input  logic          aec,
  input  logic [7:0]    p_in,
  input  logic          ss_load,
  input  logic [2303:0] ss_din,
  output logic [2303:0] ss_dout,
  output logic [31:0]   ss_width,
  output logic [31:0]   cpu_width,
  // module
  output logic [15:0]   addr,
  output logic          rw,
  output logic          sync,
  output logic [7:0]    data_out,
  output logic          ind,
  output logic          addr_en,
  output logic [7:0]    p_out,
  output logic [7:0]    p_dir,
  output logic [3:0]    p_bank,
  // reference
  output logic [15:0]   r_addr,
  output logic          r_rw,
  output logic          r_sync,
  output logic [7:0]    r_data_out,
  output logic          r_ind,
  output logic [127:0]  r_ss
);

  import rm6502_pkg::*;

  localparam int unsigned CW = rm6502_ss_width(4'd0);

  generate
    if (VAR == 0) begin : g6510
      localparam int unsigned W = rm6510_ss_width();
      logic [W-1:0] so;
      rm6510 #(.PORT_BITS(PORT_BITS)) u_dut (
        .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
        .data_in(d_ext), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
        .ss_load(ss_load), .ss_din(ss_din[W-1:0]), .ss_dout(so), .ind(ind),
        .aec(aec), .addr_en(addr_en), .p_out(p_out), .p_dir(p_dir), .p_in(p_in));
      assign ss_dout  = 2304'(so);
      assign ss_width = W;
      assign p_bank   = 4'h0;
    end
    else if (VAR == 1) begin : g6508
      localparam int unsigned W = rm6508_ss_width();
      logic [W-1:0] so;
      rm6508 u_dut (
        .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
        .data_in(d_ext), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
        .ss_load(ss_load), .ss_din(ss_din[W-1:0]), .ss_dout(so), .ind(ind),
        .aec(aec), .addr_en(addr_en), .p_out(p_out), .p_dir(p_dir), .p_in(p_in));
      assign ss_dout  = 2304'(so);
      assign ss_width = W;
      assign p_bank   = 4'h0;
    end
    else begin : g6509
      localparam int unsigned W = rm6509_ss_width();
      logic [W-1:0] so;
      rm6509 u_dut (
        .clk(clk), .cen(cen), .rst(rst), .addr(addr), .rw(rw), .sync(sync), .data_out(data_out),
        .data_in(d_ext), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
        .ss_load(ss_load), .ss_din(ss_din[W-1:0]), .ss_dout(so), .ind(ind), .p_bank(p_bank));
      assign ss_dout  = 2304'(so);
      assign ss_width = W;
      assign addr_en  = 1'b0;
      assign p_out    = 8'h00;
      assign p_dir    = 8'h00;
    end
  endgenerate

  logic [CW-1:0] rs;
  logic [7:0]    r_ahi;
  logic          r_vma, r_hsm, r_vda, r_vpa, r_vpb, r_mlb, r_emu;
  logic [1:0]    r_mx;
  /* verilator lint_off UNUSEDSIGNAL */
  logic r_mapn;   // MAP/ (MAP = 0: always 1)
  /* verilator lint_on UNUSEDSIGNAL */
  rm6502 u_ref (
    .clk(clk), .cen(cen), .rst(rst), .addr(r_addr), .rw(r_rw), .sync(r_sync), .data_out(r_data_out),
    .data_in(d_int), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(so_n), .rdy(rdy),
    .ss_load(1'b0), .ss_din('0), .ss_dout(rs),
    .addr_hi(r_ahi), .vma(r_vma), .hsm(r_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(r_vda), .vpa(r_vpa), .vpb(r_vpb), .mlb(r_mlb), .emu(r_emu), .mx(r_mx), .abort_n(1'b1), .ind(r_ind), .map_n(r_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));
  assign r_ss      = 128'(rs);
  assign cpu_width = CW;

  /* verilator lint_off UNUSEDSIGNAL */
  logic unused;
  assign unused = &{1'b0, r_ahi, r_vma, r_hsm, r_vda, r_vpa, r_vpb, r_mlb, r_emu, r_mx, ss_din, aec, p_in};
  /* verilator lint_on UNUSEDSIGNAL */

endmodule
