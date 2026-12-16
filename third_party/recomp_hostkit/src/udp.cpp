#include "recomp_hostkit/udp.hpp"
#include <charconv>
#include <array>
#include <algorithm>
#include <cstring>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#else
#include <sys/socket.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <fcntl.h>
#include <errno.h>
#include <ifaddrs.h>
#endif
namespace rhk::net {
namespace {
#ifdef _WIN32
using Native=SOCKET;constexpr Native invalid=INVALID_SOCKET;
void startup(){struct Winsock{Winsock(){WSADATA data{};if(WSAStartup(MAKEWORD(2,2),&data))throw std::runtime_error("Windows networking is unavailable");}~Winsock(){WSACleanup();}};static Winsock winsock;}
void close_socket(Native s){closesocket(s);}
#else
using Native=int;constexpr Native invalid=-1;
void startup(){}void close_socket(Native s){::close(s);}
#endif
sockaddr_in address(Endpoint p){sockaddr_in a{};a.sin_family=AF_INET;a.sin_port=htons(p.port);a.sin_addr.s_addr=htonl(p.address);return a;}
}
bool Endpoint::valid()const{return relay||(port&&address&&address!=0xffffffffu&&(address>>24)>0&&(address>>24)<224);}
bool Endpoint::lan()const{unsigned a=address>>24,b=(address>>16)&255;return !relay&&valid()&&(a==10||a==127||(a==172&&b>=16&&b<=31)||(a==192&&b==168)||(a==169&&b==254));}
std::string Endpoint::text()const{if(relay)return "RELAY PEER "+std::to_string(address);return std::to_string(address>>24)+"."+std::to_string((address>>16)&255)+"."+std::to_string((address>>8)&255)+"."+std::to_string(address&255)+":"+std::to_string(port);}
bool parse_endpoint(std::string_view text,Endpoint& out){if(text.empty()||text.size()>21)return false;auto colon=text.find(':');if(colon==std::string_view::npos||text.find(':',colon+1)!=std::string_view::npos)return false;Endpoint p{};unsigned port=0;auto tail=text.substr(colon+1);auto [end,error]=std::from_chars(tail.data(),tail.data()+tail.size(),port);if(error!=std::errc()||end!=tail.data()+tail.size()||port<1024||port>65535)return false;p.port=u16(port);auto host=text.substr(0,colon);for(unsigned i=0;i<4;++i){auto dot=host.find('.');if((i<3)==(dot==std::string_view::npos))return false;auto word=i==3?host:host.substr(0,dot);unsigned octet=0;auto [e,ec]=std::from_chars(word.data(),word.data()+word.size(),octet);if(word.empty()||ec!=std::errc()||e!=word.data()+word.size()||octet>255)return false;p.address=(p.address<<8)|octet;if(i<3)host.remove_prefix(dot+1);}if(!p.valid())return false;out=p;return true;}
Udp::~Udp(){close();}
void Udp::close(){if(is_open())close_socket(Native(socket_));socket_=~std::uintptr_t(0);port_=0;}
void Udp::open(u16 port,bool broadcast,bool reuse,u32 bind_address){close();startup();Native s=::socket(AF_INET,SOCK_DGRAM,IPPROTO_UDP);if(s==invalid)throw std::runtime_error("Cannot create a UDP socket");socket_=std::uintptr_t(s);
 try{int buffer=65536;setsockopt(s,SOL_SOCKET,SO_RCVBUF,(const char*)&buffer,sizeof(buffer));if(broadcast){int yes=1;if(setsockopt(s,SOL_SOCKET,SO_BROADCAST,(const char*)&yes,sizeof(yes)))throw std::runtime_error("LAN discovery is unavailable");}if(reuse){int yes=1;setsockopt(s,SOL_SOCKET,SO_REUSEADDR,(const char*)&yes,sizeof(yes));}
#ifdef _WIN32
  unsigned long yes=1;if(ioctlsocket(s,FIONBIO,&yes))throw std::runtime_error("Cannot configure UDP polling");
#else
  int flags=fcntl(s,F_GETFL,0);if(flags<0||fcntl(s,F_SETFL,flags|O_NONBLOCK)<0)throw std::runtime_error("Cannot configure UDP polling");
#endif
  auto addr=address({bind_address,port});if(bind(s,(sockaddr*)&addr,sizeof(addr)))throw std::runtime_error("UDP port is busy or blocked");
#ifdef _WIN32
  int size=sizeof(addr);
#else
  socklen_t size=sizeof(addr);
#endif
  if(getsockname(s,(sockaddr*)&addr,&size))throw std::runtime_error("Cannot read the UDP port");port_=ntohs(addr.sin_port);
 }catch(...){close();throw;}
}
bool Udp::send(Endpoint to,std::span<const u8> data){if(!is_open()||to.relay||!to.port||data.empty()||data.size()>max_packet)return false;auto addr=address(to);auto n=sendto(Native(socket_),(const char*)data.data(),int(data.size()),0,(sockaddr*)&addr,sizeof(addr));return n==int(data.size());}
bool Udp::receive(Endpoint& from,Packet& data){return receive(from,data.bytes,data.size);}
bool Udp::receive(Endpoint& from,std::span<u8> buffer,std::size_t& size){size=0;if(!is_open())return false;sockaddr_in addr{};
#ifdef _WIN32
 int length=sizeof(addr);int n=recvfrom(Native(socket_),(char*)buffer.data(),int(buffer.size()),0,(sockaddr*)&addr,&length);if(n==SOCKET_ERROR){if(WSAGetLastError()==WSAEMSGSIZE){from={ntohl(addr.sin_addr.s_addr),ntohs(addr.sin_port)};return true;}return false;}
#else
 socklen_t length=sizeof(addr);auto n=recvfrom(Native(socket_),buffer.data(),buffer.size(),MSG_TRUNC,(sockaddr*)&addr,&length);if(n<0)return false;
#endif
 from={ntohl(addr.sin_addr.s_addr),ntohs(addr.sin_port)};if(addr.sin_family==AF_INET&&n>=0&&std::size_t(n)<=buffer.size())size=std::size_t(n);return true;
}
std::vector<Endpoint> local_endpoints(u16 port){startup();std::vector<Endpoint> result;auto add=[&](u32 ip){Endpoint p{ip,port};if(p.valid()&&(ip>>24)!=127&&result.size()<16&&std::find(result.begin(),result.end(),p)==result.end())result.push_back(p);};
#ifdef _WIN32
 ULONG size=16384;std::vector<u8> buffer(size);auto rc=GetAdaptersAddresses(AF_INET,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER,nullptr,(IP_ADAPTER_ADDRESSES*)buffer.data(),&size);if(rc==ERROR_BUFFER_OVERFLOW&&size<=65536){buffer.resize(size);rc=GetAdaptersAddresses(AF_INET,GAA_FLAG_SKIP_ANYCAST|GAA_FLAG_SKIP_MULTICAST|GAA_FLAG_SKIP_DNS_SERVER,nullptr,(IP_ADAPTER_ADDRESSES*)buffer.data(),&size);}if(rc==NO_ERROR)for(auto* a=(IP_ADAPTER_ADDRESSES*)buffer.data();a;a=a->Next)if(a->OperStatus==IfOperStatusUp)for(auto* u=a->FirstUnicastAddress;u;u=u->Next)if(u->Address.lpSockaddr&&u->Address.lpSockaddr->sa_family==AF_INET)add(ntohl(((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.s_addr));
#else
 ifaddrs* list=nullptr;if(!getifaddrs(&list)){for(auto* i=list;i;i=i->ifa_next)if(i->ifa_addr&&i->ifa_addr->sa_family==AF_INET)add(ntohl(((sockaddr_in*)i->ifa_addr)->sin_addr.s_addr));freeifaddrs(list);}
#endif
 if(result.empty())result.push_back({0x7f000001,port});return result;
}
}
