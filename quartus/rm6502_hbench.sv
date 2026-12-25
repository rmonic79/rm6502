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

// Measurement wrappers of the HuC6280: every input and every output goes through a wrapper
// register. rm6502_hbench: rm6502 with HUC = 1. rm6280_bench: the whole rm6280. SS = 1: savestate
// on a shift register (ss_din = the register, ss_dout captured in the same one); SS = 0: savestate
// off.

module rm6502_hbench #(
  parameter bit SS = 1'b1
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  output logic [15:0] addr,
  output logic [7:0]  addr_hi,
  output logic        rw,
  output logic        vma,
  output logic        hsm,
  output logic        sync,
  output logic [7:0]  data_out,
  input  logic [7:0]  data_in,
  input  logic        irq_n,
  input  logic        irq1_n,
  input  logic        tiq_n,
  input  logic        nmi_n,
  input  logic        ss_load,
  input  logic        ss_cap,
  input  logic        ss_si,
  output logic        ss_so
);

  localparam int unsigned W = rm6502_pkg::rm6502_ss_width_h(4'd0, 1'b1);

  logic        cen_q, rst_q, irq_q, irq1_q, tiq_q, nmi_q, load_q, cap_q, si_q;
  logic [7:0]  din_q, ahi_d, dout_d;
  logic [15:0] addr_d;
  logic        rw_d, vma_d, hsm_d, sync_d;
  logic [W-1:0] ss_d, ss_i;

  always_ff @(posedge clk) begin
    cen_q    <= cen;
    rst_q    <= rst;
    irq_q    <= irq_n;
    irq1_q   <= irq1_n;
    tiq_q    <= tiq_n;
    nmi_q    <= nmi_n;
    din_q    <= data_in;
    addr     <= addr_d;
    addr_hi  <= ahi_d;
    rw       <= rw_d;
    vma      <= vma_d;
    hsm      <= hsm_d;
    sync     <= sync_d;
    data_out <= dout_d;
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

  rm6502 #(.CMOS(1'b1), .HAS_BITS(1'b1), .HUC(1'b1)) u_cpu (
    .clk(clk), .cen(cen_q), .rst(rst_q), .addr(addr_d), .rw(rw_d), .sync(sync_d),
    .data_out(dout_d), .data_in(din_q), .irq_n(irq_q), .nmi_n(nmi_q), .so_n(1'b1),
    .rdy(1'b1), .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d),
    .addr_hi(ahi_d), .vma(vma_d), .hsm(hsm_d), .irq1_n(irq1_q), .tiq_n(tiq_q));

endmodule

module rm6280_bench #(
  parameter bit SS = 1'b1
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  output logic        cyc,
  output logic [20:0] addr,
  output logic        rw,
  output logic        vma,
  output logic        hsm,
  output logic        sync,
  output logic [7:0]  data_out,
  input  logic [7:0]  data_in,
  output logic [3:0]  ce_n,
  input  logic        irq1_n,
  input  logic        irq2_n,
  input  logic        nmi_n,
  input  logic [7:0]  k_in,
  output logic [7:0]  o_out,
  input  logic        ss_load,
  input  logic        ss_cap,
  input  logic        ss_si,
  output logic        ss_so
);

  localparam int unsigned W = rm6502_pkg::rm6280_ss_width();

  logic        cen_q, rst_q, irq1_q, irq2_q, nmi_q, load_q, cap_q, si_q;
  logic [7:0]  din_q, k_q, dout_d, o_d;
  logic [20:0] addr_d;
  logic [3:0]  ce_d;
  logic        cyc_d, rw_d, vma_d, hsm_d, sync_d;
  logic [W-1:0] ss_d, ss_i;

  always_ff @(posedge clk) begin
    cen_q    <= cen;
    rst_q    <= rst;
    irq1_q   <= irq1_n;
    irq2_q   <= irq2_n;
    nmi_q    <= nmi_n;
    din_q    <= data_in;
    k_q      <= k_in;
    cyc      <= cyc_d;
    addr     <= addr_d;
    rw       <= rw_d;
    vma      <= vma_d;
    hsm      <= hsm_d;
    sync     <= sync_d;
    data_out <= dout_d;
    ce_n     <= ce_d;
    o_out    <= o_d;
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

  rm6280 u_chip (
    .clk(clk), .cen(cen_q), .rst(rst_q), .cyc(cyc_d), .addr(addr_d), .rw(rw_d), .vma(vma_d),
    .sync(sync_d), .data_out(dout_d), .hsm(hsm_d), .data_in(din_q),
    .ce7_n(ce_d[0]), .cek_n(ce_d[1]), .cep_n(ce_d[2]), .cer_n(ce_d[3]),
    .irq1_n(irq1_q), .irq2_n(irq2_q), .nmi_n(nmi_q), .k_in(k_q), .o_out(o_d),
    .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d));

endmodule
