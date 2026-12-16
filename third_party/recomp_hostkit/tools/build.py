#!/usr/bin/env python3
"""Standard-library build route; also see the CMake targets."""
from pathlib import Path
import argparse, subprocess, sys
root=Path(__file__).resolve().parents[1]
p=argparse.ArgumentParser()
p.add_argument('--compiler',default='g++');p.add_argument('--windows',action='store_true')
p.add_argument('--sodium-include',type=Path,required=True);p.add_argument('--sodium-library',type=Path,required=True)
p.add_argument('--all-tests',action='store_true');p.add_argument('--test',action='store_true');p.add_argument('--test-name',choices=['core_tests','session_tests','ui_tests','ui_bridge_tests'],default='core_tests')
p.add_argument('--demo',action='store_true');p.add_argument('--sdl-root',type=Path);p.add_argument('--sdl-library',type=Path);p.add_argument('--sdk-include',type=Path)
p.add_argument('--sanitize',action='store_true');p.add_argument('--run',action='store_true');p.add_argument('--capture-dir',type=Path)
a=p.parse_args()
if a.sanitize and a.windows:p.error('Sanitizer mode is for runnable native tests')
if (a.demo or a.all_tests or a.test_name=='ui_tests') and not a.sdl_root:p.error('SDL3 is required for the demo/UI tests')
if a.capture_dir and (not a.demo or a.windows):p.error('capture-dir requires a runnable native demo')
subprocess.run([sys.executable,str(root/'tools/fingerprint.py')],check=True)
build=root/'build'/('windows' if a.windows else 'native-asan' if a.sanitize else 'native');build.mkdir(parents=True,exist_ok=True)
flags=['-std=c++20','-O2','-g0','-DSODIUM_STATIC','-I'+str(root/'include'),'-I'+str(root/'demo'),'-I'+str(a.sodium_include)]
if a.sanitize:flags+=['-O1','-fsanitize=address,undefined','-fno-omit-frame-pointer']
if a.windows:flags+=['-D_WIN32_WINNT=0x0A00']
if a.sdk_include:flags+=['-isystem',str(a.sdk_include/'c++/v1'),'-isystem',str(a.sdk_include)]
if a.sdl_root:flags+=['-I'+str(a.sdl_root/'include')]
def compile(path):
    obj=build/(path.stem+'.o')
    subprocess.run([a.compiler,*flags,'-c',str(path),'-o',str(obj)],check=True)
    return obj
objects=[compile(root/'src'/(s+'.cpp')) for s in ['game','crypto','messages','rollback','udp','json','service','session']]
objects += [compile(root/'demo/arena.cpp')]
if a.demo or a.all_tests or a.test_name=='ui_tests':objects += [compile(root/'src'/(s+'.cpp')) for s in ['menu','overlay_sdl','input']]
names=['demo'] if a.demo else ['core_tests','session_tests','ui_tests','ui_bridge_tests'] if a.all_tests else [a.test_name]
for name in names:
    source=root/'demo/main.cpp' if name=='demo' else root/'tests'/(name+'.cpp')
    entry=compile(source)
    output=build/(('RecompHostKitDemo' if name=='demo' else name)+('.exe' if a.windows else ''))
    sdl=[str(a.sdl_library or a.sdl_root/'lib/libSDL3.dll.a')] if a.demo or a.all_tests or name=='ui_tests' else []
    extra=['-static','-lws2_32','-liphlpapi','-lbcrypt','-lwinhttp'] if a.windows else ['-pthread']
    if a.sanitize:extra+=['-fsanitize=address,undefined']
    if a.sdl_library and not a.windows:extra+=['-Wl,-rpath-link,'+str(a.sdl_library.resolve().parent)]
    subprocess.run([a.compiler,*map(str,objects),str(entry),str(a.sodium_library),*sdl,*extra,'-o',str(output)],check=True)
    print(output,flush=True)
    if (a.test and not a.windows) or a.run or a.capture_dir:
        subprocess.run([str(output),*(['--capture-dir',str(a.capture_dir)] if a.capture_dir else [])],check=True)
