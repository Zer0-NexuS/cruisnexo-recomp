#pragma once
#include "messages.hpp"
#include "udp.hpp"
#include "service.hpp"
#include <memory>
namespace rhk::net {
enum class Phase{Offline,Hosting,Connecting,Lobby,Starting,Playing,Watching,Failed};
struct LobbyEntry{Endpoint address;SessionId id{};std::string name;bool playing=false;unsigned spectators=0;std::string player_invitation,spectator_invitation;};
struct Info {
 Phase phase=Phase::Offline;bool host=false,player_connected=false;Role role=Role::Player;Config config{};
 unsigned spectators=0;u16 port=0;u64 frame=0,confirmed=0,behind=0,rollbacks=0;
 std::string status;std::vector<std::string> addresses;std::vector<LobbyEntry> lobbies;
 bool busy()const{return phase!=Phase::Offline&&phase!=Phase::Failed;}
 bool in_match()const{return phase==Phase::Playing||phase==Phase::Watching||phase==Phase::Starting;}
};
class Session {
 struct Impl;std::unique_ptr<Impl> impl;
public:
 explicit Session(std::size_t snapshot_limit=8*1024*1024);~Session();Session(const Session&)=delete;Session& operator=(const Session&)=delete;
 void host(Factory,const Key& game,Config config={},u16 port=29870,std::string name="PLAYER LOBBY");
 void host_relay(Factory,const Key&,std::string endpoint,std::string name,Config config={});
 void join(Factory,const Key& game,Endpoint,std::string_view invitation,Role);
 void join_relay(Factory,const Key&,std::string endpoint,SessionId room,Role);
 void discover(const Key& game);void select_lobby(unsigned);
 void start_match();void end_match();void leave();
 void poll(u64 now_ms);bool tick(Pad local);unsigned catch_up(unsigned budget=12);
 const Info& info()const;Machine* machine();std::vector<std::int16_t> take_audio();std::vector<Effect> take_effects();
 std::string invitation(Role)const;Endpoint selected_lobby()const;
};
}
