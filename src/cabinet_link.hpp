#pragma once
#include <cstdint>
#include "recomp_hostkit/service.hpp"
#include <filesystem>
#include <memory>
#include <span>
#include <string>
#include <thread>
#include <vector>
struct CabinetLobby {std::string id,name,origin;bool playing=false,can_join=false;unsigned players=0;};
struct CabinetPacket {uint64_t guest_cycles=0;bool isochronous=false;std::vector<uint32_t> words;unsigned source=0;};
struct CabinetLinkInfo {
 bool hosting=false,connected=false,relayed=false,playing=false,boot_ready=false,local_ready=false,peer_ready=false,starting=false,direct_path=false;unsigned node=0,roster=1,players=1,ready_count=0,lobby_capacity=2;uint16_t port=0;
 std::string status="OFFLINE",invitation,room,endpoint,invite_code,lobby_name;uint64_t sent=0,received=0,rejected=0,retransmitted=0,fast_repairs=0,peer_rtt_ms=0,max_send_queue=0,send_backpressure=0,protection_datagrams=0,parity_recovered=0;
};
struct CabinetExchange {CabinetLinkInfo info;std::vector<CabinetPacket> packets,unsent;};
// Serialized socket and crypto state. Packets never become files, native pointers,
// code, or arbitrary DMA writes; the adapter forwards validated FIFO payloads.
class CabinetLink {
 friend struct CabinetLinkTest;
 struct State;std::unique_ptr<State> state;
 void pump_locked(uint64_t now_ms);
 std::jthread race_pump;
public:
 CabinetLink();~CabinetLink();CabinetLink(const CabinetLink&)=delete;
 void host_friends();
 void host_lobby(std::string name);
 void browse_direct(bool active);
 void refresh_direct();
 std::string direct_search_status()const;
 std::vector<CabinetLobby> direct_lobbies()const;
 void join_direct_lobby(std::string_view id);
 void host_direct(uint16_t port=29870);
 void join_direct(std::string endpoint,std::string invitation);
 void host_relay(std::string endpoint,std::string room_name);
 void join_relay(std::string endpoint,std::string room_id);
 // A single copied invitation contains the HTTPS broker and private room key.
 void host_internet(std::string endpoint,std::string room_name);
 void join_invite(std::string invitation);
 void join_code(std::string endpoint,std::string code);
 std::string share_invite()const;
 void refresh_lobbies(std::string https_origin);
 std::vector<CabinetLobby> lobbies()const;
 bool refreshing_lobbies()const;std::string lobby_error()const;
 void join_lobby(std::string https_origin,std::string stable_room_id);
 void load_profile(const std::filesystem::path& directory);
 std::string player_name()const;
 void set_player_name(std::string);
 void refresh_leaderboard(std::string origin);
 std::vector<rhk::net::Standing> standings()const;
 std::vector<rhk::net::RaceRecord> recent_results()const;
 std::string leaderboard_status()const;
 bool submit_result(rhk::net::RaceResult);
#if defined(CRUISN_CABINET_PROBE) && !defined(CRUISN_WITH_HOSTKIT)
 void diagnostic_mesh(unsigned node,uint16_t base_port);
#endif
 void disconnect();void poll(uint64_t now_ms);
 void enable_race_pump();
 bool service_lobby(uint64_t now_ms);
 CabinetExchange exchange(std::vector<CabinetPacket> outgoing,std::size_t receive_limit,bool pump,uint64_t now_ms);
 void set_ready(bool);
 void mark_boot_ready();
 void request_start();bool take_start();
 bool send(const CabinetPacket&);std::vector<CabinetPacket> receive(std::size_t count=64);
 CabinetLinkInfo info(bool include_invitation=false)const;void report(const std::filesystem::path&)const;
};
