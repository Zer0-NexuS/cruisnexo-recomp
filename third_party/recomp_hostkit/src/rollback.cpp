#include "recomp_hostkit/rollback.hpp"
#include <algorithm>
namespace rhk::net {
Rollback::Rollback(Machine& m,unsigned player,unsigned input_delay,unsigned max_prediction):machine(m),slot(player),delay(input_delay),prediction(max_prediction){
 if(slot>1||delay>6||prediction<2||prediction>12||machine.frame)throw std::runtime_error("Invalid rollback setup");
 for(unsigned i=0;i<delay;++i){auto& f=record(i);f.local_known=f.remote_known=true;}
 remote_next=local_next=peer_ack=delay;
}
Rollback::Frame& Rollback::record(u64 f){auto& x=frames[f%history_size];if(x.tag!=f){x.tag=f;x.local=x.remote=x.used=0;x.local_known=x.remote_known=x.simulated=x.has_hash=false;x.audio.clear();x.effects.clear();}return x;}
const Rollback::Frame* Rollback::find(u64 f)const{const auto& x=frames[f%history_size];return x.tag==f?&x:nullptr;}
bool Rollback::receive_input(u64 f,Pad input){
 if(f>=max_frame||f>next+64||(next>=history_size&&f<=next-history_size))return false;
 auto& x=record(f);if(x.remote_known)return x.remote==input;
 if(f<confirmed||f+prediction<next)return false;
 x.remote=input;x.remote_known=true;if(x.simulated&&x.used!=input)dirty=std::min(dirty,f);
 while(const auto* n=find(remote_next)){if(!n->remote_known)break;++remote_next;}return true;
}
bool Rollback::acknowledge(u64 n){if(n>local_next)return false;peer_ack=std::max(peer_ack,n);return true;}
void Rollback::simulate(u64 f){
 auto& x=record(f);if(!x.local_known)throw std::runtime_error("Missing local rollback input");
 auto& before=saved[f%snapshot_count];before.tag=f;before.state.capture(machine);
 Pad previous=0;if(f){auto* p=find(f-1);if(!p||!p->simulated)throw std::runtime_error("Missing rollback prediction history");previous=p->used;}
 x.used=x.remote_known?x.remote:machine.game->predict(1-slot,previous);machine.step(slot?x.used:x.local,slot?x.local:x.used);x.audio=std::move(machine.output.audio);x.effects=std::move(machine.output.effects);machine.output={};x.simulated=true;x.has_hash=(f+1)%30==0;if(x.has_hash)x.hash=machine.digest();
}
void Rollback::reconcile(){
 if(dirty==no_frame)return;u64 from=dirty;dirty=no_frame;if(from<confirmed||from>=next||next-from>prediction)throw std::runtime_error("Rollback exceeded its verified window");
 auto& before=saved[from%snapshot_count];if(before.tag!=from)throw std::runtime_error("Rollback snapshot expired");before.state.restore(machine);
 ++rollbacks_;replayed_+=next-from;largest_=std::max(largest_,unsigned(next-from));for(u64 f=from;f<next;++f)simulate(f);
}
bool Rollback::advance(Pad input){
 if(next>=max_frame-delay)throw std::runtime_error("Match frame limit reached");reconcile();
 auto& future=record(next+delay);if(!future.local_known){future.local=input;future.local_known=true;while(const auto* f=find(local_next)){if(!f->local_known)break;++local_next;}}
 if(next>=remote_next+prediction||next+delay>=confirmed+history_size-1)return false;simulate(next++);return true;
}
void Rollback::commit(const std::function<void(u64,Pads,std::span<const std::int16_t>,std::span<const Effect>,const Digest*)>& consume){
 reconcile();u64 end=std::min({next,remote_next,peer_ack});for(;confirmed<end;++confirmed){auto& f=record(confirmed);if(!f.local_known||!f.remote_known||!f.simulated)throw std::runtime_error("Unconfirmed input reached output");consume(confirmed,slot?Pads{f.remote,f.local}:Pads{f.local,f.remote},f.audio,f.effects,f.has_hash?&f.hash:nullptr);f.audio.clear();f.effects.clear();}
}
bool Rollback::local_input(u64 f,Pad& out)const{auto* x=find(f);if(!x||!x->local_known)return false;out=x->local;return true;}
bool Rollback::frame_digest(u64 f,Digest& out)const{auto* x=find(f);if(!x||!x->has_hash||!x->simulated)return false;out=x->hash;return true;}
}
