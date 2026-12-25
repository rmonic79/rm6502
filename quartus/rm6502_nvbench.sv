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

// Measurement wrapper of the NMOS modules (docs/06-integration.md §6): VAR 0 = rm6510 (PORT_BITS 6,
// 7, 8), 1 = rm6508, 2 = rm6509. Every input and every output goes through a wrapper register.
// SS = 1: the savestate is connected to a shift register; SS = 0: off.

module rm6502_nvbench #(
  parameter int VAR       = 0,
  parameter int PORT_BITS = 6,
  parameter bit SS        = 1'b1
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  output logic [15:0] addr,
  output logic        rw,
  output logic        sync,
  output logic        ind,
  output logic [7:0]  data_out,
  input  logic [7:0]  data_in,
  input  logic        irq_n,
  input  logic        nmi_n,
  input  logic        so_n,
  input  logic        rdy,
  input  logic        aec,
  output logic        addr_en,
  output logic [7:0]  p_out,
  output logic [7:0]  p_dir,
  input  logic [7:0]  p_in,
  output logic [3:0]  p_bank,
  input  logic        ss_load,
  input  logic        ss_cap,
  input  logic        ss_si,
  output logic        ss_so
);

  import rm6502_pkg::*;

  localparam int unsigned W = (VAR == 0) ? rm6510_ss_width() : ((VAR == 1) ? rm6508_ss_width() : rm6509_ss_width());

  logic        cen_q, rst_q, irq_q, nmi_q, so_q, rdy_q, aec_q, load_q, cap_q, si_q;
  logic [7:0]  din_q, pin_q;
  logic [15:0] addr_d;
  logic [7:0]  dout_d, pout_d, pdir_d;
  logic [3:0]  pbank_d;
  logic        rw_d, sync_d, ind_d, aen_d;
  logic [W-1:0] ss_d, ss_i;

  always_ff @(posedge clk) begin
    cen_q    <= cen;
    rst_q    <= rst;
    irq_q    <= irq_n;
    nmi_q    <= nmi_n;
    so_q     <= so_n;
    rdy_q    <= rdy;
    aec_q    <= aec;
    din_q    <= data_in;
    pin_q    <= p_in;
    addr     <= addr_d;
    rw       <= rw_d;
    sync     <= sync_d;
    ind      <= ind_d;
    data_out <= dout_d;
    addr_en  <= aen_d;
    p_out    <= pout_d;
    p_dir    <= pdir_d;
    p_bank   <= pbank_d;
  end

  generate
    if (SS) begin : g_ss
      logic [W-1:0] ss_q;
      always_ff @(posedge clk) begin
        load_q <= ss_load;
        cap_q  <= ss_cap;
        si_q   <= ss_si;
        ss_q   <= cap_q ? ss_d : {ss_q[W-2:0], si_q};
        ss_so  <= ss_q[W-1];
      end
      assign ss_i = ss_q;
    end
    else begin : g_nss
      assign ss_i   = '0;
      assign load_q = 1'b0;
      assign cap_q  = 1'b0;
      assign si_q   = 1'b0;
      always_ff @(posedge clk) ss_so <= ss_load ^ ss_cap ^ ss_si;
    end
  endgenerate

  generate
    if (VAR == 0) begin : g6510
      rm6510 #(.PORT_BITS(PORT_BITS)) u_chip (
        .clk(clk), .cen(cen_q), .rst(rst_q), .addr(addr_d), .rw(rw_d), .sync(sync_d), .data_out(dout_d),
        .data_in(din_q), .irq_n(irq_q), .nmi_n(nmi_q), .so_n(so_q), .rdy(rdy_q),
        .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d), .ind(ind_d),
        .aec(aec_q), .addr_en(aen_d), .p_out(pout_d), .p_dir(pdir_d), .p_in(pin_q));
      assign pbank_d = 4'h0;
    end
    else if (VAR == 1) begin : g6508
      rm6508 u_chip (
        .clk(clk), .cen(cen_q), .rst(rst_q), .addr(addr_d), .rw(rw_d), .sync(sync_d), .data_out(dout_d),
        .data_in(din_q), .irq_n(irq_q), .nmi_n(nmi_q), .so_n(so_q), .rdy(rdy_q),
        .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d), .ind(ind_d),
        .aec(aec_q), .addr_en(aen_d), .p_out(pout_d), .p_dir(pdir_d), .p_in(pin_q));
      assign pbank_d = 4'h0;
    end
    else begin : g6509
      rm6509 u_chip (
        .clk(clk), .cen(cen_q), .rst(rst_q), .addr(addr_d), .rw(rw_d), .sync(sync_d), .data_out(dout_d),
        .data_in(din_q), .irq_n(irq_q), .nmi_n(nmi_q), .so_n(so_q), .rdy(rdy_q),
        .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d), .ind(ind_d), .p_bank(pbank_d));
      assign aen_d  = aec_q;
      assign pout_d = pin_q;
      assign pdir_d = 8'h00;
    end
  endgenerate

endmodule
