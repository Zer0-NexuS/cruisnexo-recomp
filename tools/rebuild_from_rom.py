#!/usr/bin/env python3
"""Import a user ROM and rebuild the ROM-free native host. Developer toolchains required."""
from pathlib import Path
import argparse,json,hashlib,shutil
from import_user_rom import import_rom
from build_runtime import build
ROOT=Path(__file__).resolve().parents[1]
def main():
 p=argparse.ArgumentParser(description=__doc__);p.add_argument('rom',type=Path);p.add_argument('destination',type=Path);p.add_argument('--compiler',default='g++');p.add_argument('--vulkan-sdk',type=Path);p.add_argument('--sdl-root',type=Path);p.add_argument('--windows-toolchain',type=Path);p.add_argument('--network-sdk',type=Path);p.add_argument('--prepare-only',action='store_true');a=p.parse_args()
 dest=a.destination.resolve();dest.mkdir(parents=True,exist_ok=True);regions=dest/'user-assets/regions';import_rom(a.rom.resolve(),regions)
 if not a.prepare_only:build(dest/'build',a.compiler,a.vulkan_sdk.resolve() if a.vulkan_sdk else None,a.sdl_root.resolve() if a.sdl_root else None,a.windows_toolchain.resolve() if a.windows_toolchain else None,rom_first=True,network_sdk=a.network_sdk.resolve() if a.network_sdk else None)
 # This manifest records local ROM-derived inputs. They never enter a source ZIP.
 record={'revision':'2.4','user_ROM_sha256':hashlib.sha256(a.rom.read_bytes()).hexdigest(),'regions':str(regions),'runtime_code_generation':'x86-64 native specializations generated locally from validated ROM at launch','compiler_required_for_players':False,'compiler_required_for_developers':True}
 (dest/'LOCAL_REBUILD.json').write_text(json.dumps(record,indent=2)+'\n')
 print('Rebuild prepared. Generated ROM assets and code caches are private local files; do not redistribute them.')
if __name__=='__main__':main()
