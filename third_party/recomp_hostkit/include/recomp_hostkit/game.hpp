#pragma once
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <vector>
namespace rhk::net {
using u8=std::uint8_t;using u16=std::uint16_t;using u32=std::uint32_t;using u64=std::uint64_t;
using Pad=u64;using Digest=std::array<u8,32>;using Bytes=std::vector<u8>;
inline constexpr Pad pad_mask=~Pad(0);
inline constexpr u64 max_frame=(u64(1)<<40);
struct Pads {Pad p1=0,p2=0;bool operator==(const Pads&)const=default;};
struct Effect {u32 kind=0;std::int32_t a=0,b=0;bool operator==(const Effect&)const=default;};
struct Output {std::vector<std::int16_t> audio;std::vector<Effect> effects;};
// All methods execute on the simulation thread. No sockets or host handles are
// part of the game state. step() may run repeatedly for one logical frame.
class Game {
public:
 virtual ~Game()=default;
 virtual void reset(u64 seed)=0;
 virtual Bytes save()const=0;
 virtual void load(std::span<const u8>)=0;
 virtual Output step(Pads)=0;
 virtual Pad predict(unsigned /*player*/,Pad previous)const{return previous;}
};
using Factory=std::function<std::unique_ptr<Game>()>;
class Machine {
 std::size_t state_limit_;
public:
 std::unique_ptr<Game> game;u64 frame=0;Output output;
 explicit Machine(std::unique_ptr<Game>,u64 seed,std::size_t state_limit=8*1024*1024);
 void step(Pad p1,Pad p2);
 Bytes save()const;void load(std::span<const u8>,u64 frame);
 Digest digest()const;
};
struct Snapshot {
 Bytes bytes;u64 frame=0;
 void capture(const Machine& m){bytes=m.save();frame=m.frame;}
 void restore(Machine& m)const{m.load(bytes,frame);}
};
struct Identity {
 std::string_view game_id,snapshot_schema,input_schema;
 Digest code{},data{},rules{};
 u32 tick_numerator=60,tick_denominator=1;
};
Digest fingerprint(const Identity&);
}
