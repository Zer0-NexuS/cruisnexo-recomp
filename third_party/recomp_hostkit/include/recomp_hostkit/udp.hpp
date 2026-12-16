#pragma once
#include "crypto.hpp"
#include <string>
#include <vector>
#include <cstdint>
namespace rhk::net {
struct Endpoint {u32 address=0;u16 port=0;bool relay=false;bool operator==(const Endpoint&)const=default;static Endpoint relayed(u16 peer){return {peer,0,true};}bool valid()const;bool lan()const;std::string text()const;};
bool parse_endpoint(std::string_view,Endpoint&);
class Udp {
 std::uintptr_t socket_=~std::uintptr_t(0);u16 port_=0;
public:
 Udp()=default;~Udp();Udp(const Udp&)=delete;Udp& operator=(const Udp&)=delete;
 void open(u16 port=0,bool broadcast=false,bool reuse=false,u32 bind_address=0);void close();bool is_open()const{return socket_!=~std::uintptr_t(0);}u16 port()const{return port_;}
 bool send(Endpoint,std::span<const u8>);bool receive(Endpoint&,Packet&);
 bool receive(Endpoint&,std::span<u8> buffer,std::size_t& size);
};
std::vector<Endpoint> local_endpoints(u16 port);
}
