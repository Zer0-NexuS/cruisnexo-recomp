#include "lobby_browser.hpp"
#include "lobby_route.hpp"
#include "recomp_hostkit/json.hpp"
#include "recomp_hostkit/service.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <map>
#include <mutex>
#include <sodium.h>
#include <stdexcept>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winhttp.h>
#endif

namespace lobby_browser {
namespace {
constexpr u16 discovery_port=29871;
constexpr u64 public_ttl=165,lan_ttl=8;
constexpr u64 publish_ms=120000,search_ms=10000,lan_search_ms=2500;
constexpr u64 rendezvous_poll_ms=5500,rendezvous_retry_ms=6500,rendezvous_ttl=24;
constexpr unsigned max_rendezvous=8;
constexpr std::size_t introduction_size=header_size+32+8+6+crypto_auth_BYTES;
constexpr std::size_t body_limit=96*1024,room_limit=96;
constexpr auto topic="cruisn-exotica-pc-lobby-directory-a0fbd9e5136147eb";
constexpr std::size_t fixed_listing_size=header_size+120+crypto_sign_BYTES;

u64 unix_time(){
 return u64(std::chrono::duration_cast<std::chrono::seconds>(
  std::chrono::system_clock::now().time_since_epoch()).count());
}

Packet listing(const Key& build,const Room& room,const Identity& identity,u64 challenge=0){
 Packet packet;
 write_header(packet,PacketKind::Advertisement,room.room,room.sequence);
 Writer writer(packet,header_size);
 writer.bytes(build);
 writer.bytes(identity.key());
 writer.bytes(room.admission);
 writer.u64v(room.expires);
 writer.u64v(challenge);
 writer.u32v(room.address.address);
 writer.u16v(room.address.port);
 writer.u8v(u8(room.players));
 writer.u8v(u8(room.name.size()));
 writer.bytes({reinterpret_cast<const u8*>(room.name.data()),room.name.size()});
 if(!writer.valid())throw std::runtime_error("Lobby listing is too long");
 return identity.sign(std::move(packet));
}

std::optional<Room> parse_listing(const Packet& packet,const Key& build,u64 current,
                                  Endpoint source={},u64 challenge=0){
 Header header;
 if(packet.size<fixed_listing_size+1||packet.size>fixed_listing_size+24||
    !read_header(packet.view(),header)||header.kind!=PacketKind::Advertisement||!header.sequence)return {};
 Reader reader(packet.view().subspan(header_size,packet.size-header_size-crypto_sign_BYTES));
 Room result;result.room=header.id;result.sequence=header.sequence;
 Key version;
 if(!reader.bytes(version)||version!=build||!reader.bytes(result.owner)||!reader.bytes(result.admission))return {};
 result.expires=reader.u64v();
 const auto nonce=reader.u64v();
 result.address.address=reader.u32v();
 result.address.port=reader.u16v();
 result.players=reader.u8v();
 const auto length=reader.u8v();
 if(!length||length>24||result.players>4||result.address.port<1024||nonce!=challenge||
    result.room==SessionId{}||result.admission==Key{})return {};
 result.name.resize(length);
 if(!reader.bytes({reinterpret_cast<u8*>(result.name.data()),length})||
    !reader.done()||!valid_room_name(result.name)||!Identity::verify(packet,result.owner))return {};
 if(challenge){
  if(result.address.address||!source.lan()||!result.players||result.players==4)return {};
  result.local=true;
  result.address.address=source.address;
  result.expires=current+lan_ttl;
 }else if(result.expires<=current||result.expires-current>public_ttl+30||!lobby_route::public_ipv4(result.address))return {};
 return result;
}

Packet introduction(const Key& build,const Room& room,Endpoint candidate,u64 nonce,u64 time){
 Packet packet;
 write_header(packet,PacketKind::Discover,room.room,nonce);
 Writer writer(packet,header_size);
 writer.bytes(build);writer.u64v(time+rendezvous_ttl);
 writer.u32v(candidate.address);writer.u16v(candidate.port);
 std::array<u8,crypto_auth_BYTES> tag{};
 crypto_auth(tag.data(),packet.bytes.data(),packet.size,room.admission.data());
 writer.bytes(tag);
 return packet;
}

struct Introduction {Endpoint candidate;u64 nonce=0,expires=0,next_send=0;unsigned sent=0;};
std::optional<Introduction> parse_introduction(const Packet& packet,const Key& build,const Room& room,u64 time){
 Header header;
 if(packet.size!=introduction_size||!read_header(packet.view(),header)||
    header.kind!=PacketKind::Discover||header.id!=room.room||!header.sequence)return {};
 Reader reader(packet.view().subspan(header_size,packet.size-header_size-crypto_auth_BYTES));
 Key version;
 if(!reader.bytes(version)||version!=build)return {};
 const u64 expires=reader.u64v();
 const Endpoint address{reader.u32v(),reader.u16v()};
 if(!reader.done()||expires<=time||expires-time>rendezvous_ttl+5||
    address.port<1024||!lobby_route::public_ipv4(address)||
    crypto_auth_verify(packet.bytes.data()+packet.size-crypto_auth_BYTES,packet.bytes.data(),
                       packet.size-crypto_auth_BYTES,room.admission.data())!=0)return {};
 return Introduction{address,header.sequence,expires};
}

std::string encode(const Packet& packet){
 std::string result(sodium_base64_encoded_len(packet.size,sodium_base64_VARIANT_URLSAFE_NO_PADDING),'\0');
 sodium_bin2base64(result.data(),result.size(),packet.bytes.data(),packet.size,sodium_base64_VARIANT_URLSAFE_NO_PADDING);
 result.pop_back();
 return result;
}

std::optional<Packet> decode(std::string_view message){
 Packet packet;
 if(message.empty()||message.size()>512||
    sodium_base642bin(packet.bytes.data(),packet.bytes.size(),message.data(),message.size(),
                       nullptr,&packet.size,nullptr,sodium_base64_VARIANT_URLSAFE_NO_PADDING)!=0)return {};
 return packet;
}

#if defined(_WIN32) && !defined(CRUISN_NETWORK_AUDIT)
struct Handle {
 HINTERNET value;
 explicit Handle(HINTERNET handle):value(handle){if(!value)throw std::runtime_error("Lobby directory is unavailable");}
 ~Handle(){WinHttpCloseHandle(value);}
 Handle(const Handle&)=delete;
};

std::string internet_exchange(std::optional<std::string_view> message){
 const std::string path=std::string("/")+topic+(message?"":"/json?poll=1&since=180s");
 const std::wstring wide_path(path.begin(),path.end());
 Handle session(WinHttpOpen(L"CruisnExoticaLobby/1",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,nullptr,nullptr,0));
 if(!WinHttpSetTimeouts(session.value,2500,2500,2500,2500))throw std::runtime_error("Lobby directory is unavailable");
 Handle connection(WinHttpConnect(session.value,L"ntfy.sh",443,0));
 Handle request(WinHttpOpenRequest(connection.value,message?L"POST":L"GET",wide_path.c_str(),
                                    nullptr,nullptr,nullptr,WINHTTP_FLAG_SECURE));
 DWORD redirects=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
 if(!WinHttpSetOption(request.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirects,sizeof(redirects)))
  throw std::runtime_error("Lobby directory is unavailable");
 constexpr auto headers=L"Content-Type: text/plain; charset=utf-8\r\nX-Firebase: no\r\nCache-Control: no-cache\r\n";
 const DWORD length=message?DWORD(message->size()):0;
 const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(7);
 if(!WinHttpSendRequest(request.value,message?headers:L"Cache-Control: no-cache\r\n",DWORD(-1),
                        message?const_cast<char*>(message->data()):nullptr,length,length,0)||
    !WinHttpReceiveResponse(request.value,nullptr))throw std::runtime_error("Lobby directory is unavailable");
 DWORD status=0,size=sizeof(status);
 if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,nullptr,&status,&size,nullptr)||
    status<200||status>=300)throw std::runtime_error(status==429?"Lobby directory is busy":"Lobby directory is unavailable");
 if(message)return {};
 std::string result;
 while(std::chrono::steady_clock::now()<deadline){
  std::array<char,4096> buffer{};
  DWORD received=0;
  if(!WinHttpReadData(request.value,buffer.data(),DWORD(buffer.size()),&received)||
     result.size()+received>body_limit)throw std::runtime_error("Lobby directory is unavailable");
  if(!received)return result;
  result.append(buffer.data(),received);
 }
 throw std::runtime_error("Lobby directory is unavailable");
}
#else
std::string internet_exchange(std::optional<std::string_view>){throw std::runtime_error("Internet listing unavailable in this test environment");}
#endif

