// Local x86-64 instruction specialization from user-owned ROM. No ROM table.
#include "c32.hpp"
#include "native_opcode_cache.hpp"
#include "native_asset_manifest.hpp"
#include "host_cache_file.hpp"
#include "native_opcode_bindings.hpp"
#include <memory>
#include <unordered_map>
#ifndef _WIN32
#include <sys/mman.h>
#endif
#if !defined(__x86_64__) && !defined(_M_X64)
#error The native instruction emitter requires x86-64.
#endif
namespace {
struct Arena {
 static constexpr size_t block_size=65536;
 std::vector<uint8_t*> blocks;size_t used=block_size;
 ~Arena(){for(auto p:blocks){
#ifdef _WIN32
 VirtualFree(p,0,MEM_RELEASE);
#else
 munmap(p,block_size);
#endif
 }}
 static void protect(uint8_t* p,bool writable){
#ifdef _WIN32
 DWORD old;if(!VirtualProtect(p,block_size,writable?PAGE_READWRITE:PAGE_EXECUTE_READ,&old))throw std::runtime_error("Native code cache protection failed");
 if(!writable)FlushInstructionCache(GetCurrentProcess(),p,block_size);
#else
 if(mprotect(p,block_size,writable?(PROT_READ|PROT_WRITE):(PROT_READ|PROT_EXEC)))throw std::runtime_error("Native code cache protection failed");
#endif
 }
 void seal(){if(!blocks.empty())protect(blocks.back(),false);}
 NativeEntry emit(uint32_t op,bool batch=false){
  if(used==block_size){
   if(batch&&!blocks.empty())seal();
#ifdef _WIN32
   auto p=static_cast<uint8_t*>(VirtualAlloc(nullptr,block_size,MEM_COMMIT|MEM_RESERVE,PAGE_READWRITE));
#else
   auto p=static_cast<uint8_t*>(mmap(nullptr,block_size,PROT_READ|PROT_WRITE,MAP_PRIVATE|MAP_ANONYMOUS,-1,0));if(p==MAP_FAILED)p=nullptr;
#endif
   if(!p)throw std::runtime_error("Native code cache allocation failed");blocks.push_back(p);used=0;
  }else if(!batch)protect(blocks.back(),true);
  auto p=blocks.back()+used;std::fill(p,p+32,0xcc);
#ifdef _WIN32
  p[0]=0xba; // mov edx, immediate (Windows x64 second argument)
#else
  p[0]=0xbe; // mov esi, immediate (System V second argument)
#endif
  std::memcpy(p+1,&op,4);p[5]=0x48;p[6]=0xb8;
  const auto target=reinterpret_cast<uint64_t>(native_handlers[op>>21]);std::memcpy(p+7,&target,8);p[15]=0xff;p[16]=0xe0;
  used+=32;if(!batch)protect(blocks.back(),false);return reinterpret_cast<NativeEntry>(p);
 }
};
struct Entry {uint32_t opcode=0;NativeEntry run=nullptr;};
struct State {
 tms320c3x_device* cpu;Arena arena;std::array<Entry,65536> low{};std::unordered_map<uint64_t,NativeEntry> variants;
 std::filesystem::path path;std::string key;size_t restored=0;bool saved=false;
 explicit State(tms320c3x_device& c,const std::filesystem::path& directory):cpu(&c){
  std::string material="C32_NATIVE_X64_V1";for(const auto& a:native_asset_manifest)material+=a.sha256;
  key=host_cache::digest(std::span(reinterpret_cast<const uint8_t*>(material.data()),material.size()));path=directory/("native-code-"+key+".cache");
  // Reading local RAM here must not add emulated bus transactions.
  for(size_t pc=0;pc<low.size();++pc){const auto op=c.bus.ram.at(pc);low[pc]={op,arena.emit(op,true)};}
  arena.seal();
  const auto bytes=host_cache::read(path,16*1024*1024);
  if(bytes.size()<136||std::string(reinterpret_cast<const char*>(bytes.data()),4)!="CENX"||host_cache::read32(bytes,4)!=1)return;
  if(std::string(reinterpret_cast<const char*>(bytes.data()+8),64)!=key)return;
  const auto end=bytes.size()-64;
  if((end-72)%8||host_cache::digest(std::span(bytes).first(end))!=std::string(reinterpret_cast<const char*>(bytes.data()+end),64))return;
  for(size_t p=72;p<end;p+=8){auto pc=host_cache::read32(bytes,p),op=host_cache::read32(bytes,p+4);if(pc>0xffffff)continue;const uint64_t id=(uint64_t(pc)<<32)|op;if(!variants.contains(id)){variants.emplace(id,arena.emit(op));++restored;}}
 }
 NativeEntry get(uint32_t pc,uint32_t op){
  if(pc<low.size()&&low[pc].opcode==op)return low[pc].run;
  const uint64_t id=(uint64_t(pc)<<32)|op;auto found=variants.find(id);if(found!=variants.end())return found->second;
  if(variants.size()>=1000000)throw std::runtime_error("Native code variant limit exceeded");
  auto run=arena.emit(op);variants.emplace(id,run);return run;
 }
 void save(){
  std::vector<uint8_t> out{'C','E','N','X'};host_cache::append32(out,1);out.insert(out.end(),key.begin(),key.end());
  std::vector<uint64_t> ids;for(const auto& [id,run]:variants)ids.push_back(id);std::sort(ids.begin(),ids.end());
  for(auto id:ids){host_cache::append32(out,uint32_t(id>>32));host_cache::append32(out,uint32_t(id));}
  const auto sum=host_cache::digest(out);out.insert(out.end(),sum.begin(),sum.end());saved=host_cache::write(path,out);
 }
};

}
namespace native_opcodes {
void initialize(tms320c3x_device& cpu,const std::filesystem::path& cache){cpu.native_code_state=std::make_shared<State>(cpu,cache);}
void finish(tms320c3x_device& cpu,const std::filesystem::path& report){auto* state=static_cast<State*>(cpu.native_code_state.get());if(!state)return;state->save();std::ofstream f(report);f<<"{\"mode\":\"local_x86_64_native_specializations\",\"base_entries\":65536,\"dynamic_variants\":"<<state->variants.size()<<",\"restored_variants\":"<<state->restored<<",\"saved\":"<<(state->saved?"true":"false")<<",\"interpreter_fallback\":false,\"ROM_code_in_distributed_table\":false}\n";}
}
bool tms320c3x_device::dispatch_aot(){
 auto* state=static_cast<State*>(native_code_state.get());
 if(!state||state->cpu!=this)throw std::runtime_error("Native code cache is not initialized");
 const auto pc=m_pc,op=ROPCODE(pc);return state->get(pc,op)(this);
}
