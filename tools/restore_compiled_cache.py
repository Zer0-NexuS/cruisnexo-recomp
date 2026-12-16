#!/usr/bin/env python3
"""Verify/install the matching object cache and patched SDL with Unix modes."""
from pathlib import Path,PurePosixPath
import argparse,hashlib,json,os,zipfile

def restore(archive,destination,sdk_only=False):
 destination.mkdir(parents=True,exist_ok=True);count=0
 with zipfile.ZipFile(archive) as source:
  if source.testzip() is not None:raise ValueError('Compiled-cache CRC failure')
  manifest=json.loads(source.read('REBUILD_CACHE_SHA256.json'))
  for name,digest in manifest['sha256'].items():
   relative=PurePosixPath(name)
   if relative.is_absolute() or '..' in relative.parts or relative.parts[0] not in ('runtime-build','windows-build','sdl-fixed'):raise ValueError('Unexpected cache path')
   data=source.read(name)
   if hashlib.sha256(data).hexdigest()!=digest:raise ValueError('Compiled-cache hash mismatch: '+name)
   if sdk_only and relative.parts[0]!='sdl-fixed':continue
   target=destination.joinpath(*relative.parts)
   if not target.resolve().is_relative_to(destination.resolve()):raise ValueError('Cache path follows an outside link')
   target.parent.mkdir(parents=True,exist_ok=True);temporary=target.with_name(target.name+'.restore-tmp')
   with temporary.open('xb') as output:output.write(data)
   temporary.chmod(manifest['modes'][name]);os.replace(temporary,target);count+=1
 (destination/'RESTORED_COMPILED_CACHE.json').write_text(json.dumps(manifest,indent=2)+'\n')
 print(json.dumps({'status':'pass','verified_installed_files':count,'sdk_only':sdk_only,
                   'source_version':manifest['source_version'],'hardware_FPS_verified':False}))

if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('archive',type=Path);p.add_argument('destination',type=Path);p.add_argument('--sdk-only',action='store_true');a=p.parse_args()
 restore(a.archive.resolve(),a.destination.resolve(),a.sdk_only)
