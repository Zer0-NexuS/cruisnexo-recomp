#pragma once
#include "game.hpp"
#include <map>
#include <string>
#include <variant>
namespace rhk {
// Strict, bounded metadata JSON. The lobby schema deliberately uses ASCII and
// non-negative integer numbers; other JSON value forms are rejected.
struct Json {
 using Array=std::vector<Json>;using Object=std::map<std::string,Json,std::less<>>;
 std::variant<std::nullptr_t,bool,net::u64,std::string,Array,Object> value=nullptr;
 const Json& at(std::string_view key)const;
 const std::string& text()const;net::u64 integer()const;bool boolean()const;
 const Array& array()const;const Object& object()const;
};
Json parse_json(std::string_view text,std::size_t max_bytes=65536);
std::string json_quote(std::string_view);
}
