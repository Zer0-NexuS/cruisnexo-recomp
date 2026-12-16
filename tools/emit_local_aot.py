#!/usr/bin/env python3
"""Optional developer export of C++ specializations from user-generated regions/cache.
The shipped Windows executable uses the local native emitter, not this file.
"""
import argparse,csv,struct
from pathlib import Path
from emit_aot import emit
from import_user_rom import validate
import json,hashlib,tempfile
ROOT=Path(__file__).resolve().parents[1]
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('regions',type=Path);p.add_argument('output',type=Path);p.add_argument('--native-cache',type=Path);a=p.parse_args()
 spec=json.loads((ROOT/'config/rom_import_manifest.json').read_text());assert validate(a.regions,spec),'Unverified ROM regions'
 ram=(a.regions/'reset_ram.bin').read_bytes();variants={(pc,op) for pc,op in enumerate(struct.unpack('<65536I',ram[:65536*4]))}
 if a.native_cache:
  raw=a.native_cache.read_bytes();assert raw[:4]==b'CENX' and len(raw)<=16*1024*1024 and len(raw)>=136 and (len(raw)-136)%8==0
  assert hashlib.sha256(raw[:-64]).hexdigest().encode()==raw[-64:]
  variants.update(struct.iter_unpack('<II',raw[72:-64]))
 a.output.parent.mkdir(parents=True,exist_ok=True)
 with tempfile.TemporaryDirectory() as temporary:
  trace=Path(temporary)/'local.csv'
  with trace.open('w',newline='') as f:
   w=csv.writer(f);w.writerow(['pc','opcode'])
   for pc,op in sorted(variants):w.writerow([f'{pc:06x}',f'{op:08x}'])
  emit(trace,a.output)
 print('Local ROM-derived source generated. Keep it out of redistribution packages.')
if __name__=='__main__':main()
