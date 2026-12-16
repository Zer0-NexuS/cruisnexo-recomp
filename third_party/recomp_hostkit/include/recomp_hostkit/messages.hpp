#pragma once
#include "crypto.hpp"
#include "rollback.hpp"
namespace rhk::net {
inline constexpr unsigned max_spectators=8,input_batch=16;
enum class MessageKind:u8{Ready=1,Begin=2,BeginAck=3,Go=4,Inputs=5,Checksum=6,Status=7,Feed=8,FeedAck=9,Leave=10,Ping=11,End=12};
struct Message {
 MessageKind kind{};u64 match=0,base=0,ack=0,frame=0;
 u8 count=0,spectators=0;bool player_connected=false;std::array<Pad,input_batch> input{};
 std::array<Pads,input_batch> feed{};Digest checksum{};
};
Packet encode(const Message&);bool decode(std::span<const u8>,Message&);
bool client_may_send(Role,MessageKind);bool server_may_send(Role,MessageKind);
}
