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

// tb_sst -- savestate gate of rm6502 (NMOS or 65C02 build, variant chosen by the build parameters).
// Instance A runs random code with random IRQ/NMI/RDY; at a random cycle its ss_dout is captured; instance B (in a
// completely different state) loads it; then A and B run together for 60 cycles with the same inputs: bus, written
// data, SYNC and ss_dout must stay equal. Negative check: with one bit of the image flipped they must diverge
// (in at least half of the corrupted cases).
// Usage: tb_sst (no arguments).
// Output: one summary line, then a final line PASS or FAIL.
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
double sc_time_stamp(){return 0;}
struct M{Vrm6502* t; uint8_t mem[65536];};
static void step(M&m,bool cen,bool rst,bool ld,const void* din){
  m.t->clk=0;m.t->cen=cen;m.t->rst=rst;m.t->ss_load=ld; if(ld)memcpy((void*)&m.t->ss_din,din,sizeof m.t->ss_din);
  m.t->data_in=m.mem[(uint16_t)m.t->addr];m.t->eval();
  if(cen&&!rst&&!m.t->rw)m.mem[(uint16_t)m.t->addr]=m.t->data_out;
  m.t->clk=1;m.t->eval();}
int main(int c,char**v){
  Verilated::commandArgs(c,v); static M a,b; a.t=new Vrm6502;b.t=new Vrm6502; srand(6502); long tests=0,bad=0,neg=0,negseen=0; size_t W=sizeof a.t->ss_dout;
  for(int seed=0;seed<400;seed++){
    for(int i=0;i<65536;i++){a.mem[i]=rand()&255;} a.mem[0xFFFC]=0x00;a.mem[0xFFFD]=4; for(int i=0;i<65536;i++)if(rand()%40==0)a.mem[i]=rand()&255;
    for(int i=0x400;i<0x500;i++){static const uint8_t ok[]={0xA9,0x69,0xE9,0x85,0x95,0x65,0xE6,0xC6,0x06,0x0A,0x48,0x68,0x08,0x28,0xAA,0xA2,0xA0,0x10,0x9D,0x7D,0xFE,0x20,0xEA,0x38,0xF8};a.mem[i]=(i&1)?rand()&255:ok[rand()%sizeof ok];}
    memcpy(b.mem,a.mem,65536); for(int k=0;k<4;k++){a.t->irq_n=b.t->irq_n=1;a.t->nmi_n=b.t->nmi_n=1;a.t->so_n=b.t->so_n=1;a.t->rdy=b.t->rdy=1;step(a,1,1,0,nullptr);step(b,1,1,0,nullptr);}
    int warm=20+rand()%300; for(int k=0;k<warm;k++){a.t->irq_n=(rand()%50)!=0;a.t->nmi_n=(rand()%70)!=0;a.t->rdy=(rand()%20)!=0;step(a,1,0,0,nullptr);} for(int k=0;k<7+rand()%50;k++)step(b,1,0,0,nullptr);
    uint8_t img[512]; memcpy(img,&a.t->ss_dout,W); memcpy(b.mem,a.mem,65536);
    bool corrupt=(seed%4==3); if(corrupt){int bt=rand()%(W*8);img[bt/8]^=1<<(bt%8);neg++;}
    step(b,0,0,1,img);
    bool diff=memcmp(&b.t->ss_dout,&a.t->ss_dout,W)!=0; for(int k=0;k<60&&!diff;k++){
      a.t->irq_n=b.t->irq_n=(rand()%9)!=0;a.t->nmi_n=b.t->nmi_n=(rand()%9)!=0;a.t->rdy=b.t->rdy=(rand()%9)!=0;a.t->so_n=b.t->so_n=(rand()%9)!=0;
      step(a,1,0,0,nullptr);step(b,1,0,0,nullptr);
      if(a.t->addr!=b.t->addr||a.t->rw!=b.t->rw||a.t->sync!=b.t->sync||(!a.t->rw&&a.t->data_out!=b.t->data_out)||memcmp(&a.t->ss_dout,&b.t->ss_dout,W))diff=true;}
    if(corrupt){if(diff)negseen++;}else{tests++;if(diff)bad++;}
  }
  printf("ss_dout width: %zu bytes; restores %ld, mismatched %ld; corrupted images %ld, divergences seen %ld\n%s\n",W,tests,bad,neg,negseen,(bad||negseen<neg/2)?"FAIL":"PASS"); return bad?1:0;}
