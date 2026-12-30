"""Copy/check local read-only viewer notices. Does not create or approve a release."""
from __future__ import annotations
import argparse
import hashlib
import json
import stat
import uuid
from pathlib import Path

# Output manifests are writable and older builds replaced them before validation.
# Only reviewed, retired vendor bytes may be removed by a prepare operation.
RETIRED_NOTICES = {
    'licenses/pdfium/libpng.txt': '452390433ba0f88aa3e2b122c647741b72a0c117cd6ed7a329b49785aecb5511',
}


def inventory(output: Path) -> set[str]:
    files = set()

    def visit(path: Path) -> None:
        info = path.lstat()
        if stat.S_ISLNK(info.st_mode) or getattr(info, 'st_file_attributes', 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT:
            raise ValueError(f'Linked license path: {path}')
        if stat.S_ISDIR(info.st_mode):
            for child in path.iterdir():
                visit(child)
        elif stat.S_ISREG(info.st_mode) and info.st_nlink == 1:
            files.add(path.relative_to(output).as_posix())
        else:
            raise ValueError(f'Unsafe license file: {path}')

    directory = output / 'licenses'
    try:
        directory.lstat()
    except FileNotFoundError:
        return files
    visit(directory)
    return files


def check_inventory(actual: set[str], expected: set[str], *, allow_missing: bool = False) -> None:
    extra, missing = actual - expected, expected - actual
    if extra or (missing and not allow_missing):
        raise ValueError(f'License inventory mismatch: expected={len(expected)}, actual={len(actual)}, '
                         f'unexpected={sorted(extra)}, missing={sorted(missing)}')


def write_notice(target: Path, data: bytes) -> None:
    target.parent.mkdir(parents=True, exist_ok=True)
    temporary = target.with_name(target.name + '.' + uuid.uuid4().hex + '.license-copy-tmp')
    stream = temporary.open('xb')
    try:
        with stream:
            stream.write(data)
        temporary.replace(target)
    finally:
        temporary.unlink(missing_ok=True)

PDFIUM_NOTICES = (
    'abseil.txt', 'agg23.txt', 'brotli.txt', 'dragonbox-Apache2-LLVM.txt', 'dragonbox-Boost.txt',
    'fast_float.txt', 'freetype.txt', 'harfbuzz.txt', 'highway.txt', 'icu.txt',
    'lcms.txt', 'libjpeg_turbo.ijg', 'libjpeg_turbo.md', 'libopenjpeg.txt',
    'libyuv.txt', 'llvm-libc.txt', 'pdfium.txt', 'rust-library.html', 'simdutf.txt', 'zlib.txt',
)

# The standard viewer shares out/bin with the application and renders formulas
# with the same MicroTeX code and XITS font. sync_microtex_assets.ps1 owns these
# notices; the standard bundle requires the complete, byte-identical set without
# copying or deleting it as part of the viewer's own 28-file notice bundle.
APP_MATH_NOTICES = {
    'licenses/microtex/LICENSE.txt': 'third_party/microtex/LICENSE',
    'licenses/xits/OFL.txt': 'third_party/microtex/res/xits/OFL.txt',
    'licenses/xits/FONTLOG.txt': 'third_party/microtex/res/xits/FONTLOG.txt',
    'licenses/xits/README.txt': 'third_party/microtex/res/xits/README.txt',
}


def source_files(root: Path, locale: str, variant: str = 'prototype') -> dict[str, Path]:
    guide = 'readonly_viewer_next' if variant == 'prototype' else 'readonly_viewer'
    files = {
        'LICENSE.md': root / 'LICENSE.md',
        'licenses/README.txt': root / f'src/{guide}/licenses_{locale}.txt',
        'licenses/project/LICENSE.md': root / f'docs/{locale}/legal/LICENSE.md',
        'licenses/pdfium/LICENSE': root / 'third_party/pdfium/LICENSE',
        'licenses/md4c/LICENSE.md': root / 'third_party/md4c/LICENSE.md',
    }
    for name in PDFIUM_NOTICES:
        files[f'licenses/pdfium/{name}'] = root / f'third_party/pdfium/licenses/{name}'
    for name in ('gcc/COPYING3.txt', 'gcc/COPYING.RUNTIME.txt', 'winpthreads/COPYING.txt'):
        files[f'licenses/mingw-w64/{name}'] = root / f'third_party/mingw_runtime_licenses/mingw-w64/{name}'
    actual = {p.name for p in (root / 'third_party/pdfium/licenses').iterdir() if p.is_file()}
    if actual != set(PDFIUM_NOTICES):
        raise ValueError('PDFium notice inventory changed or is incomplete; review required')
    return files


def prepare(root: Path, output: Path, locale: str, check: bool, variant: str = 'prototype') -> int:
    if variant not in ('prototype', 'standard'): raise ValueError('Unknown viewer variant')
    root = root.resolve()
    original = output.absolute()
    output = output.resolve()
    if output != original or output == root / 'out' or not output.is_relative_to(root / 'out'):
        raise ValueError('Prototype notice output must stay under this repository\'s out directory')
    sources = source_files(root, locale, variant)
    # Read every mandatory original before touching output. Missing/empty inputs
    # fail the build; originals and an existing bundle remain intact.
    content = {name: source.read_bytes() for name, source in sources.items()}
    for name, data in content.items():
        if not data: raise ValueError(f'Empty required license input: {sources[name]}')
        if not (output / name).resolve().is_relative_to(output):
            raise ValueError(f'Notice destination escapes prototype output: {name}')
    companions = set()
    if variant == 'standard':
        for name, source in APP_MATH_NOTICES.items():
            target = output / name
            if not target.resolve().is_relative_to(output):
                raise ValueError(f'Application notice escapes viewer output: {name}')
            if not target.is_file():
                raise ValueError(f'Application math notice missing: {name}')
            expected_data = (root / source).read_bytes()
            if not expected_data or target.read_bytes() != expected_data:
                raise ValueError(f'Application math notice missing or hash mismatch: {name}')
        companions = set(APP_MATH_NOTICES)
    manifest = {'locale': locale, 'scope': f'local-readonly-viewer-{variant}', 'files': {
        name: {'source': sources[name].relative_to(root).as_posix(), 'sha256': hashlib.sha256(data).hexdigest()}
        for name, data in content.items()}}
    manifest_bytes = (json.dumps(manifest, ensure_ascii=False, indent=2) + '\n').encode('utf-8')
    manifest_name = 'licenses/manifest.json'
    expected = {name for name in content if name.startswith('licenses/')} | companions | {manifest_name}
    actual = inventory(output)
    if not check:
        retired = (actual - expected) & RETIRED_NOTICES.keys()
        check_inventory(actual - retired, expected, allow_missing=True)
        for name in retired:
            if hashlib.sha256((output / name).read_bytes()).hexdigest() != RETIRED_NOTICES[name]:
                raise ValueError(f'Modified retired license preserved: {name}')
            (output / name).unlink()
            print(f'Removed retired license: {name}')
        for name, data in content.items():
            write_notice(output / name, data)
    else:
        check_inventory(actual, expected)
    for name, data in content.items():
        target = output / name
        if not target.is_file() or target.read_bytes() != data:
            raise ValueError(f'License missing or hash mismatch: {name}')
    if not check:
        check_inventory(inventory(output) | {manifest_name}, expected)
        write_notice(output / manifest_name, manifest_bytes)
    if (output / manifest_name).read_bytes() != manifest_bytes:
        raise ValueError(f'License missing or hash mismatch: {manifest_name}')
    return len(content)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--locale', choices=('ja', 'en'), required=True)
    parser.add_argument('--output', type=Path, required=True)
    parser.add_argument('--check', action='store_true')
    parser.add_argument('--variant', choices=('prototype', 'standard'), default='prototype')
    args = parser.parse_args()
    try:
        count = prepare(Path(__file__).resolve().parents[2], args.output, args.locale, args.check, args.variant)
    except (OSError, ValueError) as error:
        parser.exit(1, f'Read-only viewer license check failed: {error}\n')
    print(f'PASS: viewer license files={count}, locale={args.locale}, variant={args.variant}')


if __name__ == '__main__':
    main()
