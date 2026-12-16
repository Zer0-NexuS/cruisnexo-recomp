#!/usr/bin/env python3
"""Incrementally build the native runtime probe without regenerating adapted source."""
from pathlib import Path
import argparse
import subprocess
import shutil
import hashlib
import json
import re
import os

ROOT = Path(__file__).resolve().parents[1]

def file_sha256(path):
    digest=hashlib.sha256()
    with Path(path).open('rb') as source:
        for data in iter(lambda:source.read(8 << 20),b''):digest.update(data)
    return digest.hexdigest()

def artifact_inputs(command,dependencies,env=None):
    executable=shutil.which(command[0],path=(env or os.environ).get('PATH'))
    if not executable:raise FileNotFoundError('Build tool missing: '+command[0])
    paths=set(Path(p).resolve() for p in dependencies)
    paths.add(Path(executable).resolve())
    return {'schema':1,'command':command,'input_sha256':{str(p):file_sha256(p) for p in sorted(paths)}}

def artifact_current(output,inputs):
    record=Path(output).with_suffix(Path(output).suffix+'.inputs.json')
    if not Path(output).is_file() or not record.is_file():return False
    try:previous=json.loads(record.read_text())
    except (OSError,ValueError):return False
    return previous.get('inputs')==inputs and previous.get('output_sha256')==file_sha256(output)

def record_artifact(output,inputs):
    record=Path(output).with_suffix(Path(output).suffix+'.inputs.json')
    temporary=record.with_suffix(record.suffix+'.tmp')
    temporary.write_text(json.dumps({'inputs':inputs,'output_sha256':file_sha256(output)},indent=2)+'\n')
    temporary.replace(record)

def build_artifact(command,output,dependencies,env=None):
    dependencies=list(dependencies);inputs=artifact_inputs(command,dependencies,env)
    if artifact_current(output,inputs):return False
    subprocess.run(command,env=env,check=True)
    if artifact_inputs(command,dependencies,env)!=inputs:
        raise RuntimeError('Build inputs changed during compilation: '+str(output))
    record_artifact(output,inputs);return True

def local_dependencies(source, seen=None):
    """Follow quoted project includes instead of invalidating unrelated objects."""
    if seen is None:
        seen = set()
    source = source.resolve()
    if source in seen:
        return seen
    seen.add(source)
    for name in re.findall(r'^\s*#\s*include\s*"([^"]+)"', source.read_text(), re.MULTILINE):
        candidates = [source.parent / name, ROOT / 'src' / name, ROOT / 'third_party/recomp_hostkit/include' / name]
        included = next((p for p in candidates if p.is_file()), None)
        if included is None:
            raise FileNotFoundError('Missing project include: ' + name)
        local_dependencies(included, seen)
    return seen

