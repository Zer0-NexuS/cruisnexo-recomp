#!/usr/bin/env python3
"""Reconstruct native assets solely from the user's ZIP. Never downloads ROMs."""
import argparse,hashlib,json,struct,tempfile,zipfile,os,shutil
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
def sha(data):return hashlib.sha256(data).hexdigest()
def validate(path,spec):
 return all((path/(n+'.bin')).is_file() and (path/(n+'.bin')).stat().st_size==x['bytes'] and sha((path/(n+'.bin')).read_bytes())==x['sha256'] for n,x in spec['expected'].items())
def load_members(archive):
 with zipfile.ZipFile(archive) as z:
  if len(z.infolist())>256 or sum(x.file_size for x in z.infolist())>128*1024*1024:raise ValueError('ROM archive exceeds size limit')
  members=[]
  for x in z.infolist():
   if x.is_dir():continue
   if x.file_size>32*1024*1024:raise ValueError('Unexpected ROM chip size')
   data=z.read(x);members.append((Path(x.filename).name,data,sha(data)))
  return members
def resolve(members,rec):
 for name,data,digest in members:
  if len(data)==rec['size'] and digest==rec['sha256']:return data
 suffix=rec['name'].rsplit('.',1)[-1]
 if suffix in ('u18','u19'):
  names=('exotica.'+suffix,'exotica.u'+str(int(suffix[1:])+2));parts={n:d for n,d,h in members if n in names}
  if all(n in parts for n in names):
   data=b''.join(parts[n] for n in names)
   if sha(data)==rec['sha256']:return data
 raise ValueError('Missing or invalid ROM chip: '+rec['name'])
def import_rom(archive,output):
 spec=json.loads((ROOT/'config/rom_import_manifest.json').read_text());members=load_members(archive)
 output.parent.mkdir(parents=True,exist_ok=True)
 # Validate all chips before creating a complete atomic file set.
 resolved=[(reg,[(rec,resolve(members,rec)) for rec in reg['loads']]) for reg in spec['regions']]
 with tempfile.TemporaryDirectory(prefix='rom-import-',dir=output.parent) as temporary:
  staging=Path(temporary)
  for reg,loads in resolved:
   data=bytearray([reg['fill']])*reg['size']
   for rec,chip in loads:
    off=rec['offset'];size=rec['size']
    if rec['interleaved']:
     data[off:off+size*2:4]=chip[0::2];data[off+1:off+size*2:4]=chip[1::2]
    else:data[off:off+size]=chip
   (staging/(reg['name']+'.bin')).write_bytes(data)
  reset=bytearray((staging/'maindata.bin').read_bytes()[:1048576]);struct.pack_into('<I',reset,0,(struct.unpack_from('<I',reset)[0]<<1)&0xffffffff);(staging/'reset_ram.bin').write_bytes(reset)
  if not validate(staging,spec):raise ValueError('Reconstructed ROM regions do not match the supported revision')
  output.mkdir(parents=True,exist_ok=True)
  for p in staging.iterdir():os.replace(p,output/p.name)
  (output/'import.json').write_text(json.dumps(dict(schema=1,revision='2.4',source_sha256=sha(Path(archive).read_bytes()),validated=True),indent=2)+'\n')
 return spec
if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('rom',type=Path);p.add_argument('output',type=Path);a=p.parse_args();import_rom(a.rom,a.output);print('ROM verified; four native asset regions generated locally.')
