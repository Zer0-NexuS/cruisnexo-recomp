#pragma once
#include "c32.hpp"
#include "local_rom_code_guard.hpp"
// Exact collapse of the pinned RAM polling loop. Every guard must pass;
// all other code retains ordinary instruction execution.
inline uint64_t collapse_frame_wait(tms320c3x_device& c,uint64_t deadline){
 if(c.m_pc!=0x82a2||!c.aot||c.before_instruction||c.record_visited||c.bus.trace_enabled)return 0;
 const auto st=c.m_r[TMR_ST].integer(),ie=c.m_r[TMR_IE].integer();
 if(c.m_delayed||c.m_irq_pending||c.m_is_idling||c.m_is_lopower||(st&RMFLAG)||!(st&GIEFLAG))return 0;
 if((ie&~15u)||(c.m_r[TMR_IF].integer()&ie&0xfffu)||(c.m_irq_state&ie))return 0;
 // No unknown asynchronous interrupt source may wake the polling CPU.
 if(c.bus.ioasic.irq||((c.bus.ioasic.reg[15]&1u)&&(c.bus.ioasic.reg[15]&0xc0u)))return 0;
 if(c.m_r[TMR_DP].integer()!=0||c.m_r[TMR_R0].integer()!=1||(st&(NFLAG|ZFLAG|VFLAG|UFFLAG)))return 0;
 if(c.bus.ram.size()<=0x82a3||c.bus.ram[0x525]!=1||!local_rom_code_matches<2>(c.bus.ram,0x82a2,"1d2a209ff28b9c141171f1d9135196450cb6171be7d28fb9b787cad1a197c2bd"))return 0;
 const auto& z=c.bus.zeus;
 deadline=std::min({deadline,z.next_blank(),z.fifo_timer.deadline,z.irq0_clear,c.bus.fw.reset_deadline});
 if(deadline<=c.cycles)return 0;
 const auto loops=(deadline-c.cycles-1)/5;if(loops<8)return 0;
 // LDI costs1cycle and a taken BRC costs4: two instructions, three RAM reads.
 // The last bus advance occurs before BRC, four cycles before the endpoint.
 // Retain that exact phase; advancing devices to the endpoint would be early.
 const auto cycles=loops*5;
 if(cycles>uint64_t(INT32_MAX))return 0;
 c.instructions+=loops*2;c.bus.reads+=loops*3;
 c.burn_cycle(int(cycles-4));c.bus.advance();c.burn_cycle(4);
 return loops;
}