def build(destination: Path, compiler: str = "g++", vulkan_sdk: Path | None = None, sdl_root: Path | None = None, windows_toolchain: Path | None = None, driving_probe=False, rom_first=False, network_sdk=None,cabinet_probe=False):
    if cabinet_probe and (sdl_root or windows_toolchain or driving_probe):
        raise ValueError('Cabinet probe is a separate Linux diagnostic')
    if driving_probe and (vulkan_sdk or sdl_root or windows_toolchain):
        raise ValueError('Driving discovery uses a separate CPU diagnostic executable')
    if sdl_root and not vulkan_sdk:
        raise ValueError('The game window requires the Vulkan build')
    rom_first = rom_first or not (ROOT / "src/bootstrap_aot.cpp").exists()
    if rom_first:
        from emit_native_opcode_bindings import emit
        emit()
        from emit_rom_import_spec import emit as emit_spec
        emit_spec()
    destination.mkdir(parents=True, exist_ok=True)
    env = os.environ.copy()
    if windows_toolchain:
        prefix = windows_toolchain / 'root/usr/bin'
        compiler = str(prefix / 'x86_64-w64-mingw32-g++-posix')
        env['PATH'] = str(prefix) + os.pathsep + env['PATH']
    flags = [compiler, "-std=c++20", "-O2", "-g1", "-fwrapv", "-pthread", "-I" + str(ROOT / "src")]
    if rom_first: flags.append("-DCRUISN_ROM_FIRST_RECOMP")
    objects = []
    names = ["c32", "bus", "serialpic", "zeus_adapter", "reference_rasterizer", "gpu_frame_capture", "adsp2104", "dcs2", "dcs_clock_worker", "firewire", "bootstrap_aot", "native_startup", "crash_log", "runtime_main"]
    if rom_first:
        names[names.index("bootstrap_aot")] = "native_opcode_cache"
        names.append("rom_import")
    if vulkan_sdk:
        names += ["vulkan_transfer", "raw_vulkan_renderer"]
    if sdl_root or cabinet_probe:
        names += ["cabinet_link", "lobby_route", "lobby_browser", "rhk_crypto", "rhk_udp", "rhk_service", "rhk_json"]
    if sdl_root:
        names += ["game_host", "window_vulkan", "rhk_menu", "rhk_input", "rhk_overlay_sdl"]
    for name in names:
        source = (ROOT / "third_party/recomp_hostkit/src" / (name[4:] + ".cpp") if name.startswith("rhk_") else ROOT / "src" / (name + ".cpp"))
        variant = ("_cabinet" if cabinet_probe else "_driving" if driving_probe else "_host" if sdl_root else "_vulkan" if vulkan_sdk else "") if name == "runtime_main" else ""
        obj = destination / (name + variant + ".o")
        extra = []
        if driving_probe and name == 'runtime_main':
            extra.append('-DCRUISN_DRIVING_PROBE')
        if vulkan_sdk and name in ("runtime_main", "vulkan_transfer", "window_vulkan"):
            extra = ["-I" + str(vulkan_sdk / "usr/include"), "-pthread"]
            if name == "runtime_main":
                extra.append("-DCRUISN_WITH_VULKAN")
        if sdl_root and (name in ("runtime_main", "game_host", "window_vulkan") or name.startswith("rhk_")):
            extra += ["-I" + str(sdl_root / "include"), "-I" + str(ROOT / "third_party/recomp_hostkit/include"), "-pthread"]
            if name == "runtime_main":
                extra.append("-DCRUISN_WITH_HOSTKIT")
        if sdl_root and (name in ("cabinet_link", "lobby_route", "lobby_browser") or name in ("rhk_crypto", "rhk_service")):
            net_sdk=network_sdk or (ROOT.parent/'cache/net-deps'/('windows/libsodium-win64' if windows_toolchain else 'linux'))
            if not (net_sdk/'include/sodium.h').is_file():raise ValueError('Missing pinned libsodium SDK: '+str(net_sdk))
            extra += ['-DSODIUM_STATIC','-I'+str(net_sdk/'include'),'-I'+str(ROOT/'third_party/recomp_hostkit/include')]
        if cabinet_probe and (name in ("runtime_main","cabinet_link","lobby_route","lobby_browser") or name.startswith("rhk_")):
            net_sdk=network_sdk or (ROOT.parent/'cache/net-deps/linux')
            extra += ['-DCRUISN_CABINET_PROBE','-DSODIUM_STATIC','-I'+str(net_sdk/'include'),'-I'+str(ROOT/'third_party/recomp_hostkit/include')]
        command = [*flags, *extra, "-c", str(source), "-o", str(obj)]
        signature = obj.with_suffix('.command.json')
        inputs=artifact_inputs(command,local_dependencies(source),env)
        if not artifact_current(obj,inputs):
            print("Compiling", name, flush=True)
            build_artifact(command,obj,local_dependencies(source),env)
            signature.write_text(json.dumps(command))
        objects.append(obj)
    executable = destination / ("cruisn_game" if sdl_root else "cruisn_probe_vulkan" if vulkan_sdk else "cruisn_probe")
    if cabinet_probe:
        executable = destination / "cruisn_cabinet_probe"
    if driving_probe:
        executable = destination / 'cruisn_drive_probe'
    if windows_toolchain:
        executable = executable.with_suffix('.exe')
        if vulkan_sdk:
            exports = sorted(set(re.findall(r'\b(vk[A-Za-z0-9_]+)\s*\(', '\n'.join((ROOT / 'src' / name).read_text() for name in (('vulkan_transfer.cpp','window_vulkan.cpp') if sdl_root else ('vulkan_transfer.cpp',))))))
            definition = destination / 'vulkan-1.def'
            content = 'LIBRARY vulkan-1.dll\nEXPORTS\n' + '\n'.join(exports) + '\n'
            if not definition.exists() or definition.read_text() != content:
                definition.write_text(content)
            library = destination / 'libvulkan-1.a'
            build_artifact([str(prefix / 'x86_64-w64-mingw32-dlltool'), '-m', 'i386:x86-64',
                    '-d', str(definition), '-l', str(library)],library,[definition],env)
    # Link keys include object contents, so restored timestamps cannot hide a
    # changed translation unit or an executable from another source version.
    link_flags = ["-pthread"] + (["-l:libvulkan.so.1"] if vulkan_sdk else [])
    if windows_toolchain:
        link_flags = ['-static', '-pthread', '-Wl,-Map=' + str(executable.with_suffix('.map'))] + ([str(destination / 'libvulkan-1.a')] if vulkan_sdk else [])
        if rom_first: link_flags.append('-lcomdlg32')
        if sdl_root:
            link_flags.append('-mwindows')
    if sdl_root:
        link_flags += ([str(sdl_root / 'lib/libSDL3.dll.a')] if windows_toolchain else ["-L" + str(sdl_root / "lib"), "-lSDL3"])
    if sdl_root or cabinet_probe:
        net_sdk=network_sdk or (ROOT.parent/'cache/net-deps'/('windows/libsodium-win64' if windows_toolchain else 'linux'))
        link_flags += [str(net_sdk/'lib/libsodium.a')]
        if windows_toolchain:link_flags += ['-lws2_32','-liphlpapi','-lwinhttp','-lbcrypt','-ladvapi32']
    libraries=[Path(p) for p in link_flags if p.endswith('.a') and Path(p).is_file()]
    if sdl_root and not windows_toolchain:libraries.append(sdl_root/'lib/libSDL3.so')
    build_artifact([compiler, *map(str, objects), *link_flags, "-o", str(executable)],executable,[*objects,*libraries],env)
    if windows_toolchain and sdl_root:
        shutil.copyfile(sdl_root / 'bin/SDL3.dll', destination / 'SDL3.dll')
    if vulkan_sdk:
        defaults = destination / "defaults"
        defaults.mkdir(exist_ok=True)
        shader = defaults / "zeus_frame.spv"
        source=ROOT/'shaders/zeus_frame.comp'
        if build_artifact([str(vulkan_sdk / "usr/bin/glslangValidator"), "-V", "--target-env", "vulkan1.1", "-S", "comp", str(source), "-o", str(shader)],shader,local_dependencies(source)):
            subprocess.run([str(vulkan_sdk / "usr/bin/spirv-val"), "--target-env", "vulkan1.1", str(shader)], check=True)
        for name in ('zeus_geometry','zeus_geometry_native','zeus_geometry_textured','zeus_dispatch','zeus_palette','zeus_resample','zeus_resident_copy','zeus_view','zeus_ui_summary'):
            source=ROOT/'shaders'/(name+'.comp');binary=defaults/(name+'.spv')
            shader_options=['-DZEUS_SCENE_CACHE=0'] if name=='zeus_geometry_native' else []
            if build_artifact([str(vulkan_sdk/'usr/bin/glslangValidator'),'-V','--target-env','vulkan1.1','-S','comp',*shader_options,str(source),'-o',str(binary)],binary,local_dependencies(source)):
                subprocess.run([str(vulkan_sdk/'usr/bin/spirv-val'),'--target-env','vulkan1.1',str(binary)],check=True)
    profile = ROOT / "config/freeplay"
    if profile.exists():
        metadata = json.loads((profile / "profile.json").read_text())
        if metadata.get("freeplay") is not True or (profile / "m48t35").read_bytes()[0x73] != 1:
            raise ValueError("Required Free Play operator preset is disabled")
        defaults = destination / "defaults"
        defaults.mkdir(exist_ok=True)
        for name, expected in metadata["sha256"].items():
            if hashlib.sha256((profile / name).read_bytes()).hexdigest() != expected:
                raise ValueError("Free Play preset hash mismatch: " + name)
            shutil.copyfile(profile / name, defaults / name)
        shutil.copyfile(profile / "profile.json", defaults / "profile.json")
    branding = ROOT / 'config/branding'
    if sdl_root:
        asset = json.loads((branding/'manifest.json').read_text())
        logo = branding/asset['filename']
        if hashlib.sha256(logo.read_bytes()).hexdigest()!=asset['sha256']:
            raise ValueError('Supplied branding asset hash mismatch')
        defaults=destination/'defaults';defaults.mkdir(exist_ok=True)
        shutil.copyfile(logo,defaults/asset['filename'])
    print(executable)

if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination", type=Path)
    parser.add_argument("--compiler", default="g++")
    parser.add_argument("--vulkan-sdk", type=Path)
    parser.add_argument("--sdl-root", type=Path)
    parser.add_argument("--windows-toolchain", type=Path)
    parser.add_argument("--network-sdk", type=Path)
    parser.add_argument("--rom-first", action="store_true")
    parser.add_argument("--driving-probe", action='store_true')
    parser.add_argument("--cabinet-probe", action="store_true")
    args = parser.parse_args()
    build(args.destination.resolve(), args.compiler, args.vulkan_sdk.resolve() if args.vulkan_sdk else None, args.sdl_root.resolve() if args.sdl_root else None, args.windows_toolchain.resolve() if args.windows_toolchain else None, args.driving_probe, args.rom_first, args.network_sdk.resolve() if args.network_sdk else None, args.cabinet_probe)
