#include "lobby_route.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cstring>
#include <fstream>
#include <random>
#include <sstream>
#include <sodium.h>
#include <utility>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <windows.h>
#include <winhttp.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#endif

namespace lobby_route {
using namespace rhk::net;
using namespace std::chrono_literals;

bool public_ipv4(Endpoint p){
 const auto a=p.address>>24,b=(p.address>>16)&255,c=(p.address>>8)&255;
 return p.valid()&&!p.relay&&!p.lan()&&
        !(a==100&&b>=64&&b<=127)&&
        !(a==192&&b==0&&(c==0||c==2))&&
        !(a==198&&(b==18||b==19||(b==51&&c==100)))&&
        !(a==203&&b==0&&c==113);
}

namespace {
constexpr auto lease_seconds=180u;
struct Gateway {u32 router=0,local=0;};
struct Lease {Endpoint endpoint;unsigned seconds;};

void put16(std::span<u8> data,unsigned at,unsigned value){data[at]=u8(value>>8);data[at+1]=u8(value);}
void put32(std::span<u8> data,unsigned at,u32 value){put16(data,at,value>>16);put16(data,at+2,value&65535);}
unsigned get16(std::span<const u8> data,unsigned at){return unsigned(data[at])<<8|data[at+1];}
u32 get32(std::span<const u8> data,unsigned at){return u32(get16(data,at))<<16|get16(data,at+2);}

Gateway gateway(){
 Gateway result;
#ifdef _WIN32
 MIB_IPFORWARDROW route{};
 // Query the routing table. This sends no traffic to the lookup address.
 if(GetBestRoute(htonl(0x08080808),0,&route)!=NO_ERROR)return result;
 result.router=ntohl(route.dwForwardNextHop);
 ULONG size=0;
 if(GetIpAddrTable(nullptr,&size,FALSE)!=ERROR_INSUFFICIENT_BUFFER||size>65536)return result;
 std::vector<u8> buffer(size);auto* table=reinterpret_cast<MIB_IPADDRTABLE*>(buffer.data());
 if(GetIpAddrTable(table,&size,FALSE)!=NO_ERROR)return result;
 for(DWORD i=0;i<table->dwNumEntries;++i){
  const auto& row=table->table[i];
  if(row.dwIndex!=route.dwForwardIfIndex)continue;
  const auto addr=ntohl(row.dwAddr),mask=ntohl(row.dwMask);
  if(!result.local)result.local=addr;
  if(result.router&&(addr&mask)==(result.router&mask)){result.local=addr;break;}
 }
#else
 std::string iface;
 std::ifstream routes("/proc/net/route");std::string row;
 while(std::getline(routes,row)){
  std::istringstream columns(row);std::string device;u32 dest,hop;unsigned flags;
  if(columns>>device>>std::hex>>dest>>hop>>flags;columns&&!dest&&(flags&1)){
   iface=device;result.router=ntohl(hop);break;
  }
 }
 ifaddrs* list=nullptr;if(getifaddrs(&list)!=0)return result;
 for(auto* item=list;item;item=item->ifa_next){
  if(!item->ifa_addr||item->ifa_addr->sa_family!=AF_INET||iface!=item->ifa_name)continue;
  result.local=ntohl(reinterpret_cast<sockaddr_in*>(item->ifa_addr)->sin_addr.s_addr);break;
 }
 freeifaddrs(list);
#endif
 return result;
}

template<class Parse>
auto exchange(Udp& udp,Endpoint router,std::span<const u8> request,std::stop_token stop,Parse parse){
 using Response=decltype(parse(request));
 for(const auto timeout:{180ms,360ms}){
  if(stop.stop_requested()||!udp.send(router,request))return Response{};
  const auto deadline=std::chrono::steady_clock::now()+timeout;
  do{
   Endpoint source;Packet packet;
   for(unsigned count=0;count<16&&udp.receive(source,packet);++count){
    if(source==router){if(auto response=parse(packet.view()))return response;}
   }
   std::this_thread::sleep_for(10ms);
  }while(!stop.stop_requested()&&std::chrono::steady_clock::now()<deadline);
 }
 return Response{};
}

struct NatMapping {
 Udp control;
 Gateway route;
 std::array<u8,12> nonce{};
 explicit NatMapping(Gateway gateway):route(gateway){
  std::random_device random;
  for(auto& value:nonce)value=u8(random());
  control.open(0,false,false,route.local);
 }
 std::optional<Lease> pcp(u16 port,u16 external,std::stop_token stop){
  std::array<u8,60> request{};
  request[0]=2;request[1]=1;put32(request,4,lease_seconds);
  request[18]=request[19]=255;put32(request,20,route.local);
  std::copy(nonce.begin(),nonce.end(),request.begin()+24);
  request[36]=17;put16(request,40,port);put16(request,42,external);
  return exchange(control,{route.router,5351},request,stop,[&](std::span<const u8> reply)->std::optional<Lease>{
   constexpr std::array<u8,12> v4_mapped={0,0,0,0,0,0,0,0,0,0,255,255};
   if(reply.size()<60||reply[0]!=2||reply[1]!=0x81||reply[3]!=0||reply[36]!=17||
      !std::equal(nonce.begin(),nonce.end(),reply.begin()+24)||get16(reply,40)!=port||
      !std::equal(v4_mapped.begin(),v4_mapped.end(),reply.begin()+44))return {};
   Endpoint p{get32(reply,56),u16(get16(reply,42))};
   const auto ttl=get32(reply,4);
   if(!public_ipv4(p)||!ttl||p.port<1024)return {};
   return Lease{p,ttl};
  });
 }
 std::optional<Lease> pmp(u16 port,u16 external,std::stop_token stop){
  const std::array<u8,2> locate{};
  const auto ip=exchange(control,{route.router,5351},locate,stop,[](std::span<const u8> reply)->std::optional<u32>{
   if(reply.size()!=12||reply[0]!=0||reply[1]!=128||get16(reply,2)!=0)return {};
   return get32(reply,8);
  });
  if(!ip||!public_ipv4({*ip,port}))return {};
  std::array<u8,12> request{};
  request[1]=1;put16(request,4,port);put16(request,6,external);put32(request,8,lease_seconds);
  return exchange(control,{route.router,5351},request,stop,[&](std::span<const u8> reply)->std::optional<Lease>{
   if(reply.size()!=16||reply[0]!=0||reply[1]!=129||get16(reply,2)!=0||get16(reply,8)!=port)return {};
   const auto mapped=get16(reply,10),ttl=get32(reply,12);
   if(mapped<1024||!ttl)return {};
   return Lease{Endpoint{*ip,u16(mapped)},ttl};
  });
 }
};
struct RouterUrl {u16 port=80;std::string path;};
std::optional<RouterUrl> router_url(std::string_view url,u32 router){
 const auto host=Endpoint{router,80}.text();
 const auto origin="http://"+host.substr(0,host.rfind(':'));
 if(!url.starts_with(origin)||url.size()>512)return {};
 url.remove_prefix(origin.size());
 RouterUrl result;
 if(url.starts_with(':')){
  url.remove_prefix(1);const auto end=url.find('/');if(end==url.npos)return {};
  const auto port=url.substr(0,end);
  unsigned value=0;const auto parsed=std::from_chars(port.data(),port.data()+port.size(),value);
  if(parsed.ec!=std::errc()||parsed.ptr!=port.data()+port.size()||value<1||value>65535)return {};
  result.port=u16(value);url.remove_prefix(end);
 }
 if(!url.starts_with('/')||url.starts_with("//")||url.find_first_not_of(
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789/._-+?=;&%")!=url.npos)return {};
 result.path=url;return result;
}
#ifdef _WIN32
struct HttpHandle {
 HINTERNET value=nullptr;
 ~HttpHandle(){if(value)WinHttpCloseHandle(value);}
 HttpHandle(const HttpHandle&)=delete;
 explicit HttpHandle(HINTERNET v):value(v){}
};
std::wstring wide(std::string_view s){return {s.begin(),s.end()};}
std::optional<std::string> router_http(u32 router,const RouterUrl& url,std::string_view action,
                                      std::string_view service,std::string_view args){
 const auto addr=Endpoint{router,80}.text();
 const auto host=wide(addr.substr(0,addr.rfind(':')));
 HttpHandle session(WinHttpOpen(L"CruisnExotica/1",WINHTTP_ACCESS_TYPE_NO_PROXY,nullptr,nullptr,0));
 if(!session.value||!WinHttpSetTimeouts(session.value,600,600,650,650))return {};
 HttpHandle connection(WinHttpConnect(session.value,host.c_str(),url.port,0));
 if(!connection.value)return {};
 const auto path=wide(url.path);
 HttpHandle request(WinHttpOpenRequest(connection.value,action.empty()?L"GET":L"POST",path.c_str(),nullptr,nullptr,nullptr,0));
 if(!request.value)return {};
 DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
 if(!WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects)))return {};
 std::wstring headers;std::string body;
 if(!action.empty()){
  headers=wide("Content-Type: text/xml; charset=\"utf-8\"\r\nSOAPAction: \""+std::string(service)+"#"+std::string(action)+"\"\r\n");
  body="<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\"><s:Body><u:"+std::string(action)+" xmlns:u=\""+
       std::string(service)+"\">"+std::string(args)+"</u:"+std::string(action)+"></s:Body></s:Envelope>";
 }
 const auto deadline=std::chrono::steady_clock::now()+1700ms;
 if(!WinHttpSendRequest(request.value,headers.c_str(),DWORD(headers.size()),body.empty()?nullptr:body.data(),
                        DWORD(body.size()),DWORD(body.size()),0)||!WinHttpReceiveResponse(request.value,nullptr))return {};
 DWORD status=0,n=sizeof(status);
 if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&n,nullptr)||status!=200)return {};
 std::string result;std::array<char,2048> chunk{};
 while(result.size()<32768&&std::chrono::steady_clock::now()<deadline){
  DWORD read=0;if(!WinHttpReadData(request.value,chunk.data(),DWORD(chunk.size()),&read))return {};
  if(!read)return result;
  result.append(chunk.data(),read);
 }
 return {};
}
std::string_view element(std::string_view xml,std::string_view name){
 const auto tag="<"+std::string(name)+">",close="</"+std::string(name)+">";
 const auto first=xml.find(tag);if(first==xml.npos)return {};
 xml.remove_prefix(first+tag.size());const auto last=xml.find(close);
 return last==xml.npos?std::string_view{}:xml.substr(0,last);
}
struct Igd {RouterUrl control;std::string service;};
std::optional<Igd> find_igd(NatMapping& nat,std::stop_token stop){
 constexpr std::string_view request="M-SEARCH * HTTP/1.1\r\nHOST: 239.255.255.250:1900\r\n"
     "MAN: \"ssdp:discover\"\r\nMX: 1\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:1\r\n\r\n";
 if(!nat.control.send({0xeffffffa,1900},{reinterpret_cast<const u8*>(request.data()),request.size()}))return {};
 const auto deadline=std::chrono::steady_clock::now()+1300ms;
 while(!stop.stop_requested()&&std::chrono::steady_clock::now()<deadline){
  Endpoint source;std::array<u8,2048> response_bytes{};std::size_t size=0;
  if(!nat.control.receive(source,response_bytes,size)){std::this_thread::sleep_for(10ms);continue;}
  if(source.address!=nat.route.router)continue;
  std::istringstream response(std::string(reinterpret_cast<const char*>(response_bytes.data()),size));std::string line;
  while(std::getline(response,line)){
   if(line.size()<10)continue;
   auto header=line.substr(0,9);for(auto& c:header)if(c>='A'&&c<='Z')c+=32;
   if(header!="location:")continue;
   const auto from=line.find_first_not_of(" \t",9),to=line.find_last_not_of(" \t\r");
   if(from==std::string::npos||to<from)break;
   const auto url=router_url(std::string_view(line).substr(from,to-from+1),nat.route.router);
   if(!url)break;
   auto xml=router_http(nat.route.router,*url,{},{},{});if(!xml)return {};
   std::string_view remaining=*xml;
   while(remaining.find("<service>")!=remaining.npos){
    const auto begin=remaining.find("<service>")+9,end=remaining.find("</service>",begin);
    if(end==remaining.npos)break;
    const auto entry=remaining.substr(begin,end-begin);
    const auto type=element(entry,"serviceType");
    const auto control=element(entry,"controlURL");
    remaining.remove_prefix(end+10);
    if(type!="urn:schemas-upnp-org:service:WANIPConnection:1"&&
       type!="urn:schemas-upnp-org:service:WANIPConnection:2"&&
       type!="urn:schemas-upnp-org:service:WANPPPConnection:1")continue;
    const auto host=Endpoint{nat.route.router,url->port}.text();
    const auto base=url->path.substr(0,url->path.rfind('/')+1);
    const auto full=control.starts_with("http://")?std::string(control):
      "http://"+host+(control.starts_with('/')?std::string(control):base+std::string(control));
    if(auto candidate=router_url(full,nat.route.router))return Igd{*candidate,std::string(type)};
   }
   return {};
  }
 }
 return {};
}
std::optional<Lease> upnp(const Igd& igd,Gateway gateway,u16 port,u16 external){
 const auto ip=router_http(gateway.router,igd.control,"GetExternalIPAddress",igd.service,{});
 Endpoint endpoint;
 if(!ip||!parse_endpoint(std::string(element(*ip,"NewExternalIPAddress"))+":"+std::to_string(external),endpoint)||
    !public_ipv4(endpoint))return {};
 auto local=Endpoint{gateway.local,port}.text();local.resize(local.rfind(':'));
 const auto args="<NewRemoteHost></NewRemoteHost><NewExternalPort>"+std::to_string(external)+
   "</NewExternalPort><NewProtocol>UDP</NewProtocol><NewInternalPort>"+std::to_string(port)+
   "</NewInternalPort><NewInternalClient>"+local+"</NewInternalClient><NewEnabled>1</NewEnabled>"
   "<NewPortMappingDescription>Cruisn Exotica lobby</NewPortMappingDescription><NewLeaseDuration>"+
   std::to_string(lease_seconds)+"</NewLeaseDuration>";
 if(!router_http(gateway.router,igd.control,"AddPortMapping",igd.service,args))return {};
 return Lease{endpoint,lease_seconds};
}
#endif
}

