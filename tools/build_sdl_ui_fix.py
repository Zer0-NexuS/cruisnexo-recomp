#!/usr/bin/env python3
"""Rebuild a private SDL runtime with per-frame Vulkan vertex storage."""
from pathlib import Path
import argparse,hashlib,json,os,shutil,subprocess
ROOT=Path(__file__).resolve().parents[1]
def sha(p):return hashlib.sha256(p.read_bytes()).hexdigest()
def build(cache,platform):
    work=cache/'sdl-fixed';source=work/'source';patch=ROOT/'third_party/sdl_game_fixes/vulkan-frame-vertices.patch';meta=json.loads((patch.parent/'manifest.json').read_text());relative=Path('src/render/vulkan/SDL_render_vulkan.c')
    if not source.exists():
        original=cache/'host-deps/src/SDL3-3.4.20'
        if sha(original/relative)!=meta['upstream_file_sha256']:raise ValueError('Wrong pinned SDL source')
        shutil.copytree(original,source);subprocess.run(['patch','-p1','--batch','-i',str(patch)],cwd=source,check=True)
    if sha(source/relative)!=meta['patched_file_sha256']:raise ValueError('Private SDL patch differs')
    cmake=cache/'host-deps/root/usr/bin/cmake';prefix=work/platform;obj=work/(platform+'-build');env=os.environ.copy();env['LD_LIBRARY_PATH']=str(cache/'host-deps/root/usr/lib/x86_64-linux-gnu')
    args=[str(cmake),'-S',str(source),'-B',str(obj),'-DCMAKE_BUILD_TYPE=Release','-DCMAKE_INSTALL_PREFIX='+str(prefix),'-DCMAKE_INSTALL_LIBDIR=lib','-DSDL_SHARED=ON','-DSDL_STATIC=OFF','-DSDL_TEST_LIBRARY=OFF','-DSDL_TESTS=OFF','-DSDL_EXAMPLES=OFF','-DSDL_VULKAN=ON']
    if platform=='linux':
        ref=cache/'reference-deps/root';env['PKG_CONFIG_SYSROOT_DIR']=str(ref);env['PKG_CONFIG_LIBDIR']=':'.join(str(ref/n) for n in ('usr/lib/x86_64-linux-gnu/pkgconfig','usr/share/pkgconfig'))
        args+=['-DCMAKE_PREFIX_PATH='+str(ref/'usr'),'-DSDL_X11=ON','-DSDL_X11_XTEST=OFF','-DSDL_WAYLAND=OFF','-DSDL_KMSDRM=OFF']
    else:
        tc=cache/'windows-deps/root/usr/bin';env['PATH']=str(tc)+':'+env['PATH']
        args+=['-DCMAKE_SYSTEM_NAME=Windows','-DCMAKE_C_COMPILER='+str(tc/'x86_64-w64-mingw32-gcc-posix'),'-DCMAKE_CXX_COMPILER='+str(tc/'x86_64-w64-mingw32-g++-posix'),'-DCMAKE_RC_COMPILER='+str(tc/'x86_64-w64-mingw32-windres'),'-DCMAKE_SHARED_LINKER_FLAGS=-static-libgcc -static-libstdc++','-DCMAKE_RC_FLAGS=--preprocessor='+str(tc/'x86_64-w64-mingw32-gcc-posix')+' --preprocessor-arg=-E --preprocessor-arg=-xc --preprocessor-arg=-DRC_INVOKED']
    subprocess.run(args,env=env,check=True);subprocess.run([str(cmake),'--build',str(obj),'--parallel','4'],env=env,check=True);subprocess.run([str(cmake),'--install',str(obj)],env=env,check=True)
    lib=prefix/('lib/libSDL3.so.0' if platform=='linux' else 'bin/SDL3.dll');receipt={'status':'built','platform':platform,'patch_sha256':sha(patch),'patched_file_sha256':sha(source/relative),'library_sha256':sha(lib),'configure':args}
    (work/(platform+'_receipt.json')).write_text(json.dumps(receipt,indent=2)+'\n');print(json.dumps(receipt))
if __name__=='__main__':
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('cache',type=Path);p.add_argument('--platform',choices=('linux','windows'),required=True);a=p.parse_args();build(a.cache.resolve(),a.platform)
