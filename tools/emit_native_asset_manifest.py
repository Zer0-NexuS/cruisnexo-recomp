#!/usr/bin/env python3
"""Pin native startup files only after validating their ROM reconstruction provenance."""
from pathlib import Path
import argparse,hashlib,json,struct
ROOT=Path(__file__).resolve().parents[1]
def emit(cache):
    manifest=json.loads((cache/'regions_manifest.json').read_text());regions=cache/'regions'
    for item in manifest['regions']:
        data=(regions/(item['name']+'.bin')).read_bytes()
        if len(data)!=item['bytes'] or hashlib.sha256(data).hexdigest()!=item['sha256']:raise ValueError('Region differs from reconstruction manifest: '+item['name'])
    reset=bytearray((regions/'maindata.bin').read_bytes()[:0x100000]);struct.pack_into('<I',reset,0,(struct.unpack_from('<I',reset)[0]<<1)&0xffffffff)
    if (regions/'reset_ram.bin').read_bytes()!=reset:raise ValueError('Reset image differs from audited native loader recipe')
    assets=[{'name':p.name,'bytes':p.stat().st_size,'sha256':hashlib.sha256(p.read_bytes()).hexdigest()} for p in sorted(regions.glob('*.bin')) if p.name in ('reset_ram.bin','maindata.bin','bankeddata.bin','dcs.bin')]
    if len(assets)!=4:raise ValueError('Expected four native game region files')
    lines=['#pragma once','#include <array>','#include <cstdint>','struct NativeAssetIdentity {const char* name;uint64_t bytes;const char* sha256;};','// Cruisn Exotica 2.4, validated against the pinned reconstruction manifest.','inline constexpr std::array<NativeAssetIdentity,4> native_asset_manifest{{']
    for a in assets:lines.append(' {"'+a['name']+'",'+str(a['bytes'])+'ULL,"'+a['sha256']+'"},')
    lines+=['}};',''];path=ROOT/'src/native_asset_manifest.hpp';path.write_text('\n'.join(lines))
    proof={'status':'pass','source_archive_sha256':manifest['source_archive_sha256'],'reconstruction_manifest_sha256':hashlib.sha256((cache/'regions_manifest.json').read_bytes()).hexdigest(),'assets':assets,'header_sha256':hashlib.sha256(path.read_bytes()).hexdigest(),'native_pc_startup_implemented':False}
    output=ROOT/'evidence/native_startup/native_asset_manifest';output.mkdir(parents=True,exist_ok=True);(output/'qualification.json').write_text(json.dumps(proof,indent=2)+'\n');print(json.dumps(proof))
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('cache',type=Path);a=p.parse_args();emit(a.cache.resolve())
