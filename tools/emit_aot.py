#!/usr/bin/env python3
"""Emit strict static PC/opcode specializations for captured C32 instructions.

Generated native code checks RAM instructions for modification. Unknown code
returns failure, never silently runs the reference interpreter. Trace capture
is coverage discovery, not proof that every game path has been translated.
"""
from pathlib import Path
import argparse
import csv
import json

ROOT = Path(__file__).resolve().parents[1]


def emit(trace: Path, output: Path):
    names = json.loads((ROOT / "tools/opcode_table.json").read_text())
    variants = {}
    with trace.open() as source:
        for row in csv.DictReader(source):
            pc, opcode = int(row["pc"], 16), int(row["opcode"], 16)
            if not 0 <= pc <= 0xffffff or not 0 <= opcode <= 0xffffffff:
                raise ValueError("Invalid PC/opcode")
            variants.setdefault(pc, set()).add(opcode)
    # Bound each compiler control-flow graph to one 256-address page. A single
    # giant function becomes prohibitively expensive to optimize as coverage grows.
    pages = {}
    for pc, opcodes in sorted(variants.items()):
        pages.setdefault(pc >> 8, []).append((pc, opcodes))
    lines = ['// Generated C32 AOT dispatch. No interpreter fallback.', '#include "c32.hpp"',
             '#if defined(__GNUC__)', '#define AOT_NOINLINE __attribute__((noinline))',
             '#else', '#define AOT_NOINLINE __declspec(noinline)', '#endif']
    for page, entries in sorted(pages.items()):
        lines += [f'static AOT_NOINLINE bool aot_page_{page:x}(tms320c3x_device& c){{',
                  'const uint32_t pc=c.m_pc;', 'switch(pc){']
        for pc, opcodes in entries:
            lines += [f'case 0x{pc:06x}: {{', 'const uint32_t actual=c.ROPCODE(pc);']
            for op in sorted(opcodes):
                lines += [f'if(actual==0x{op:08x}u){{',
                          f'if(c.before_instruction)c.before_instruction(pc,0x{op:08x}u);',
                          '++c.instructions;c.burn_cycle(1);++c.m_pc;',
                          f'c.{names[op >> 21]}(0x{op:08x}u);return true;', '}']
            lines += ['return false;}', '']
        lines += ['default:return false;', '}}', '']
    lines += ['bool tms320c3x_device::dispatch_aot(){', 'switch(m_pc>>8){']
    for page in sorted(pages):
        lines += [f'case 0x{page:x}:return aot_page_{page:x}(*this);']
    lines += ['default:return false;', '}}', '']
    output.write_text('\n'.join(lines))
    print(json.dumps(dict(pc_count=len(variants), specializations=sum(map(len, variants.values())),
                          dispatch_pages=len(pages), source=str(output))))


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("trace", type=Path)
    p.add_argument("output", type=Path)
    a = p.parse_args()
    emit(a.trace, a.output)
