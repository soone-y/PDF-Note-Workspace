"""Run from the repository root with python -B tests/python/test_extract_slides.py."""
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

import pymupdf as pdf

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/dev"))
from extract_slides import extract, slide_edges


def sample(path, sheets=(6,), border=True):
    with pdf.open() as doc:
        for number, count in enumerate(sheets):
            page = doc.new_page(width=600, height=800)
            for i in range(count):
                x = 32 + i % 2 * 280
                y = 65 + i // 2 * 230 + (i % 2) * 2
                if border and not (number and i == 2):
                    page.draw_rect((x, y, x+256, y+160), color=(.2, .3, .4))
                page.insert_text((x+12, y+28), f"Slide {number*6+i+1}", fontsize=18)
                for j in range(5):
                    page.draw_rect((x+12, y+43+j*22, x+240-j*15, y+55+j*22),
                                   fill=(.1, .45, .65), color=None)
            page.insert_text((290, 785), str(number+1))
        doc.save(path)


class Extraction(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory(dir=ROOT / "out")
        self.addCleanup(tmp.cleanup)
        self.source = Path(tmp.name) / "配布 資料.pdf"
        self.target = self.source.parent / "結果"

    def test_partial_with_missing_frame(self):
        sample(self.source, (6, 4))
        raw = self.source.read_bytes()
        self.assertEqual(extract(self.source, self.target), 10)
        self.assertEqual(self.source.read_bytes(), raw)
        with pdf.open(self.target / "slides.pdf") as doc:
            for i, page in enumerate(doc):
                self.assertEqual(page.get_text().strip(), f"Slide {i+1}")
                self.assertAlmostEqual(page.rect.width, 256, delta=3)
                self.assertTrue(page.get_drawings())
        with pdf.open(self.target / "preview.pdf") as doc:
            self.assertEqual(len(doc), 2)

    def test_gutters(self):
        sample(self.source, border=False)
        self.assertEqual(extract(self.source, self.target), 6)

    def test_printed_number_is_outside_slide(self):
        for ratio in (16/9, 4/3, 16/10):
            with self.subTest(ratio=ratio), pdf.open() as doc:
                page = doc.new_page(width=400, height=500)
                right = 30 + 180*ratio
                page.draw_rect((30, 30, right, 210), fill=(1, 1, 1), color=None)
                page.insert_text((35, 200), "42")
                page.insert_text((30, 227), "9")
                boxes = [[25/400, 25/500, (right+3)/400, 234/500]]
                self.assertFalse(slide_edges(page, boxes))
                x, y, r, b = boxes[0]
                clip = pdf.Rect(x*400, y*500, r*400, b*500)
                self.assertEqual(page.get_text(clip=clip).strip(), "42")
                self.assertAlmostEqual(clip.width/clip.height, ratio, places=5)
                page.insert_text((70, 227), "Caption")
                wider = [[25/400, 25/500, (right+3)/400, 234/500]]
                original = wider[0].copy()
                slide_edges(page, wider)
                self.assertEqual(wider[0], original)

    def test_rotation(self):
        with pdf.open() as doc:
            page = doc.new_page(width=800, height=600)
            page.insert_text((50, 500), "First")
            page.insert_text((50, 100), "Second")
            page.set_rotation(90)
            doc.save(self.source)
        extract(self.source, self.target, (2, 1))
        with pdf.open(self.target / "slides.pdf") as doc:
            self.assertEqual([p.get_text().strip() for p in doc], ["First", "Second"])

    def test_publish_failure(self):
        sample(self.source)
        with patch.object(Path, "rename", side_effect=PermissionError):
            with self.assertRaises(PermissionError):
                extract(self.source, self.target)
        self.assertEqual(list(self.source.parent.iterdir()), [self.source])

    def test_manual_and_validation(self):
        sample(self.source)
        self.assertEqual(extract(self.source, self.target, (2, 3)), 6)
        layout = self.target / "layout.json"
        data = json.loads(layout.read_text())
        data["pages"][0] = [[.05, .08, .49, .29]]
        layout.write_text(json.dumps(data))
        other = self.target.parent / "corrected"
        self.assertEqual(extract(self.source, other, layout=layout), 1)
        data["pages"][0][0][0] = -1
        layout.write_text(json.dumps(data))
        bad = self.target.parent / "bad"
        with self.assertRaises(ValueError):
            extract(self.source, bad, layout=layout)
        self.assertFalse(bad.exists())

    def test_no_overwrite_or_empty_detection(self):
        sample(self.source, (0,))
        raw = self.source.read_bytes()
        with self.assertRaises(FileExistsError):
            extract(self.source, self.source)
        with self.assertRaises(ValueError):
            extract(self.source, self.target)
        self.assertEqual(self.source.read_bytes(), raw)
        self.assertFalse(self.target.exists())


if __name__ == "__main__":
    unittest.main()
