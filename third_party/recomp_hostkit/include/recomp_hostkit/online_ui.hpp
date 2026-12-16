#pragma once
#include "session.hpp"
#include <algorithm>
#include <optional>
#include <utility>
namespace rhk::online {
using namespace net;
enum class Transport { Lan, Hosted };
struct LobbyKey {
 Transport transport=Transport::Lan;SessionId id{};Endpoint address{};std::string origin;
 bool operator==(const LobbyKey&)const=default;
};
struct LobbyRow {
 LobbyKey key;std::string name,address;unsigned spectators=0;
 bool playing=false,can_join=false,can_spectate=false;
};
struct Model {
 Phase phase=Phase::Offline;Role role=Role::Player;
 bool host=false,busy=false,in_match=false,player_connected=false;
 bool can_host=true,can_start=false,can_end=false,refreshing=false;
 unsigned spectators=0;u16 port=0;u64 frame=0,confirmed=0,behind=0,rollbacks=0;
 std::optional<unsigned> local_player;std::string status,directory_error;
 std::vector<LobbyRow> rooms;
};
// One simulation/UI thread owns this controller. HTTP/WSS workers own their
// queues. A separate UI thread should queue actions and receive Model copies.
// Lobby rows contain public metadata, never admission tokens or invitations.
class Controller {
 Factory factory_;Key identity_;std::string origin_,directory_origin_;
 Session session_;Directory directory_;bool auto_start_=true,had_player_=false;
 void idle()const {if(session_.info().busy())throw std::logic_error("Leave the current lobby first");}
 void has_origin()const {if(origin_.empty())throw std::logic_error("Configure your HTTPS lobby/relay service origin");}
public:
 Controller(Factory factory,Key identity,std::string https_origin={},bool auto_start=true,
            std::size_t snapshot_limit=8*1024*1024)
  :factory_(std::move(factory)),identity_(identity),origin_(std::move(https_origin)),
   session_(snapshot_limit),auto_start_(auto_start) {
  if(!factory_)throw std::invalid_argument("A deterministic game factory is required");
 }
 Controller(const Controller&)=delete;Controller& operator=(const Controller&)=delete;
 void set_service_origin(std::string origin){
  idle();if(directory_.busy())throw std::logic_error("Wait for the lobby refresh to finish");
  origin_=std::move(origin);directory_origin_.clear();
 }
 void auto_start_when_friend_joins(bool enabled){if(enabled&&!auto_start_)had_player_=false;auto_start_=enabled;}
 void host_online(std::string name,Config config={}){
  idle();has_origin();had_player_=false;session_.host_relay(factory_,identity_,origin_,std::move(name),config);
 }
 void host_lan(std::string name,Config config={},u16 port=29870){
  idle();had_player_=false;session_.host(factory_,identity_,config,port,std::move(name));
 }
 void refresh_online(){idle();has_origin();if(directory_.busy())return;directory_origin_=origin_;directory_.refresh(origin_,identity_);}
 void refresh_lan(){idle();session_.discover(identity_);}
 void join(const LobbyKey& key,Role role=Role::Player){
  idle();had_player_=false;
  if(key.transport==Transport::Hosted){
   has_origin();
   if(key.origin!=origin_||key.origin!=directory_origin_)throw std::invalid_argument("Refresh rooms after changing service");
   const auto rooms=directory_.rooms();
   const auto it=std::find_if(rooms.begin(),rooms.end(),[&](const Room&r){return r.id==key.id&&r.game==identity_;});
   if(it==rooms.end())throw std::runtime_error("Room is no longer listed; refresh lobbies");
   if(role==Role::Player&&(it->playing||it->players>=2))throw std::runtime_error("Player seat unavailable");
   if(role==Role::Spectator&&it->spectators>=8)throw std::runtime_error("Spectator seats full");
   session_.join_relay(factory_,identity_,origin_,key.id,role);
  }else{
   const auto& rooms=session_.info().lobbies;
   const auto it=std::find_if(rooms.begin(),rooms.end(),[&](const LobbyEntry&r){return r.id==key.id&&r.address==key.address;});
   if(it==rooms.end())throw std::runtime_error("Room is no longer listed; refresh lobbies");
   const auto room=*it; // join resets discovery: retain a value, not an iterator.
   if(role==Role::Player&&room.playing)throw std::runtime_error("Match already in progress");
   if(role==Role::Spectator&&room.spectators>=8)throw std::runtime_error("Spectator seats full");
   session_.join(factory_,identity_,room.address,role==Role::Player?room.player_invitation:room.spectator_invitation,role);
  }
 }
 void join_direct(std::string_view ipv4_port,std::string_view invitation,Role role=Role::Player){
  idle();Endpoint endpoint;if(!parse_endpoint(ipv4_port,endpoint))throw std::invalid_argument("Use a numeric IPv4 address:port");
  had_player_=false;session_.join(factory_,identity_,endpoint,invitation,role);
 }
 std::string direct_invitation(Role role)const{return session_.invitation(role);}
 void start(){session_.start_match();had_player_=session_.info().player_connected;}
 void return_to_lobby(){session_.end_match();had_player_=session_.info().player_connected;}
 void leave(){session_.leave();had_player_=false;}
 void poll(u64 monotonic_ms){
  session_.poll(monotonic_ms);const auto&info=session_.info();
  const bool new_friend=info.player_connected&&!had_player_;had_player_=info.player_connected;
  if(auto_start_&&info.host&&new_friend&&!info.in_match())session_.start_match();
 }
 // Increment your due-tick counter only when tick returns true. On false,
 // keep polling and retain the tick; never silently skip game simulation.
 bool tick(Pad local_game_input){return session_.tick(local_game_input);}
 unsigned catch_up(unsigned budget=12){return session_.catch_up(budget);}
 const Machine* machine(){return session_.machine();}
 std::vector<std::int16_t> take_audio(){return session_.take_audio();}
 std::vector<Effect> take_effects(){return session_.take_effects();}
 Model model()const {
  const auto&i=session_.info();Model out;
  out.phase=i.phase;out.role=i.role;out.host=i.host;out.busy=i.busy();out.in_match=i.in_match();
  out.player_connected=i.player_connected;out.can_host=!out.busy;
  out.can_start=i.host&&i.player_connected&&!out.in_match;out.can_end=i.host&&out.in_match;
  out.refreshing=directory_.busy();out.spectators=i.spectators;out.port=i.port;
  out.frame=i.frame;out.confirmed=i.confirmed;out.behind=i.behind;out.rollbacks=i.rollbacks;
  out.status=i.status;out.directory_error=directory_.error();
  if(out.in_match&&i.role==Role::Player)out.local_player=i.host?0:1;
  for(const auto&r:i.lobbies)
   out.rooms.push_back({{Transport::Lan,r.id,r.address,{}},r.name,r.address.text(),r.spectators,r.playing,!r.playing,r.spectators<8});
  if(directory_origin_==origin_)for(const auto&r:directory_.rooms())
   out.rooms.push_back({{Transport::Hosted,r.id,{},directory_origin_},r.name,directory_origin_,r.spectators,r.playing,!r.playing&&r.players<2,r.spectators<8});
  return out;
 }
};
}