class Transport {
 Exchange exchange;
 struct Job {std::string data;Key owner;u64 sequence;};
 mutable std::mutex mutex;
 std::condition_variable_any wake;
 std::deque<Job> outgoing;
 bool requested=false;
 std::jthread worker;
public:
 struct Snapshot {
  u64 read=0,write=0;
  Key owner{};
  u64 sequence=0;
  std::string response,error_read,error_write;
 };
private:
 Snapshot latest;
 void start(){
  if(worker.joinable())return;
  worker=std::jthread([this](std::stop_token stop){
   while(!stop.stop_requested()){
    std::optional<Job> send;
    {
     std::unique_lock lock(mutex);
     if(!wake.wait(lock,stop,[this]{return requested||!outgoing.empty();})||stop.stop_requested())return;
     if(!outgoing.empty()){send=std::move(outgoing.front());outgoing.pop_front();}
     else requested=false;
    }
    std::string response,error;
    try{
     response=exchange(send?std::optional<std::string_view>(send->data):std::nullopt);
     if(response.size()>body_limit)throw std::runtime_error("Lobby directory response exceeded its limit");
    }catch(const std::exception& e){error=e.what();}
    std::lock_guard lock(mutex);
    if(send){++latest.write;latest.owner=send->owner;latest.sequence=send->sequence;latest.error_write=std::move(error);}
    else{++latest.read;latest.response=std::move(response);latest.error_read=std::move(error);}
   }
  });
 }
public:
 explicit Transport(Exchange transport):exchange(transport?std::move(transport):internet_exchange){}
 ~Transport(){if(worker.joinable()){worker.request_stop();wake.notify_all();worker.join();}}
 void read(){
  std::lock_guard lock(mutex);requested=true;start();wake.notify_one();
 }
 void write(std::string data,Key owner,u64 sequence){
  std::lock_guard lock(mutex);
  auto old=std::find_if(outgoing.begin(),outgoing.end(),[&](const Job& job){return job.owner==owner;});
  if(old!=outgoing.end())*old={std::move(data),owner,sequence};
  else if(outgoing.size()<8)outgoing.push_back({std::move(data),owner,sequence});
  start();wake.notify_one();
 }
 Snapshot snapshot(u64 revision)const{
  std::lock_guard lock(mutex);
  Snapshot r{latest.read,latest.write,latest.owner,latest.sequence,{},{},latest.error_write};
  if(r.read!=revision){r.response=latest.response;r.error_read=latest.error_read;}
  return r;
 }
};