Probe::~Probe(){
 stop();
 if(worker.joinable()){worker.request_stop();worker.join();}
}
void Probe::stop(){
 std::lock_guard lock(mutex);
 cancel.request_stop();pending_port.reset();latest={};
}
Snapshot Probe::snapshot()const{std::lock_guard lock(mutex);return latest;}
void Probe::start(u16 port){
 std::lock_guard lock(mutex);
 cancel.request_stop();cancel=std::stop_source{};pending_port=port;latest={{},{},true};
 if(!worker.joinable())worker=std::jthread([this](std::stop_token shutdown){
  for(;;){
   std::unique_lock lock(mutex);
   if(!work_ready.wait(lock,shutdown,[this]{return pending_port.has_value();}))return;
   const auto port=*pending_port;pending_port.reset();
   const auto stop=cancel.get_token();
   lock.unlock();
   run(port,stop);
  }
 });
 work_ready.notify_one();
}
void Probe::run(u16 port,std::stop_token stop){
  auto publish=[&](Snapshot value){std::lock_guard lock(mutex);if(!stop.stop_requested())latest=value;};
  Gateway route;
  try{
   route=gateway();
   const Endpoint local{route.local,port};
   if(public_ipv4(local)){publish({local,local,false});return;}
   if(!route.router||!route.local){publish({{},local,false});return;}
   NatMapping nat(route);
   auto lease=nat.pcp(port,port,stop);
   unsigned protocol=1;
   if(!lease&&!stop.stop_requested()){protocol=2;lease=nat.pmp(port,port,stop);}
#ifdef _WIN32
   std::optional<Igd> igd;if(!lease&&!stop.stop_requested()){
    igd=find_igd(nat,stop);if(igd&&!stop.stop_requested()){protocol=3;lease=upnp(*igd,route,port,port);}
   }
#endif
   // A lease is renewed only while the lobby remains open.
   while(lease&&!stop.stop_requested()){
    publish({lease->endpoint,local,false});
    const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(std::max(1u,lease->seconds/2));
    while(!stop.stop_requested()&&std::chrono::steady_clock::now()<deadline)std::this_thread::sleep_for(50ms);
    if(stop.stop_requested())return;
    const auto external=lease->endpoint.port;
#ifdef _WIN32
    if(protocol==3){lease=upnp(*igd,route,port,external);continue;}
#endif
    lease=protocol==1?nat.pcp(port,external,stop):nat.pmp(port,external,stop);
   }
  }catch(const std::exception&){}
  publish({{},Endpoint{route.local,port},false});
}
namespace {
constexpr u32 stun_cookie=0x2112a442;
constexpr u64 stun_keepalive=15000,stun_timeout=2500,stun_lifetime=38000;

std::vector<Endpoint> stun_servers(){
 std::vector<Endpoint> endpoints;
#ifdef _WIN32
 addrinfo hints{};hints.ai_family=AF_INET;hints.ai_socktype=SOCK_DGRAM;hints.ai_protocol=IPPROTO_UDP;
 for(const auto& [name,port]:{std::pair{"stun.cloudflare.com","3478"},std::pair{"stun.l.google.com","19302"}}){
  addrinfo* result=nullptr;
  if(getaddrinfo(name,port,&hints,&result))continue;
  for(auto* row=result;row&&endpoints.size()<6;row=row->ai_next){
   if(row->ai_family!=AF_INET||row->ai_addrlen<sizeof(sockaddr_in))continue;
   const auto& address=*reinterpret_cast<const sockaddr_in*>(row->ai_addr);
   const Endpoint candidate{ntohl(address.sin_addr.s_addr),ntohs(address.sin_port)};
   if(public_ipv4(candidate)&&std::find(endpoints.begin(),endpoints.end(),candidate)==endpoints.end())
    endpoints.push_back(candidate);
  }
  freeaddrinfo(result);
 }
#endif
 return endpoints;
}

std::optional<Endpoint> stun_address(std::span<const u8> response,std::span<const u8> request){
 if(response.size()<20||get16(response,0)!=0x0101||get32(response,4)!=stun_cookie||
    get16(response,2)!=response.size()-20||response.size()%4||
    !std::equal(request.begin()+8,request.end(),response.begin()+8))return {};
 std::optional<Endpoint> mapped;
 for(std::size_t at=20;at<response.size();){
  if(response.size()-at<4)return {};
  const unsigned type=get16(response,at),length=get16(response,at+2);
  const std::size_t padded=(length+3u)&~3u;
  at+=4;
  if(padded>response.size()-at)return {};
  if(type==0x0020&&length==8&&response[at]==0&&response[at+1]==1){
   if(mapped)return {};
   mapped=Endpoint{get32(response,at+4)^stun_cookie,u16(get16(response,at+2)^(stun_cookie>>16))};
  }
  at+=padded;
 }
 return mapped;
}
}

