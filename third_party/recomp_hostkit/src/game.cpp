#include "recomp_hostkit/game.hpp"
#include "recomp_hostkit/build_id.hpp"
#include <sodium.h>
#include <limits>
namespace rhk::net {
Machine::Machine(std::unique_ptr<Game> g,u64 seed,std::size_t limit):state_limit_(limit),game(std::move(g)){
 if(!game||!limit||limit>64*1024*1024)throw std::invalid_argument("Invalid game factory / snapshot limit");game->reset(seed);(void)save();
}
void Machine::step(Pad a,Pad b){if(frame>=max_frame)throw std::runtime_error("Match frame limit reached");output=game->step({a,b});if(output.audio.size()>16384||output.effects.size()>256)throw std::runtime_error("Game output exceeds per-frame limit");++frame;}
Bytes Machine::save()const{auto s=game->save();if(s.empty()||s.size()>state_limit_)throw std::runtime_error("Invalid game snapshot length");return s;}
void Machine::load(std::span<const u8> s,u64 f){if(s.empty()||s.size()>state_limit_||f>max_frame)throw std::runtime_error("Invalid local rollback snapshot");game->load(s);frame=f;output={};}
Digest Machine::digest()const{
 const auto s=save();crypto_generichash_state h{};Digest out{};if(sodium_init()<0)throw std::runtime_error("Secure hashing unavailable");crypto_generichash_init(&h,nullptr,0,out.size());
 u8 time[8]{};for(unsigned i=0;i<8;++i)time[i]=u8(frame>>(i*8));crypto_generichash_update(&h,time,8);crypto_generichash_update(&h,s.data(),s.size());crypto_generichash_final(&h,out.data(),out.size());return out;
}
Digest fingerprint(const Identity& id){
 if(!id.tick_numerator||!id.tick_denominator||id.tick_numerator>1000000||id.tick_denominator>1000000)throw std::invalid_argument("Invalid deterministic tick rate");
 crypto_generichash_state h{};Digest out{};if(sodium_init()<0)throw std::runtime_error("Secure hashing unavailable");crypto_generichash_init(&h,nullptr,0,out.size());
 auto word=[&](u32 v){u8 b[4];for(unsigned i=0;i<4;++i)b[i]=u8(v>>(i*8));crypto_generichash_update(&h,b,4);};
 auto text=[&](std::string_view s){if(s.empty()||s.size()>256)throw std::invalid_argument("Invalid game identity");word(u32(s.size()));crypto_generichash_update(&h,reinterpret_cast<const u8*>(s.data()),s.size());};
 crypto_generichash_update(&h,detail::library_id.data(),detail::library_id.size());text("Recomp HostKit protocol1 / canonical state1");text(id.game_id);text(id.snapshot_schema);text(id.input_schema);
 for(const auto* d:{&id.code,&id.data,&id.rules})crypto_generichash_update(&h,d->data(),d->size());word(id.tick_numerator);word(id.tick_denominator);crypto_generichash_final(&h,out.data(),out.size());return out;
}
}
