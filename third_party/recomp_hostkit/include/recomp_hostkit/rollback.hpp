#pragma once
#include "game.hpp"
#include <functional>
#include <limits>
namespace rhk::net {
inline constexpr u64 no_frame=std::numeric_limits<u64>::max();
class Rollback {
 static constexpr unsigned history_size=128,snapshot_count=14;
 struct Frame {
  u64 tag=no_frame;Pad local=0,remote=0,used=0;
  bool local_known=false,remote_known=false,simulated=false,has_hash=false;
  Digest hash{};std::vector<std::int16_t> audio;std::vector<Effect> effects;
 };
 struct Saved{u64 tag=no_frame;Snapshot state;};
 Machine& machine;const unsigned slot,delay,prediction;
 std::array<Frame,history_size> frames{};std::array<Saved,snapshot_count> saved{};
 u64 next=0,remote_next=0,local_next=0,peer_ack=0,confirmed=0,dirty=no_frame;
 u64 rollbacks_=0,replayed_=0;unsigned largest_=0;
 Frame& record(u64);const Frame* find(u64)const;void simulate(u64);
public:
 Rollback(Machine&,unsigned local_player,unsigned input_delay=2,unsigned max_prediction=8);
 bool receive_input(u64,Pad);bool acknowledge(u64 next_input);
 void reconcile();bool advance(Pad local_input);
 void commit(const std::function<void(u64,Pads,std::span<const std::int16_t>,std::span<const Effect>,const Digest*)>&);
 u64 frame()const{return next;}u64 remote_received()const{return remote_next;}u64 local_ready()const{return local_next;}u64 committed()const{return confirmed;}
 u64 rollbacks()const{return rollbacks_;}u64 replayed_ticks()const{return replayed_;}unsigned largest_rollback()const{return largest_;}
 bool local_input(u64,Pad&)const;bool frame_digest(u64,Digest&)const;
};
}
