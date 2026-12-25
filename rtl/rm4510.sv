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

// rm4510 -- CSG 4510: rm6502 with CE02 = 1 and MAP = 1, plus two 4526 I/O cores, the 4511 UART, port E, FSREG
// and FAST SERIAL, PC/, RESTORE, power-on reset, AEC and DMA/ (docs/06-integration.md §8; facts
// docs/05-65ce02-4510.md §8; timing choices and rules docs/05-65ce02-4510.md §9, P1-P24).
//
// Single clock domain: cen = CPU cycle (PH0), bcen = BAUDCLK pulse. Every state changes on the clk edge; on
// the same edge first the counter events (from the state before the edge), then the CPU access, which wins on
// the fields it touches (P19). A register read returns the state before the edge that closes the cycle;
// interrupt and UART events on the same edge as a read that clears them are kept (P19, P24 i).

/* verilator lint_off DECLFILENAME */
module rm4510 #(
/* verilator lint_on DECLFILENAME */
  parameter bit          ICRB_NMI      = 1'b0,      // 1: ICRB on NMI/ instead of IRQ/ (P11)
  parameter int unsigned POR_TICKS     = 6443181,   // power-on reset, bcen pulses (P15)
  parameter int unsigned RESTORE_TICKS = 30068,     // RESTORE NMI, bcen pulses (P14)
  parameter int unsigned C1_DIV        = 7,         // C1MHZ = bcen / C1_DIV (P1, P20)
  parameter int unsigned TOD_DIV60     = 102273,    // 10 Hz of the TODs from C1MHZ, CRx7 = 0
  parameter int unsigned TOD_DIV50     = 101339     // CRx7 = 1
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
  output logic [rm6502_pkg::rm4510_ss_width(C1_DIV, TOD_DIV60, TOD_DIV50, POR_TICKS, RESTORE_TICKS)-1:0] ss_dout
);

  import rm6502_pkg::*;

  // ---------------------------------------------------------------------------
  // Chain: CPU, core A, core B, UART, rest, C1MHZ divider, power-on, RESTORE
  // ---------------------------------------------------------------------------
  localparam int unsigned CW  = rm6502_ss_width_z(4'd0, 1'b0, 1'b0, 1'b1, 1'b0, 1'b1);
  localparam int unsigned C1W = rm4510_cw(C1_DIV - 1);
  localparam int unsigned TW  = rm4510_cw((TOD_DIV60 > TOD_DIV50) ? TOD_DIV60 : TOD_DIV50);
  localparam int unsigned PW  = rm4510_cw(POR_TICKS);
  localparam int unsigned RW  = rm4510_cw(RESTORE_TICKS);
  localparam int unsigned KW  = $bits(rm4526_ss_t) + TW;
  localparam int unsigned UW  = $bits(rm4511_ss_t);
  localparam int unsigned MW  = $bits(rm4510_ss_t);
  localparam int unsigned OA  = CW;
  localparam int unsigned OB  = OA + KW;
  localparam int unsigned OU  = OB + KW;
  localparam int unsigned OM  = OU + UW;
  localparam int unsigned OC  = OM + MW;
  localparam int unsigned OP  = OC + C1W;
  localparam int unsigned OR  = OP + PW;
  localparam int unsigned SSW = rm4510_ss_width(C1_DIV, TOD_DIV60, TOD_DIV50, POR_TICKS, RESTORE_TICKS);
  /* verilator lint_off UNUSEDPARAM */
  localparam logic SS_CHECK = {((SSW == OR + RW) && (C1_DIV >= 1) && (TOD_DIV60 >= 1) && (TOD_DIV50 >= 1) ? 1 : 0){1'b1}};
  /* verilator lint_on UNUSEDPARAM */
  localparam logic [C1W-1:0] C1_TOP = C1W'(C1_DIV - 1);
  localparam logic [PW-1:0]  P_TOP  = PW'(POR_TICKS);
  localparam logic [RW-1:0]  R_TOP  = RW'(RESTORE_TICKS);

  // ---------------------------------------------------------------------------
  // Power-on reset (P15): from the configuration, POR_TICKS bcen pulses; rst does not restart it
  // ---------------------------------------------------------------------------
  logic [PW-1:0] porc, porc_d;
  initial porc = '0;                            // value from the configuration
  logic          por, rp, ldp;
  // registered por: equals (porc != POR_TICKS), computed from the value of porc after the edge
  initial por = (POR_TICKS != 0);
  assign rp  = rst | (por & ~ss_load);          // reset of everything else
  assign ldp = ss_load & ~rst;                  // chain load (rst wins)
  assign porc_d = ldp ? ss_din[OP +: PW] : ((bcen & por) ? porc + 1'b1 : porc);
  always_ff @(posedge clk) begin
    porc <= porc_d;
    por  <= (porc_d != P_TOP);
  end
  assign extrst_n  = ~por;
  assign rst_drv_n = ~por;

  // ---------------------------------------------------------------------------
  // Rest of the state: port E, FSREG, PC/, input samples; C1MHZ divider; RESTORE
  // ---------------------------------------------------------------------------
  rm4510_ss_t    m, m0, mi;
  logic [C1W-1:0] c1c;
  logic [RW-1:0]  rsc;                          // RESTORE: remaining pulses with NMI low
  assign mi = rm4510_ss_t'(ss_din[OM +: MW]);
  always_comb begin
    m0      = '0;
    m0.smp  = '1;                               // samples at 1, lines high (P24 a)
  end

  // samples at bcen and edges (P20): edge = input at that bcen differs from the saved sample
  logic [9:0] smp_in;
  assign smp_in = {cnta_in, spa_in, cntb_in, spb_in, flaga_n_in, flagb_n_in, rxd, pc2_in, restr_n, prc57_in};
  logic r_cnta, r_cntb, f_flaga, f_flagb, r_pc2, f_restr;
  assign r_cnta  = bcen &  cnta_in    & ~m.smp[9];
  assign r_cntb  = bcen &  cntb_in    & ~m.smp[7];
  assign f_flaga = bcen & ~flaga_n_in &  m.smp[5];
  assign f_flagb = bcen & ~flagb_n_in &  m.smp[4];
  assign r_pc2   = bcen &  pc2_in     & ~m.smp[2];
  assign f_restr = bcen & ~restr_n    &  m.smp[1];

  // C1MHZ (P20)
  logic c1;
  assign c1 = bcen & (c1c == C1_TOP);

  // FAST SERIAL (P10, P24 f)
  logic dmode, fsdir;
  assign dmode = m.fsreg[1];
  assign fsdir = m.fsreg[0];

  // ---------------------------------------------------------------------------
  // CPU
  // ---------------------------------------------------------------------------
  logic [15:0] c_addr;
  logic [7:0]  c_dout, c_din;
  logic        c_rw, c_sync, c_mapn, c_rdy, c_irq, c_nmi;
  logic [CW-1:0] c_ss;
  /* verilator lint_off UNUSEDSIGNAL */
  logic        c_vma, c_hsm, c_vda, c_vpa, c_vpb, c_mlb, c_emu, c_ind;   // ports of other variants
  logic [7:0]  c_ahi;                                                  // A19-A16 in bits 3-0
  logic [1:0]  c_mx;
  /* verilator lint_on UNUSEDSIGNAL */
  assign c_rdy = aec & dma_n;                   // P16: CPU stopped, writes included

  rm6502 #(.CMOS(1'b1), .HAS_BITS(1'b1), .CE02(1'b1), .MAP(1'b1)) u_cpu (
    .clk(clk), .cen(cen), .rst(rp), .addr(c_addr), .rw(c_rw), .sync(c_sync), .data_out(c_dout),
    .data_in(c_din), .irq_n(c_irq), .nmi_n(c_nmi), .so_n(1'b1), .rdy(c_rdy),
    .ss_load(ss_load), .ss_din(ss_din[CW-1:0]), .ss_dout(c_ss),
    .addr_hi(c_ahi), .vma(c_vma), .hsm(c_hsm), .irq1_n(1'b1), .tiq_n(1'b1),
    .vda(c_vda), .vpa(c_vpa), .vpb(c_vpb), .mlb(c_mlb), .emu(c_emu), .mx(c_mx), .abort_n(1'b1), .ind(c_ind),
    .map_n(c_mapn),
    .opc_xf_i(1'b0), .opc_perm_i(24'd0), .opc_cond_i(1'b0), .opc_amask_i(16'd0));

  assign addr     = c_addr;
  assign addr_hi  = c_ahi[3:0];
  assign rw       = c_rw;
  assign sync     = c_sync;
  assign map_n    = c_mapn;
  assign data_out = c_dout;
  assign addr_en  = aec & dma_n;

  // ---------------------------------------------------------------------------
  // Internal registers (P2, P24 h): io_n low, MAP/ high, A9:A8 other than 3, CPU bus (addr_en);
  // the access takes effect on the edge that closes the cycle (cen with the CPU advancing)
  // ---------------------------------------------------------------------------
  logic       acc, rd, wr;
  logic [1:0] g;
  logic [3:0] ra;
  assign g    = c_addr[9:8];
  assign ra   = c_addr[3:0];
  assign ireg = ~io_n & c_mapn & (g != 2'b11) & addr_en;
  assign acc  = ireg & cen;
  assign rd   = acc & c_rw;
  assign wr   = acc & ~c_rw;

  logic rd_a, wr_a, rd_b, wr_b, rd_u, wr_u, prd_acc;
  assign rd_a    = rd & (g == 2'd0);
  assign wr_a    = wr & (g == 2'd0);
  assign rd_b    = rd & (g == 2'd1);
  assign wr_b    = wr & (g == 2'd1);
  assign rd_u    = rd & (g == 2'd2) & (ra < 4'd7);
  assign wr_u    = wr & (g == 2'd2) & (ra < 4'd7);
  assign prd_acc = acc & (g == 2'd1) & (ra == 4'd1);

  // ---------------------------------------------------------------------------
  // I/O cores
  // ---------------------------------------------------------------------------
  /* verilator lint_off UNUSEDSIGNAL */
  logic [7:0] a_rd, b_rd, u_rd;   // read from the current state (for the block benches)
  logic [7:0] a_pr1x, a_ddr1x, b_pr1x, b_ddr1x;   // PR1/DDR1 after the edge: port C needs them
  /* verilator lint_on UNUSEDSIGNAL */
  logic [7:0] a_rdx, b_rdx, u_rdx;
  logic [7:0] a_pr1, a_ddr1, a_pr2, a_ddr2, b_pr2, b_ddr2, pc_rd;
  /* verilator lint_off UNUSEDSIGNAL */
  logic [7:0] b_pr1, b_ddr1;      // port C: PC6, PC7 and DDRC 0, 1, 6, 7 without pin (registers in the chain)
  /* verilator lint_on UNUSEDSIGNAL */
  logic       a_t1on, a_t2on, a_t1o, a_t2o, b_t1on, b_t2on, b_t1o, b_t2o, a_ir, b_ir;
  logic       a_cnto, a_cntoe, a_spo, a_spoe;
  logic [KW-1:0] a_ss, b_ss;

  rm4526 #(.TOD_DIV60(TOD_DIV60), .TOD_DIV50(TOD_DIV50), .TW(TW)) u_ia (
    .clk(clk), .rst(rp), .ld(ldp), .c1(c1),
    .cnt_rise(r_cnta & ~dmode), .cnt_lv(cnta_in), .sp_lv(spa_in), .flg_fall(f_flaga & ~dmode),
    .rd(rd_a), .wr(wr_a), .ra(ra), .wd(c_dout), .p1_rd(pa_in), .p2_rd(pb_in), .rdat(a_rd),
    .ra_nx(ra), .rdat_nx(a_rdx), .pr1_nx(a_pr1x), .ddr1_nx(a_ddr1x),
    .pr1(a_pr1), .ddr1(a_ddr1), .pr2(a_pr2), .ddr2(a_ddr2),
    .t1_on(a_t1on), .t2_on(a_t2on), .t1_out(a_t1o), .t2_out(a_t2o), .ir(a_ir),
    .cnt_oe(a_cntoe), .cnt_out(a_cnto), .sp_oe(a_spoe), .sp_out(a_spo),
    .ss_din(ss_din[OA +: KW]), .ss_dout(a_ss));

  // port C (P5): PC0, PC1 register; PC2 normal; PC3-PC5 as inputs read 1 (line low), as outputs the written
  // value (line low if 1); PC6, PC7 read the lines
  assign pc_rd = {prc57_in, prc46_in, b_ddr1[5] ? b_pr1[5] : 1'b1, b_ddr1[4] ? b_pr1[4] : 1'b1,
                  b_ddr1[3] ? b_pr1[3] : 1'b1, pc2_in, b_pr1[1:0]};

  rm4526 #(.TOD_DIV60(TOD_DIV60), .TOD_DIV50(TOD_DIV50), .TW(TW)) u_ib (
    .clk(clk), .rst(rp), .ld(ldp), .c1(c1),
    .cnt_rise(r_cntb), .cnt_lv(cntb_in), .sp_lv(spb_in), .flg_fall(f_flagb),
    .rd(rd_b), .wr(wr_b), .ra(ra), .wd(c_dout), .p1_rd(pc_rd), .p2_rd(pd_in), .rdat(b_rd),
    .ra_nx(ra), .rdat_nx(b_rdx), .pr1_nx(b_pr1x), .ddr1_nx(b_ddr1x),
    .pr1(b_pr1), .ddr1(b_ddr1), .pr2(b_pr2), .ddr2(b_ddr2),
    .t1_on(b_t1on), .t2_on(b_t2on), .t1_out(b_t1o), .t2_out(b_t2o), .ir(b_ir),
    .cnt_oe(cntb_oe), .cnt_out(cntb_out), .sp_oe(spb_oe), .sp_out(spb_out),
    .ss_din(ss_din[OB +: KW]), .ss_dout(b_ss));

  // ---------------------------------------------------------------------------
  // UART
  // ---------------------------------------------------------------------------
  logic u_txd, u_pc2o, u_ovr, u_irq, u_nmi;
  logic [UW-1:0] u_ss;
  rm4511 u_ur (
    .clk(clk), .rst(rp), .ld(ldp), .bcen(bcen), .rxd_lv(rxd), .pc2_rise(r_pc2),
    .rd(rd_u), .wr(wr_u), .ra(ra[2:0]), .wd(c_dout), .rdat(u_rd), .ra_nx(ra[2:0]), .rdat_nx(u_rdx),
    .txd(u_txd), .pc2o(u_pc2o), .pc2_ovr(u_ovr), .irq(u_irq), .nmi(u_nmi),
    .ss_din(ss_din[OU +: UW]), .ss_dout(u_ss));

  // ---------------------------------------------------------------------------
  // Read (docs/06-integration.md §8: a CPU cycle lasts at least 2 clk ticks, cen never on two edges in a
  // row). The edge before the one that closes a cycle has no cen: the address is already stable. On every clk
  // tick the following are registered: the read of the register at the current address from the state after
  // the edge (at the edge before the close: the state before the edge that closes the cycle,
  // docs/05-65ce02-4510.md §9 P19), the pin choice and the part of ireg that does not depend on AEC and DMA/
  // (io_n and address, stable within the cycle; with the CPU stopped the data does not matter). The pins
  // (ports A, B, D, E, PC2, PRC46, PRC57) are still read live (P4)
  // ---------------------------------------------------------------------------
  logic [1:0] ddre_x, fsreg_x;
  // read from the state after the edge, registered in rv_q: it only matters on the edge before the
  // close, which never has cen, hence no CPU access; after ss_load the tick has cen=0
  assign ddre_x  = rp ? 2'b00 : m.ddre;
  assign fsreg_x = rp ? 2'b00 : m.fsreg;
  logic [7:0] rv_x, rv_q, pin_c;
  // pins to read, binary code (not a state machine: one LUT per bit with the 4 pins):
  // 0 A, 1 B, 2 D, 3 C and E
  logic [1:0] pk_x;
  logic [1:0] pk_q /* synthesis syn_encoding = "user" */;
  logic [7:0] pe_x, pe_q;                       // bits that come from the pins
  logic       s_pa, s_pb, s_pc, s_pd, s_pe;
  always_comb begin
    case (g)
      2'd0:    rv_x = a_rdx;
      2'd1:    rv_x = (ra == 4'd0) ? {2'b00, b_ddr1x[5] ? b_pr1x[5] : 1'b1, b_ddr1x[4] ? b_pr1x[4] : 1'b1,
                                      b_ddr1x[3] ? b_pr1x[3] : 1'b1, 1'b0, b_pr1x[1:0]} : b_rdx;
      2'd2: begin
        case (ra)
          4'd0, 4'd1, 4'd2, 4'd3, 4'd4, 4'd5, 4'd6: rv_x = u_rdx;
          4'd8:    rv_x = {6'd0, ddre_x};
          4'd9:    rv_x = {fsreg_x, 6'd0};
          default: rv_x = 8'h00;                // PRE (pins), 2XA-2XF (P24 h)
        endcase
      end
      default: rv_x = 8'h00;
    endcase
  end
  // port A: all bits; B: all; D: all; C: PC2, PC6, PC7; E: PE0, PE1 (C and E from the same source,
  // different bits)
  assign s_pa = (g == 2'd0) & (ra == 4'd0);
  assign s_pb = (g == 2'd0) & (ra == 4'd1);
  assign s_pc = (g == 2'd1) & (ra == 4'd0);
  assign s_pd = (g == 2'd1) & (ra == 4'd1);
  assign s_pe = (g == 2'd2) & (ra == 4'd7);
  assign pk_x = {s_pd | s_pc | s_pe, s_pb | s_pc | s_pe};
  assign pe_x = {8{s_pa | s_pb | s_pd}} | ({8{s_pc}} & 8'hC4) | ({8{s_pe}} & 8'h03);
  logic ir_q;                                   // ireg without AEC and DMA/, from the clk before
  always_ff @(posedge clk) begin
    rv_q <= rv_x;
    pk_q <= pk_x;
    pe_q <= pe_x;
    ir_q <= ~io_n & c_mapn & (g != 2'b11);
  end
  assign pin_c = {prc57_in, prc46_in, 3'd0, pc2_in, pe_in};
  // chosen pin: one LUT per bit (keep: the final choice stays a LUT of ir_q, rv_q, pe_q, pin_m, data_in)
  wire  [7:0] pin_m /* synthesis keep */;
  assign pin_m = (pk_q == 2'd0) ? pa_in : ((pk_q == 2'd1) ? pb_in : ((pk_q == 2'd2) ? pd_in : pin_c));
  assign c_din = ir_q ? (rv_q | (pe_q & pin_m)) : data_in;

  // ---------------------------------------------------------------------------
  // Rest of the state
  // ---------------------------------------------------------------------------
  always_ff @(posedge clk) begin
    if (rp) begin
      m <= m0; c1c <= '0; rsc <= '0;
    end
    else if (ldp) begin
      m <= mi; c1c <= ss_din[OC +: C1W]; rsc <= ss_din[OR +: RW];
    end
    else begin
      if (bcen) begin
        m.smp <= smp_in;
        c1c   <= c1 ? '0 : c1c + 1'b1;
      end
      if (cen) m.pcs <= {m.pcs[1:0], prd_acc};                     // PC/ (P6, P24 g)
      if (wr & (g == 2'd2)) begin
        if (ra == 4'd7) m.pre   <= c_dout[1:0];
        if (ra == 4'd8) m.ddre  <= c_dout[1:0];
        if (ra == 4'd9) m.fsreg <= c_dout[7:6];
      end
      // RESTORE (P14): a falling edge with the window closed opens RESTORE_TICKS pulses of NMI low
      if (rsc != '0) begin
        if (bcen) rsc <= rsc - 1'b1;
      end
      else if (f_restr) rsc <= R_TOP;
    end
  end

  assign ss_dout = {rsc, porc, c1c, m, u_ss, b_ss, a_ss, c_ss};

  // ---------------------------------------------------------------------------
  // Interrupts (P11-P14): internal sources on the shared wire
  // ---------------------------------------------------------------------------
  logic irq_i, nmi_i;
  assign irq_i     = a_ir | (b_ir & ~ICRB_NMI) | u_irq;
  assign nmi_i     = (rsc != '0) | u_nmi | (b_ir & ICRB_NMI);
  assign irq_drv_n = ~irq_i;
  assign nmi_drv_n = ~nmi_i;
  assign c_irq     = irq_n & ~irq_i;
  assign c_nmi     = nmi_n & ~nmi_i;

  // ---------------------------------------------------------------------------
  // Pins
  // ---------------------------------------------------------------------------
  assign pa_out = a_pr1;
  assign pa_dir = a_ddr1;
  // PRB6, PRB7, PRD6, PRD7: timer output with CRx1 = 1, forced direction (P4)
  assign pb_out = {a_t2on ? a_t2o : a_pr2[7], a_t1on ? a_t1o : a_pr2[6], a_pr2[5:0]};
  assign pb_dir = {a_ddr2[7] | a_t2on, a_ddr2[6] | a_t1on, a_ddr2[5:0]};
  assign pd_out = {b_t2on ? b_t2o : b_pr2[7], b_t1on ? b_t1o : b_pr2[6], b_pr2[5:0]};
  assign pd_dir = {b_ddr2[7] | b_t2on, b_ddr2[6] | b_t1on, b_ddr2[5:0]};
  assign pe_out = m.pre;
  assign pe_dir = m.ddre;
  // port C; PRC2 UART clock in synchronous transmit (P23)
  assign pc2_out   = u_ovr ? u_pc2o : b_pr1[2];
  assign pc2_dir   = u_ovr | b_ddr1[2];
  assign prc3_drv  = b_ddr1[3] ? b_pr1[3] : 1'b1;
  assign prc46_drv = b_ddr1[4] ? b_pr1[4] : 1'b1;
  // FAST SERIAL OUTPUT MODE: PRC57 pulled low even if SPA (sample) is 0
  assign prc57_drv = (b_ddr1[5] ? b_pr1[5] : 1'b1) | (dmode & fsdir & ~m.smp[8]);
  assign pc_n      = ~(m.pcs[1] | m.pcs[2]);
  // serial A and FLAGA/: FAST SERIAL INPUT MODE, CNTA = FLAGA/ and SPA = PRC57 (samples);
  // OUTPUT MODE, FLAGA/ = CNTA (sample)
  assign cnta_oe   = (dmode & ~fsdir) | a_cntoe;
  assign cnta_out  = (dmode & ~fsdir) ? m.smp[5] : a_cnto;
  assign spa_oe    = (dmode & ~fsdir) | a_spoe;
  assign spa_out   = (dmode & ~fsdir) ? m.smp[0] : a_spo;
  assign flaga_oe  = dmode & fsdir;
  assign flaga_out = m.smp[9];
  assign fs_dmode  = dmode;
  assign fs_dir    = fsdir;
  assign txd       = u_txd;

endmodule


// rm4526 -- an I/O core of the 4510 (docs/05-65ce02-4510.md §8; choices §9): two ports (registers; the pins
// and port C are in rm4510), two timers, TOD with alarm, synchronous serial port, ICR.
/* verilator lint_off DECLFILENAME */
module rm4526 #(
/* verilator lint_on DECLFILENAME */
  parameter int unsigned TOD_DIV60 = 102273,
  parameter int unsigned TOD_DIV50 = 101339,
  parameter int unsigned TW        = 17
) (
  input  logic        clk,
  input  logic        rst,
  input  logic        ld,
  input  logic        c1,          // C1MHZ pulse
  input  logic        cnt_rise,    // CNT rising edge
  input  logic        cnt_lv,      // CNT level (new sample)
  input  logic        sp_lv,       // SP input (new sample)
  input  logic        flg_fall,    // FLAG falling edge
  input  logic        rd,          // CPU access that closes on this edge
  input  logic        wr,
  input  logic [3:0]  ra,
  input  logic [7:0]  wd,
  input  logic [7:0]  p1_rd,       // read of PR1 and PR2
  input  logic [7:0]  p2_rd,
  output logic [7:0]  rdat,
  input  logic [3:0]  ra_nx,       // register to read from the state after the edge (rm4510: current address)
  output logic [7:0]  rdat_nx,     // its read from the state after the edge (ports: 0, rm4510 adds the pins)
  output logic [7:0]  pr1_nx,      // PR1 and DDR1 after the edge (port C)
  output logic [7:0]  ddr1_nx,
  output logic [7:0]  pr1,
  output logic [7:0]  ddr1,
  output logic [7:0]  pr2,
  output logic [7:0]  ddr2,
  output logic        t1_on,       // CRx1: timer output on PR2 bit 6 / 7
  output logic        t2_on,
  output logic        t1_out,
  output logic        t2_out,
  output logic        ir,          // ICR data and mask
  output logic        cnt_oe,
  output logic        cnt_out,
  output logic        sp_oe,
  output logic        sp_out,
  input  logic [$bits(rm6502_pkg::rm4526_ss_t)+TW-1:0] ss_din,
  output logic [$bits(rm6502_pkg::rm4526_ss_t)+TW-1:0] ss_dout
);

  localparam logic [TW-1:0] M60 = TW'(TOD_DIV60);
  localparam logic [TW-1:0] M50 = TW'(TOD_DIV50);

  rm6502_pkg::rm4526_ss_t    s, n, s0, si;
  logic [TW-1:0] t10, t10_i, t10_n;
  assign si      = rm6502_pkg::rm4526_ss_t'(ss_din[$bits(rm6502_pkg::rm4526_ss_t)+TW-1:TW]);
  assign ss_dout = {s, t10};

  // values at reset (P24 a): timers and latches FFFF, TOD at 0 and running, CNT and SP high
  always_comb begin
    s0      = '0;
    s0.ta   = 16'hFFFF;
    s0.la   = 16'hFFFF;
    s0.tb   = 16'hFFFF;
    s0.lb   = 16'hFFFF;
    s0.run  = 1'b1;
    s0.cnto = 1'b1;
    s0.spo  = 1'b1;
  end

  // CR: cr1 = {CRA7 TODIN, CRA6 SPMODE, CRA5 INMODE, CRA3 RUNMODE, CRA2 OUTMODE, CRA1 PBON, CRA0 START};
  //     cr2 = {CRB7 ALARM, CRB6:5 INMODE, CRB3, CRB2, CRB1, CRB0}

  // --- timers (P7, P21): on each source pulse, at 0 underflow (reload), otherwise down by 1
  logic tk1, tk2, uf1, uf2, src2;
  assign tk1 = s.cr1[0] & (s.cr1[4] ? cnt_rise : c1);
  assign uf1 = tk1 & (s.ta == 16'h0000);
  always_comb begin
    case (s.cr2[5:4])
      2'd0:    src2 = c1;
      2'd1:    src2 = cnt_rise;
      2'd2:    src2 = uf1;
      default: src2 = uf1 & cnt_lv;
    endcase
  end
  assign tk2 = s.cr2[0] & src2;
  assign uf2 = tk2 & (s.tb == 16'h0000);

  // --- TOD (P8, P22): 10 Hz from the C1MHZ divider (P20), running tenths, BCD, hours 1-12 with PM
  logic tk10, inc;
  assign t10_i = t10 + 1'b1;
  assign tk10  = c1 & (t10_i >= (s.cr1[6] ? M50 : M60));
  assign t10_n = c1 ? (tk10 ? '0 : t10_i) : t10;
  assign inc   = tk10 & s.run;
  logic [3:0] i_tth;
  logic [6:0] i_sec, i_mnt;
  logic [5:0] i_hr;
  logic       cs, cm, ch;
  always_comb begin
    cs    = (s.tth == 4'd9);
    i_tth = cs ? 4'd0 : s.tth + 4'd1;
    cm    = cs & (s.sec == 7'h59);
    i_sec = s.sec;
    if (cs) i_sec = (s.sec[3:0] == 4'd9) ? ((s.sec[6:4] == 3'd5) ? 7'h00 : {s.sec[6:4] + 3'd1, 4'd0})
                                         : {s.sec[6:4], s.sec[3:0] + 4'd1};
    ch    = cm & (s.mnt == 7'h59);
    i_mnt = s.mnt;
    if (cm) i_mnt = (s.mnt[3:0] == 4'd9) ? ((s.mnt[6:4] == 3'd5) ? 7'h00 : {s.mnt[6:4] + 3'd1, 4'd0})
                                         : {s.mnt[6:4], s.mnt[3:0] + 4'd1};
    i_hr  = s.hr;
    if (ch) begin
      if (s.hr[4:0] == 5'h11)      i_hr = {~s.hr[5], 5'h12};     // 11 -> 12 toggles PM
      else if (s.hr[4:0] == 5'h12) i_hr = {s.hr[5], 5'h01};
      else if (s.hr[4:0] == 5'h00) i_hr = {s.hr[5], 5'h01};      // hour 0 goes to 1
      else if (s.hr[3:0] == 4'd9)  i_hr = {s.hr[5], 5'h10};
      else                         i_hr = {s.hr[5], s.hr[4], s.hr[3:0] + 4'd1};
    end
  end

  // --- state after the edge: first the events (e), then the CPU access (n) (P19)
  rm6502_pkg::rm4526_ss_t e;
  logic sp_ev, al_ev, twr;
  always_comb begin
    e     = s;
    sp_ev = 1'b0;
    // timers 1 and 2: underflow (reload, toggle, pulse, one-shot stops), otherwise down by 1;
    // output pulse high until the next C1MHZ
    if (uf1) begin
      e.ta = s.la; e.tga = ~s.tga; e.pla = 1'b1;
      if (s.cr1[3]) e.cr1[0] = 1'b0;
    end
    else begin
      if (tk1) e.ta = s.ta - 16'd1;
      if (c1)  e.pla = 1'b0;
    end
    if (uf2) begin
      e.tb = s.lb; e.tgb = ~s.tgb; e.plb = 1'b1;
      if (s.cr2[3]) e.cr2[0] = 1'b0;
    end
    else begin
      if (tk2) e.tb = s.tb - 16'd1;
      if (c1)  e.plb = 1'b0;
    end
    // TOD
    if (inc) begin e.tth = i_tth; e.sec = i_sec; e.mnt = i_mnt; e.hr = i_hr; end
    // SDR (P9, P22, P24 e)
    if (s.cr1[5]) begin                                          // output: timer 1 underflow
      if (uf1) begin
        if (~s.act) begin
          if (s.pend) begin                                      // 1st underflow: CNT 0, SP = bit 7
            e.sr = s.sdr; e.act = 1'b1; e.pend = 1'b0; e.ucnt = 5'd1; e.cnto = 1'b0; e.spo = s.sdr[7];
          end
        end
        else if (s.ucnt == 5'd15) begin                          // 16th: CNT rises, flag
          e.cnto = 1'b1; e.act = 1'b0; e.ucnt = 5'd0; sp_ev = 1'b1;
        end
        else begin
          e.ucnt = s.ucnt + 5'd1;
          if (~s.ucnt[0]) begin e.cnto = 1'b0; e.sr = {s.sr[6:0], 1'b0}; e.spo = s.sr[6]; end   // down
          else            e.cnto = 1'b1;                                                        // up
        end
      end
    end
    else if (cnt_rise) begin                                     // input: SP on the CNT rising edge
      e.sr = {s.sr[6:0], sp_lv};
      if (s.incnt == 3'd7) begin e.sdr = {s.sr[6:0], sp_lv}; sp_ev = 1'b1; e.incnt = 3'd0; end
      else e.incnt = s.incnt + 3'd1;
    end
    // ICR with the events only (the alarm from the increment only): it is n without CPU access
    e.icd = s.icd | {flg_fall, sp_ev, inc & ({e.tth, e.sec, e.mnt, e.hr} == {e.atth, e.asec, e.amnt, e.ahr}),
                     uf2, uf1};
  end
  always_comb begin
    n = e;
    // read: TOD latch (P8, P24 c)
    if (rd) begin
      if ((ra == 4'hB) & ~s.lat) begin n.lat = 1'b1; n.ltth = s.tth; n.lsec = s.sec; n.lmnt = s.mnt; n.lhr = s.hr; end
      if (ra == 4'h8) n.lat = 1'b0;
    end
    // write
    twr = 1'b0;
    if (wr) begin
      case (ra)
        4'h0: n.pr1  = wd;
        4'h1: n.pr2  = wd;
        4'h2: n.ddr1 = wd;
        4'h3: n.ddr2 = wd;
        4'h4: n.la[7:0] = wd;
        4'h5: begin n.la[15:8] = wd; if (~n.cr1[0]) n.ta = {wd, s.la[7:0]}; end   // loads when stopped
        4'h6: n.lb[7:0] = wd;
        4'h7: begin n.lb[15:8] = wd; if (~n.cr2[0]) n.tb = {wd, s.lb[7:0]}; end
        4'h8: if (s.cr2[6]) n.atth = wd[3:0];                    // CRB7 = 1: alarm
              else begin n.tth = wd[3:0]; n.run = 1'b1; twr = 1'b1; end
        4'h9: if (s.cr2[6]) n.asec = wd[6:0]; else begin n.sec = wd[6:0]; twr = 1'b1; end
        4'hA: if (s.cr2[6]) n.amnt = wd[6:0]; else begin n.mnt = wd[6:0]; twr = 1'b1; end
        4'hB: if (s.cr2[6]) n.ahr = {wd[7], wd[4:0]};
              else begin n.hr = {wd[7], wd[4:0]}; n.run = 1'b0; twr = 1'b1; end
        4'hC: begin n.sdr = wd; if (s.cr1[5]) n.pend = 1'b1; end
        4'hD: n.icm = wd[7] ? (s.icm | wd[4:0]) : (s.icm & ~wd[4:0]);
        4'hE: begin
          if (wd[0] & ~n.cr1[0]) n.tga = 1'b1;                   // START from stopped: toggle high
          if (wd[4]) n.ta = s.la;                                // LOAD
          if (wd[6] != s.cr1[5]) begin                           // SPMODE change
            n.act = 1'b0; n.ucnt = 5'd0; n.incnt = 3'd0; n.cnto = 1'b1;
          end
          n.cr1 = {wd[7:5], wd[3:0]};
        end
        default: begin                                           // 4'hF
          if (wd[0] & ~n.cr2[0]) n.tgb = 1'b1;
          if (wd[4]) n.tb = s.lb;
          n.cr2 = {wd[7:5], wd[3:0]};
        end
      endcase
    end
    // alarm: compared on every change of the time (increment or write of the time)
    al_ev = (inc | twr) & ({n.tth, n.sec, n.mnt, n.hr} == {n.atth, n.asec, n.amnt, n.ahr});
    // ICR: the events of the edge are kept even with the read, which clears what it returned
    n.icd = ((rd & (ra == 4'hD)) ? 5'd0 : s.icd) | {flg_fall, sp_ev, al_ev, uf2, uf1};
  end

  always_ff @(posedge clk) begin
    if (rst) begin
      s <= s0; t10 <= '0;
    end
    else if (ld) begin
      s <= si; t10 <= ss_din[TW-1:0];
    end
    else begin
      s <= n; t10 <= t10_n;
    end
  end

  // read (state before the edge)
  logic [5:0] hr_r;
  assign hr_r = s.lat ? s.lhr : s.hr;
  always_comb begin
    case (ra)
      4'h0: rdat = p1_rd;
      4'h1: rdat = p2_rd;
      4'h2: rdat = s.ddr1;
      4'h3: rdat = s.ddr2;
      4'h4: rdat = s.ta[7:0];
      4'h5: rdat = s.ta[15:8];
      4'h6: rdat = s.tb[7:0];
      4'h7: rdat = s.tb[15:8];
      4'h8: rdat = {4'd0, s.lat ? s.ltth : s.tth};
      4'h9: rdat = {1'b0, s.lat ? s.lsec : s.sec};
      4'hA: rdat = {1'b0, s.lat ? s.lmnt : s.mnt};
      4'hB: rdat = {hr_r[5], 2'b00, hr_r[4:0]};
      4'hC: rdat = s.sdr;
      4'hD: rdat = {|(s.icd & s.icm), 2'b00, s.icd};
      4'hE: rdat = {s.cr1[6:4], 1'b0, s.cr1[3:0]};
      default: rdat = {s.cr2[6:4], 1'b0, s.cr2[3:0]};
    endcase
  end

  // state after the edge without CPU access and without load, and its read: rm4510 registers it on the edge
  // before the close, which never has cen (after ss_load the tick has cen=0), and it is the state before
  // the edge that closes the cycle (docs/06-integration.md §8)
  /* verilator lint_off UNUSEDSIGNAL */
  rm6502_pkg::rm4526_ss_t q;      // only its visible fields are read
  /* verilator lint_on UNUSEDSIGNAL */
  logic [5:0] hq;
  assign q  = rst ? s0 : e;
  assign hq = q.lat ? q.lhr : q.hr;
  always_comb begin
    case (ra_nx)
      4'h0, 4'h1: rdat_nx = 8'h00;
      4'h2: rdat_nx = q.ddr1;
      4'h3: rdat_nx = q.ddr2;
      4'h4: rdat_nx = q.ta[7:0];
      4'h5: rdat_nx = q.ta[15:8];
      4'h6: rdat_nx = q.tb[7:0];
      4'h7: rdat_nx = q.tb[15:8];
      4'h8: rdat_nx = {4'd0, q.lat ? q.ltth : q.tth};
      4'h9: rdat_nx = {1'b0, q.lat ? q.lsec : q.sec};
      4'hA: rdat_nx = {1'b0, q.lat ? q.lmnt : q.mnt};
      4'hB: rdat_nx = {hq[5], 2'b00, hq[4:0]};
      4'hC: rdat_nx = q.sdr;
      4'hD: rdat_nx = {|(q.icd & q.icm), 2'b00, q.icd};
      4'hE: rdat_nx = {q.cr1[6:4], 1'b0, q.cr1[3:0]};
      default: rdat_nx = {q.cr2[6:4], 1'b0, q.cr2[3:0]};
    endcase
  end
  assign pr1_nx  = q.pr1;
  assign ddr1_nx = q.ddr1;

  assign pr1     = s.pr1;
  assign ddr1    = s.ddr1;
  assign pr2     = s.pr2;
  assign ddr2    = s.ddr2;
  assign t1_on   = s.cr1[1];
  assign t2_on   = s.cr2[1];
  assign t1_out  = s.cr1[2] ? s.tga : s.pla;
  assign t2_out  = s.cr2[2] ? s.tgb : s.plb;
  assign ir      = |(s.icd & s.icm);
  assign cnt_oe  = s.cr1[5];
  assign cnt_out = s.cnto;
  assign sp_oe   = s.cr1[5];
  assign sp_out  = s.spo;
endmodule


// rm4511 -- 4510 UART (docs/05-65ce02-4510.md §8; choices §9 P12, P23, P24 d, i): DREG, URSR, URCR, BRLO,
// BRHI, URIEN, URIFG (registers 2X0-2X6).
/* verilator lint_off DECLFILENAME */
module rm4511 (
/* verilator lint_on DECLFILENAME */
  input  logic        clk,
  input  logic        rst,
  input  logic        ld,
  input  logic        bcen,
  input  logic        rxd_lv,      // RXD, new sample
  input  logic        pc2_rise,    // PRC2 rising edge (synchronous receive)
  input  logic        rd,
  input  logic        wr,
  input  logic [2:0]  ra,
  input  logic [7:0]  wd,
  output logic [7:0]  rdat,
  input  logic [2:0]  ra_nx,       // register to read from the state after the edge (rm4510: current address)
  output logic [7:0]  rdat_nx,     // its read from the state after the edge
  output logic        txd,
  output logic        pc2o,
  output logic        pc2_ovr,     // synchronous transmit: PRC2 as output
  output logic        irq,
  output logic        nmi,
  input  logic [$bits(rm6502_pkg::rm4511_ss_t)-1:0] ss_din,
  output logic [$bits(rm6502_pkg::rm4511_ss_t)-1:0] ss_dout
);

  rm6502_pkg::rm4511_ss_t s, n, s0, si;
  assign si      = rm6502_pkg::rm4511_ss_t'(ss_din);
  assign ss_dout = s;
  always_comb begin
    s0      = '0;
    s0.txd  = 1'b1;
    s0.pc2o = 1'b1;
  end

  // flags and conditions (P24 d)
  logic tempty, rcvflg;
  assign tempty = ~s.txf & (~s.endt | s.tdone);
  assign rcvflg = s.rfull | s.ovr | s.prty | s.frme;

  // 16x pulse: the counter goes down on every bcen, at 0 it gives the pulse and restarts from COUNT
  logic p16;
  assign p16 = bcen & (s.bcnt == 16'h0000);

  // transmit: format fixed at the transfer (tfmt = {synchronous, CH, PARITY EN, EVEN})
  logic [3:0] tn, tns;
  logic [7:0] tmask;
  logic       tpar, tval;
  assign tn    = 4'd8 - {2'd0, s.tfmt[3:2]};
  assign tns   = 4'd1 + tn + {3'd0, s.tfmt[1]} + (((s.tfmt[1]) & (s.tfmt[3:2] == 2'd0)) ? 4'd1 : 4'd2);
  assign tmask = 8'hFF >> s.tfmt[3:2];
  assign tpar  = s.tfmt[0] ? ^(s.txsr & tmask) : ~^(s.txsr & tmask);
  logic [3:0] tnx;
  assign tnx   = s.tslot + 4'd1;
  always_comb begin
    if ((tnx >= 4'd1) & (tnx <= tn)) tval = s.txsr[3'(tnx - 4'd1)];
    else if (s.tfmt[1] & (tnx == tn + 4'd1)) tval = tpar;
    else tval = 1'b1;
  end

  // asynchronous receive: format fixed when the start bit opens (rfmt = {CH, PARITY EN, EVEN})
  logic [3:0] rn, rk;
  logic [7:0] rmask, rcn, rbyte, sbyte;
  logic       rexp, rsync;
  assign rn    = 4'd8 - {2'd0, s.rfmt[3:2]};
  assign rmask = 8'hFF >> s.rfmt[3:2];
  assign rexp  = s.rfmt[0] ? ^(s.rsr & rmask) : ~^(s.rsr & rmask);
  assign rcn   = s.rcnt + 8'd1;
  assign rk    = rcn[7:4];                       // sample k at s0 + 8 + 16k
  assign rbyte = (s.rsr & rmask) | ~rmask;       // unused high bits at 1
  assign rsync = (s.urcr[5:4] == 2'b01);
  always_comb begin
    sbyte = s.rsr;
    sbyte[s.rbit] = rxd_lv;
  end

  // state after the edge: first the events (e), then the CPU access (n)
  rm6502_pkg::rm4511_ss_t e;
  logic tend, e_rf, e_ov, e_pr, e_fr, dlv;
  logic [7:0] dv;
  always_comb begin
    e    = s;
    tend = 1'b0;
    e_rf = 1'b0; e_ov = 1'b0; e_pr = 1'b0; e_fr = 1'b0;
    dlv  = 1'b0; dv = 8'h00;
    // baud divider
    if (bcen) e.bcnt = (s.bcnt == 16'h0000) ? {s.brhi, s.brlo} : s.bcnt - 16'd1;
    // --- transmit (P23)
    if (p16 & s.txa) begin
      if (s.tfmt[4]) begin                                       // sync: 8 bits, PRC2 low then high
        if (s.tsub == 4'd15) begin
          e.tsub = 4'd0;
          if (s.tslot == 4'd7) tend = 1'b1;
          else begin e.tslot = tnx; e.txd = s.txsr[tnx[2:0]]; e.pc2o = 1'b0; end
        end
        else begin
          e.tsub = s.tsub + 4'd1;
          if (s.tsub == 4'd7) e.pc2o = 1'b1;
        end
      end
      else begin                                                 // async: start, data, parity, stop
        if (s.tsub == 4'd15) begin
          e.tsub = 4'd0;
          if (tnx == tns) tend = 1'b1;
          else begin e.tslot = tnx; e.txd = tval; end
        end
        else e.tsub = s.tsub + 4'd1;
      end
    end
    if (tend) begin
      e.txa = 1'b0; e.txd = 1'b1; e.pc2o = 1'b1;
      if (~s.txf) e.tdone = 1'b1;
    end
    if (p16 & s.urcr[7] & s.txf & (~s.txa | tend)) begin         // DREG moves into the shift register
      e.txa = 1'b1; e.txsr = s.xmt; e.txf = 1'b0; e.tdone = 1'b0;
      e.tfmt = {s.urcr[5], s.urcr[3:0]};
      e.tslot = 4'd0; e.tsub = 4'd0;
      if (s.urcr[5]) begin e.txd = s.xmt[0]; e.pc2o = 1'b0; end
      else e.txd = 1'b0;                                         // start
    end
    // --- receive (P23, P24 d, i): stopped and idle without RCVER EN or with IDLE
    if (~s.urcr[6] | s.idle) begin
      e.rxa = 1'b0; e.rbit = 3'd0;
    end
    else if (rsync) begin                                        // sync: one bit on each PRC2 rise
      if (pc2_rise) begin
        e.rsr = sbyte;
        if (s.rbit == 3'd7) begin dlv = 1'b1; dv = sbyte; e.rbit = 3'd0; end
        else e.rbit = s.rbit + 3'd1;
      end
    end
    else if (~s.rxa) begin
      if (p16 & ~rxd_lv) begin e.rxa = 1'b1; e.rcnt = 8'd0; e.rfmt = s.urcr[3:0]; end
    end
    else if (p16) begin
      e.rcnt = rcn;
      if (rcn == 8'd8) begin
        if (rxd_lv) e.rxa = 1'b0;                                // invalid start
      end
      else if (rcn[3:0] == 4'd8) begin
        if (rk <= rn) e.rsr[3'(rk - 4'd1)] = rxd_lv;               // data from the LSB
        else if (s.rfmt[1] & (rk == rn + 4'd1)) e.rpar = rxd_lv; // parity
        else begin                                               // stop
          e_fr = ~rxd_lv;
          e_pr = s.rfmt[1] & (s.rpar != rexp);
          if (rxd_lv & ~e_pr) begin dlv = 1'b1; dv = rbyte; end
          e.rxa = 1'b0;
        end
      end
    end
    if (dlv) begin                                               // character ready
      if (s.rfull) e_ov = 1'b1;
      else begin e.rcv = dv; e_rf = 1'b1; end
    end
    // IDLE: 160 consecutive 16x pulses with RXD at 1
    if (p16 & s.idle) begin
      if (rxd_lv) begin
        if (s.icnt == 8'd159) begin e.idle = 1'b0; e.icnt = 8'd0; end
        else e.icnt = s.icnt + 8'd1;
      end
      else e.icnt = 8'd0;
    end
    // flags: set (with the events only: it is n without CPU access)
    e.rfull = s.rfull | e_rf; e.ovr = s.ovr | e_ov; e.prty = s.prty | e_pr; e.frme = s.frme | e_fr;
  end
  always_comb begin
    n = e;
    // the DREG read clears the flags from before the edge (the events are kept)
    if (rd & (ra == 3'd0)) begin
      n.rfull = e_rf; n.ovr = e_ov; n.prty = e_pr; n.frme = e_fr;
    end
    // write
    if (wr) begin
      case (ra)
        3'd0: begin n.xmt = wd; n.txf = 1'b1; n.endt = 1'b0; end
        3'd1: begin n.endt = wd[5]; n.idle = wd[4]; if (wd[4]) n.icnt = 8'd0; end
        3'd2: begin
          n.urcr = wd;
          if ((wd[5:4] == 2'b01) != rsync) begin n.rxa = 1'b0; n.rbit = 3'd0; end   // RX mode changed
        end
        3'd3: n.brlo = wd;
        3'd4: n.brhi = wd;
        3'd5: n.urien = wd[7:4];
        default: ;                                               // URIFG: read-only
      endcase
    end
  end

  always_ff @(posedge clk) begin
    if (rst)     s <= s0;
    else if (ld) s <= si;
    else         s <= n;
  end

  always_comb begin
    case (ra)
      3'd0:    rdat = s.rcv;
      3'd1:    rdat = {s.tdone, tempty, s.endt, s.idle, s.frme, s.prty, s.ovr, s.rfull};
      3'd2:    rdat = s.urcr;
      3'd3:    rdat = s.brlo;
      3'd4:    rdat = s.brhi;
      3'd5:    rdat = {s.urien, 4'd0};
      3'd6:    rdat = {tempty, rcvflg, 6'd0};
      default: rdat = 8'h00;
    endcase
  end

  // state after the edge without CPU access and without load, and its read (as in rm4526)
  /* verilator lint_off UNUSEDSIGNAL */
  rm6502_pkg::rm4511_ss_t q;      // only its visible fields are read
  /* verilator lint_on UNUSEDSIGNAL */
  logic qte, qrf;
  assign q   = rst ? s0 : e;
  assign qte = ~q.txf & (~q.endt | q.tdone);
  assign qrf = q.rfull | q.ovr | q.prty | q.frme;
  always_comb begin
    case (ra_nx)
      3'd0:    rdat_nx = q.rcv;
      3'd1:    rdat_nx = {q.tdone, qte, q.endt, q.idle, q.frme, q.prty, q.ovr, q.rfull};
      3'd2:    rdat_nx = q.urcr;
      3'd3:    rdat_nx = q.brlo;
      3'd4:    rdat_nx = q.brhi;
      3'd5:    rdat_nx = {q.urien, 4'd0};
      3'd6:    rdat_nx = {qte, qrf, 6'd0};
      default: rdat_nx = 8'h00;
    endcase
  end

  assign txd     = s.txd;
  assign pc2o    = s.pc2o;
  assign pc2_ovr = s.txa ? s.tfmt[4] : s.urcr[5];
  assign irq     = (tempty & s.urien[3]) | (rcvflg & s.urien[2]);
  assign nmi     = (tempty & s.urien[1]) | (rcvflg & s.urien[0]);
endmodule
