"""Interactive slide inspection. Run directly or launch extract_slides.py without arguments."""
from concurrent.futures import ThreadPoolExecutor
from copy import deepcopy
import hashlib
from pathlib import Path
import shutil
import tempfile
import tkinter as tk
from tkinter import filedialog, ttk

from PIL import Image, ImageTk

import extract_slides as engine


def load_page(path, index, known_digest=None, box=None):
    with engine.open_source(path) as (doc, digest):
        if known_digest and digest != known_digest:
            raise ValueError("原本が変更されました。PDFを選択し直してください。")
        layout = None
        if not known_digest:
            pages, borders = engine.detect_layout(doc)
            sizes = [(p.rect.width, p.rect.height) for p in doc]
            layout = pages, borders, sizes
        page = doc[index]
        clip = page.rect
        if box:
            l, t, r, b = box
            dx, dy = (r-l)*.12, (b-t)*.16
            clip = engine.pdf.Rect((l-dx)*clip.width, (t-dy)*clip.height,
                                   (r+dx)*clip.width, (b+dy)*clip.height) & page.rect
        scale = (2600 if box else 1800) / max(clip.width, clip.height)
        pix = page.get_pixmap(matrix=engine.pdf.Matrix(scale, scale), clip=clip, annots=False)
        size = (page.rect.width, page.rect.height)
        return (digest, layout, Image.frombytes("RGB", (pix.width, pix.height), pix.samples),
                size, (pix.x, pix.y, scale))


OUTPUTS = ("slides.pdf", "preview.pdf", "layout.json")
LOCAL_OUT = Path(__file__).resolve().parents[2] / "out"


