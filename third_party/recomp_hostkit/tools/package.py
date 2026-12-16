#!/usr/bin/env python3
"""Package editable HostKit source and its licensed Windows dependency SDK."""
from pathlib import Path
import argparse
import hashlib
import json
import zipfile

root = Path(__file__).resolve().parents[1]
parser = argparse.ArgumentParser()
parser.add_argument('--output', type=Path, default=root.parent / 'Recomp_HostKit_Source_1_1.zip')
args = parser.parse_args()
required = ['LICENSE', 'README.md', 'CMakeLists.txt', 'BUILD_WINDOWS.ps1',
            'include/recomp_hostkit/online_ui.hpp', 'docs/FRIEND_CONNECTION.md',
            'src/session.cpp', 'src/rollback.cpp', 'src/service.cpp',
            'service/relay.ts', 'tests/ui_bridge_tests.cpp']
for name in required:
    if not (root / name).is_file():
        raise RuntimeError('Missing source: ' + name)
selected = []
for path in sorted(root.rglob('*')):
    rel = path.relative_to(root)
    if not path.is_file() or any(p in {'build', 'out', '__pycache__', '.git'} for p in rel.parts):
        continue
    if rel.parts[0] == 'windows' or rel.as_posix() == 'package_manifest.json':
        continue
    if path.suffix.lower() in {'.exe', '.o', '.obj', '.pyc', '.bmp'}:
        continue
    if path.is_symlink() or path.read_bytes()[:4] == b'\x7fELF':
        raise RuntimeError('Unexpected executable or symlink: ' + str(rel))
    selected.append((path, rel.as_posix()))
manifest = {'format': 1, 'kit_version': '1.1.0', 'files': [
    {'path': rel, 'bytes': path.stat().st_size,
     'sha256': hashlib.sha256(path.read_bytes()).hexdigest()}
    for path, rel in selected]}
args.output.parent.mkdir(parents=True, exist_ok=True)
with zipfile.ZipFile(args.output, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
    for path, rel in selected:
        archive.write(path, 'RecompHostKit/' + rel)
    archive.writestr('RecompHostKit/package_manifest.json', json.dumps(manifest, indent=2) + '\n')
with zipfile.ZipFile(args.output) as archive:
    if archive.testzip() is not None:
        raise RuntimeError('ZIP CRC verification failed')
    for record in manifest['files']:
        data = archive.read('RecompHostKit/' + record['path'])
        if len(data) != record['bytes'] or hashlib.sha256(data).hexdigest() != record['sha256']:
            raise RuntimeError('Manifest verification failed: ' + record['path'])
print(json.dumps({'path': str(args.output.resolve()), 'bytes': args.output.stat().st_size,
                  'sha256': hashlib.sha256(args.output.read_bytes()).hexdigest()}))
