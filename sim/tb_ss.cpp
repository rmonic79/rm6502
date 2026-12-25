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

// tb_ss -- gate of the rm6502 core (NMOS, 2A03 and 65C02 builds) against the SingleStepTests suite in packed binary
// form. Per test: reset into a prologue at 0200 (LDX #s, TXS, LDA #p, PHA, LDX #x, LDY #y, LDA #a, PLP, JMP pc);
// from the 10th SYNC after the reset vector every test cycle is compared (address, rw, SYNC on cycle 0 only, written
// data); then the fetch at the final PC; an epilogue served from there (PHP, STA 0600, STX 0601, STY 0602, TSX,
// STX 0603) captures P, A, X, Y, S for comparison with the final state (P under mask CF); then the final RAM.
// Expected values are NOT printed.
// Usage: tb_ss <tests.bin> [expected_test_count, default 488000] [skip_list]
//   skip_list: string holding the hex opcodes to skip (e.g. CB,DB,5C). Env DBG set: details of each failing test.
// Output: per opcode with errors (first 40) failed/total, first failing cycle and kind; then totals and a final line
// PASS or FAIL (FAIL also when the number of tests differs from the expected one).
#include "Vrm6502.h"
#include "verilated.h"
#include <cstdio>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <vector>
#include <string>
double sc_time_stamp(){return 0;}
static Vrm6502* t; static uint8_t ov[65536], mem[65536];
static void edge(uint8_t din){t->clk=0;t->data_in=din;t->eval();t->clk=1;t->eval();}
int main(int c,char**v){
  Verilated::commandArgs(c,v); t=new Vrm6502; const char* fn=v[1];
  FILE* f=fopen(fn,"rb"); if(!f){printf("cannot open %s\n",fn);return 2;}
  t->cen=1;t->rst=0;t->irq_n=1;t->nmi_n=1;t->so_n=1;t->rdy=1;t->ss_load=0;t->clk=0;t->data_in=0;t->eval();
  static const uint8_t EPI[14]={0x08,0x8D,0,6,0x8E,1,6,0x8C,2,6,0xBA,0x8E,3,6};
  unsigned fail[256]={0},tot[256]={0}; char first[256][64]; memset(first,0,sizeof first); unsigned long n=0, EXP=c>2?strtoul(v[2],0,10):488000ul;
  std::vector<uint8_t> b; uint16_t L;
  while(fread(&L,2,1,f)==1){
    b.resize(L); if(fread(b.data(),1,L,f)!=L) return 2; const uint8_t* p=b.data();
    if(c>3&&strstr(v[3],(std::string(1,"0123456789ABCDEF"[b[0]>>4])+"0123456789ABCDEF"[b[0]&15]).c_str())) continue;
    auto u8=[&]{return *p++;}; auto u16=[&]{uint16_t x=p[0]|(p[1]<<8);p+=2;return x;};
    uint8_t op=u8(); uint16_t pc=u16(); uint8_t s=u8(),a=u8(),x=u8(),y=u8(),pr=u8(); int nr=u8();
    std::vector<uint16_t> used; for(int k=0;k<nr;k++){uint16_t q=u16();mem[q]=u8();used.push_back(q);}
    uint16_t fpc=u16(); uint8_t fs=u8(),fa=u8(),fx=u8(),fy=u8(),fp=u8(); int nf=u8();
    std::vector<std::pair<uint16_t,uint8_t>> fr; for(int k=0;k<nf;k++){uint16_t q=u16();uint8_t d=u8();fr.push_back({q,d});}
    int nc=u8(); struct C{uint16_t a;uint8_t d,r;}; std::vector<C> cy; for(int k=0;k<nc;k++){C z;z.a=u16();z.d=u8();z.r=u8();cy.push_back(z);}
    memset(ov,0xEA,sizeof ov); uint8_t PRO[]={0xA2,s,0x9A,0xA9,pr,0x48,0xA2,x,0xA0,y,0xA9,a,0x28,0x4C,(uint8_t)(pc&255),(uint8_t)(pc>>8)};
    memcpy(ov+0x200,PRO,sizeof PRO); ov[0xFFFC]=0;ov[0xFFFD]=2;
    for(int k=0;k<4;k++){t->rst=1;edge(0xEA);} t->rst=0;
    int phase=0,syn=0,ci=0,guard=0; bool vec=false; uint16_t pad=0; const char* err=nullptr; int ec=0; uint16_t sp_addr=0; int gotP=-1,gA=-1,gX=-1,gY=-1,gS=-1; bool done=false;
    while(!done && guard++<400){
      uint16_t ad=t->addr; int sy=t->sync, rw=t->rw; uint8_t d;
      if(phase==0 && rw && ad==0xFFFD && pad==0xFFFC) vec=true; pad=ad;
      if(phase==0 && sy && vec){ if(syn==9) phase=1; else syn++; }
      if(phase==0){ d=ov[ad]; if(!rw) ov[ad]=t->data_out; }  // write captured before the clock edge
      else if(phase==1){
        if(ci<nc){
          bool free2=(op==0x69||op==0xE9)&&(pr&8)&&nc==3&&ci==2; if(!free2&&ad!=cy[ci].a){err="address";ec=ci;break;}
          if(rw!=cy[ci].r){err="rw";ec=ci;break;}
          if((sy?1:0)!=(ci==0)){err="sync";ec=ci;break;}
          if(!rw && (uint8_t)t->data_out!=cy[ci].d){err="data";ec=ci;break;}
          d=mem[ad]; if(!rw){mem[ad]=t->data_out;used.push_back(ad);} ci++;
        } else phase=2;
      }
      if(phase==2){
        if(ci==nc){ if(!sy||ad!=fpc){err="final pc";ec=ci;break;} ci++; }
        uint16_t off=ad-fpc; d=(rw&&off<14)?EPI[off]:0xEA;
        if(!rw){ uint8_t w=t->data_out; if((ad>>8)==1&&gotP<0) gotP=w; else if(ad==0x600)gA=w; else if(ad==0x601)gX=w; else if(ad==0x602)gY=w; else if(ad==0x603){gS=w;done=true;} }
      }
      edge(d);
    }
    if(!err&&!done){err="epilogue not completed";ec=99;}
    if(!err){ if(gA!=fa||gX!=fx||gY!=fy||gS!=((fs-1)&255)||((gotP)&0xCF)!=(fp&0xCF)) {err="registers";ec=98;} }
    if(!err){ for(auto&z:fr) if(mem[z.first]!=z.second){err="memory";ec=97;break;} }
    tot[op]++; n++;
    if(err&&getenv("DBG")) printf("  op %02X pc=%04X s=%02X p=%02X addr=%04X syn=%d vec=%d guard=%d phase=%d\n",op,pc,s,pr,t->addr,syn,(int)vec,guard,phase);
    if(err){fail[op]++; if(!first[op][0]) snprintf(first[op],63,"%s cycle %d",err,ec);}
    for(auto q:used) mem[q]=0;
  }
  unsigned bad=0,fo=0; for(int k=0;k<256;k++) if(fail[k]){bad+=fail[k];fo++; if(fo<=40)printf("%02X: %u/%u first: %s\n",k,fail[k],tot[k],first[k]);}
  if(n!=EXP) printf("WARNING: tests %lu, expected %lu\n",n,EXP);
  printf("tests %lu, failed %u, opcodes with errors %u\n%s\n",n,bad,fo,(bad||n!=EXP)?"FAIL":"PASS"); return (bad||n!=EXP)?1:0;
}
