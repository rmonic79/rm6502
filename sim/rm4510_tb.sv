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

// Bench of the whole rm4510: ports brought out, small dividers (parameters) to run timer, TOD, power-on
// and RESTORE in simulation; chain width and ICRB_NMI as outputs for the C++ program.
module rm4510_tb #(
  parameter bit          ICRB_NMI      = 1'b0,
  parameter int unsigned POR_TICKS     = 20,
  parameter int unsigned RESTORE_TICKS = 37,
  parameter int unsigned C1_DIV        = 3,
  parameter int unsigned TOD_DIV60     = 4,
  parameter int unsigned TOD_DIV50     = 3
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
  input  logic        restr_n,
  input  logic [7:0]  pa_in,
  output logic [7:0]  pa_out,
  output logic [7:0]  pa_dir,
  input  logic [7:0]  pb_in,
  output logic [7:0]  pb_out,
  output logic [7:0]  pb_dir,
  input  logic [7:0]  pd_in,
  output logic [7:0]  pd_out,
  output logic [7:0]  pd_dir,
  input  logic [1:0]  pe_in,
  output logic [1:0]  pe_out,
  output logic [1:0]  pe_dir,
  input  logic        pc2_in,
  output logic        pc2_out,
  output logic        pc2_dir,
  output logic        prc3_drv,
  input  logic        prc46_in,
  output logic        prc46_drv,
  input  logic        prc57_in,
  output logic        prc57_drv,
  output logic        pc_n,
  input  logic        cnta_in,
  output logic        cnta_out,
  output logic        cnta_oe,
  input  logic        spa_in,
  output logic        spa_out,
  output logic        spa_oe,
  input  logic        cntb_in,
  output logic        cntb_out,
  output logic        cntb_oe,
  input  logic        spb_in,
  output logic        spb_out,
  output logic        spb_oe,
  input  logic        flaga_n_in,
  output logic        flaga_out,
  output logic        flaga_oe,
  input  logic        flagb_n_in,
  output logic        fs_dmode,
  output logic        fs_dir,
  output logic        txd,
  input  logic        rxd,
  input  logic        ss_load,
  input  logic [rm6502_pkg::rm4510_ss_width(C1_DIV, TOD_DIV60, TOD_DIV50, POR_TICKS, RESTORE_TICKS)-1:0] ss_din,
  output logic [rm6502_pkg::rm4510_ss_width(C1_DIV, TOD_DIV60, TOD_DIV50, POR_TICKS, RESTORE_TICKS)-1:0] ss_dout,
  output logic [31:0] ss_width,
  output logic        icrb_nmi
);
  rm4510 #(.ICRB_NMI(ICRB_NMI), .POR_TICKS(POR_TICKS), .RESTORE_TICKS(RESTORE_TICKS), .C1_DIV(C1_DIV),
           .TOD_DIV60(TOD_DIV60), .TOD_DIV50(TOD_DIV50)) u_dut (.*);
  assign ss_width = rm6502_pkg::rm4510_ss_width(C1_DIV, TOD_DIV60, TOD_DIV50, POR_TICKS, RESTORE_TICKS);
  assign icrb_nmi = ICRB_NMI;
endmodule