Packet query(const Key& build,u64 challenge){
 Packet packet;
 write_header(packet,PacketKind::Discover,{},challenge);
 Writer writer(packet,header_size);
 writer.bytes(build);
 constexpr std::array<u8,256> padding{};
 writer.bytes(padding);
 return packet;
}
}

Identity::Identity(){
 if(sodium_init()<0||crypto_sign_keypair(public_key.data(),signing_key.data())!=0)
  throw std::runtime_error("Cannot create a lobby identity");
}
Identity::~Identity(){sodium_memzero(signing_key.data(),signing_key.size());}
Packet Identity::sign(Packet packet)const{
 if(packet.size+crypto_sign_BYTES>packet.bytes.size())throw std::runtime_error("Cannot sign a lobby packet");
 std::array<u8,crypto_sign_BYTES> signature{};
 crypto_sign_detached(signature.data(),nullptr,packet.bytes.data(),packet.size,signing_key.data());
 Writer writer(packet,packet.size);writer.bytes(signature);return packet;
}
bool Identity::verify(const Packet& packet,const Key& key){
 if(packet.size<crypto_sign_BYTES||packet.size>packet.bytes.size())return false;
 const auto len=packet.size-crypto_sign_BYTES;
 return crypto_sign_verify_detached(packet.bytes.data()+len,packet.bytes.data(),len,key.data())==0;
}

