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

// Measurement wrapper of rm4510 (docs/06-integration.md §8): every input and every output goes through a
// wrapper register. To fit in the 145 pins of the device: the 37 inputs of the ports, the serial ports and
// RESTORE come from a shift register on one pin (p_si); the port and serial outputs leave XOR-folded onto 8
// pins (no bit is lost). The CPU bus, the interrupt lines and the resets have their own pins. SS = 1: the
// savestate is connected to a shift register (ss_din = the register, ss_dout captured in the same one).
// SS = 0: savestate off. Chip parameters at their default values.

module rm4510bench #(
  parameter bit SS = 1'b1
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        bcen,
  input  logic        rst,
  output logic        extrst_n,
  output logic        rst_drv_n,
  output logic [15:0] addr,
  output logic [3:0]  addr_hi,
  output logic        rw,
  output logic        sync,
  output logic        map_n,
  output logic [7:0]  data_out,
  output logic        addr_en,
  input  logic [7:0]  data_in,
  input  logic        io_n,
  output logic        ireg,
  input  logic        aec,
  input  logic        dma_n,
  input  logic        irq_n,
  input  logic        nmi_n,
  output logic        irq_drv_n,
  output logic        nmi_drv_n,
  input  logic        p_si,
  output logic [7:0]  p_xo,
  input  logic        ss_load,
  input  logic        ss_cap,
  input  logic        ss_si,
  output logic        ss_so
);

  localparam int unsigned W = rm6502_pkg::rm4510_ss_width(7, 102273, 101339, 6443181, 30068);

  // inputs with a pin, registered
  logic        q_cen, q_bcen, q_rst, q_io_n, q_aec, q_dma_n, q_irq_n, q_nmi_n;
  logic [7:0]  q_din;
  always_ff @(posedge clk)
    {q_cen, q_bcen, q_rst, q_din, q_io_n, q_aec, q_dma_n, q_irq_n, q_nmi_n} <=
      {cen, bcen, rst, data_in, io_n, aec, dma_n, irq_n, nmi_n};

  // port inputs from a shift register
  logic [36:0] p_q;
  always_ff @(posedge clk) p_q <= {p_q[35:0], p_si};
  logic [7:0]  q_pa, q_pb, q_pd;
  logic [1:0]  q_pe;
  logic        q_restr_n, q_pc2, q_p46, q_p57, q_cnta, q_spa, q_cntb, q_spb, q_fla, q_flb, q_rxd;
  assign {q_pa, q_pb, q_pd, q_pe, q_restr_n, q_pc2, q_p46, q_p57, q_cnta, q_spa, q_cntb, q_spb, q_fla, q_flb,
          q_rxd} = p_q;

  // outputs with a pin, registered
  logic        d_extrst_n, d_rst_drv_n, d_rw, d_sync, d_map_n, d_addr_en, d_ireg, d_irq_drv_n, d_nmi_drv_n;
  logic [15:0] d_addr;
  logic [3:0]  d_addr_hi;
  logic [7:0]  d_dout;
  always_ff @(posedge clk)
    {extrst_n, rst_drv_n, addr, addr_hi, rw, sync, map_n, data_out, addr_en, ireg, irq_drv_n, nmi_drv_n} <=
      {d_extrst_n, d_rst_drv_n, d_addr, d_addr_hi, d_rw, d_sync, d_map_n, d_dout, d_addr_en, d_ireg,
       d_irq_drv_n, d_nmi_drv_n};

  // port and serial outputs, XOR-folded
  logic [7:0]  d_pa_out, d_pa_dir, d_pb_out, d_pb_dir, d_pd_out, d_pd_dir;
  logic [1:0]  d_pe_out, d_pe_dir;
  logic        d_pc2_out, d_pc2_dir, d_prc3, d_prc46, d_prc57, d_pc_n;
  logic        d_cnta_out, d_cnta_oe, d_spa_out, d_spa_oe, d_cntb_out, d_cntb_oe, d_spb_out, d_spb_oe;
  logic        d_flaga_out, d_flaga_oe, d_fs_dmode, d_fs_dir, d_txd;
  logic [71:0] pv;
  assign pv = {d_pa_out, d_pa_dir, d_pb_out, d_pb_dir, d_pd_out, d_pd_dir, d_pe_out, d_pe_dir, d_pc2_out,
               d_pc2_dir, d_prc3, d_prc46, d_prc57, d_pc_n, d_cnta_out, d_cnta_oe, d_spa_out, d_spa_oe,
               d_cntb_out, d_cntb_oe, d_spb_out, d_spb_oe, d_flaga_out, d_flaga_oe, d_fs_dmode, d_fs_dir,
               d_txd, 1'b0};
  always_ff @(posedge clk)
    for (int k = 0; k < 8; k++) p_xo[k] <= ^pv[9*k +: 9];

  logic        load_q, cap_q, si_q;
  logic [W-1:0] ss_d, ss_i;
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

  rm4510 u_chip (
    .clk(clk), .cen(q_cen), .bcen(q_bcen), .rst(q_rst), .extrst_n(d_extrst_n), .rst_drv_n(d_rst_drv_n),
    .addr(d_addr), .addr_hi(d_addr_hi), .rw(d_rw), .sync(d_sync), .map_n(d_map_n), .data_out(d_dout),
    .addr_en(d_addr_en), .data_in(q_din), .io_n(q_io_n), .ireg(d_ireg), .aec(q_aec), .dma_n(q_dma_n),
    .irq_n(q_irq_n), .nmi_n(q_nmi_n), .irq_drv_n(d_irq_drv_n), .nmi_drv_n(d_nmi_drv_n), .restr_n(q_restr_n),
    .pa_in(q_pa), .pa_out(d_pa_out), .pa_dir(d_pa_dir), .pb_in(q_pb), .pb_out(d_pb_out), .pb_dir(d_pb_dir),
    .pd_in(q_pd), .pd_out(d_pd_out), .pd_dir(d_pd_dir), .pe_in(q_pe), .pe_out(d_pe_out), .pe_dir(d_pe_dir),
    .pc2_in(q_pc2), .pc2_out(d_pc2_out), .pc2_dir(d_pc2_dir), .prc3_drv(d_prc3), .prc46_in(q_p46),
    .prc46_drv(d_prc46), .prc57_in(q_p57), .prc57_drv(d_prc57), .pc_n(d_pc_n),
    .cnta_in(q_cnta), .cnta_out(d_cnta_out), .cnta_oe(d_cnta_oe), .spa_in(q_spa), .spa_out(d_spa_out),
    .spa_oe(d_spa_oe), .cntb_in(q_cntb), .cntb_out(d_cntb_out), .cntb_oe(d_cntb_oe), .spb_in(q_spb),
    .spb_out(d_spb_out), .spb_oe(d_spb_oe), .flaga_n_in(q_fla), .flaga_out(d_flaga_out), .flaga_oe(d_flaga_oe),
    .flagb_n_in(q_flb), .fs_dmode(d_fs_dmode), .fs_dir(d_fs_dir), .txd(d_txd), .rxd(q_rxd),
    .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d));

endmodule
