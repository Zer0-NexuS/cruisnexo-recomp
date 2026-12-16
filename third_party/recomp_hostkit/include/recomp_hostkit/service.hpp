#pragma once
#include "crypto.hpp"
#include <memory>
#include <string>
#include <optional>
#include <vector>
namespace rhk::net {
struct Room {SessionId id{};Key game{};std::string name;Config config{};bool playing=false;unsigned players=1,spectators=0,capacity=2;std::string code;};
std::string hex(std::span<const u8>);bool unhex(std::string_view,std::span<u8>);
bool valid_room_name(std::string_view);
bool valid_service_origin(std::string_view);
struct Admission {Room room;u16 peer=0;unsigned seat=0;std::string token,invitation,udp_broker;};
struct OnlineProfile {std::string key,name;};
struct RaceResult {unsigned track=0,place=0,time=0;};
struct Standing {std::string name;unsigned points=0,wins=0,races=0;};
struct Finish {std::string name;unsigned place=0,time=0;};
struct RaceRecord {unsigned track=0;std::vector<Finish> order;};
struct RelayMember {u16 peer;unsigned seat;};
struct DirectCandidate {u16 peer=0;std::string endpoint;};
class Directory {
 struct Impl;std::unique_ptr<Impl> impl;
public:
 Directory();~Directory();Directory(const Directory&)=delete;Directory& operator=(const Directory&)=delete;
 void refresh(std::string endpoint,Key game);bool busy()const;
 std::vector<Room> rooms()const;
 void refresh_leaderboard(std::string endpoint);
 std::vector<Standing> standings()const;
 std::vector<RaceRecord> recent_results()const;std::string error()const;
};
// Network workers own bounded send/receive queues. The simulation thread only
// polls/copies complete packets and never performs a blocking HTTP/WS call.
class Relay {
 struct Impl;std::unique_ptr<Impl> impl;
public:
 Relay();~Relay();Relay(const Relay&)=delete;Relay& operator=(const Relay&)=delete;
 void host(std::string endpoint,Room,Key player_secret,Key spectator_secret,OnlineProfile profile={});
 void join(std::string endpoint,SessionId room,Key game,Role,OnlineProfile profile={});
 void join_code(std::string endpoint,std::string code,Key game,OnlineProfile profile={});
 void close();bool ready()const;std::string error()const;Admission admission()const;
 bool send(u16 peer,std::span<const u8>);bool receive(u16& peer,Packet&);
 DirectCandidate direct_candidate()const;
 std::vector<RelayMember> cabinet_members()const;
 std::optional<DirectCandidate> direct_candidate(u16 peer)const;
 void playing(bool,unsigned roster=0);
 int start_lock()const;
 bool submit_result(RaceResult);
 std::string result_status()const;
};
}
