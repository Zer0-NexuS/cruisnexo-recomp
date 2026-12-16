#!/usr/bin/env python3
"""Generate C++ ROM identities/region layout from hash-only public manifest."""
from pathlib import Path
import json
ROOT=Path(__file__).resolve().parents[1]
def emit():
 spec=json.loads((ROOT/'config/rom_import_manifest.json').read_text())
 lines=['// ROM identity hashes and reconstruction layout; no game bytes.','#pragma once','struct RomChipSpec {const char* name;uint32_t offset,size;const char* sha256;bool interleaved;};','struct RomRegionSpec {const char* name;uint32_t size;uint8_t fill;const RomChipSpec* chips;size_t count;};']
 for reg in spec['regions']:
  lines+=['static constexpr RomChipSpec chips_'+reg['name']+'[]={']
  for c in reg['loads']:lines.append('{"%s",%su,%su,"%s",%s},'%(c['name'],c['offset'],c['size'],c['sha256'],'true' if c['interleaved'] else 'false'))
  lines+=['};']
 lines+=['static constexpr RomRegionSpec rom_regions[]={']
 for reg in spec['regions']:lines.append('{"%s",%su,%s,chips_%s,std::size(chips_%s)},'%(reg['name'],reg['size'],reg['fill'],reg['name'],reg['name']))
 lines+=['};',''];p=ROOT/'src/rom_import_spec.hpp';data='\n'.join(lines)
 if not p.exists() or p.read_text()!=data:p.write_text(data)
if __name__=='__main__':emit()
