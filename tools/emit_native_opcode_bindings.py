#!/usr/bin/env python3
"""Emit generic ISA bindings. Input is the BSD CPU opcode table, never game ROM."""
import json,re
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def emit():
 names=json.loads((ROOT/'tools/opcode_table.json').read_text())
 assert len(names)==2048 and all(re.fullmatch(r'[a-zA-Z_][a-zA-Z_0-9]*',n) for n in names)
 lines=['// Generic TMS320C32 ISA bindings. No game opcodes or addresses.', '#pragma once', 'using NativeEntry=bool(*)(tms320c3x_device*);', 'using NativeHandler=bool(*)(tms320c3x_device*,uint32_t);']
 for n in sorted(set(names)):
  lines.append(f'static bool native_{n}(tms320c3x_device* p,uint32_t op){{auto& c=*p;if(c.before_instruction)c.before_instruction(c.m_pc,op);++c.instructions;c.burn_cycle(1);++c.m_pc;c.{n}(op);return true;}}')
 lines+=['static constexpr NativeHandler native_handlers[2048]={', ',\n'.join('native_'+n for n in names), '};','']
 p=ROOT/'src/native_opcode_bindings.hpp';data='\n'.join(lines)
 if not p.exists() or p.read_text()!=data:p.write_text(data)
if __name__=='__main__':emit()
