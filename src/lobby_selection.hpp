#pragma once
#include "recomp_hostkit/service.hpp"
#include <algorithm>
#include <span>
#include <stdexcept>
inline rhk::net::Room select_native_lobby(std::span<const rhk::net::Room> rooms,
 std::string_view current_origin,std::string_view refreshed_origin,std::string_view room_id,
 const rhk::net::Key& game){
 if(current_origin!=refreshed_origin)throw std::invalid_argument("Refresh lobbies after changing the server");
 const auto it=std::find_if(rooms.begin(),rooms.end(),[&](const auto&r){return rhk::net::hex(r.id)==room_id&&r.game==game;});
 if(it==rooms.end()||it->playing||it->players>=it->capacity)throw std::runtime_error("Lobby closed or full; refresh the list");
 return *it;
}
