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

// Bench wrapper of the HuC6280: rm6502 with HUC = 1 or the whole rm6280 (TOP6280 = 1).
// Savestate on 320 bits; start state at an instruction boundary, with MPR, T and speed.

module rm6502_huc_tb #(
  parameter bit TOP6280 = 1'b0
) (
  input  logic         clk,
  input  logic         cen,      // CPU: one cycle; rm6280: one period
  input  logic         rst,
  output logic [20:0]  paddr,
  output logic         rw,
  output logic         vma,
  output logic         sync,
  output logic         hsm,
  output logic         cyc,
  output logic [7:0]   data_out,
  input  logic [7:0]   data_in,
  input  logic         irq_n,    // CPU: IRQ2 masked; rm6280: IRQ2 pin
  input  logic         irq1_n,
  input  logic         tiq_n,    // CPU only
  input  logic         nmi_n,
  input  logic         ss_load,
  input  logic [319:0] ss_din,
  output logic [319:0] ss_dout,
  output logic [31:0]  ss_width,
  output logic         ind,         // CPU only
  // rm6280
  output logic [3:0]   ce_n,     // {cer, cep, cek, ce7}
  input  logic [7:0]   k_in,
  output logic [7:0]   o_out,
  // start state
  input  logic [15:0]  b_pc,
  input  logic [7:0]   b_a,
  input  logic [7:0]   b_x,
  input  logic [7:0]   b_y,
  input  logic [7:0]   b_s,
  input  logic [7:0]   b_p,      // N V T B D I Z C: bit 5 is T
  input  logic [63:0]  b_mpr,
  input  logic         b_hsm,
  output logic [319:0] ss_boot,
  // registers
  output logic [7:0]   q_a,
  output logic [7:0]   q_x,
  output logic [7:0]   q_y,
  output logic [7:0]   q_s,
  output logic [7:0]   q_p,      // N V T 0 D I Z C
  output logic [15:0]  q_pc,
  output logic [63:0]  q_mpr
);

  import rm6502_pkg::*;

  localparam int unsigned CW  = rm6502_ss_width_h(4'd0, 1'b1);
  localparam int unsigned SSW = TOP6280 ? rm6280_ss_width() : CW;

  logic [SSW-1:0] dout;
  rm6502_ss_t     st;
  rm6502_ssh_t    sh;

  generate
    if (TOP6280) begin : g_top
      logic [20:0] a21;
      rm6280 u_dut (
        .clk(clk), .cen(cen), .rst(rst), .cyc(cyc), .addr(a21), .rw(rw), .vma(vma), .sync(sync),
        .data_out(data_out), .hsm(hsm), .data_in(data_in),
        .ce7_n(ce_n[0]), .cek_n(ce_n[1]), .cep_n(ce_n[2]), .cer_n(ce_n[3]),
        .irq1_n(irq1_n), .irq2_n(irq_n), .nmi_n(nmi_n), .k_in(k_in), .o_out(o_out),
        .ss_load(ss_load), .ss_din(ss_din[SSW-1:0]), .ss_dout(dout));
      assign paddr = a21;
      assign ind   = 1'b0;
    end
    else begin : g_cpu
      logic [15:0] a16;
      logic [7:0]  ahi;
      /* verilator lint_off UNUSEDSIGNAL */
      logic        c8_vda, c8_vpa, c8_vpb, c8_mlb, c8_emu, c8_mapn;   // 65816 ports (C816 = 0)
      logic [1:0]  c8_mx;
      /* verilator lint_on UNUSEDSIGNAL */
      rm6502 #(.CMOS(1'b1), .HAS_BITS(1'b1), .HUC(1'b1)) u_dut (
        .clk(clk), .cen(cen), .rst(rst), .addr(a16), .rw(rw), .sync(sync), .data_out(data_out),
        .data_in(data_in), .irq_n(irq_n), .nmi_n(nmi_n), .so_n(1'b1), .rdy(1'b1),
        .ss_load(ss_load), .ss_din(ss_din[SSW-1:0]), .ss_dout(dout),
        .addr_hi(ahi), .vma(vma), .hsm(hsm), .irq1_n(irq1_n), .tiq_n(tiq_n),
        .vda(c8_vda), .vpa(c8_vpa), .vpb(c8_vpb), .mlb(c8_mlb), .emu(c8_emu), .mx(c8_mx), .abort_n(1'b1), .ind(ind), .map_n(c8_mapn),
        .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));
      assign paddr = {ahi[4:0], a16};
      assign cyc   = cen;
      assign ce_n  = 4'hF;
      assign o_out = 8'hFF;
      /* verilator lint_off UNUSEDSIGNAL */
      logic unused_c;
      assign unused_c = &{1'b0, ahi[7:5], k_in};
      /* verilator lint_on UNUSEDSIGNAL */
    end
  endgenerate

  // start state: rm6502_ss_boot, with the physical address and the HuC6280 extension
  rm6502_ss_t  bs;
  rm6502_ssh_t bh;
  logic [7:0]  mp;
  always_comb begin
    mp       = b_mpr[b_pc[15:13]*8 +: 8];
    bs       = rm6502_ss_boot(b_pc, b_a, b_x, b_y, b_s, b_p);
    bs.addr  = {mp[2:0], b_pc[12:0]};
    bh       = '0;
    bh.mpr   = b_mpr;
    bh.pend  = 3'b011;
    bh.vma   = 1'b1;
    bh.lah   = b_pc[15:13];
    bh.ph    = mp[7:3];
    bh.t     = b_p[5];
    bh.hsm   = b_hsm;
    ss_boot  = 320'({bh, bs});
    ss_width = SSW;
    ss_dout  = 320'(dout);
    st       = rm6502_ss_t'(dout[$bits(rm6502_ss_t)-1:0]);
    sh       = rm6502_ssh_t'(dout[CW-1:$bits(rm6502_ss_t)]);
    q_a      = st.a;
    q_x      = st.x;
    q_y      = st.y;
    q_s      = st.s;
    q_p      = {st.p[5:4], sh.t, 1'b0, st.p[3:0]};
    q_pc     = st.pc;
    q_mpr    = sh.mpr;
  end

  /* verilator lint_off UNUSEDSIGNAL */
  logic unused;
  assign unused = &{1'b0, ss_din, st, sh, b_p[4], tiq_n};
  /* verilator lint_on UNUSEDSIGNAL */

endmodule
