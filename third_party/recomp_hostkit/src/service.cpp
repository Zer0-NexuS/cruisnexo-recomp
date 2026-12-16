#include "recomp_hostkit/service.hpp"
#include "recomp_hostkit/json.hpp"
#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <chrono>
#include <deque>
#include <mutex>
#include <map>
#include <thread>
#include <sodium.h>
#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <winhttp.h>
#endif
namespace rhk::net {
std::string hex(std::span<const u8> bytes){std::string out(bytes.size()*2,'0');const char d[]="0123456789abcdef";for(std::size_t i=0;i<bytes.size();++i){out[i*2]=d[bytes[i]>>4];out[i*2+1]=d[bytes[i]&15];}return out;}
bool unhex(std::string_view text,std::span<u8> out){if(text.size()!=out.size()*2)return false;auto digit=[](char c)->int{return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};for(std::size_t i=0;i<out.size();++i){int a=digit(text[i*2]),b=digit(text[i*2+1]);if(a<0||b<0)return false;out[i]=u8((a<<4)|b);}return true;}
bool valid_room_name(std::string_view s){return !s.empty()&&s.size()<=24&&std::all_of(s.begin(),s.end(),[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c==' '||c=='.'||c=='_'||c=='-';});}
bool valid_service_origin(std::string_view endpoint){
 if(!endpoint.starts_with("https://")||endpoint.size()>255||endpoint.find_first_of("?#@\\\r\n")!=std::string_view::npos)return false;
 auto authority=endpoint.substr(8);if(authority.ends_with('/'))authority.remove_suffix(1);
 if(authority.empty()||authority.find('/')!=std::string_view::npos)return false;
 auto colon=authority.find(':');if(colon!=std::string_view::npos){auto digits=authority.substr(colon+1);unsigned p=0;
  if(digits.empty()||digits.size()>5)return false;for(char c:digits){if(c<'0'||c>'9')return false;p=p*10+unsigned(c-'0');}
  if(!p||p>65535)return false;authority=authority.substr(0,colon);}
 return !authority.empty()&&std::all_of(authority.begin(),authority.end(),[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.';});
}
namespace {
Room room_from(const Json& j){Room r;if(!unhex(j.at("id").text(),r.id)||!unhex(j.at("game").text(),r.game)||!valid_room_name(j.at("name").text()))throw std::runtime_error("Invalid lobby identity");r.name=j.at("name").text();auto d=j.at("delay").integer(),p=j.at("prediction").integer();if(d>6||p<2||p>12)throw std::runtime_error("Invalid lobby settings");r.config={u8(d),u8(p)};r.playing=j.at("playing").boolean();auto a=j.at("players").integer(),b=j.at("spectators").integer();if(auto cap=j.object().find("capacity");cap!=j.object().end()){auto n=cap->second.integer();if(n!=2&&n!=4)throw std::runtime_error("Invalid lobby capacity");r.capacity=unsigned(n);}
 if(auto code=j.object().find("code");code!=j.object().end()){r.code=code->second.text();if(r.code.size()!=8||r.code.find_first_not_of("23456789ABCDEFGHJKLMNPQRSTUVWXYZ")!=std::string::npos)throw std::runtime_error("Invalid lobby code");}
 if(a<1||a>r.capacity||b>8||(r.capacity==4&&b))throw std::runtime_error("Invalid lobby capacity");r.players=unsigned(a);r.spectators=unsigned(b);return r;}
Admission admission_from(std::string_view text,const Key& game,Role role,bool host){const auto j=parse_json(text);if(j.at("protocol").integer()!=1)throw std::runtime_error("Lobby protocol mismatch");Admission a;a.room=room_from(j.at("room"));if(a.room.game!=game)throw std::runtime_error("Lobby build does not match");auto peer=j.at("peer").integer();if(peer>65535||(host?peer!=0:peer==0))throw std::runtime_error("Invalid lobby peer");if(auto o=j.object().find("udp_broker");o!=j.object().end()){a.udp_broker=o->second.text();if(a.udp_broker.size()>21)throw std::runtime_error("Invalid UDP broker");}a.peer=u16(peer);
 if(a.room.capacity==4){auto seat=j.at("seat").integer();if(seat>3||(host?seat!=0:seat==0))throw std::runtime_error("Invalid cabinet seat");a.seat=unsigned(seat);}
 a.token=j.at("token").text();Key token{};if(!unhex(a.token,token))throw std::runtime_error("Invalid lobby admission");sodium_memzero(token.data(),token.size());if(!host){a.invitation=j.at("invitation").text();SessionId id;Key key{};if(!parse_invitation(a.invitation,id,key)||id!=a.room.id)throw std::runtime_error("Invalid lobby invitation");sodium_memzero(key.data(),key.size());}(void)role;return a;}
#ifdef _WIN32
struct Handle {HINTERNET value=nullptr;Handle()=default;explicit Handle(HINTERNET h):value(h){if(!h)throw std::runtime_error("Windows network operation failed");}~Handle(){if(value)WinHttpCloseHandle(value);}Handle(const Handle&)=delete;Handle& operator=(const Handle&)=delete;};
std::wstring wide(std::string_view s){if(s.size()>2048)throw std::runtime_error("Network text too long");std::wstring w;for(unsigned char c:s){if(c<32||c>126)throw std::runtime_error("Invalid network text");w+=wchar_t(c);}return w;}
struct Http {
 Handle session,connection;std::wstring host;INTERNET_PORT port=443;
 std::chrono::steady_clock::time_point expires=std::chrono::steady_clock::now()+std::chrono::seconds(8);
 void check_deadline(){if(std::chrono::steady_clock::now()>expires)throw std::runtime_error("Lobby request deadline reached");}
 explicit Http(std::string_view endpoint):session(WinHttpOpen(L"RecompHostKit/1",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)){
  if(!endpoint.starts_with("https://")||endpoint.size()>255||endpoint.find_first_of("?#@\\\r\n")!=std::string_view::npos)throw std::runtime_error("Use an HTTPS lobby service origin");
  auto authority=endpoint.substr(8);if(authority.ends_with('/'))authority.remove_suffix(1);if(authority.empty()||authority.find('/')!=std::string_view::npos)throw std::runtime_error("Use an HTTPS service origin without a path");
  auto colon=authority.find(':');if(colon!=std::string_view::npos){auto digits=authority.substr(colon+1);unsigned p=0;if(digits.empty()||digits.size()>5)throw std::runtime_error("Invalid service port");for(char c:digits){if(c<'0'||c>'9')throw std::runtime_error("Invalid service port");p=p*10+unsigned(c-'0');}if(!p||p>65535)throw std::runtime_error("Invalid service port");port=INTERNET_PORT(p);authority=authority.substr(0,colon);}
  if(!std::all_of(authority.begin(),authority.end(),[](char c){return (c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='.';}))throw std::runtime_error("Invalid lobby hostname");
  host=wide(authority);if(!WinHttpSetTimeouts(session.value,3000,3000,3000,3000))throw std::runtime_error("Cannot set network deadlines");connection.value=WinHttpConnect(session.value,host.c_str(),port,0);if(!connection.value)throw std::runtime_error("Cannot reach lobby service");
 }
 HINTERNET request(std::string_view method,std::string_view path,std::string_view body={},std::string_view bearer={},bool upgrade=false){
  check_deadline();auto verb=wide(method),url=wide(path);Handle req(WinHttpOpenRequest(connection.value,verb.c_str(),url.c_str(),nullptr,WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE));DWORD redirect=WINHTTP_OPTION_REDIRECT_POLICY_NEVER;if(!WinHttpSetOption(req.value,WINHTTP_OPTION_REDIRECT_POLICY,&redirect,sizeof(redirect)))throw std::runtime_error("Cannot disable redirects");
  if(upgrade&&!WinHttpSetOption(req.value,WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET,nullptr,0))throw std::runtime_error("WebSockets unavailable");
  if(body.size()>2048)throw std::runtime_error("Lobby request too large");std::wstring headers=L"Content-Type: application/json\r\n";if(!bearer.empty()){Key key{};if(!unhex(bearer,key))throw std::runtime_error("Invalid bearer token");headers+=L"Authorization: Bearer "+wide(bearer)+L"\r\n";sodium_memzero(key.data(),key.size());}
  if(!WinHttpSendRequest(req.value,headers.c_str(),DWORD(headers.size()),body.empty()?WINHTTP_NO_REQUEST_DATA:const_cast<char*>(body.data()),DWORD(body.size()),DWORD(body.size()),0)||!WinHttpReceiveResponse(req.value,nullptr))throw std::runtime_error("Lobby request failed");
  check_deadline();DWORD status=0,length=sizeof(status);if(!WinHttpQueryHeaders(req.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,WINHTTP_HEADER_NAME_BY_INDEX,&status,&length,WINHTTP_NO_HEADER_INDEX))throw std::runtime_error("Invalid HTTP status");
  if(upgrade){if(status!=101)throw std::runtime_error("Lobby upgrade rejected");Handle ws(WinHttpWebSocketCompleteUpgrade(req.value,0));auto result=ws.value;ws.value=nullptr;return result;}
  if(status<200||status>=300)throw std::runtime_error(status==409?"Lobby occupied or game build mismatch":status==404?"Lobby closed":status==429?"Lobby service rate limit":"Lobby request rejected");auto result=req.value;req.value=nullptr;return result;
 }
 std::string json_request(std::string_view method,std::string_view path,std::string_view body={}){Handle r(request(method,path,body));std::string text;std::array<char,4096> buffer{};for(;;){check_deadline();DWORD n=0;if(!WinHttpReadData(r.value,buffer.data(),DWORD(buffer.size()),&n))throw std::runtime_error("Lobby reply interrupted");if(!n)break;if(text.size()+n>65536)throw std::runtime_error("Lobby reply exceeds limit");text.append(buffer.data(),n);}return text;}
};
#else
struct Http {explicit Http(std::string_view){throw std::runtime_error("Hosted relay transport requires Windows WinHTTP");}std::string json_request(std::string_view,std::string_view,std::string_view={}){throw std::runtime_error("WinHTTP unavailable on this host");}};
#endif
}
struct Directory::Impl {
 mutable std::mutex mutex;std::jthread worker;std::atomic<bool> running=false;std::vector<Room> found;std::vector<Standing> ranking;std::vector<RaceRecord> recent;std::string failure;
 ~Impl(){if(worker.joinable())worker.join();}
};
Directory::Directory():impl(std::make_unique<Impl>()){}Directory::~Directory()=default;
void Directory::refresh(std::string endpoint,Key game){if(impl->running)return;if(impl->worker.joinable())impl->worker.join();{std::lock_guard lock(impl->mutex);impl->failure.clear();impl->found.clear();}impl->running=true;impl->worker=std::jthread([p=impl.get(),endpoint=std::move(endpoint),game]{try{Http h(endpoint);auto j=parse_json(h.json_request("GET","/api/v1/rooms"));if(j.at("protocol").integer()!=1)throw std::runtime_error("Lobby protocol mismatch");std::vector<Room> rooms;for(const auto& entry:j.at("rooms").array()){auto r=room_from(entry);if(r.game==game)rooms.push_back(std::move(r));}{std::lock_guard lock(p->mutex);p->found=std::move(rooms);}}catch(const std::exception& e){std::lock_guard lock(p->mutex);p->failure=e.what();}p->running=false;});}
bool Directory::busy()const{return impl->running;}std::vector<Room> Directory::rooms()const{std::lock_guard lock(impl->mutex);return impl->found;}std::string Directory::error()const{std::lock_guard lock(impl->mutex);return impl->failure;}
void Directory::refresh_leaderboard(std::string endpoint){
 if(impl->running)return;
 if(impl->worker.joinable())impl->worker.join();
 {std::lock_guard lock(impl->mutex);impl->ranking.clear();impl->recent.clear();impl->failure.clear();}
 impl->running=true;
 impl->worker=std::jthread([p=impl.get(),endpoint=std::move(endpoint)]{
  try{
   Http http(endpoint);const auto data=parse_json(http.json_request("GET","/api/v1/leaderboard"));
   if(data.at("protocol").integer()!=1)throw std::runtime_error("Leaderboard protocol mismatch");
   if(!data.at("enabled").boolean())throw std::runtime_error("This lobby server has disabled the leaderboard");
   const auto& records=data.at("players").array();
   if(records.size()>20)throw std::runtime_error("Invalid leaderboard length");
   std::vector<Standing> ranking;
   for(const auto& record:records){
    const auto& name=record.at("name").text();const auto points=record.at("points").integer();
    const auto wins=record.at("wins").integer(),races=record.at("races").integer();
    if(!valid_room_name(name)||name.size()>16||!races||wins>races||races>1000000||points<wins||points>4*races)
     throw std::runtime_error("Invalid leaderboard entry");
    ranking.push_back({name,unsigned(points),unsigned(wins),unsigned(races)});
   }
   const auto& races=data.at("recent").array();
   if(races.size()>5)throw std::runtime_error("Invalid race records");
   std::vector<RaceRecord> recent;
   for(const auto& race:races){
    RaceRecord record;const auto track=race.at("track").integer();auto& order=race.at("drivers").array();
    if(track>12||order.size()<2||order.size()>4)throw std::runtime_error("Invalid race record");
    record.track=unsigned(track);
    for(const auto& driver:order){
     const auto name=driver.at("name").text();
     const auto position=driver.at("place").integer(),time=driver.at("time").integer();
     if(name.size()>16||!valid_room_name(name)||position<1||position>10||(time&&(time<1000||time>90000)))
      throw std::runtime_error("Invalid race result");
     record.order.push_back({name,unsigned(position),unsigned(time)});
    }
    recent.push_back(std::move(record));
   }
   std::lock_guard lock(p->mutex);p->ranking=std::move(ranking);p->recent=std::move(recent);
  }catch(const std::exception& e){std::lock_guard lock(p->mutex);p->failure=e.what();}
  p->running=false;
 });
}
std::vector<Standing> Directory::standings()const{std::lock_guard lock(impl->mutex);return impl->ranking;}
std::vector<RaceRecord> Directory::recent_results()const{std::lock_guard lock(impl->mutex);return impl->recent;}
struct Relay::Impl {
 struct Frame{u16 peer=0;Packet packet;};mutable std::mutex mutex;std::condition_variable cv;std::jthread worker,sender;
 DirectCandidate candidate;std::map<u16,DirectCandidate> candidates;std::vector<RelayMember> members;std::deque<Frame> incoming,outgoing;std::deque<std::string> controls;Admission admitted;std::string failure,result;std::atomic<int> locked=0;std::atomic<bool> connected=false,stopping=false;
#ifdef _WIN32
 std::atomic<HINTERNET> socket=nullptr;
#endif
 void cancel(){stopping=true;connected=false;cv.notify_all();
#ifdef _WIN32
  if(auto h=socket.exchange(nullptr))WinHttpCloseHandle(h);
#endif
 }
 void fail(std::string text){{std::lock_guard lock(mutex);if(failure.empty())failure=std::move(text);}cancel();}
 ~Impl(){cancel();if(worker.joinable())worker.join();if(sender.joinable())sender.join();sodium_memzero(admitted.token.data(),admitted.token.size());sodium_memzero(admitted.invitation.data(),admitted.invitation.size());}
 void start(std::string endpoint,Room room,Key player,Key spectator,Role role,bool host,OnlineProfile profile,std::string code={}){worker=std::jthread([this,endpoint=std::move(endpoint),room=std::move(room),player,spectator,role,host,profile=std::move(profile),code=std::move(code)]()mutable{
  try{
   Http http(endpoint);std::string payload;
   if(host)payload="{\"protocol\":1,\"id\":"+json_quote(hex(room.id))+",\"name\":"+json_quote(room.name)+",\"game\":"+json_quote(hex(room.game))+",\"delay\":"+std::to_string(room.config.input_delay)+",\"prediction\":"+std::to_string(room.config.prediction)+",\"player\":"+json_quote(hex(player))+",\"spectator\":"+json_quote(hex(spectator))+"}";
   else payload="{\"protocol\":1,\"game\":"+json_quote(hex(room.game))+",\"role\":"+json_quote(role==Role::Player?"player":"spectator")+"}";
   if(host&&room.capacity==4){payload.pop_back();payload+=",\"capacity\":4}";}
   if(!profile.key.empty()){
    Key key{};if(!unhex(profile.key,key)||!valid_room_name(profile.name)||profile.name.size()>16)throw std::runtime_error("Invalid online profile");
    sodium_memzero(key.data(),key.size());
    payload.pop_back();payload+=",\"profile\":"+json_quote(profile.key)+",\"tag\":"+json_quote(profile.name)+"}";
   }
   const auto path=host?"/api/v1/rooms":code.empty()?"/api/v1/rooms/"+hex(room.id)+"/join":"/api/v1/invites/"+code;
   auto admission=admission_from(http.json_request("POST",path,payload),room.game,role,host);
   if((code.empty()&&room.id!=admission.room.id)||(!code.empty()&&code!=admission.room.code))throw std::runtime_error("Lobby admission mismatch");
   sodium_memzero(payload.data(),payload.size());sodium_memzero(player.data(),player.size());sodium_memzero(spectator.data(),spectator.size());
#ifdef _WIN32
   Handle ws(http.request("GET","/ws/"+hex(admission.room.id)+"/"+std::to_string(admission.peer),{},admission.token,true));
   {std::lock_guard lock(mutex);if(stopping)return;admitted=std::move(admission);socket=ws.value;ws.value=nullptr;connected=true;}
   sender=std::jthread([this]{for(;;){Frame f;std::string control;{std::unique_lock lock(mutex);cv.wait(lock,[&]{return stopping||!outgoing.empty()||!controls.empty();});if(stopping)return;if(!controls.empty()){control=std::move(controls.front());controls.pop_front();}else{f=outgoing.front();outgoing.pop_front();}}
    DWORD rc=0;if(control.empty()){std::array<u8,max_packet+2> wire{};wire[0]=u8(f.peer);wire[1]=u8(f.peer>>8);std::copy(f.packet.view().begin(),f.packet.view().end(),wire.begin()+2);rc=WinHttpWebSocketSend(socket.load(),WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,wire.data(),DWORD(f.packet.size+2));}else rc=WinHttpWebSocketSend(socket.load(),WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE,control.data(),DWORD(control.size()));if(rc){fail("Relay send interrupted");return;}
   }});
   std::array<u8,4096> buffer{};std::size_t used=0;bool text=false;
   while(!stopping){DWORD size=0;WINHTTP_WEB_SOCKET_BUFFER_TYPE type;auto h=socket.load();if(!h)break;const DWORD rc=WinHttpWebSocketReceive(h,buffer.data()+used,DWORD(buffer.size()-used),&size,&type);if(rc){if(!stopping)fail("Relay connection interrupted");break;}if(type==WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE){fail("Lobby connection closed");break;}
    const bool fragment_text=type==WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE||type==WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE;if(used&&fragment_text!=text){fail("Invalid relay fragmentation");break;}text=fragment_text;used+=size;if(used>(text?4096u:max_packet+2u)){fail("Relay message exceeds limit");break;}
    if(type==WINHTTP_WEB_SOCKET_BINARY_FRAGMENT_BUFFER_TYPE||type==WINHTTP_WEB_SOCKET_UTF8_FRAGMENT_BUFFER_TYPE){if(used==buffer.size()){fail("Relay message exceeds limit");break;}continue;}
    if(text){auto j=parse_json(std::string_view(reinterpret_cast<char*>(buffer.data()),used),4096);
     const auto& type=j.at("type").text();
     if(type=="members"){
      auto& peers=j.at("peers").array();if(peers.size()>(admitted.room.capacity==4?4u:10u))throw std::runtime_error("Invalid relay membership");
      std::vector<RelayMember> present;unsigned seats=0;bool self=false;
      for(const auto& p:peers){
       auto id=p.at("id").integer();const auto role=p.at("role").text();
       if(id>65535||!(role=="host"||role=="player"||role=="spectator"))throw std::runtime_error("Invalid relay member");
       if(admitted.room.capacity!=4)continue;
       auto seat=p.at("seat").integer();
       if(seat>3||(seats&(1u<<seat))||(seat==0?(id!=0||role!="host"):(id==0||role!="player"))||
          std::any_of(present.begin(),present.end(),[&](const auto& item){return item.peer==id;}))throw std::runtime_error("Invalid cabinet membership");
       seats|=1u<<seat;present.push_back({u16(id),unsigned(seat)});self|=id==admitted.peer&&seat==admitted.seat;
      }
      if(admitted.room.capacity==4&&(!(seats&1)||!self))throw std::runtime_error("Missing cabinet membership");
      std::lock_guard lock(mutex);members=std::move(present);
      if(admitted.room.capacity==4)std::erase_if(candidates,[&](auto& item){return std::none_of(members.begin(),members.end(),[&](auto m){return m.peer==item.first;});});
     }else if(type=="direct"){
      auto peer=j.at("peer").integer();auto address=j.at("endpoint").text();
      if(peer>65535||address.size()>21)throw std::runtime_error("Invalid direct candidate");
      std::lock_guard lock(mutex);candidate={u16(peer),std::move(address)};
      if(admitted.room.capacity==4&&peer!=admitted.peer&&std::any_of(members.begin(),members.end(),[&](auto m){return m.peer==peer;}))candidates[u16(peer)]=candidate;
     }
     else if(type=="start_locked")locked=1;
     else if(type=="start_failed")locked=-1;
     else if(type=="result_saved"||type=="result_failed"){
      std::lock_guard lock(mutex);result=type=="result_saved"?"RESULT SAVED":"RACE RESULT COULD NOT BE CONFIRMED";
     }
     else throw std::runtime_error("Invalid relay control");}

    else{if(used<34)throw std::runtime_error("Truncated relay packet");Frame f;f.peer=u16(buffer[0])|u16(buffer[1])<<8;f.packet.size=used-2;std::copy_n(buffer.begin()+2,f.packet.size,f.packet.bytes.begin());std::lock_guard lock(mutex);if(incoming.size()>=2048)throw std::runtime_error("Relay receive queue exceeded");incoming.push_back(f);}
    used=0;
   }
#else
   (void)admission;throw std::runtime_error("Hosted relay transport requires Windows WinHTTP");
#endif
  }catch(const std::exception& e){fail(e.what());}sodium_memzero(player.data(),player.size());sodium_memzero(spectator.data(),spectator.size());
   sodium_memzero(profile.key.data(),profile.key.size());
 });}
};
Relay::Relay():impl(std::make_unique<Impl>()){}Relay::~Relay()=default;
void Relay::close(){impl.reset();impl=std::make_unique<Impl>();}
void Relay::host(std::string endpoint,Room room,Key player,Key spectator,OnlineProfile profile){close();if(!valid_room_name(room.name)||!room.config.valid())throw std::invalid_argument("Invalid relay room");impl->start(std::move(endpoint),std::move(room),player,spectator,Role::Player,true,std::move(profile));}
void Relay::join(std::string endpoint,SessionId room,Key game,Role role,OnlineProfile profile){close();if(role!=Role::Player&&role!=Role::Spectator)throw std::invalid_argument("Invalid relay role");Room r;r.id=room;r.game=game;impl->start(std::move(endpoint),r,{},{},role,false,std::move(profile));}
void Relay::join_code(std::string endpoint,std::string code,Key game,OnlineProfile profile){
 if(code.size()!=8||code.find_first_not_of("23456789ABCDEFGHJKLMNPQRSTUVWXYZ")!=std::string::npos)throw std::invalid_argument("Enter the eight-character lobby code");
 close();Room room;room.game=game;impl->start(std::move(endpoint),room,{},{},Role::Player,false,std::move(profile),std::move(code));
}
bool Relay::ready()const{return impl->connected;}std::string Relay::error()const{std::lock_guard lock(impl->mutex);return impl->failure;}Admission Relay::admission()const{std::lock_guard lock(impl->mutex);return impl->admitted;}
bool Relay::send(u16 peer,std::span<const u8> data){if(data.empty()||data.size()>max_packet||!ready())return false;Impl::Frame f;f.peer=peer;f.packet.size=data.size();std::copy(data.begin(),data.end(),f.packet.bytes.begin());{std::lock_guard lock(impl->mutex);if(impl->outgoing.size()>=2048)return false;impl->outgoing.push_back(f);}impl->cv.notify_one();return true;}
bool Relay::receive(u16& peer,Packet& packet){std::lock_guard lock(impl->mutex);if(impl->incoming.empty())return false;auto f=impl->incoming.front();impl->incoming.pop_front();peer=f.peer;packet=f.packet;return true;}
DirectCandidate Relay::direct_candidate()const{std::lock_guard lock(impl->mutex);return impl->candidate;}
std::vector<RelayMember> Relay::cabinet_members()const{std::lock_guard lock(impl->mutex);return impl->members;}
std::optional<DirectCandidate> Relay::direct_candidate(u16 peer)const{
 std::lock_guard lock(impl->mutex);const auto it=impl->candidates.find(peer);
 return it==impl->candidates.end()?std::nullopt:std::optional(it->second);
}
void Relay::playing(bool value,unsigned roster){
 if(!ready())return;
 {
  std::lock_guard lock(impl->mutex);if(impl->controls.size()>=8)return;
  impl->locked=0;
  if(roster)impl->controls.push_back("{\"playing\":true,\"roster\":"+std::to_string(roster)+"}");
  else impl->controls.push_back(value?"{\"playing\":true}":"{\"playing\":false}");
 }
 impl->cv.notify_one();
}
int Relay::start_lock()const{return impl->locked;}
bool Relay::submit_result(RaceResult result){
 if(!ready())return false;
 {
  std::lock_guard lock(impl->mutex);if(impl->controls.size()>=8)return false;
  impl->controls.push_back("{\"result\":{\"track\":"+std::to_string(result.track)+",\"place\":"+
   std::to_string(result.place)+",\"time\":"+std::to_string(result.time)+"}}");
  impl->result="WAITING FOR OTHER CABINETS";
 }
 impl->cv.notify_one();return true;
}
std::string Relay::result_status()const{std::lock_guard lock(impl->mutex);return impl->result;}
}
