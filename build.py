#!/usr/bin/env python3
"""Builds Helitone for the handheld: dist/Helitone.pak, and the same as a zip.

    python3 build.py                  needs zig 0.14 on the path (`mise install` gets it) and nothing else
    python3 build.py --libs FILE      with the libraries' zip that is here already
    python3 build.py --strict         a warning of the compiler is an error, as for a pull request
    python3 build.py --version        what it would build

The app is what is in src/. The libraries under it come compiled, with their headers: libs.json says from where, and they are
fetched once. What else goes onto the card (icons, nx-bridge, the receiver of AirPlay, licences) comes with them.

To go to newer libraries: https://github.com/hydra07/helitone/releases has them, as "Kit"; put the version, address and sum into libs.json."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import pathlib
import shutil
import subprocess
import sys
import urllib.request
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
BUILD, DIST = HERE / 'build', HERE / 'dist'
SAYS = json.loads((HERE / 'pak.json').read_text(encoding='utf-8'))
NAME, VERSION = SAYS['name'], SAYS['version'].lstrip('v')


def libraries(given):
    """The folder of the libraries, unpacked"""
    wanted = json.loads((HERE / 'libs.json').read_text())
    folder = BUILD / f'libs-{wanted["sha256"][:12]}'
    if folder.is_dir() and not given:
        return folder
    if given:
        data = pathlib.Path(given).read_bytes()
    else:
        print(f'fetching {wanted["url"]}', flush=True)
        with urllib.request.urlopen(wanted['url']) as answer:
            data = answer.read()
    if hashlib.sha256(data).hexdigest() != wanted['sha256']:
        sys.exit('these are not the libraries that libs.json names')
    BUILD.mkdir(exist_ok=True)
    packed, half = BUILD / 'libs.zip', BUILD / 'libs-half'
    packed.write_bytes(data)
    shutil.rmtree(half, ignore_errors=True)
    shutil.rmtree(folder, ignore_errors=True)
    with zipfile.ZipFile(packed) as z:
        z.extractall(half)
    next(half.iterdir()).rename(folder)  # all of it is in one folder there
    half.rmdir()
    packed.unlink()
    return folder


def compiled(libs, how, strict):
    sources = sorted((HERE / 'src').rglob('*.c'))
    headers = [*(HERE / 'src').rglob('*.h'), *(libs / 'include').rglob('*.h')]
    folders = [libs / 'include', libs / 'system/include', HERE / 'src', *sorted({h.parent for h in (HERE / 'src').rglob('*.h')})]
    define = {'APP_NAME': f'"{NAME}"', 'APP_VERSION': f'"{VERSION}"', 'GL_GLEXT_PROTOTYPES': '1'}
    command = ['zig', 'cc', '-target', how['target'], *how['flags'], *how['warnings'], *(['-Werror'] if strict else []), f'-ffile-prefix-map={HERE}{os.sep}=',
               *(f'-D{k}={v}' for k, v in define.items()), *(f'-I{f}' for f in folders)]
    note = BUILD / 'command.txt'
    fresh = not note.exists() or note.read_text() != '\n'.join(command)
    newest = max(h.stat().st_mtime for h in headers)
    objects = {s: BUILD / 'obj' / ('_'.join(s.relative_to(HERE / 'src').with_suffix('').parts) + '.o') for s in sources}
    old = [s for s, o in objects.items() if fresh or not o.exists() or o.stat().st_mtime < max(s.stat().st_mtime, newest)]
    (BUILD / 'obj').mkdir(parents=True, exist_ok=True)

    def one(source):
        return subprocess.run([*command, '-c', str(source), '-o', str(objects[source])], capture_output=True, text=True)
    if old:
        print(f'compiling {len(old)} of {len(sources)} files', flush=True)
    note.unlink(missing_ok=True)
    wrong = 0
    with concurrent.futures.ThreadPoolExecutor(os.cpu_count()) as pool:
        for done in pool.map(one, old):
            print(done.stderr, end='', file=sys.stderr)
            wrong += done.returncode != 0
    if wrong:
        sys.exit(f'{wrong} files do not compile')
    note.write_text('\n'.join(command))
    # for an editor with clangd: it finds its way in the headers then
    how_each = [{'directory': str(HERE), 'file': str(s), 'arguments': ['clang', *command[2:], '-c', str(s)]} for s in sources]
    (HERE / 'compile_commands.json').write_text(json.dumps(how_each, indent=1))
    return list(objects.values())


def linked(libs, how, objects):
    program, names = BUILD / 'helitone.elf', BUILD / 'link.txt'
    parts = [*objects, '-Wl,--start-group', *sorted((libs / 'lib/tg5040').glob('*.a')), '-Wl,--end-group', *how['link'], '-Wl,--as-needed',
             f'-L{libs / "system/lib"}', *(f'-l{name}' for name in how['libraries']), '-o', program]
    names.write_text('\n'.join('"' + str(p).replace('\\', '/') + '"' for p in parts))  # a command may not be this long everywhere
    if subprocess.run(['zig', 'cc', '-target', how['target'], f'@{names}']).returncode:
        sys.exit('it does not link')
    return program


def packed(libs, program):
    pak = DIST / f'{NAME}.pak'
    shutil.rmtree(pak, ignore_errors=True)
    shutil.copytree(libs / 'beside', pak)
    for name in ('icons', 'lang'):
        shutil.copytree(libs / 'res' / name, pak / name)
    shutil.copytree(libs / 'licenses', pak / 'licenses')
    shutil.copytree(HERE / 'pak', pak, dirs_exist_ok=True)
    for name in ('NOTICE.txt', 'LICENSE.md'):
        if (HERE / name).is_file():
            shutil.copy(HERE / name, pak)
    shutil.copy(program, pak)
    for path in (p for p in pak.rglob('*') if p.is_file()):
        with path.open('rb') as file:
            if file.read(4).startswith((b'\x7fELF', b'#!')):  # a zip that was unpacked here has lost that
                path.chmod(0o755)
    whole = DIST / f'{NAME}.pak.zip'
    with zipfile.ZipFile(whole, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
        for path in sorted(p for p in pak.rglob('*') if p.is_file()):
            z.write(path, path.relative_to(DIST))
    return whole


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument('--libs', metavar='FILE')
    parser.add_argument('--strict', action='store_true')
    parser.add_argument('--version', action='version', version=f'{NAME} {VERSION}')
    args = parser.parse_args()
    if not shutil.which('zig'):
        sys.exit('there is no zig here: mise install, or https://ziglang.org/download (0.14)')
    libs = libraries(args.libs).resolve()
    how = json.loads((libs / 'build.json').read_text())
    whole = packed(libs, linked(libs, how, compiled(libs, how, args.strict)))
    print(f'{whole.relative_to(HERE)}: {whole.stat().st_size / 1e6:.1f} MB')


if __name__ == '__main__':
    main()
