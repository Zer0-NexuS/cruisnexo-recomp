// Offline startup audit. Never linked into the Windows game executable.
#include "c32.hpp"
#include "reference_rasterizer.hpp"
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <map>
#include <cstdlib>
#include <sstream>
namespace {
void load_bytes(const std::filesystem::path& p,void* data,size_t size){std::ifstream f(p,std::ios::binary|std::ios::ate);if(!f||f.tellg()!=std::streamoff(size))throw std::runtime_error("Invalid startup operator preset");f.seekg(0);f.read(static_cast<char*>(data),size);if(!f)throw std::runtime_error("Short operator preset");}
struct Site {uint64_t count=0,first=0,last=0;uint32_t sp=0,r0=0,r1=0,r2=0,r3=0;};
struct MemoryWatch {
 std::vector<uint8_t> ram=std::vector<uint8_t>(0x40000),internal=std::vector<uint8_t>(0x200);
 tms320c3x_device* cpu=nullptr;bool enabled=false;std::ofstream output;
 void observe(bool write,uint32_t address,uint32_t value){
  if(!enabled)return;address&=0xffffff;uint8_t* flag=nullptr;
  if(address<ram.size())flag=&ram[address];else if(address>=0x87fe00&&address<=0x87ffff)flag=&internal[address-0x87fe00];
  if(!flag||*flag!=1)return;*flag=write?3:2;output<<std::hex<<address<<','<<(write?'W':'R')<<','<<value<<','<<cpu->m_pc<<'\n';
 }
};
MemoryWatch* watch=nullptr;
}
// Diagnostic ELF link wrappers observe real bus calls without changing the
// production bus or access counts. No wrapper is linked into the game.
extern "C" uint32_t __real__ZN12BootstrapBus4readEj(BootstrapBus*,uint32_t);
extern "C" void __real__ZN12BootstrapBus5writeEjj(BootstrapBus*,uint32_t,uint32_t);
extern "C" uint32_t __wrap__ZN12BootstrapBus4readEj(BootstrapBus* bus,uint32_t a){auto value=__real__ZN12BootstrapBus4readEj(bus,a);if(watch)watch->observe(false,a,value);return value;}
extern "C" void __wrap__ZN12BootstrapBus5writeEjj(BootstrapBus* bus,uint32_t a,uint32_t value){__real__ZN12BootstrapBus5writeEjj(bus,a,value);if(watch)watch->observe(true,a,value);}
int main(int argc,char** argv){try{
 if(argc<5||argc>6)throw std::runtime_error("usage: startup_probe REGIONS DEFAULTS OUTPUT SECONDS [INPUT.csv]");
 const double seconds=std::stod(argv[4]);if(seconds<=0||seconds>90)throw std::runtime_error("Startup audit is limited to 90 guest seconds");
 const bool omit_post_experiment=std::getenv("CRUISN_SKIP_POST_EXPERIMENT")!=nullptr;
 const std::filesystem::path output=argv[3],defaults=argv[2];std::filesystem::create_directories(output);
 BootstrapBus bus;bus.load(argv[1]);bus.trace_enabled=false;
 std::array<uint8_t,0x8000> nvram;load_bytes(defaults/"m48t35",nvram.data(),nvram.size());std::copy_n(nvram.begin(),0x7ff8,bus.timekeeper.ram.begin());
 load_bytes(defaults/"nvram",bus.zpram.data(),bus.zpram.size()*4);load_bytes(defaults/"ioasic",bus.ioasic.pic.m_nvram,sizeof(bus.ioasic.pic.m_nvram));
 if(bus.timekeeper.ram[0x73]!=1)throw std::runtime_error("FREEPLAY preset disabled");
 tms320c3x_device cpu(bus);cpu.aot=true;cpu.record_visited=false;ReferenceRasterizer renderer(bus.zeus);
 MemoryWatch memory_watch;memory_watch.cpu=&cpu;memory_watch.output.open(output/"post_first_accesses.csv");memory_watch.output<<"address,direction,value,pc\n";watch=&memory_watch;
 struct Event {uint64_t cycles;uint16_t system,buttons;uint8_t wheel,gas,brake;};std::vector<Event> events;
 if(argc==6){std::ifstream input(argv[5]);if(!input)throw std::runtime_error("Cannot open audit timeline");std::string line;
  while(std::getline(input,line)){if(line.empty()||line[0]=='#')continue;std::replace(line.begin(),line.end(),',',' ');std::istringstream row(line);double time;std::string system,buttons;unsigned wheel,gas,brake;
   if(!(row>>time>>system>>buttons>>wheel>>gas>>brake)||!std::isfinite(time)||time<0||wheel>255||gas>255||brake>255)throw std::runtime_error("Invalid audit input event");
   const auto s=std::stoul(system,nullptr,0),b=std::stoul(buttons,nullptr,0);if(s>65535||b>65535||(s&0x8183)!=0x8183)throw std::runtime_error("Startup replay must not inject coin/bill/service credit inputs");
   const uint64_t cycle=uint64_t(time*30000000);if(!events.empty()&&cycle<events.back().cycles)throw std::runtime_error("Unordered audit timeline");events.push_back({cycle,uint16_t(s),uint16_t(b),uint8_t(wheel),uint8_t(gas),uint8_t(brake)});
  }
 }
 uint16_t pending_system=0xffff,pending_buttons=0xffff;size_t event_index=0;
 bus.input_poll=[&](uint64_t cycle){while(event_index<events.size()&&events[event_index].cycles<=cycle){const auto e=events[event_index++];pending_system=e.system;pending_buttons=e.buttons;bus.cabinet.analog[3]=e.wheel;bus.cabinet.analog[2]=e.gas;bus.cabinet.analog[1]=e.brake;}};
 auto irq=std::move(bus.zeus.irq_sink);bus.zeus.irq_sink=[&,irq=std::move(irq)](unsigned line,bool state){if(line==0&&state){bus.ioasic.inputs[1]=pending_system;bus.ioasic.inputs[2]=pending_buttons;}irq(line,state);};
 std::vector<uint64_t> count(0x40000);std::map<uint32_t,uint64_t> external;
 std::map<std::pair<uint32_t,uint32_t>,Site> calls;
 bool post_entered=false,post_returned=false;uint64_t post_begin=0,post_begin_instructions=0;
 std::array<std::vector<uint32_t>,4> before_memory;
 auto memory_regions=[&]{return std::array<const std::vector<uint32_t>*,4>{&bus.ram,&bus.ram2,&bus.internal,&bus.zpram};};
 auto capture_registers=[&](const char* name){
  std::ofstream f(output/name);f<<"kind,index,low,high\n";
  for(unsigned i=0;i<36;++i)f<<"cpu,"<<i<<','<<std::hex<<cpu.m_r[i].i32[0]<<','<<cpu.m_r[i].i32[1]<<std::dec<<'\n';
  for(unsigned i=0;i<std::size(bus.control);++i)f<<"control,"<<i<<','<<std::hex<<bus.control[i]<<",0\n"<<std::dec;
  for(unsigned i=0;i<std::size(bus.zeus.m_zeusbase);++i)f<<"zeus,"<<i<<','<<std::hex<<bus.zeus.m_zeusbase[i]<<",0\n"<<std::dec;
  for(unsigned i=0;i<std::size(bus.zeus.m_renderRegs);++i)f<<"render,"<<i<<','<<std::hex<<bus.zeus.m_renderRegs[i]<<",0\n"<<std::dec;
  for(unsigned i=0;i<std::size(bus.ioasic.reg);++i)f<<"ioasic,"<<i<<','<<std::hex<<bus.ioasic.reg[i]<<",0\n"<<std::dec;
 };
 uint32_t call_pc=0,call_opcode=0,call_sp=0;std::array<uint32_t,4> args{};uint64_t call_cycle=0;
 cpu.before_instruction=[&](uint32_t pc,uint32_t op){
  if(pc<count.size())++count[pc];else ++external[pc];const auto index=op>>21;
  if((index>=0x310&&index<=0x317)||index==0x390||index==0x380){call_pc=pc;call_opcode=op;call_cycle=cpu.cycles;call_sp=cpu.m_r[TMR_SP].integer();for(unsigned i=0;i<4;++i)args[i]=cpu.m_r[i].integer();}
 };
 std::map<uint32_t,uint32_t> device_values;
 std::ofstream devices(output/"device_transitions.csv");devices<<"cpu_cycles,pc,direction,address,value\n";
 bus.device_trace=[&](bool write,uint32_t address,uint32_t value){
  if(address<0x990000||address>0x99000f)return;const uint32_t key=address|(uint32_t(write)<<24);auto it=device_values.find(key);if(it!=device_values.end()&&it->second==value)return;device_values[key]=value;
  devices<<std::dec<<bus.cpu_cycles<<','<<std::hex<<cpu.m_pc<<','<<(write?'W':'R')<<','<<address<<','<<value<<'\n';
 };
 std::ofstream phases(output/"phases.csv");phases<<"seconds,instructions,pc,dsp_pc,top_pc,top_instructions\n";
 uint64_t next=30000000;auto begin=std::chrono::steady_clock::now();
 while(cpu.cycles<uint64_t(seconds*30000000)){
  if(!post_entered&&cpu.m_pc==0x72ce){
   post_entered=true;post_begin=cpu.cycles;post_begin_instructions=cpu.instructions;const auto regions=memory_regions();for(unsigned i=0;i<4;++i)before_memory[i]=*regions[i];capture_registers("post_entry_registers.csv");
  }
  if(omit_post_experiment&&post_entered&&!post_returned&&cpu.m_pc==0x72ce){
   // Offline dependency experiment only. This does not initialize/validate the
   // native devices/assets and is never linked into the production game.
   if(bus.ram.at(0x822e)!=0x620072ceu||bus.ram.at(0x72ce)!=0x082111c6u||bus.read(cpu.m_r[TMR_SP].integer())!=0x822f)throw std::runtime_error("Unexpected POST call boundary");
   cpu.ldi_imm(0x08600000u);cpu.retsc_reg(0x78800000u);
  }
  if(post_entered&&!post_returned&&cpu.m_pc==0x822f){
   post_returned=true;capture_registers("post_return_registers.csv");const auto regions=memory_regions();
   std::ofstream diff(output/"post_memory_changes.csv");diff<<"region,offset,before,after\n";uint64_t changed=0;
   for(unsigned i=0;i<4;++i)for(size_t word=0;word<regions[i]->size();++word)if(before_memory[i][word]!=(*regions[i])[word]){diff<<i<<','<<std::hex<<word<<','<<before_memory[i][word]<<','<<(*regions[i])[word]<<'\n'<<std::dec;++changed;if(i==0)memory_watch.ram.at(word)=1;if(i==2)memory_watch.internal.at(word)=1;}
   memory_watch.enabled=true;
   std::ofstream contract(output/"post_contract.json");contract<<"{\"entry_pc\":29390,\"return_pc\":33327,\"cpu_cycles\":"<<cpu.cycles-post_begin<<",\"instructions\":"<<cpu.instructions-post_begin_instructions<<",\"changed_memory_words\":"<<changed<<",\"native_replacement_implemented\":false,\"scope\":\"Observed POST call boundary and memory/device/register delta; diagnostic evidence, not a runtime state image\"}\n";
  }
  call_opcode=0;cpu.step();
  if(call_opcode&&cpu.m_pc!=call_pc+1){auto& site=calls[{call_pc,cpu.m_pc}];if(!site.count){site.first=call_cycle;site.sp=call_sp;site.r0=args[0];site.r1=args[1];site.r2=args[2];site.r3=args[3];}++site.count;site.last=call_cycle;}
  if(cpu.cycles>=next){const auto hot=std::max_element(count.begin(),count.end());phases<<std::dec<<cpu.cycles/30000000<<','<<cpu.instructions<<','<<std::hex<<cpu.m_pc<<','<<bus.dcs.dsp.m_pc<<','<<std::distance(count.begin(),hot)<<','<<std::dec<<*hot<<'\n'<<std::flush;next+=30000000;}
 }
 std::ofstream pcs(output/"pc_counts.csv");pcs<<"pc,instructions\n";for(uint32_t pc=0;pc<count.size();++pc)if(count[pc])pcs<<std::hex<<pc<<','<<std::dec<<count[pc]<<'\n';for(auto [pc,n]:external)pcs<<std::hex<<pc<<','<<std::dec<<n<<'\n';
 std::ofstream edges(output/"calls.csv");edges<<"caller,target,count,first_cycle,last_cycle,first_sp,first_r0,first_r1,first_r2,first_r3\n";
 for(const auto& [edge,s]:calls)edges<<std::hex<<edge.first<<','<<edge.second<<','<<std::dec<<s.count<<','<<s.first<<','<<s.last<<','<<std::hex<<s.sp<<','<<s.r0<<','<<s.r1<<','<<s.r2<<','<<s.r3<<'\n';
 const auto hot=std::max_element(count.begin(),count.end());
 std::ofstream frame(output/"frame.ppm",std::ios::binary);const unsigned width=bus.zeus.display.width,height=bus.zeus.display.height;frame<<"P6\n"<<width<<' '<<height<<"\n255\n";uint64_t frame_hash=14695981039346656037ULL;
 for(unsigned y=0;y<height;++y)for(unsigned x=0;x<width;++x){const auto color=bus.zeus.m_frameColor[bus.zeus.frame_addr_from_xy(x,y,false)];const char rgb[]{char(color>>16),char(color>>8),char(color)};frame.write(rgb,3);frame_hash=(frame_hash^(color&0xffffff))*1099511628211ULL;}
 if(!frame)throw std::runtime_error("Startup audit frame write failed");
 std::ofstream report(output/"result.json");report<<"{\"seconds\":"<<seconds<<",\"instructions\":"<<cpu.instructions<<",\"cycles\":"<<cpu.cycles<<",\"pc\":"<<cpu.m_pc<<",\"cpu_digest\":\""<<std::hex<<cpu.digest()<<"\",\"bus_digest\":\""<<bus.digest()<<"\",\"framebuffer_hash\":\""<<frame_hash<<"\",\"hot_pc\":"<<std::dec<<std::distance(count.begin(),hot)<<",\"hot_instructions\":"<<*hot<<",\"distinct_call_edges\":"<<calls.size()<<",\"operator_freeplay_byte_set\":"<<(bus.timekeeper.ram[0x73]==1?"true":"false")<<",\"zero_coin_input_events\":0,\"inputs_applied\":"<<event_index<<",\"post_omission_experiment\":"<<(omit_post_experiment?"true":"false")<<",\"native_pc_startup_implemented\":false,\"scope\":\"Offline cold-start profiling or POST-omission dependency experiment; not native startup implementation or gameplay/FPS acceptance\",\"wall_seconds\":"<<std::chrono::duration<double>(std::chrono::steady_clock::now()-begin).count()<<"}\n";
 watch=nullptr;std::cout<<"Startup audit completed: "<<cpu.instructions<<" instructions, "<<calls.size()<<" call edges\n";
}catch(const std::exception& e){std::cerr<<e.what()<<'\n';return 1;}}