struct Browser::State {
 Key build;
 Transport service;
 Udp announce_socket,search_socket;
 const Identity* identity=nullptr;
 Room own;
 std::optional<Room> connecting;
 std::deque<Introduction> introductions;
 u64 introduction_nonce=0,previous_nonce=0,last_introduction=0,probe_window=0;
 unsigned probes_sent=0;
 bool join_request_written=false;
 std::map<std::string,Room> public_rooms,local_rooms;
 bool active=false,public_open=false,lan_failed=false;
 u64 now=0,last_query=0,last_poll=0,last_publish=0,last_read=0,last_write=0,challenge=0;
 u64 last_lan_second=0,published_sequence=0;
 unsigned lan_replies=0;
 Endpoint published_address;
 unsigned published_players=0;
 std::string read_error,write_error;
 explicit State(Key key,Exchange transport):build(key),service(std::move(transport)){}
 void record(std::map<std::string,Room>& table,Room room){
  const auto id=room_id(room);
  const auto old=table.find(id);
  if(old!=table.end()&&old->second.sequence>=room.sequence)return;
  if(identity&&room.owner==identity->key())return;
  if(old==table.end()&&table.size()>=room_limit)return;
  table[id]=std::move(room);
 }
 void expire(u64 time){
  for(auto* table:{&local_rooms,&public_rooms})
   std::erase_if(*table,[&](const auto& entry){return entry.second.expires<=time;});
 }
 void ingest(std::string_view json,u64 time){
  for(unsigned i=0;i<512&&!json.empty();++i){
   const auto cut=json.find('\n');auto line=json.substr(0,cut);
   json=cut==json.npos?std::string_view{}:json.substr(cut+1);
   if(line.empty()||line.size()>2048)continue;
   try{
    const auto message=rhk::parse_json(line,2048);
    if(message.at("event").text()!="message")continue;
    const auto packet=decode(message.at("message").text());
    if(!packet)continue;
    if(active)if(auto room=parse_listing(*packet,build,time))record(public_rooms,std::move(*room));
    if(!identity||!public_open)continue;
    auto incoming=parse_introduction(*packet,build,own,time);
    if(!incoming||introductions.size()>=max_rendezvous)continue;
    const auto known=std::find_if(introductions.begin(),introductions.end(),[&](const auto& request){
     return request.nonce==incoming->nonce||request.candidate==incoming->candidate;
    });
    if(known==introductions.end())introductions.push_back(*incoming);
    else if(incoming->expires>known->expires&&known->sent>=2&&now-known->next_send>=4500)
     *known=*incoming;
   }catch(const std::exception&){}
  }
 }
 void publish(Endpoint address,unsigned players,u64 time){
  auto ad=own;ad.address=address;ad.players=players;ad.expires=time+public_ttl;
  ad.sequence=++own.sequence;
  service.write(encode(listing(build,ad,*identity)),own.owner,ad.sequence);
  public_open=players>0;published_address=address;published_players=players;last_publish=now;
 }
 void announce_lan(unsigned players,u64 time){
  if(!announce_socket.is_open())return;
  if(time!=last_lan_second){last_lan_second=time;lan_replies=0;}
  for(unsigned i=0;i<32;++i){
   Endpoint source;Packet request;
   if(!announce_socket.receive(source,request))break;
   Header header;
   if(!source.lan()||source.port<1024||request.size!=header_size+build.size()+256||
      !read_header(request.view(),header)||header.kind!=PacketKind::Discover||!header.sequence||
      !std::equal(build.begin(),build.end(),request.bytes.begin()+header_size)||lan_replies>=24)continue;
   auto response=own;response.players=players;response.expires=time+lan_ttl;response.sequence=++own.sequence;
   auto wire=listing(build,response,*identity,header.sequence);
   if(wire.size<=request.size){announce_socket.send(source,wire.view());++lan_replies;}
  }
 }
};

