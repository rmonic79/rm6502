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

// Measurement wrapper of the NMOS core with the opcode transform set at run time (OPC_RT = 1,
// docs/06-integration.md §9): like rm6502_bench, every input and every output goes through a wrapper
// register, the 42 configuration bits too (so the opc_*_i ports are not constant). SS = 1: the savestate
// is connected to a shift register (ss_din = the register, ss_dout captured in the same one), so a few
// pins are enough. SS = 0: savestate off.

module rm6502_xrbench #(
  parameter bit          SS    = 1'b1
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
  input  logic        ss_cap,
  input  logic        ss_si,
  output logic        ss_so,
  input  logic        opc_xf,
  input  logic [23:0] opc_perm,
  input  logic        opc_cond,
  input  logic [15:0] opc_amask
);

  localparam int unsigned W = rm6502_pkg::rm6502_ss_width_w(4'd0, 1'b0, 1'b0, 1'b0, 1'b1);

  logic        cen_q, rst_q, irq_q, nmi_q, so_q, rdy_q, load_q, cap_q, si_q;
  logic [7:0]  din_q;
  logic        xf_q, cond_q;
  logic [23:0] perm_q;
  logic [15:0] amask_q;
  logic [15:0] addr_d;
  logic        rw_d, sync_d;
  logic [7:0]  dout_d;
  logic [W-1:0] ss_d, ss_i;

  always_ff @(posedge clk) begin
    cen_q    <= cen;
    rst_q    <= rst;
    irq_q    <= irq_n;
    nmi_q    <= nmi_n;
    so_q     <= so_n;
    rdy_q    <= rdy;
    din_q    <= data_in;
    xf_q     <= opc_xf;
    perm_q   <= opc_perm;
    cond_q   <= opc_cond;
    amask_q  <= opc_amask;
    addr     <= addr_d;
    rw       <= rw_d;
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

  rm6502 #(.OPC_RT(1'b1)) u_cpu (
    .clk(clk), .cen(cen_q), .rst(rst_q), .addr(addr_d), .rw(rw_d), .sync(sync_d),
    .data_out(dout_d), .data_in(din_q), .irq_n(irq_q), .nmi_n(nmi_q), .so_n(so_q),
    .rdy(rdy_q), .ss_load(load_q), .ss_din(ss_i), .ss_dout(ss_d),
    .opc_xf_i(xf_q), .opc_perm_i(perm_q), .opc_cond_i(cond_q), .opc_amask_i(amask_q));

endmodule
