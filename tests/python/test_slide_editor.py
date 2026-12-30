"""Exercise the editor with a withdrawn Tk window and substituted file dialogs."""
import gc
from pathlib import Path
import sys
import tempfile
import time
import tkinter as tk
from types import SimpleNamespace
import unittest
from unittest.mock import patch

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools/dev"))
import slide_editor as ui
from test_extract_slides import sample


class EditorTest(unittest.TestCase):
    def setUp(self):
        # Release prior Tk cycles on the owning thread before starting a PDF worker.
        gc.collect()
        tmp = tempfile.TemporaryDirectory(dir=ROOT / "out")
        self.addCleanup(tmp.cleanup)
        self.folder = Path(tmp.name)
        self.path = self.folder / "資料 A.pdf"
        sample(self.path, (6, 4))
        self.root = tk.Tk()
        self.root.withdraw()
        self.addCleanup(self.root.destroy)
        self.editor = ui.Editor(self.root)
        self.addCleanup(self.editor.invalidate)
        self.addCleanup(self.editor.worker.shutdown)
        self.root.update()

    def wait(self):
        deadline = time.monotonic() + 15
        while self.editor.busy and time.monotonic() < deadline:
            self.root.update()
            time.sleep(.01)
        self.assertFalse(self.editor.busy, self.editor.status.get())

    def test_edit_and_save(self):
        e = self.editor
        other = self.folder / "B.pdf"
        sample(other)
        with patch.object(ui.filedialog, "askopenfilenames", return_value=[self.path, other]):
            e.open_button.invoke()
        self.wait()
        self.assertEqual(e.paths, [self.path, other], e.status.get())
        self.assertEqual(list(map(len, e.pages)), [6, 4])
        e.next.invoke()
        self.wait()
        self.assertEqual(e.index, 1)
        e.apply_grid()
        self.assertEqual(len(e.pages[1]), 6)
        e.undo()
        self.assertEqual(len(e.pages[1]), 4)
        e.w, e.h, e.x, e.y = 600, 800, 0, 0
        e.begin_add()
        e.press(SimpleNamespace(x=260, y=700))
        e.release(SimpleNamespace(x=40, y=550))
        self.assertEqual(len(e.pages[1]), 5)
        e.press(SimpleNamespace(x=260, y=700))
        e.release(SimpleNamespace(x=270, y=720))
        self.assertEqual(e.pages[1][-1][2:], [.45, .9])
        e.delete.invoke()
        self.assertEqual(len(e.pages[1]), 4)
        e.files.current(1)
        e.switch(None)
        self.assertEqual(e.files.current(), 0)
        self.assertTrue(e.save.instate(["disabled"]))
        e.generate.invoke()
        self.wait()
        self.assertEqual(e.output_index, 0, e.status.get())
        self.assertEqual(e.slides.size(), 10)
        e.zoom(6)
        self.wait()
        self.assertEqual(e.output_index, 6)
        session = e.generated.folder.parent
        self.assertEqual(session.parent, ui.LOCAL_OUT)
        self.assertFalse((self.folder / "資料 A_slides").exists())
        with patch.object(ui.filedialog, "askdirectory", return_value=str(self.folder)), \
                patch.object(ui.engine, "publish", side_effect=AssertionError("regenerated")):
            for suffix in ("", "_2"):
                e.save.invoke()
                self.wait()
                target = self.folder / ("資料 A_slides"+suffix)
                for name in ui.OUTPUTS:
                    self.assertEqual((target/name).read_bytes(), (e.generated.folder/name).read_bytes())
                with ui.engine.pdf.open(target / "slides.pdf") as doc:
                    self.assertEqual(len(doc), 10)
        e.files.current(1)
        e.switch(None)
        self.wait()
        self.assertEqual(e.path, other)
        self.assertEqual(len(e.pages), 1)
        self.assertFalse(session.exists())

    def test_borders_and_zoom(self):
        e = self.editor
        e.open_files([self.path], 0)
        self.wait()
        original = ui.deepcopy(e.pages)
        edited = [.12, .12, .36, .26]
        e.change([edited] + e.pages[0][1:])
        e.border.invoke()
        self.assertEqual(e.pages[0][0], edited)
        self.assertLess(e.pages[0][1][0], original[0][1][0])
        self.assertLess(e.pages[1][0][0], original[1][0][0])
        e.border.invoke()
        self.assertEqual(e.pages[0][1:], original[0][1:])
        e.inspect.invoke()
        self.wait()
        self.assertIsNotNone(e.preview)
        self.assertEqual(e.selected, 0)
        e.zoom(1)
        self.wait()
        self.assertEqual(e.selected, 1)
        e.remove()
        self.assertEqual(len(e.pages[0]), 6)
        e.inspect.invoke()
        self.assertIsNone(e.preview)
        self.assertEqual(e.pages[0][0], edited)

    def test_cancel_and_changed_source(self):
        e = self.editor
        with patch.object(ui.filedialog, "askopenfilenames", return_value=()):
            e.open_button.invoke()
        self.assertFalse(e.paths)
        e.open_files([self.path], 0)
        self.wait()
        e.generate.invoke()
        self.wait()
        session = e.generated.folder.parent
        with patch.object(ui.filedialog, "askdirectory", return_value=""):
            e.save.invoke()
        self.assertTrue(session.exists())
        e.back.invoke()
        e.apply_grid()
        self.assertFalse(session.exists())
        self.assertTrue(e.save.instate(["disabled"]))
        self.path.write_bytes(self.path.read_bytes()+b"\n")
        e.generate.invoke()
        self.wait()
        self.assertIn("原本が変更", e.status.get())
        self.assertEqual(list(self.folder.iterdir()), [self.path])

    def test_live_detail_without_generation(self):
        e = self.editor
        e.open_files([self.path], 0)
        self.wait()
        e.generate.invoke()
        self.wait()
        session = e.generated.folder.parent
        e.edit()
        e.inspect.invoke()
        self.wait()
        before = e.pages[0][0].copy()
        with patch.object(ui.engine, "publish") as publish, patch.object(ui, "load_page") as load, \
                patch.object(e.canvas, "winfo_width", return_value=900), \
                patch.object(e.canvas, "winfo_height", return_value=640):
            e.fit()
            x, y, r, b = e.coords(before)
            e.press(SimpleNamespace(x=x, y=(y+b)/2))
            end = SimpleNamespace(x=x+9, y=(y+b)/2)
            previous = e.dimensions.get()
            e.motion(end)
            self.assertNotEqual(e.dimensions.get(), previous)
            self.assertEqual(e.pages[0][0], before)
            e.escape(None)
            self.assertEqual(e.dimensions.get(), previous)
            self.assertTrue(session.exists())
            e.press(SimpleNamespace(x=x, y=(y+b)/2))
            e.release(end)
            self.assertFalse(session.exists())
            self.assertTrue(e.save.instate(["disabled"]))
            self.assertGreater(e.pages[0][0][0], before[0])
            self.assertEqual(e.pages[0][0][1:], before[1:])
            e.undo()
            self.assertEqual(e.pages[0][0], before)
            e.nudge("n", 0, 1)
            self.assertAlmostEqual((e.pages[0][0][1]-before[1])*800, .1)
            e.toggle_clean()
            e.arrow(SimpleNamespace(state=1), 1, 0)
            self.assertAlmostEqual((e.pages[0][0][0]-before[0])*600, 1)
            self.assertTrue(e.clean)
            e.toggle_clean()
            publish.assert_not_called()
            load.assert_not_called()
        e.generate.invoke()
        self.wait()
        self.assertEqual(e.output_index, 0, e.status.get())
        e.edit()
        self.assertIsNone(e.preview)

    def test_edge_limits(self):
        box = [.1, .2, .7, .8]
        self.assertEqual(ui.adjust(box, "nw", -1, -1), [0, 0, .7, .8])
        self.assertEqual(ui.adjust(box, "se", 1, 1), [.1, .2, 1, 1])
        thin = ui.adjust(box, "e", -1, 0)
        self.assertGreaterEqual(thin[2]-thin[0], .01)
        moved = ui.adjust(box, "move", -1, 1)
        self.assertAlmostEqual(moved[2]-moved[0], .6)
        self.assertAlmostEqual(moved[3]-moved[1], .6)

    def test_apply_physical_offsets_and_compare(self):
        path = self.folder / "mixed.pdf"
        with ui.engine.pdf.open(self.path) as doc:
            doc[1].set_mediabox(ui.engine.pdf.Rect(0, 0, 720, 900))
            doc.save(path)
        e = self.editor
        e.open_files([path], 0)
        self.wait()
        self.assertEqual(e.sizes, [(600, 800), (720, 900)])
        self.assertTrue(e.pages[1])
        start = ui.deepcopy(e.pages)
        e.inspect.invoke()
        self.wait()
        e.step.set("0.5")
        e.nudge("w", 1, 0)
        e.nudge("s", 0, -1)
        local = ui.deepcopy(e.pages)
        e.overlay.invoke()
        self.assertEqual(len(e.canvas.find_withtag("detected")), len(start[0]))
        self.assertEqual(e.original, start)
        self.assertEqual(e.pages, local)
        e.overlay.invoke()
        self.assertFalse(e.canvas.find_withtag("detected"))
        with patch.object(ui.engine, "publish") as publish, patch.object(ui, "load_page") as load:
            e.batch.invoke()
            self.assertTrue(e.batch.instate(["disabled"]))
            e.batch.invoke()
            for source, result, size in zip(start, e.pages, e.sizes):
                for before, after in zip(source, result):
                    for a, b, length, pt in zip(before, after, size*2, (.5, 0, 0, -.5)):
                        self.assertAlmostEqual((b-a)*length, pt)
            e.undo()
            self.assertEqual(e.pages, local)
            self.assertFalse(e.batch.instate(["disabled"]))
            e.batch.invoke()
            e.nudge("w", 1, 0)
            e.batch.invoke()
            self.assertAlmostEqual((e.pages[1][0][0]-start[1][0][0])*720, 1)
            publish.assert_not_called()
            load.assert_not_called()

    def test_reject_batch_as_a_unit(self):
        e = self.editor
        e.open_files([self.path], 0)
        self.wait()
        e.change([e.pages[0][0], e.pages[0][1], [0, .4, .5, .6]])
        e.inspect.invoke()
        self.wait()
        e.nudge("w", -1, 0)
        local = ui.deepcopy(e.pages)
        e.batch.invoke()
        self.assertEqual(e.pages, local)
        self.assertIn("中止", e.status.get())
        self.assertFalse(e.batch.instate(["disabled"]))

    def test_failed_copy_keeps_preview(self):
        e = self.editor
        e.open_files([self.path], 0)
        self.wait()
        e.generate.invoke()
        self.wait()
        session = e.generated.folder.parent
        with patch.object(ui.filedialog, "askdirectory", return_value=str(self.folder)):
            with patch.object(ui.shutil, "copyfile", side_effect=PermissionError("denied")):
                e.save.invoke()
                self.wait()
            self.assertIn("denied", e.status.get())
            self.assertEqual(list(self.folder.iterdir()), [self.path])
            self.assertTrue(session.exists())
            e.save.invoke()
            self.wait()
            self.assertTrue((self.folder / "資料 A_slides/slides.pdf").exists())
        e.edit()
        e.generate.invoke()
        self.assertEqual(session, e.generated.folder.parent)

    def test_modified_output_requires_regeneration(self):
        e = self.editor
        e.open_files([self.path], 0)
        self.wait()
        e.generate.invoke()
        self.wait()
        session = e.generated.folder.parent
        (e.generated.folder / "layout.json").write_bytes(b"{}")
        with patch.object(ui.filedialog, "askdirectory", return_value=str(self.folder)):
            e.save.invoke()
            self.wait()
        self.assertIn("一致しません", e.status.get())
        self.assertEqual(list(self.folder.iterdir()), [self.path])
        e.generate.invoke()
        self.wait()
        self.assertFalse(session.exists())
        self.assertEqual(e.output_index, 0)
        self.assertTrue(e.save.instate(["!disabled"]))


if __name__ == "__main__":
    unittest.main()