Browser::Browser(Key build,Exchange transport):state(std::make_unique<State>(build,std::move(transport))){}
Browser::~Browser()=default;
void Browser::host(const Identity& owner,const SessionId& room,const Key& admission,std::string name,u16 port){
 close();
 auto& s=*state;s.identity=&owner;s.own.owner=owner.key();s.own.room=room;s.own.admission=admission;
 s.own.name=std::move(name);s.own.address.port=port;
 try{s.announce_socket.open(discovery_port);}catch(const std::exception&){s.lan_failed=true;}
}
void Browser::close(){
 auto& s=*state;
 if(s.identity&&s.public_open)s.publish(s.published_address,0,unix_time());
 stop_connecting();s.introductions.clear();
 s.announce_socket.close();s.identity=nullptr;s.public_open=false;s.own={};s.lan_failed=false;
 s.last_publish=0;s.published_sequence=0;s.write_error.clear();
}
void Browser::connect(Room room){
 auto& s=*state;stop_connecting();s.write_error.clear();s.connecting=std::move(room);
}
void Browser::stop_connecting(){
 auto& s=*state;s.connecting.reset();s.introduction_nonce=s.previous_nonce=s.last_introduction=0;s.join_request_written=false;
}
std::vector<std::pair<Endpoint,Packet>> Browser::rendezvous(Endpoint candidate){
 auto& s=*state;
 if(s.connecting&&lobby_route::public_ipv4(candidate)&&candidate.port>=1024&&
    (!s.last_introduction||s.now-s.last_introduction>=rendezvous_retry_ms)){
  s.previous_nonce=s.introduction_nonce;s.introduction_nonce=randombytes_random();
  s.introduction_nonce=(s.introduction_nonce<<32)|randombytes_random();
  if(!s.introduction_nonce)s.introduction_nonce=1;
  s.service.write(encode(introduction(s.build,*s.connecting,candidate,s.introduction_nonce,unix_time())),{},s.introduction_nonce);
  s.last_introduction=s.now;
 }
 if(!s.identity||!s.public_open)return {};
 std::vector<std::pair<Endpoint,Packet>> outgoing;
 const auto time=unix_time();
 std::erase_if(s.introductions,[time](const auto& request){return request.expires<=time;});
 if(!s.probe_window||s.now-s.probe_window>=rendezvous_poll_ms){
  s.probe_window=s.now;s.probes_sent=0;
 }
 for(auto& request:s.introductions){
  if(s.probes_sent>=max_rendezvous)break;
  if(request.sent>=2||s.now<request.next_send)continue;
  Packet packet;
  write_header(packet,PacketKind::Discover,s.own.room,request.nonce);
  packet=s.identity->sign(packet);
  outgoing.emplace_back(request.candidate,packet);
  ++request.sent;++s.probes_sent;
  request.next_send=s.now+500;
 }
 return outgoing;
}
std::optional<Endpoint> Browser::accept_rendezvous(Endpoint source,const Packet& packet)const{
 const auto& s=*state;Header header;
 if(!s.connecting||packet.size!=header_size+crypto_sign_BYTES||
    !lobby_route::public_ipv4(source)||source.port<1024||
    !read_header(packet.view(),header)||header.kind!=PacketKind::Discover||!header.sequence||
    header.id!=s.connecting->room||
    (header.sequence!=s.introduction_nonce&&header.sequence!=s.previous_nonce)||
    !Identity::verify(packet,s.connecting->owner))return {};
 return source;
}
void Browser::browsing(bool active){
 auto& s=*state;if(s.active==active)return;s.active=active;
 if(!active){s.search_socket.close();s.local_rooms.clear();return;}
 s.last_query=0;
 try{s.search_socket.open(0,true);}catch(const std::exception&){}
}
void Browser::refresh(){state->last_query=0;}
void Browser::tick(u64 now_ms,Endpoint public_address,unsigned players,bool joinable){
 auto& s=*state;s.now=now_ms;
 if(!s.identity&&!s.active&&!s.connecting)return;
 const auto time=unix_time();
 const auto reply=s.service.snapshot(s.last_read);
 if(reply.read!=s.last_read){
  s.last_read=reply.read;s.read_error=reply.error_read;
  if(reply.error_read.empty())s.ingest(reply.response,time);
 }
 if(reply.write!=s.last_write){
  s.last_write=reply.write;
  if(s.identity&&s.own.owner==reply.owner){
   s.write_error=reply.error_write;
   if(s.write_error.empty())s.published_sequence=reply.sequence;
  }else if(s.connecting&&reply.owner==Key{}&&reply.sequence==s.introduction_nonce){
   s.write_error=reply.error_write;s.join_request_written=s.write_error.empty();
  }
 }
 s.expire(time);
 if(s.identity){
  const bool open=joinable&&players>0&&players<4;
  if(open)s.announce_lan(players,time);
  const bool reachable=open&&lobby_route::public_ipv4(public_address);
  const bool changed=s.published_players!=players||s.published_address!=public_address||!s.public_open;
  if(reachable&&(!s.last_publish||now_ms-s.last_publish>=publish_ms||
      (changed&&s.write_error.empty()&&now_ms-s.last_publish>=10000))){
   s.publish(public_address,players,time);
  }else if(!reachable&&s.public_open)s.publish(s.published_address,0,time);
 }
 if(s.active||s.public_open){
  const auto interval=!s.read_error.empty()?60000:s.public_open?rendezvous_poll_ms:search_ms;
  if(!s.last_poll||now_ms-s.last_poll>=interval){
   s.service.read();s.last_poll=now_ms;
  }
 }
 if(!s.active)return;
 if(!s.last_query||now_ms-s.last_query>=lan_search_ms){
  s.challenge=randombytes_random();
  if(!s.challenge)s.challenge=1;
  const auto packet=query(s.build,s.challenge);
  s.search_socket.send({0xffffffffu,discovery_port},packet.view());
  s.search_socket.send({0x7f000001,discovery_port},packet.view());
  s.last_query=now_ms;
 }
 for(unsigned i=0;i<48;++i){
  Endpoint source;Packet p;if(!s.search_socket.receive(source,p))break;
  if(auto room=parse_listing(p,s.build,time,source,s.challenge))s.record(s.local_rooms,std::move(*room));
 }
}
std::string room_id(const Room& room){return hex(room.owner).substr(0,32);}
std::vector<Room> Browser::rooms()const{
 const auto& s=*state;std::vector<Room> found;const auto time=unix_time();
 for(const auto& [id,room]:s.local_rooms)if(room.players&&room.players<4&&room.expires>time)found.push_back(room);
 for(const auto& [id,room]:s.public_rooms)if(room.players&&room.players<4&&room.expires>time&&!s.local_rooms.contains(id))found.push_back(room);
 return found;
}
std::optional<Room> Browser::find(std::string_view id)const{
 const auto found=rooms();
 const auto it=std::find_if(found.begin(),found.end(),[id](const auto& room){return room_id(room)==id;});
 return it==found.end()?std::nullopt:std::optional<Room>(*it);
}
std::string Browser::search_status()const{
 const auto& s=*state;
 if(!s.read_error.empty())return "INTERNET LIST UNAVAILABLE - CHECKING LOCAL NETWORK";
 if(!s.last_read)return "SEARCHING FOR LOBBIES";
 return "SELECT A LOBBY TO CONNECT DIRECTLY";
}
std::string Browser::host_status()const{
 const auto& s=*state;
 if(!s.write_error.empty())return "INTERNET LIST UNAVAILABLE";
 if(s.public_open&&!s.read_error.empty())return "INTERNET JOIN SERVICE UNAVAILABLE";
 if(s.public_open)return s.published_sequence?"LISTED FOR DIRECT INTERNET PLAY":"LISTING LOBBY ON THE INTERNET";
 return s.lan_failed?"LOCAL DISCOVERY UNAVAILABLE":"LISTED ON YOUR LOCAL NETWORK";
}
std::string Browser::directory_status()const{
 const auto& s=*state;
 if(!s.write_error.empty())return s.write_error;
 if(!s.read_error.empty())return s.read_error;
 if(s.published_sequence)return "LISTING PUBLISHED";
 if(s.connecting&&s.join_request_written)return "JOIN REQUEST SENT";
 if(s.last_read)return "DIRECTORY READ";
 return "NO DIRECTORY RESPONSE YET";
}
}