def file_hash(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").digest()


class Generated:
    """One immutable output set, owned by this editor until it is invalidated."""

    def __init__(self, path, digest, pages):
        LOCAL_OUT.mkdir(exist_ok=True)
        if LOCAL_OUT.resolve() != LOCAL_OUT:
            raise ValueError("一時出力先が別の場所を参照しています。")
        self.session = tempfile.TemporaryDirectory(dir=LOCAL_OUT, prefix="slide-preview-")
        self.folder = Path(self.session.name) / "result"
        try:
            with engine.open_source(path) as (doc, current):
                if current != digest:
                    raise ValueError("原本が変更されたため生成を中止しました。")
                data = engine.validate_layout(doc, digest, pages)
                self.count = engine.publish(doc, self.folder, data)
            self.hashes = {name: file_hash(self.folder / name) for name in OUTPUTS}
            self.first = self.read(0)
        except Exception:
            self.close()
            raise

    def close(self):
        self.session.cleanup()

    def read(self, number):
        with engine.pdf.open(self.folder / "slides.pdf") as doc:
            page = doc[number]
            scale = 1800 / max(page.rect.width, page.rect.height)
            pix = page.get_pixmap(matrix=engine.pdf.Matrix(scale, scale))
            return Image.frombytes("RGB", (pix.width, pix.height), pix.samples)

    def copy_to(self, path, parent):
        if parent.resolve().is_relative_to(Path(self.session.name)):
            raise ValueError("一時生成先の外を選んでください。")
        base = path.stem + "_slides"
        target = parent / base
        suffix = 2
        while target.exists():
            target = parent / f"{base}_{suffix}"
            suffix += 1
        with tempfile.TemporaryDirectory(dir=parent) as staging:
            folder = Path(staging)
            for name, expected in self.hashes.items():
                shutil.copyfile(self.folder / name, folder / name)
                if file_hash(folder / name) != expected:
                    raise ValueError("生成結果とコピーが一致しません。再生成してください。")
            folder.rename(target)
        return target, self.count


def resize_box(start, end):
    x, y = start
    r, b = end
    return [min(x, r), min(y, b), max(x, r), max(y, b)]


NO_CHANGE = (0., 0., 0., 0.)


def shifted(box, delta, size):
    """Apply physical edge offsets without silently clamping a recipient."""
    edges = [v + d/length for v, d, length in zip(box, delta, size*2)]
    if min(edges) < -1e-10 or max(edges) > 1+1e-10:
        return None
    l, t, r, b = [max(0., min(1., v)) for v in edges]
    if r-l < .01 or b-t < .01:
        return None
    return [l, t, r, b]


def adjust(box, handle, dx, dy):
    l, t, r, b = box
    if handle == "move":
        dx = max(-l, min(1-r, dx))
        dy = max(-t, min(1-b, dy))
        return [l+dx, t+dy, r+dx, b+dy]
    if "w" in handle:
        l = max(0, min(r-.010001, l+dx))
    if "e" in handle:
        r = min(1, max(l+.010001, r+dx))
    if "n" in handle:
        t = max(0, min(b-.010001, t+dy))
    if "s" in handle:
        b = min(1, max(t+.010001, b+dy))
    return [l, t, r, b]


class Editor:
    def __init__(self, root):
        self.root = root
        root.title("スライド切り出し")
        root.geometry("1060x760")
        root.minsize(820, 640)
        root.configure(bg="#edf1f5")
        self.worker = ThreadPoolExecutor(max_workers=1)
        self.busy = False
        self.paths = []
        self.history = []
        self.image = self.drag = self.selected = None
        self.preview = None
        self.generated = self.output_index = None
        self.status = tk.StringVar(value="PDFを選択してください。複数のファイルをまとめて選べます。")
        self.summary = tk.StringVar(value="資料が選択されていません")
        self.buttons = []
        style = ttk.Style()
        style.configure("TButton", padding=(8, 3))
        header = tk.Frame(root, bg="#173147", padx=16, pady=12)
        header.pack(fill="x")
        tk.Label(header, text="スライド切り出し", font=("Yu Gothic UI", 15, "bold"),
                 bg="#173147", fg="white").pack(side="left", padx=(0, 20))
        self.open_button = ttk.Button(header, text="PDFを選択…", command=self.choose)
        self.open_button.pack(side="left")
        self.files = ttk.Combobox(header, state="disabled", width=32)
        self.files.pack(side="left", padx=10, expand=True, fill="x")
        self.files.bind("<<ComboboxSelected>>", self.switch)
        self.save = ttk.Button(header, text="保存…", command=self.save_as)
        self.save.pack(side="right")
        self.generate = ttk.Button(header, text="生成", command=self.generate_pdf)
        self.generate.pack(side="right", padx=(0, 6))
        tk.Label(root, textvariable=self.status, bg="#fff", fg="#174861",
                 anchor="w", padx=14, pady=9, wraplength=780).pack(side="bottom", fill="x")
        self.panel = panel = tk.Frame(root, bg="white", padx=15, pady=7)
        panel.pack(side="right", fill="y")

        def label(text):
            tk.Label(panel, text=text, bg="white", fg="#173147", justify="left",
                     anchor="w").pack(fill="x", pady=(9, 4))

        def button(text, action, parent=panel):
            item = ttk.Button(parent, text=text, command=action)
            item.pack(fill="x", pady=2, side="top" if parent == panel else "left", expand=True)
            self.buttons.append(item)
            return item

        tk.Label(panel, textvariable=self.summary, bg="white", fg="#126960",
                 font=("Yu Gothic UI", 11, "bold")).pack()
        nav = tk.Frame(panel, bg="white")
        nav.pack(fill="x", pady=6)
        self.prev = button("前へ", lambda: self.goto(self.index-1), nav)
        self.page = ttk.Combobox(nav, width=5, state="disabled")
        self.page.pack(side="left", padx=3)
        self.page.bind("<<ComboboxSelected>>", lambda e: self.goto(self.page.current()))
        self.next = button("次へ", lambda: self.goto(self.index+1), nav)
        self.inspect = button("拡大して微調整", self.zoom)
        self.border = button("外枠線を含める（全ページ）", self.toggle_border)
        label("このページの枠")
        self.grid = ttk.Combobox(panel, state="readonly", values=[
            "1列 × 1行", "1列 × 2行", "1列 × 3行", "2列 × 1行", "2列 × 2行",
            "2列 × 3行", "3列 × 2行", "2列 × 4行", "3列 × 3行", "3列 × 4行"])
        self.grid.current(5)
        self.grid.pack(fill="x", pady=3)
        button("均等に分割", self.apply_grid)
        button("自動検出に戻す", lambda: self.change(self.original[self.index]))
        button("この配置を全ページに適用", self.apply_all)
        label("辺・四隅でサイズ変更　枠外で追加\nダブルクリックで微調整")
        self.add = button("新しい枠を描く", self.begin_add)
        self.delete = button("選択した枠を削除", self.remove)
        self.undo_button = button("元に戻す   Ctrl+Z", self.undo)
        label("番号順に出力します。\n枠外の情報はPDF内に残ります。\n注釈とリンクは転記されません。")
        self.build_detail()
        self.viewer = tk.Frame(root, bg="white", padx=15, pady=12)
        self.position = tk.StringVar()
        tk.Label(self.viewer, textvariable=self.position, bg="white", fg="#126960",
                 font=("Yu Gothic UI", 11, "bold")).pack(pady=(0, 10))
        self.back = ttk.Button(self.viewer, text="枠の編集に戻る", command=self.edit)
        self.back.pack(fill="x", pady=(0, 10))
        tk.Label(self.viewer, text="出力順　　　　元のページ", bg="white", fg="#173147").pack()
        scroll = ttk.Scrollbar(self.viewer)
        scroll.pack(side="right", fill="y")
        self.slides = tk.Listbox(self.viewer, width=23, activestyle="none", exportselection=False,
                                selectbackground="#126960", selectforeground="white",
                                relief="flat", font=("Yu Gothic UI", 11), yscrollcommand=scroll.set)
        scroll.configure(command=self.slides.yview)
        self.slides.pack(fill="both", expand=True)
        self.slides.bind("<<ListboxSelect>>", self.pick_slide)
        self.canvas = tk.Canvas(root, bg="#e3e9ef", highlightthickness=0)
        self.canvas.pack(fill="both", expand=True)
        self.canvas.bind("<Configure>", self.fit)
        self.canvas.bind("<Button-1>", self.press)
        self.canvas.bind("<B1-Motion>", self.motion)
        self.canvas.bind("<ButtonRelease-1>", self.release)
        root.bind("<Control-z>", lambda e: self.undo())
        root.bind("<Delete>", lambda e: self.remove())
        self.canvas.bind("<Motion>", self.hover)
        self.canvas.bind("<Double-Button-1>", self.double_click)
        self.canvas.bind("<space>", lambda e: self.toggle_clean() if self.detail_active else None)
        for key, x, y in (("Left", -1, 0), ("Right", 1, 0), ("Up", 0, -1), ("Down", 0, 1)):
            self.canvas.bind(f"<{key}>", lambda e, x=x, y=y: self.arrow(e, x, y))
        root.bind("<Escape>", self.escape)
        root.bind("<Left>", lambda e: self.zoom(-1) if self.preview else None)
        root.bind("<Right>", lambda e: self.zoom(1) if self.preview else None)
        root.protocol("WM_DELETE_WINDOW", self.close)
        self.confirm = None
        self.dirty = self.drawing = False
        self.controls()
        self.fit()

    def controls(self):
        active = self.image is not None and not self.busy
        self.open_button.configure(state="disabled" if self.busy else "normal")
        self.files.configure(state="readonly" if active else "disabled")
        viewing = self.output_index is not None
        self.generate.configure(text="再生成" if viewing else "プレビュー" if self.generated else "生成",
                                state="normal" if active else "disabled")
        self.save.configure(state="normal" if active and self.generated else "disabled")
        self.back.configure(state="normal" if active else "disabled")
        self.slides.configure(state="disabled" if self.busy else "normal")
        self.grid.configure(state="readonly" if active and not self.preview else "disabled")
        self.page.configure(state="readonly" if active else "disabled")
        for button in self.buttons:
            button.configure(state="normal" if active else "disabled")
        for item in self.detail_buttons:
            item.configure(state="normal" if active else "disabled")
        self.inspect.configure(text="枠の編集に戻る" if self.preview else "拡大して微調整")
        if active and self.preview:
            if self.detail_active:
                self.update_batch()
            for button in self.buttons:
                if button != self.inspect:
                    button.configure(state="disabled")
            self.page.configure(state="disabled")
            return
        if active:
            include = self.can_include()
            self.border.configure(text="外枠線を含める（全ページ）" if include
                                  else "外枠線を除く（全ページ）")
            if not include and not self.border_updates():
                self.border.configure(text="外枠線の検出なし")
                self.border.configure(state="disabled")
            if not self.pages[self.index]:
                self.inspect.configure(state="disabled")
            self.summary.set(f"{self.index+1} / {len(self.pages)} ページ　計 {sum(map(len, self.pages))} 枚")
            for button, enabled in [(self.prev, self.index > 0), (self.next, self.index+1 < len(self.pages)),
                                    (self.delete, self.selected is not None), (self.undo_button, self.history)]:
                if not enabled:
                    button.configure(state="disabled")

    def run(self, message, work, done):
        self.cancel_drag()
        self.busy = True
        self.confirm = None
        self.controls()
        self.status.set(message)
        future = self.worker.submit(work)

        def wait():
            if not future.done():
                self.root.after(60, wait)
                return
            self.busy = False
            try:
                done(future.result())
            except Exception as error:
                self.status.set(f"処理できませんでした　{error}")
                if self.paths:
                    self.files.current(self.file_index)
                    self.page.current(self.index)
                    if self.output_index is not None:
                        self.mark_slide()
            self.controls()
        self.root.after(60, wait)

    def discard(self, action):
        if self.dirty and self.confirm != action:
            self.confirm = action
            self.status.set("未保存の変更があります。破棄する場合は同じ操作をもう一度行ってください。")
            return False
        self.confirm = None
        return True

    def close(self):
        if not self.busy and self.discard("close"):
            self.invalidate()
            self.worker.shutdown(wait=False)
            self.root.destroy()

    def choose(self):
        if self.busy or not self.discard("open"):
            return
        paths = filedialog.askopenfilenames(parent=self.root, title="配布資料を選択",
                                            filetypes=[("PDF", "*.pdf")])
        if paths:
            self.open_files(list(map(Path, paths)), 0)

    def switch(self, event):
        index = self.files.current()
        self.files.current(self.file_index)
        if index != self.file_index and self.discard(("switch", index)):
            self.open_files(self.paths, index)

    def open_files(self, paths, index):
        def loaded(result):
            self.invalidate()
            self.digest, (self.original, self.borders, self.sizes), self.image, self.page_size, _ = result
            self.pages = deepcopy(self.original)
            self.pending = [[NO_CHANGE]*len(boxes) for boxes in self.pages]
            self.paths, self.file_index = paths, index
            self.path = paths[index]
            self.files.configure(values=[p.name for p in paths])
            self.files.current(index)
            self.page.configure(values=list(range(1, len(self.pages)+1)))
            self.history.clear()
            self.dirty = False
            self.show(0, self.image)
        self.run("スライドを検出しています…", lambda: load_page(paths[index], 0), loaded)

    def goto(self, index):
        if not self.busy and 0 <= index < len(self.pages):
            self.run("ページを読み込んでいます…", lambda: load_page(self.path, index, self.digest),
                     lambda result: self.show(index, result[2], result[3]))

    def show(self, index, image, size=None):
        if self.detail_active:
            self.leave_detail()
        if size:
            self.page_size = size
        self.preview = None
        self.index, self.image = index, image
        self.page.current(index)
        self.selected = None
        self.fit()
        missing = next((i+1 for i, boxes in enumerate(self.pages) if not boxes), None)
        self.status.set(f"{missing}ページに枠がありません。均等分割かドラッグで追加してください。"
                        if missing else "切り出す範囲と番号を確認してください。")

    @property
    def detail_active(self):
        return self.preview is not None and self.output_index is None

    def build_detail(self):
        self.detail = p = tk.Frame(self.root, bg="white", padx=14, pady=9)
        self.detail_buttons = []
        self.clean = False
        self.step = tk.StringVar(value="0.1")
        self.dimensions = tk.StringVar()
        self.detail_title = tk.StringVar()

        def action(parent, title, callback, width=None):
            widget = ttk.Button(parent, text=title, command=callback, width=width)
            widget.pack(side="top" if parent is p else "left", fill="x", expand=parent is not p, pady=1)
            self.detail_buttons.append(widget)
            return widget

        def row():
            frame = tk.Frame(p, bg="white")
            frame.pack(fill="x")
            return frame

        tk.Label(p, textvariable=self.detail_title, bg="white", fg="#126960",
                 font=("Yu Gothic UI", 12, "bold")).pack()
        nav = row()
        action(nav, "前の枠", lambda: self.zoom(-1))
        action(nav, "次の枠", lambda: self.zoom(1))
        self.sample = tk.Canvas(p, width=216, height=100, bg="#e3e9ef", highlightthickness=0)
        self.sample.pack(pady=2)
        self.clean_button = action(p, "仕上がりを大きく表示", self.toggle_clean)
        self.compare = tk.BooleanVar(value=False)
        self.overlay = ttk.Checkbutton(p, text="自動検出枠を重ねる（橙の破線）",
                                       variable=self.compare, command=self.compare_detection)
        self.overlay.pack(pady=2)
        self.detail_buttons.append(self.overlay)
        tk.Label(p, textvariable=self.dimensions, bg="white", fg="#173147").pack(pady=2)
        options = row()
        for step in ("0.1", "0.5", "1"):
            ttk.Radiobutton(options, text=step+" pt", variable=self.step, value=step).pack(side="left", expand=True)
        for edge, name, dx, dy in (("w", "左辺", -1, 0), ("n", "上辺", 0, -1),
                                   ("e", "右辺", 1, 0), ("s", "下辺", 0, 1)):
            line = row()
            tk.Label(line, text=name, bg="white", width=5).pack(side="left")
            for sign, label in ((-1, "内側"), (1, "外側")):
                action(line, label, lambda k=edge, x=sign*dx, y=sign*dy: self.nudge(k, x, y), 6)
        tk.Label(p, text="矢印キーで枠を移動　Shiftで10倍", bg="white", fg="#456175").pack(pady=2)
        self.delta_text = tk.StringVar()
        tk.Label(p, textvariable=self.delta_text, bg="#edf5f5", fg="#126960").pack(fill="x")
        self.batch = action(p, "他の枠にも適用", self.apply_delta)
        bottom = row()
        action(bottom, "元に戻す", self.undo)
        action(bottom, "全体に戻る", self.edit)

    def compare_detection(self):
        if self.clean:
            self.toggle_clean()
        else:
            self.draw_detail(self.pages[self.index][self.selected])
        count = len(self.original[self.index])
        if self.compare.get():
            self.status.set(f"このページの自動検出は {count} 枠です。橙の破線が検出時、緑の実線が現在の枠です。")
        else:
            self.status.set("自動検出枠を非表示にしました。")

    def update_batch(self):
        if self.selected >= len(self.pending[self.index]):
            self.batch.configure(state="disabled")
            return
        delta = self.pending[self.index][self.selected]
        count = sum(map(len, self.pages))-1
        l, t, r, b = delta
        self.delta_text.set(f"調整量（内側が＋、単位 pt）\n左 {l:+.2f}　右 {0-r:+.2f}\n上 {t:+.2f}　下 {0-b:+.2f}"
                            if any(delta) else "この枠の変更量を\n他の枠にも適用できます")
        self.batch.configure(text=f"他の {count} 枠に適用（全ページ）",
                             state="normal" if count and any(delta) else "disabled")

    def apply_delta(self):
        if self.busy or not self.detail_active:
            return
        delta = self.pending[self.index][self.selected]
        if not any(delta):
            return
        updates = {}
        for i, boxes in enumerate(self.pages):
            changed = boxes.copy()
            for j, box in enumerate(boxes):
                if (i, j) == (self.index, self.selected):
                    continue
                changed[j] = shifted(box, delta, self.sizes[i])
                if changed[j] is None:
                    self.status.set(f"{i+1}ページの{j+1}枠目が用紙外または小さすぎるため、一括適用を中止しました。")
                    return
            updates[i] = changed
        # Propagated offsets are not new local edits on the receiving slides.
        pending = self.pending[self.index].copy()
        pending[self.selected] = NO_CHANGE
        self.replace(updates, {self.index: pending})
        self.status.set(f"他の {sum(map(len, self.pages))-1} 枠に同じ調整量を適用しました。Ctrl+Z で一括適用を取り消せます。")

    def leave_detail(self):
        self.detail.pack_forget()
        self.panel.pack(side="right", fill="y", before=self.canvas)
        self.preview = None
        self.clean = False

    def escape(self, event):
        if self.drag:
            self.cancel_drag()
            if self.detail_active:
                self.draw_detail(self.pages[self.index][self.selected])
        elif self.preview:
            self.edit()
        else:
            self.cancel_drag()

    def toggle_clean(self):
        if self.detail_active and not self.busy:
            self.clean = not self.clean
            self.fit()
            self.canvas.focus_set()

    def crop_pixels(self, box):
        ox, oy, scale = self.origin
        w, h = self.page_size
        l, t, r, b = box
        return (l*w*scale-ox, t*h*scale-oy, r*w*scale-ox, b*h*scale-oy)

    def draw_detail(self, box):
        c = self.canvas
        c.delete("detail")
        l, t, r, b = self.crop_pixels(box)
        w, h = r-l, b-t
        self.dimensions.set(f"左 {box[0]*self.page_size[0]:.2f}　上 {box[1]*self.page_size[1]:.2f} pt\n"
                            f"幅 {w/self.origin[2]:.2f}　高さ {h/self.origin[2]:.2f} pt")
        factor = min(216/w, 100/h)
        size = max(1, round(w*factor)), max(1, round(h*factor))
        if l < 0 or t < 0 or r > self.preview.width or b > self.preview.height:
            # A long drag can leave the high-resolution tile before mouse-up.
            source = self.image
            area = tuple(v*length for v, length in zip(box, source.size*2))
        else:
            source, area = self.preview, (l, t, r, b)
        thumb = source.resize(size, Image.Resampling.BILINEAR, box=area, reducing_gap=2)
        self.thumb = ImageTk.PhotoImage(thumb)
        self.sample.delete("all")
        self.sample.create_image(108, 50, image=self.thumb)
        if self.clean:
            return
        x, y, right, bottom = self.coords(box)
        for area in ((0,0,c.winfo_width(),y), (0,bottom,c.winfo_width(),c.winfo_height()),
                     (0,y,x,bottom), (right,y,c.winfo_width(),bottom)):
            c.create_rectangle(*area, fill="#12293b", stipple="gray50", outline="", tags="detail")
        c.create_rectangle(x-1,y-1,right+1,bottom+1, outline="#007c83", width=2, tags="detail")
        if self.compare.get():
            for detected in self.original[self.index]:
                c.create_rectangle(*self.coords(detected), outline="#e86b10", width=2,
                                   dash=(6, 4), tags=("detail", "detected"))
        for a in (x, (x+right)/2, right):
            for b in (y, (y+bottom)/2, bottom):
                if a in (x, right) or b in (y, bottom):
                    c.create_rectangle(a-4,b-4,a+4,b+4,fill="white",outline="#007c83",tags="detail")

    def fit(self, event=None):
        self.cancel_drag()
        c = self.canvas
        c.delete("all")
        w, h = c.winfo_width(), c.winfo_height()
        if self.image is None:
            c.create_text(w/2, h/2, text="「PDFを選択」から配布資料を開く",
                          fill="#456175", font=("Yu Gothic UI", 15))
            return
        image = self.preview or self.image
        if self.detail_active:
            self.clean_button.configure(text="枠を表示する" if self.clean else "仕上がりを大きく表示")
            box = self.pages[self.index][self.selected]
            if self.clean:
                l, t, r, b = self.crop_pixels(box)
                factor = min(max(1, w-32)/(r-l), max(1, h-32)/(b-t))
                size = max(1, round((r-l)*factor)), max(1, round((b-t)*factor))
                image = image.transform(size, Image.Transform.EXTENT, (l,t,r,b), Image.Resampling.BICUBIC)
        if not (self.detail_active and self.clean):
            image = image.copy()
            image.thumbnail((max(1, w-32), max(1, h-32)))
        self.photo = ImageTk.PhotoImage(image)
        self.w, self.h = image.size
        self.x, self.y = (w-self.w)//2, (h-self.h)//2
        c.create_image(self.x, self.y, anchor="nw", image=self.photo)
        if self.detail_active:
            if not self.clean:
                ox, oy, scale = self.origin
                sx, sy = self.w/self.preview.width, self.h/self.preview.height
                self.x -= ox*sx
                self.y -= oy*sy
                self.w = self.page_size[0]*scale*sx
                self.h = self.page_size[1]*scale*sy
            self.draw_detail(box)
        elif not self.preview:
            self.paint()

    def zoom(self, step=0):
        if self.busy:
            return
        if self.output_index is not None:
            if step:
                self.view_slide(self.output_index + step)
            return
        if self.preview and not step:
            self.leave_detail()
            self.fit()
            self.controls()
            self.status.set("切り出す範囲と番号を確認してください。")
            return
        position = (self.selected or 0) + step
        if not 0 <= position < len(self.pages[self.index]):
            return
        self.recenter(position)

    def recenter(self, position):
        box = self.pages[self.index][position]

        def display(result):
            self.panel.pack_forget()
            self.detail.pack(side="right", fill="y", before=self.canvas)
            self.selected = position
            self.preview = result[2]
            self.origin = result[4]
            self.fit()
            self.canvas.focus_set()
            number = sum(map(len, self.pages[:self.index])) + position + 1
            self.detail_title.set(f"スライド {number}　微調整")
            self.status.set("辺や四隅をドラッグして調整。Space で仕上がりを表示、Esc で全体に戻ります。")
        self.run("切り出しを確認しています…",
                 lambda: load_page(self.path, self.index, self.digest, box), display)

    def can_include(self):
        return any(tuple(box) in mapping for boxes, mapping in zip(self.pages, self.borders)
                   for box in boxes)

    def border_updates(self):
        include = self.can_include()
        updates = {}
        for i, (boxes, mapping) in enumerate(zip(self.pages, self.borders)):
            if not include:
                mapping = {tuple(outer): list(inner) for inner, outer in mapping.items()}
            changed = [mapping.get(tuple(box), box) for box in boxes]
            if changed != boxes:
                updates[i] = changed
        return updates

    def toggle_border(self):
        updates = self.border_updates()
        pending = {i: [d if old == new else NO_CHANGE
                       for old, new, d in zip(self.pages[i], boxes, self.pending[i])]
                   for i, boxes in updates.items()}
        self.replace(updates, pending)
        self.status.set("自動検出した外枠線の扱いを変更しました。手動で調整した枠は維持します。")

    def coords(self, box):
        x, y, r, b = box
        return self.x+x*self.w, self.y+y*self.h, self.x+r*self.w, self.y+b*self.h

    def point(self, event):
        return tuple(max(0, min(1, v)) for v in ((event.x-self.x)/self.w, (event.y-self.y)/self.h))

    def paint(self):
        c = self.canvas
        c.delete("box")
        offset = sum(map(len, self.pages[:self.index]))
        for i, box in enumerate(self.pages[self.index]):
            x, y, r, b = self.coords(box)
            color = "#006bb3" if i == self.selected else "#d33c25"
            c.create_rectangle(x, y, r, b, outline=color, width=2, tags="box")
            c.create_rectangle(x, y, x+32, y+19, fill=color, outline="", tags="box")
            c.create_text(x+16, y+9, text=str(offset+i+1), fill="white", tags="box")
            if i == self.selected:
                for u in (x, r):
                    for v in (y, b):
                        c.create_rectangle(u-4, v-4, u+4, v+4, fill="white", outline=color, tags="box")

    def begin_add(self):
        self.drawing = True
        self.canvas.configure(cursor="crosshair")
        self.status.set("対角線をドラッグして枠を追加します。Escで取り消します。")

    def cancel_drag(self):
        self.drag = None
        self.drawing = False
        self.canvas.delete("draft")
        self.canvas.configure(cursor="")

    def double_click(self, event):
        if not self.preview and self.selected is not None and not self.busy:
            self.zoom()

    def arrow(self, event, x, y):
        if self.output_index is not None:
            self.zoom(x or y)
        else:
            mult = 10 if event.state & 1 else 1
            self.nudge("move", x*mult, y*mult)
        return "break"

    def nudge(self, handle, x, y):
        if self.busy or self.drag or self.selected is None or self.output_index is not None:
            return
        step = float(self.step.get())
        box = self.pages[self.index][self.selected]
        self.commit_box(adjust(box, handle, x*step/self.page_size[0], y*step/self.page_size[1]))
        self.canvas.focus_set()

    def handle_at(self, event, box):
        l, t, r, b = self.coords(box)
        x, y = event.x, event.y
        if l-7 <= x <= r+7 and t-7 <= y <= b+7:
            vertical = "n" if abs(y-t)<=7 else "s" if abs(y-b)<=7 else ""
            horizontal = "w" if abs(x-l)<=7 else "e" if abs(x-r)<=7 else ""
            return vertical+horizontal or "move"
        return ""

    def hover(self, event):
        if self.detail_active and not self.clean and not self.drag:
            handle = self.handle_at(event, self.pages[self.index][self.selected])
            cursor = {"move":"fleur", "w":"sb_h_double_arrow", "e":"sb_h_double_arrow",
                      "n":"sb_v_double_arrow", "s":"sb_v_double_arrow", "":""}
            self.canvas.configure(cursor=cursor.get(handle, "crosshair"))

    def press(self, event):
        if self.busy or self.image is None:
            return
        self.canvas.focus_set()
        if self.output_index is not None:
            return
        self.confirm = None
        point = self.point(event)
        self.down = (event.x, event.y)
        if self.detail_active:
            if self.clean:
                self.toggle_clean()
                return
            handle = self.handle_at(event, self.pages[self.index][self.selected])
            if handle:
                self.drag = (handle, point)
            return
        self.drag = ("draw", point)
        boxes = self.pages[self.index]
        order = list(range(len(boxes)))
        if self.selected is not None:
            order.remove(self.selected)
            order.insert(0, self.selected)
        self.selected = None
        if not self.drawing:
            for i in order:
                handle = self.handle_at(event, boxes[i])
                if handle:
                    self.selected = i
                    self.drag = (handle, point)
                    break
        self.paint()
        self.controls()

    def candidate(self, event):
        mode, start = self.drag
        end = self.point(event)
        if mode == "draw":
            return resize_box(start, end)
        return adjust(self.pages[self.index][self.selected], mode, end[0]-start[0], end[1]-start[1])

    def motion(self, event):
        if self.drag:
            if self.detail_active:
                self.draw_detail(self.candidate(event))
                return
            self.canvas.delete("draft")
            self.canvas.create_rectangle(*self.coords(self.candidate(event)), tags="draft",
                                         outline="#007965", width=3, dash=(5, 3))

    def release(self, event):
        if not self.drag:
            return
        box = self.candidate(event)
        self.cancel_drag()
        if not self.detail_active and max(abs(event.x-self.down[0]), abs(event.y-self.down[1])) < 3:
            return
        if box[2]-box[0] < .01 or box[3]-box[1] < .01:
            return
        self.commit_box(box)

    def commit_box(self, box):
        boxes = self.pages[self.index].copy()
        pending = self.pending[self.index].copy()
        if self.selected is None:
            boxes.append(box)
            pending.append(NO_CHANGE)
        else:
            old = boxes[self.selected]
            pending[self.selected] = tuple(
                round(prior + (end-start)*length, 9)
                for prior, start, end, length in zip(pending[self.selected], old, box, self.page_size*2))
            boxes[self.selected] = box
        position = len(boxes)-1 if self.selected is None else self.selected
        if boxes != self.pages[self.index]:
            self.replace({self.index: boxes}, {self.index: pending})
        self.selected = position
        if self.detail_active:
            self.refresh_detail()
        else:
            self.paint()
        self.controls()

    def refresh_detail(self):
        box = self.pages[self.index][self.selected]
        x, y, r, b = self.crop_pixels(box)
        if x < -0.01 or y < -0.01 or r > self.preview.width+.01 or b > self.preview.height+.01:
            self.recenter(self.selected)
        elif self.clean:
            self.fit()
        else:
            self.draw_detail(box)

    def change(self, boxes):
        if boxes != self.pages[self.index]:
            self.replace({self.index: boxes})

    def replace(self, updates, pending=None):
        self.cancel_drag()
        if pending is None:
            pending = {i: [NO_CHANGE]*len(boxes) for i, boxes in updates.items()}
        self.history.append(({i: self.pages[i] for i in updates}, self.dirty,
                             {i: self.pending[i] for i in pending}))
        self.pages_update(updates, True, pending)

    def pages_update(self, updates, dirty, pending):
        self.invalidate()
        for i, boxes in updates.items():
            self.pages[i] = boxes
        for i, deltas in pending.items():
            self.pending[i] = deltas
        self.dirty = dirty
        self.confirm = None
        if not self.detail_active:
            self.selected = None
            self.paint()
        self.controls()
        self.status.set("枠の変更を反映しました。保存する場合は「生成」を押してください。")

    def undo(self):
        if not self.busy and self.output_index is None and self.history:
            self.cancel_drag()
            self.pages_update(*self.history.pop())
            if self.detail_active:
                if self.selected >= len(self.pages[self.index]):
                    self.edit()
                else:
                    self.refresh_detail()

    def apply_grid(self):
        cols, rows = self.grid.get().split(" × ")
        self.change(engine.grid_boxes(int(cols[:-1]), int(rows[:-1])))

    def apply_all(self):
        boxes = self.pages[self.index]
        if boxes:
            self.replace(dict.fromkeys(range(len(self.pages)), boxes))

    def remove(self):
        if not self.busy and not self.preview and self.selected is not None:
            boxes = self.pages[self.index].copy()
            pending = self.pending[self.index].copy()
            boxes.pop(self.selected)
            pending.pop(self.selected)
            self.replace({self.index: boxes}, {self.index: pending})

    def invalidate(self):
        if self.generated:
            self.generated.close()
            self.generated = None
        if self.output_index is not None:
            self.leave_viewer()

    def leave_viewer(self):
        self.viewer.pack_forget()
        self.panel.pack(side="right", fill="y", before=self.canvas)
        self.output_index = self.preview = None

    def edit(self):
        if self.busy:
            return
        if self.output_index is None:
            self.zoom()
            return
        self.leave_viewer()
        self.fit()
        self.controls()
        self.status.set("枠を変更すると再生成が必要です。")

    def mark_slide(self):
        self.slides.configure(state="normal")
        self.slides.selection_clear(0, "end")
        self.slides.selection_set(self.output_index)
        self.slides.activate(self.output_index)
        self.slides.see(self.output_index)

    def display_slide(self, index, image):
        self.preview = image
        self.output_index = index
        self.mark_slide()
        self.position.set(f"生成PDF　{index+1} / {self.generated.count} 枚")
        self.fit()
        self.status.set("← → でスライドを確認できます。「保存」で生成したファイルをコピーします。")

    def pick_slide(self, event):
        selection = self.slides.curselection()
        if selection and self.output_index is not None:
            self.view_slide(selection[0])

    def view_slide(self, index):
        if self.busy or index == self.output_index or not 0 <= index < self.generated.count:
            return
        self.run("生成PDFを読み込んでいます…", lambda: self.generated.read(index),
                 lambda image: self.display_slide(index, image))

    def show_generated(self, result):
        if self.detail_active:
            self.leave_detail()
        if self.generated and self.generated is not result:
            self.generated.close()
        self.generated = result
        self.panel.pack_forget()
        self.viewer.pack(side="right", fill="y", before=self.canvas)
        self.slides.configure(state="normal")
        self.slides.delete(0, "end")
        number = 0
        for source, boxes in enumerate(self.pages, 1):
            for _ in boxes:
                number += 1
                self.slides.insert("end", f"  {number:>3} 枚目　　　 {source} ページ")
        self.display_slide(0, result.first)
        self.controls()

    def generate_pdf(self):
        if self.generated and self.output_index is None:
            self.show_generated(self.generated)
            return
        for i, boxes in enumerate(self.pages):
            if not 1 <= len(boxes) <= 100:
                self.status.set(f"{i+1}ページの枠を1～100個にしてください。")
                return
        self.run("PDFを生成しています…", lambda: Generated(self.path, self.digest, self.pages),
                 self.show_generated)

    def save_as(self):
        if not self.generated or self.busy:
            return
        parent = filedialog.askdirectory(parent=self.root, mustexist=True,
                                         title="出力先を選択（資料名_slides フォルダーを新規作成）")
        if not parent:
            return

        def saved(result):
            target, count = result
            self.dirty = False
            self.history.clear()
            self.status.set(f"{count}枚を保存しました　{target.name} 内の slides.pdf ／ preview.pdf ／ layout.json")
        self.run("生成したファイルをコピーしています…",
                 lambda: self.generated.copy_to(self.path, Path(parent)), saved)


def main():
    root = tk.Tk()
    Editor(root)
    root.mainloop()


if __name__ == "__main__":
    main()
