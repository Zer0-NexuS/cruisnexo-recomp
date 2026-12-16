#!/usr/bin/env python3
from pathlib import Path
import hashlib
root=Path(__file__).resolve().parents[1]
causal=['game','crypto','messages','rollback','udp','session','service','json']
files=[root/'src'/(n+'.cpp') for n in causal]+[root/'include/recomp_hostkit'/(n+'.hpp') for n in causal]+[root/'include/recomp_hostkit/callback_game.hpp',root/'include/recomp_hostkit/clock.hpp']
def calculate(paths):
 h=hashlib.sha256(b'RecompHostKit causal-source revision1\n')
 for path in sorted(paths):h.update(path.relative_to(root).as_posix().encode()+b'\0'+hashlib.sha256(path.read_bytes()).digest())
 return h.digest()
def write(path,name,data):
 text='#pragma once\n#include <array>\n#include <cstdint>\nnamespace rhk::detail {inline constexpr std::array<std::uint8_t,32> '+name+'={'+','.join('0x%02x'%b for b in data)+'};}\n'
 if not path.exists() or path.read_text()!=text:path.write_text(text)
write(root/'include/recomp_hostkit/build_id.hpp','library_id',calculate(files))
write(root/'demo/build_id.hpp','arena_id',calculate([root/'demo/arena.cpp',root/'demo/arena.hpp']))
