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

// rm6280 -- HuC6280 without PSG (docs/03-huc6280.md, docs/06-integration.md §4): rm6502 with
// HUC = 1, plus timer, interrupt registers, ports K and O, chip enable and the CPU cen.
//
// cen = one period (OSC1/3). A CPU cycle lasts 1 period at high speed, 4 at low speed; cyc = 1 in the
// period that closes it. The timer counts periods at any speed (docs/03-huc6280.md §6).
// Choices: a read at 1FEC00 and at 1FEC01 returns the counter; at 1FF400/1FF401 and at 1FF800-1FFFFF
// it reads 00; undefined bits read 0; a start written during a slow cycle starts in the period that
// closes that cycle; writing start with the timer already running does nothing.

module rm6280 #(
  parameter bit VDC_WAIT = 1'b1
) (
  input  logic        clk,
  input  logic        cen,
  input  logic        rst,
  output logic        cyc,
  output logic [20:0] addr,
  output logic        rw,
  output logic        vma,
  output logic        sync,
  output logic [7:0]  data_out,
  output logic        hsm,
  input  logic [7:0]  data_in,
  output logic        ce7_n,
  output logic        cek_n,
  output logic        cep_n,
  output logic        cer_n,
  input  logic        irq1_n,
  input  logic        irq2_n,
  input  logic        nmi_n,
  input  logic [7:0]  k_in,
  output logic [7:0]  o_out,
  input  logic        ss_load,
  input  logic [rm6502_pkg::rm6280_ss_width()-1:0] ss_din,
  output logic [rm6502_pkg::rm6280_ss_width()-1:0] ss_dout
);

  import rm6502_pkg::*;

  localparam int unsigned CW = rm6502_ss_width_h(4'd0, 1'b1);   // CPU chain

  /* verilator lint_off UNUSEDPARAM */
  localparam logic SS_CHECK = {((rm6280_ss_width() == CW + $bits(rm6280_ss_t)) ? 1 : 0){1'b1}};
  /* verilator lint_on UNUSEDPARAM */

  // ---------------------------------------------------------------------------
  // State
  // ---------------------------------------------------------------------------
  logic [1:0] tcnt;     // periods of the slow cycle
  logic [6:0] reload, count;
  // Reload write in one step: the CPU data enters rl_d with no logic in front and rl_p says it is
  // pending; it enters reload in the next period. The visible reload is rl_v, which in every period
  // behaves like the original reload (new from the period after the write). Outside the chain.
  logic       rl_p;
  logic [6:0] rl_d, rl_v;
  assign rl_v = rl_p ? rl_d : reload;
  logic [9:0] pre;
  logic       run, tiq;
  logic [2:0] dis;      // IRQ2D, IRQ1D, TIQD (bits 0, 1, 2)
  logic [7:0] o_r;

  rm6280_ss_t si, so;
  assign si = rm6280_ss_t'(ss_din[CW +: $bits(rm6280_ss_t)]);
  always_comb begin
    so.tcnt   = tcnt;
    so.reload = rl_v;
    so.count  = count;
    so.pre    = pre;
    so.run    = run;
    so.tiq    = tiq;
    so.dis    = dis;
    so.o      = o_r;
  end

  // ---------------------------------------------------------------------------
  // CPU
  // ---------------------------------------------------------------------------
  logic        ccen, c_rw, c_vma, c_sync, c_hsm;
  logic [15:0] c_addr;
  /* verilator lint_off UNUSEDSIGNAL */
  logic [7:0]  c_ahi;          // only 21 bits: the top three are 0
  logic        c_vda, c_vpa, c_vpb, c_mlb, c_emu, c_ind, c_mapn;   // 65816 ports (C816 = 0) and ind
  logic [1:0]  c_mx;
  /* verilator lint_on UNUSEDSIGNAL */
  logic [7:0]  c_dout, c_din;
  logic        c_irq2_n, c_irq1_n, c_tiq_n;
  logic [CW-1:0] c_ssout;

  assign ccen = cen & (c_hsm | (tcnt == 2'd3));
  assign cyc  = ccen;

  rm6502 #(.CMOS(1'b1), .HAS_BITS(1'b1), .HAS_WAI_STP(1'b0), .HUC(1'b1), .VDC_WAIT(VDC_WAIT)) u_cpu (
    .clk(clk), .cen(ccen), .rst(rst), .addr(c_addr), .rw(c_rw), .sync(c_sync), .data_out(c_dout),
    .data_in(c_din), .irq_n(c_irq2_n), .nmi_n(nmi_n), .so_n(1'b1), .rdy(1'b1),
    .ss_load(ss_load), .ss_din(ss_din[CW-1:0]), .ss_dout(c_ssout),
    .addr_hi(c_ahi), .vma(c_vma), .hsm(c_hsm), .irq1_n(c_irq1_n), .tiq_n(c_tiq_n),
    .vda(c_vda), .vpa(c_vpa), .vpb(c_vpb), .mlb(c_mlb), .emu(c_emu), .mx(c_mx), .abort_n(1'b1), .ind(c_ind), .map_n(c_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  assign ss_dout = {so, c_ssout};

  assign addr     = {c_ahi[4:0], c_addr};
  assign rw       = c_rw;
  assign vma      = c_vma;
  assign sync     = c_sync;
  assign data_out = c_dout;
  assign hsm      = c_hsm;
  assign o_out    = o_r;

  // ---------------------------------------------------------------------------
  // Map of the FF block (docs/03-huc6280.md §2) and chip enable (docs/06-integration.md §4)
  // ---------------------------------------------------------------------------
  logic       blk_ff, r_tim, r_prt, r_int, r_int2, r_int3, r_none, intreg, wr_now;
  logic [2:0] sub;
  assign blk_ff = (addr[20:13] == 8'hFF);
  assign sub    = addr[12:10];
  assign ce7_n  = ~(c_vma & blk_ff & (sub == 3'd0));
  assign cek_n  = ~(c_vma & blk_ff & (sub == 3'd1));
  assign cep_n  = ~(c_vma & blk_ff & (sub == 3'd2));
  assign cer_n  = ~(c_vma & ~blk_ff);
  assign r_tim  = blk_ff & (sub == 3'd3);
  assign r_prt  = blk_ff & (sub == 3'd4);
  assign r_int  = blk_ff & (sub == 3'd5);
  assign r_int2 = r_int & (addr[1:0] == 2'b10);
  assign r_int3 = r_int & (addr[1:0] == 2'b11);
  assign r_none = blk_ff & sub[2] & sub[1];          // 1FF800-1FFFFF
  assign intreg = r_tim | r_prt | r_int | r_none;
  assign wr_now = c_vma & ~c_rw;

  // read of the internal registers
  logic [7:0] rd_int;
  always_comb begin
    rd_int = 8'h00;
    if (r_tim)       rd_int = {1'b0, count};
    else if (r_prt)  rd_int = k_in;
    else if (r_int2) rd_int = {5'd0, dis};
    else if (r_int3) rd_int = {5'd0, tiq, ~irq1_n, ~irq2_n};
  end
  assign c_din = (c_vma & intreg) ? rd_int : data_in;

  // Lines to the CPU, already masked. A write in the last cycle of an instruction already takes
  // effect in that cycle (docs/03-huc6280.md §6): removing a mask lets it be served immediately.
  logic [2:0] dis_now;
  logic       tiq_now;
  assign dis_now  = (wr_now & r_int2) ? c_dout[2:0] : dis;
  assign tiq_now  = tiq & ~(wr_now & r_int3);
  assign c_irq2_n = irq2_n | dis_now[0];
  assign c_irq1_n = irq1_n | dis_now[1];
  assign c_tiq_n  = ~(tiq_now & ~dis_now[2]);

  // ---------------------------------------------------------------------------
  // Registers: timer (docs/03-huc6280.md §6), ports, interrupts
  // ---------------------------------------------------------------------------
  logic wr_go, start;
  assign wr_go = ccen & wr_now;
  assign start = wr_go & r_tim & addr[0] & c_dout[0] & ~run;

  always_ff @(posedge clk) if (wr_go & r_tim & ~addr[0]) rl_d <= c_dout[6:0];

  always_ff @(posedge clk) begin
    if (rst) begin
      tcnt   <= 2'd0;
      reload <= 7'd0;
      count  <= 7'd0;
      pre    <= 10'd0;
      rl_p   <= 1'b0;
      run    <= 1'b0;
      tiq    <= 1'b0;
      dis    <= 3'd0;
      o_r    <= 8'hFF;
    end
    else if (ss_load) begin
      tcnt   <= si.tcnt;
      reload <= si.reload;
      count  <= si.count;
      pre    <= si.pre;
      rl_p   <= 1'b0;
      run    <= si.run;
      tiq    <= si.tiq;
      dis    <= si.dis;
      o_r    <= si.o;
    end
    else if (cen) begin
      tcnt <= ccen ? 2'd0 : tcnt + 2'd1;
      // reload: the pending write enters the register (rl_v already gave it)
      rl_p <= wr_go & r_tim & ~addr[0];
      if (rl_p) reload <= rl_d;
      // one decrement every 1024 periods; on borrow, reload and TIQ in the same period
      if (run) begin
        if (pre == 10'd1023) begin
          pre <= 10'd0;
          if (count == 7'd0) begin
            count <= rl_v;
            tiq   <= 1'b1;
          end
          else count <= count - 7'd1;
        end
        else pre <= pre + 10'd1;
      end
      if (wr_go) begin
        if (r_tim &  addr[0]) run    <= c_dout[0];
        if (r_prt)            o_r    <= c_dout;
        if (r_int2)           dis    <= c_dout[2:0];
        if (r_int3 & ~(run & (pre == 10'd1023) & (count == 7'd0))) tiq <= 1'b0;
      end
      // start: reload and prescaler cleared in the period of the write. The period of the write counts
      // as the first: the decrement falls at the close of period 1023, and a read in cycle 1024
      // already returns reload - 1 (docs/03-huc6280.md §6)
      if (start) begin
        count <= rl_v;
        pre   <= 10'd1;
      end
    end
  end

endmodule
