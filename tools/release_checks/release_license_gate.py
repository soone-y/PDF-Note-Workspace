#!/usr/bin/env python3
"""Refuse a release set whose distributable folders or ZIPs lack license material."""

from __future__ import annotations

import argparse
import hashlib
import json
import stat
import sys
import zipfile
from pathlib import Path, PurePosixPath, PureWindowsPath


REQUIRED_LICENSE_FILES = (
    "docs/legal/LICENSE.md",
    "docs/legal/THIRD_PARTY_NOTICES.md",
    "licenses/README.txt",
    "licenses/pdfium/LICENSE",
    "licenses/md4c/LICENSE.md",
    "licenses/microtex/LICENSE.txt",
    "licenses/xits/OFL.txt",
    "licenses/xits/FONTLOG.txt",
    "licenses/xits/README.txt",
    "licenses/zlib/LICENSE",
    "licenses/mingw-w64/gcc/COPYING.RUNTIME.txt",
    "licenses/mingw-w64/gcc/COPYING3.txt",
    "licenses/mingw-w64/winpthreads/COPYING.txt",
    "licenses/libreoffice/license.txt",
    "licenses/libreoffice/LICENSE.html",
    "licenses/libreoffice/NOTICE",
)

MATH_FONT = "resources/math/xits/XITSMath-Regular.clm2"
MATH_FONT_SHA256 = "1bf9cbe66a4357d63600e3f8e8415321d9d2f87f1476cd4b7e36bed6534e3042"


def required_license_files(locale: str) -> tuple[str, ...]:
    if locale not in {"ja", "en"}:
        raise ValueError(f"release locale must be ja or en, not {locale!r}")
    return REQUIRED_LICENSE_FILES + ("LICENSE.md", MATH_FONT)


def sha256_bytes(content: bytes) -> str:
    return hashlib.sha256(content).hexdigest()


def validate_release_directory(release_dir: Path, locale: str = "ja") -> list[str]:
    """Check the license contract of one unpacked distribution folder."""
    errors: list[str] = []
    if not release_dir.is_dir():
        return [f"release directory does not exist: {release_dir}"]
    for relative_path in required_license_files(locale):
        path = release_dir / relative_path
        if not path.is_file():
            errors.append(f"required license file is missing: {relative_path}")
        elif path.stat().st_size == 0:
            errors.append(f"required license file is empty: {relative_path}")
    font_path = release_dir / MATH_FONT
    if font_path.is_file() and sha256_bytes(font_path.read_bytes()) != MATH_FONT_SHA256:
        errors.append(f"math font differs from the reviewed XITS resource: {MATH_FONT}")
    return errors


def validate_release_zip(
    release_dir: Path, zip_path: Path, locale: str = "ja", archive_root: str | None = None
) -> list[str]:
    """Require each ZIP to contain byte-identical required license files."""
    errors: list[str] = []
    if not zip_path.is_file() or zip_path.stat().st_size == 0:
        return [f"release ZIP does not exist or is empty: {zip_path}"]
    try:
        with zipfile.ZipFile(zip_path) as archive:
            members: dict[str, list[zipfile.ZipInfo]] = {}
            for entry in archive.infolist():
                name = entry.filename
                parts = name.removesuffix("/").split("/")
                if (entry.orig_filename != name or PureWindowsPath(name).drive or "\\" in name
                        or any(not part.rstrip(" .") or part.endswith((" ", ".")) or ":" in part for part in parts)):
                    errors.append(f"release ZIP contains an unsafe entry: {name}")
                    continue
                members.setdefault(name.removesuffix("/").casefold(), []).append(entry)
            for relative_path in required_license_files(locale):
                directory_path = release_dir / relative_path
                if directory_path.is_symlink() or not directory_path.is_file() or not directory_path.stat().st_size:
                    errors.append(f"missing or empty unpacked license file: {relative_path}")
                    continue
                expected = f"{archive_root or release_dir.name}/{relative_path}"
                matches = members.get(expected.casefold(), [])
                if len(matches) != 1 or matches[0].filename != expected or matches[0].is_dir():
                    errors.append(f"release ZIP is missing required license file: {relative_path} (expected one exact match)")
                    continue
                member = matches[0]
                mode = member.external_attr >> 16
                if member.external_attr & 0x10 or (member.create_system == 3 and stat.S_IFMT(mode) not in (0, stat.S_IFREG)):
                    errors.append(f"release ZIP license is not a regular file: {relative_path}")
                    continue
                if sha256_bytes(archive.read(member)) != sha256_bytes(directory_path.read_bytes()):
                    errors.append(f"release ZIP license file differs from unpacked release: {relative_path}")
    except zipfile.BadZipFile as error:
        errors.append(f"invalid release ZIP: {zip_path} ({error})")
    return errors


def child_path(root: Path, value: object, *, label: str) -> Path:
    if not isinstance(value, str) or not value:
        raise ValueError(f"release-set manifest is missing {label}")
    candidate = (root / value).resolve()
    if root.resolve() not in candidate.parents:
        raise ValueError(f"release-set manifest {label} escapes the release set: {value}")
    return candidate


def validate_release_set(release_set: Path) -> list[str]:
    manifest_path = release_set / "release_set_manifest.json"
    if not manifest_path.is_file():
        return [f"release-set manifest does not exist: {manifest_path}"]
    try:
        manifest = json.loads(manifest_path.read_text(encoding="utf-8-sig"))
        components = manifest["components"]
        zip_roots = manifest.get("zip_roots", {})
        locale = manifest["locale"]
    except (OSError, UnicodeDecodeError, json.JSONDecodeError, KeyError, TypeError) as error:
        return [f"invalid release-set manifest: {manifest_path} ({error})"]

    if not isinstance(components, dict):
        return ["release-set manifest has invalid components"]
    if locale not in ("ja", "en"):
        return ["release-set locale must be ja or en"]
    errors: list[str] = []
    if not isinstance(zip_roots, dict):
        return ["release-set manifest has invalid ZIP root metadata"]
    for label, directory_key, zip_key in (
        ("full", "release", "release_zip"),
        ("Lite", "release_lite", "release_lite_zip"),
    ):
        try:
            release_dir = child_path(release_set, components.get(directory_key), label=f"{label} directory")
            zip_path = child_path(release_set, components.get(zip_key), label=f"{label} ZIP")
        except ValueError as error:
            errors.append(str(error))
            continue
        errors.extend(f"{label}: {error}" for error in validate_release_directory(release_dir, locale))
        archive_root = zip_roots.get(zip_key)
        if archive_root is not None and not isinstance(archive_root, str):
            errors.append(f"{label}: release-set manifest has an invalid ZIP root")
            continue
        errors.extend(f"{label}: {error}" for error in validate_release_zip(release_dir, zip_path, locale, archive_root))
    return errors


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--release-set", type=Path, required=True, help="release set containing release_set_manifest.json")
    args = parser.parse_args(argv)
    errors = validate_release_set(args.release_set)
    if errors:
        print("Release license gate failed:", file=sys.stderr)
        for error in errors:
            print(f"- {error}", file=sys.stderr)
        return 1
    print(f"Release license gate passed: {args.release_set}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