Stun::Stun(std::vector<Endpoint> endpoints):servers(std::move(endpoints)),lookup_started(!servers.empty()){}
void Stun::start(){
 stop();active=true;
 if(lookup_started)return;
 lookup_started=true;
 resolver=std::jthread([this]{
  auto candidates=stun_servers();
  std::lock_guard lock(mutex);servers=std::move(candidates);
 });
}
void Stun::stop(){active=waiting=false;next=expires=0;server_index=0;mapped={};server={};}
void Stun::tick(Udp& socket,u64 now){
 if(!active||now<next||!socket.is_open())return;
 {
  std::lock_guard lock(mutex);
  if(servers.empty())return;
  if(waiting)server_index=(server_index+1)%servers.size();
  server=servers[server_index];
 }
 put16(request,0,0x0001);put32(request,4,stun_cookie);
 randombytes_buf(request.data()+8,12);
 waiting=socket.send(server,request);
 next=now+stun_timeout;
}
bool Stun::receive(Endpoint source,const Packet& packet,u64 now){
 if(!active||source!=server||packet.size<20||get32(packet.view(),4)!=stun_cookie)return false;
 if(waiting&&now<=next){
  const auto endpoint=stun_address(packet.view(),request);
  if(endpoint&&public_ipv4(*endpoint)&&endpoint->port>=1024){
   mapped=*endpoint;expires=now+stun_lifetime;next=now+stun_keepalive;waiting=false;
  }
 }
 return true;
}

}
