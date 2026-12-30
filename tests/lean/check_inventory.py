"""Check actual documentation and release inventories against PdfNote.Checks."""
from __future__ import annotations

import json
from pathlib import Path
import re
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT))
from tools.release_checks import dependency_security_gate, release_license_gate

LICENSES = {
    "PDFium": "licenses/pdfium/LICENSE",
    "LibreOffice custom runtime": "licenses/libreoffice/NOTICE",
    "MD4C": "licenses/md4c/LICENSE.md",
    "zlib runtime": "licenses/zlib/LICENSE",
    "MicroTeX": "licenses/microtex/LICENSE.txt",
}


def display_version(name: str, version: str) -> str:
    if name == "MicroTeX":
        return version.removeprefix("openmath ")[:7]
    if name == "MD4C" and "+git." in version:
        return version.split("+git.")[0] + "+git." + version.split("+git.")[1][:7]
    return version


def main() -> None:
    if shutil.which("lake") is None:
        raise SystemExit("Lean verification requires Lake. See tests/lean/README.md")
    checks = ["import PdfNote.Checks", "open PdfNote.Checks", "set_option maxRecDepth 4096"]

    def check(label: str, predicate: str, need: list[str], actual: list[str]) -> None:
        # Only data literals enter Lean. Reject control characters unsupported by this encoding.
        if any(not s.isprintable() for s in need + actual):
            raise ValueError(label)
        args = " ".join(json.dumps(items, ensure_ascii=False) for items in (need, actual))
        checks.append(f"theorem {label} : {predicate} {args} = true := by decide")

    review = ROOT / "tools/release_checks/dependency_security_review.json"
    rows = json.loads(review.read_text(encoding="utf-8-sig"))["components"]
    mandatory = sorted(dependency_security_gate.REQUIRED_COMPONENTS)
    check("reviewed", "sameInventory", mandatory, [row["name"] for row in rows])
    check("mapped", "sameInventory", mandatory, list(LICENSES))
    versions = [row["name"] + "=" + display_version(row["name"], row["local_version"]) for row in rows]
    source = (ROOT / "src/help/help.cpp").read_text(encoding="utf-8-sig")
    referenced = sorted(set(re.findall(r'L"([^"\n]+\.md)"', source)))
    inventories = []
    for lang in ("ja", "en"):
        docs = ROOT / "docs" / lang
        files = sorted(p.relative_to(docs).as_posix() for p in docs.rglob("*.md") if p.stat().st_size)
        inventories.append(files)
        check("help_" + lang, "covered", referenced, files)
        check("legal_" + lang, "covered", ["legal/LICENSE.md", "legal/THIRD_PARTY_NOTICES.md"], files)
        notices = (docs / "legal/THIRD_PARTY_NOTICES.md").read_text(encoding="utf-8-sig")
        intro = notices.split("\n\n")[1]
        found = []
        for name in mandatory:
            marker = name.split()[0]
            match = re.search(re.escape(marker) + r"[^\x60\n]*\x60([^\x60]+)\x60", intro)
            if match:
                found.append(name + "=" + match[1])
        check("versions_" + lang, "sameInventory", versions, found)
        required = list(LICENSES.values()) + ["licenses/xits/OFL.txt", "licenses/mingw-w64/gcc/COPYING.RUNTIME.txt",
                                             "docs/legal/LICENSE.md", "docs/legal/THIRD_PARTY_NOTICES.md"]
        check("licenses_" + lang, "covered", required, list(release_license_gate.required_license_files(lang)))
    check("translations", "sameInventory", *inventories)
    # Preserve the original exact-line contract, including the final newline.
    required_dirs = ["locales/", "tools/localization/", "docs/ja/", "docs/en/"]
    allowlist = ROOT / "docs/internal/public_repo_release_allowlist_2026-11-13.txt"
    entries = allowlist.read_text(encoding="utf-8-sig").split("\n")[:-1]
    check("public_inputs", "covered", required_dirs, [e for e in entries if e in required_dirs])
    check("input_directories", "covered", required_dirs, [e for e in required_dirs if (ROOT / e).is_dir()])

    intro_dir = ROOT / "introduction"
    index = (intro_dir / "index.md").read_text(encoding="utf-8-sig")
    details = ["project_overview.md"] + sorted(p.relative_to(intro_dir).as_posix()
                                              for p in (intro_dir / "core").glob("*.md"))
    links = re.findall(r"\]\(([^)\n]+)\)", index)
    check("intro_links", "sameInventory", details,
          [link for link in links if link == "project_overview.md" or link.startswith("core/")])
    check("intro_files", "covered", details, [link for link in details if (intro_dir / link).is_file()
                                             and (intro_dir / link).stat().st_size])
    # Explicit module targets also check files not yet imported by PdfNote.lean.
    modules = sorted(".".join(p.relative_to(HERE).with_suffix("").parts)
                     for p in (HERE / "PdfNote").rglob("*.lean"))
    subprocess.run(["lake", "build", "PdfNote", *modules], cwd=HERE, check=True)
    subprocess.run(["lake", "env", "lean", "--stdin"], cwd=HERE, check=True,
                   input="\n".join(checks) + "\n", encoding="utf-8")
    print(f"PASS: {len(inventories[0])} document pairs, {len(referenced)} help targets, {len(rows)} reviews, "
          f"{len(details)} introductions, {len(required_dirs)} public inputs, {len(modules)} proof modules")


if __name__ == "__main__":
    main()
