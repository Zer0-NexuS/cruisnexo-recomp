#pragma once
#include "c32.hpp"
#include "local_rom_code_guard.hpp"
// Fold completed, sorted, read-only list passes while
// preserving their virtual cycles, instruction/read counts and final bus phase.
inline uint64_t collapse_sorted_pass(tms320c3x_device& c,uint64_t deadline){
 if(c.m_pc!=0xbdea||!c.aot||c.before_instruction||c.record_visited||c.bus.trace_enabled)return 0;
 const auto st=c.m_r[TMR_ST].integer(),ie=c.m_r[TMR_IE].integer();
 if(c.m_delayed||c.m_irq_pending||c.m_is_idling||c.m_is_lopower||(st&RMFLAG)||!(st&GIEFLAG))return 0;
 if((ie&~15u)||(c.m_r[TMR_IF].integer()&ie&0xfffu)||(c.m_irq_state&ie))return 0;
 if(c.bus.ioasic.irq||((c.bus.ioasic.reg[15]&1u)&&(c.bus.ioasic.reg[15]&0xc0u)))return 0;
 if(c.m_r[TMR_DP].integer()||c.m_r[TMR_R0].integer()||c.m_r[TMR_AR1].integer()||c.m_r[TMR_AR4].integer()!=0x808024||c.m_r[TMR_IR0].integer()!=20)return 0;
 const auto pass=c.m_r[TMR_R4].integer(),budget=c.m_r[TMR_R2].integer();
 if(!pass||pass>=0x7fffffffu||!budget||budget>=0x7fffffffu||(st&(CFLAG|NFLAG|ZFLAG|VFLAG|UFFLAG)))return 0;
 if(!local_rom_code_matches<28>(c.bus.ram,0xbdcf,"5df513158ffb8ae8b1f3026d59210f5abc3bca6b58c5036f7cee0868c9f65f71"))return 0;
 const auto& ram=c.bus.ram;uint32_t head=ram[0x109e];
 if(head>=ram.size()||ram.size()-head<=27)return 0;
 uint32_t node=ram[head+27],last=0,count=0;int32_t weight=0;
 while(node){
  if(node>=ram.size()||ram.size()-node<=27||++count>4096)return 0;
  const int32_t next_weight=int32_t(ram[node+20]);
  if(count>1&&(weight>next_weight||int64_t(next_weight)-weight>INT32_MAX))return 0;
  weight=next_weight;last=node;node=ram[node+27];
 }
 if(count<2||last!=c.m_r[TMR_AR0].integer())return 0;
 // Each completed no-swap pass has 8 instructions per adjacent pair plus9;
 // all taken BRCs cost4 cycles and all other instructions cost1.
 const uint64_t pass_cycles=uint64_t(count-1)*14+9;
 const uint64_t pass_instructions=uint64_t(count-1)*8+9,pass_reads=uint64_t(count)*12;
 const auto& z=c.bus.zeus;
 deadline=std::min({deadline,z.next_blank(),z.fifo_timer.deadline,z.irq0_clear,c.bus.fw.reset_deadline,c.bus.timer_epoch[0]+uint64_t(budget)*3});
 if(deadline<=c.cycles)return 0;
 auto loops=(deadline-c.cycles-1)/pass_cycles;
 loops=std::min(loops,uint64_t(0x7fffffff-pass));
 if(loops<2||loops*pass_cycles>uint64_t(INT32_MAX))return 0;
 c.instructions+=loops*pass_instructions;c.bus.reads+=loops*pass_reads;
 c.m_r[TMR_R4].i32[0]+=uint32_t(loops);
 c.burn_cycle(int(loops*pass_cycles-1));c.bus.advance();c.burn_cycle(1);
 return loops;
}
