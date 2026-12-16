#!/usr/bin/env python3
"""Verify and restore the compact development cache from its numbered parts."""
from pathlib import Path,PurePosixPath
import argparse,hashlib,json,os,shutil,tarfile,tempfile

def sha(path):
 h=hashlib.sha256()
 with path.open('rb') as f:
  for data in iter(lambda:f.read(8<<20),b''):h.update(data)
 return h.hexdigest()

def safe(root,name):
 parts=PurePosixPath(name)
 if parts.is_absolute() or '..' in parts.parts:raise ValueError('Unsafe cache path: '+name)
 return root.joinpath(*parts.parts)

def restore(parts_dir,destination,verify_only=False,pristine=False):
 manifest=Path(__file__).parent/'ACTIVE_CACHE_PARTS.json'
 if not manifest.is_file():manifest=Path(__file__).resolve().parents[1]/'config/recovery/ACTIVE_CACHE_PARTS.json'
 metadata=json.loads(manifest.read_text())
 with tempfile.TemporaryDirectory(prefix='cruisn-cache-') as temp:
  archive=Path(temp)/metadata['archive'];whole=hashlib.sha256()
  with archive.open('wb') as output:
   for entry in metadata['parts']:
    source=parts_dir/entry['name'];h=hashlib.sha256();size=0
    with source.open('rb') as f:
     for data in iter(lambda:f.read(8<<20),b''):size+=len(data);h.update(data);whole.update(data);output.write(data)
    if size!=entry['bytes'] or h.hexdigest()!=entry['sha256']:raise ValueError('Part mismatch: '+entry['name'])
  if whole.hexdigest()!=metadata['sha256'] or archive.stat().st_size!=metadata['bytes']:raise ValueError('Combined cache hash mismatch')
  if not verify_only:
   destination.mkdir(parents=True,exist_ok=False)
  aliases={};seen=set();catalog=None
  with tarfile.open(archive,'r|xz') as contents:
   for entry in contents:
    if not entry.isfile():raise ValueError('Unexpected archive entry')
    stream=contents.extractfile(entry)
    if entry.name=='CATALOG.json':
     if catalog is not None:raise ValueError('Repeated catalog')
     catalog=json.loads(stream.read())
     for name,info in catalog['files'].items():
      safe(destination,name);aliases.setdefault(info['sha256'],[]).append((name,info))
     for name in catalog['links']:safe(destination,name)
     continue
    if catalog is None or not entry.name.startswith('blobs/'):raise ValueError('Missing catalog')
    key=entry.name.split('/')[1]
    if key not in aliases or key in seen:raise ValueError('Unknown/repeated payload')
    with tempfile.TemporaryFile() as temporary:
     h=hashlib.sha256();size=0
     for data in iter(lambda:stream.read(8<<20),b''):size+=len(data);h.update(data);temporary.write(data)
     if h.hexdigest()!=key or any(info['bytes']!=size for _,info in aliases[key]):raise ValueError('Payload mismatch')
     if not verify_only:
      for name,info in aliases[key]:
       target=safe(destination,name);target.parent.mkdir(parents=True,exist_ok=True);temporary.seek(0)
       with target.open('xb') as output:shutil.copyfileobj(temporary,output,8<<20)
       target.chmod(info['mode'])
    seen.add(key)
  if set(aliases)!=seen:raise ValueError('Missing payloads')
  if not verify_only:
   # Links are created after all regular files, so no write follows a link.
   for name,value in catalog['links'].items():
    target=safe(destination,name);target.parent.mkdir(parents=True,exist_ok=True)
    for prefix in catalog['source_prefixes']:
     if value.startswith(prefix+'/'):value=str(destination/value[len(prefix)+1:]);break
    if os.path.lexists(target):raise ValueError('Link destination already exists: '+name)
    target.symlink_to(value)
   # These loader JSON files are generated paths, not source inputs. Rebase
   # them after verifying the original stored bytes so another cache root works.
   relocated=[];sdk=destination/'vulkan-deps/root'
   configurations=[sdk/'lvp_absolute.json']
   for folder in ('usr/share/vulkan/icd.d','usr/share/vulkan/explicit_layer.d'):
    configurations.extend((sdk/folder).glob('*.json'))
   for config in configurations:
    if not config.is_file():continue
    data=json.loads(config.read_text());changed=False
    for section in (data.get('ICD'),data.get('layer')):
     if not isinstance(section,dict) or not isinstance(section.get('library_path'),str):continue
     library=sdk/'usr/lib/x86_64-linux-gnu'/Path(section['library_path']).name
     if library.is_file() and section['library_path']!=str(library):section['library_path']=str(library);changed=True
    if changed:config.write_text(json.dumps(data,indent=2)+'\n');relocated.append(config.relative_to(destination).as_posix())
   (destination/'RELOCATED_LOADER_PATHS.json').write_text(json.dumps(relocated,indent=2)+'\n')
   (destination/'ACTIVE_CACHE_CATALOG.json').write_text(json.dumps(catalog,indent=2)+'\n')
   if pristine:
    for name,info in catalog['pristine_MAME_files'].items():
     current=destination/'mame-mame0289'/name;override=destination/'pristine_overrides'/name
     if override.is_file():current.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(override,current);current.chmod(info['mode'])
     if not current.is_file() or sha(current)!=info['sha256']:raise ValueError('Pristine source mismatch: '+name)
  print(json.dumps({'status':'pass','verified_files':len(catalog['files']),'unique_payloads':len(seen),
                    'verify_only':verify_only,'pristine_MAME_source_verified':pristine and not verify_only,
                    'hardware_FPS_verified':False}))

if __name__=='__main__':
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('parts_dir',type=Path);p.add_argument('destination',type=Path)
 p.add_argument('--verify-only',action='store_true');p.add_argument('--pristine-mame',action='store_true');a=p.parse_args()
 restore(a.parts_dir.resolve(),a.destination.resolve(),a.verify_only,a.pristine_mame)
