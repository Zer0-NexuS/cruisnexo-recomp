#pragma once
#include "recomp_hostkit/menu.hpp"
#include <utility>

// Shared by the production Online Play page and its menu-entry regression test.
inline rhk::ui::Row make_online_invite_row(
 std::function<std::string()> value,
 std::function<std::string(std::string_view)> commit){
 rhk::ui::Row row;
 row.id="invite";row.label="ENTER INVITE";row.kind=rhk::ui::Kind::Text;
 row.max_length=rhk::ui::maximum_text_input_length;row.sensitive=true;
 row.value=std::move(value);row.commit=std::move(commit);
 return row;
}
