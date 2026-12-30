"""Local checks for tools/dev/slide_native/build.ps1 -Locale ja -WithEditorTests."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile
import unittest

import pymupdf as pdf

ROOT = Path(__file__).resolve().parents[2]
EXE = ROOT / "out/slide-native/ja/slide_editor.exe"


class NativeSlides(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=ROOT / "out")
        self.addCleanup(tmp.cleanup)
        self.source = Path(tmp.name) / "資料 A.pdf"
        self.target = Path(tmp.name) / "分割.pdf"

    def extract(self, success=True):
        before = self.source.read_bytes()
        result = subprocess.run([EXE, "--extract", self.source, self.target], timeout=20)
        self.assertEqual(result.returncode, 0 if success else 1)
        self.assertEqual(self.source.read_bytes(), before)

    def handout(self):
        with pdf.open() as doc:
            for count in (6, 2):
                page = doc.new_page(width=600, height=800)
                for i in range(count):
                    x, y = 25+290*(i%2), 55+230*(i//2)
                    page.draw_rect((x, y, x+256, y+144), fill=(1, 1, 1), color=None)
                    page.insert_text((x+20, y+75), f"Slide {i+1}")
                    page.insert_text((x, y+162), str(i+1))
                    if count == 2:
                        page.draw_rect((x, y, x+256, y+144), width=2)
            doc.save(self.source)

    def test_editor(self):
        self.handout()
        before = self.source.read_bytes()
        subprocess.run([EXE.with_name("editor_tests.exe"), self.source, self.source.parent],
                       check=True, timeout=30)
        self.assertEqual(before, self.source.read_bytes())
        for suffix in ("", "_2"):
            bundle = self.source.parent / (self.source.stem + "_slides" + suffix)
            layout = json.loads((bundle / "layout.json").read_text())
            self.assertEqual(layout["sha256"], hashlib.sha256(before).hexdigest())
            self.assertEqual(list(map(len, layout["pages"])), [6, 2])
            self.assertAlmostEqual(layout["pages"][0][0][0] * 600, 25.5)
            with pdf.open(bundle / "preview.pdf") as guide:
                self.assertEqual(len(guide), 2)
                self.assertIn("8", guide[1].get_text().split())
            with pdf.open(bundle / "slides.pdf") as slides:
                self.assertEqual(len(slides), 8)
                self.assertAlmostEqual(slides[0].rect.width, 255.5)

    def test_frames_text_order_and_existing_output(self):
        self.handout()
        self.extract()
        with pdf.open(self.target) as output:
            self.assertEqual(len(output), 8)
            for i, page in enumerate(output):
                self.assertEqual(page.get_text().strip(), f"Slide {i%6+1}")
                self.assertAlmostEqual(page.rect.width, 256 if i<6 else 253.7, places=2)
        saved = self.target.read_bytes()
        self.extract(False)
        self.assertEqual(self.target.read_bytes(), saved)

    def test_image_gutters(self):
        with pdf.open() as doc:
            page = doc.new_page(width=600, height=800)
            image = pdf.Pixmap(pdf.csRGB, (0, 0, 240, 140), False)
            image.clear_with(80)
            for y in (60, 300, 540):
                for x in (30, 320):
                    page.insert_image((x, y, x+240, y+140), pixmap=image)
            doc.save(self.source)
        self.extract()
        with pdf.open(self.target) as output:
            self.assertEqual(len(output), 6)

    def test_reject_invalid_and_rotated_pdf(self):
        self.source.write_bytes(b"invalid")
        self.extract(False)
        self.assertFalse(self.target.exists())
        with pdf.open() as doc:
            doc.new_page().set_rotation(90)
            doc.save(self.source)
        self.extract(False)
        self.assertFalse(self.target.exists())


if __name__ == "__main__":
    unittest.main()
