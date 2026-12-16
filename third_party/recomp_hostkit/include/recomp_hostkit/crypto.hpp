#pragma once
#include "game.hpp"
#include <span>
#include <string>
#include <string_view>
namespace rhk::net {
inline constexpr unsigned max_packet=512,header_size=32,handshake_size=192;
using Key=std::array<u8,32>;using SessionId=std::array<u8,16>;
enum class Role:u8{Player=1,Spectator=2};
enum class PacketKind:u8{Hello=1,Welcome=2,Traffic=3,Discover=4,Advertisement=5};
struct Packet{std::array<u8,max_packet> bytes{};std::size_t size=0;std::span<const u8> view()const{return {bytes.data(),size};}};
struct Header{PacketKind kind{};SessionId id{};u64 sequence=0;};
struct Config{u8 input_delay=2,prediction=8;bool operator==(const Config&)const=default;bool valid()const{return input_delay<=6&&prediction>=2&&prediction<=12;}};
bool read_header(std::span<const u8>,Header&);void write_header(Packet&,PacketKind,const SessionId&,u64 sequence=0);
class Writer {
 Packet& packet;bool valid_=true;
public:
 explicit Writer(Packet& p,std::size_t offset=0):packet(p){p.size=offset;if(offset>max_packet)valid_=false;}
 void u8v(u8);void u16v(u16);void u32v(u32);void u64v(u64);void bytes(std::span<const u8>);
 bool valid()const{return valid_;}
};
class Reader {
 std::span<const u8> data;std::size_t position=0;bool valid_=true;
public:
 explicit Reader(std::span<const u8> d):data(d){}
 u8 u8v();u16 u16v();u32 u32v();u64 u64v();bool bytes(std::span<u8>);
 bool zeros();bool done()const{return valid_&&position==data.size();}bool valid()const{return valid_;}
};
struct Ephemeral {Key pub{},secret{};Ephemeral();~Ephemeral();Ephemeral(const Ephemeral&)=delete;Ephemeral& operator=(const Ephemeral&)=delete;};
struct Hello{Role role{};SessionId nonce{};Key pub{},game{};};
struct Welcome{Role role{};SessionId nonce{};Key pub{},game{},hello_hash{};Config config{};};
Packet make_hello(const SessionId&,const Key& invitation,const Ephemeral&,Role,const Key& game,const SessionId& nonce);
bool read_hello(std::span<const u8>,const SessionId&,const Key& invitation,Hello&);
Packet make_welcome(const SessionId&,const Key& invitation,const Ephemeral&,Role,const Key& game,Config,const SessionId& nonce,std::span<const u8> hello);
bool read_welcome(std::span<const u8>,const SessionId&,const Key& invitation,std::span<const u8> hello,Welcome&);
struct ChannelKeys{Key rx{},tx{};SessionId id{};~ChannelKeys();};
bool derive_keys(bool server,const Ephemeral&,const Key& peer,const Key& invitation,std::span<const u8> hello,std::span<const u8> welcome,ChannelKeys&);
class ReplayWindow {
 u64 high=0,low_bits=0,high_bits=0;bool initialized=false;
public:
 bool seen(u64)const;bool accept(u64);
};
class Channel {
 Key rx{},tx{};SessionId id{};u64 next=0;ReplayWindow replay;
public:
 explicit Channel(const ChannelKeys&);~Channel();Channel(const Channel&)=delete;Channel& operator=(const Channel&)=delete;
 Packet seal(std::span<const u8>);bool open(std::span<const u8>,Packet& plaintext);
};
Key random_key();SessionId random_id();Key hash32(std::span<const u8>);
std::string make_invitation(const SessionId&,const Key&);bool parse_invitation(std::string_view,SessionId&,Key&);
}
