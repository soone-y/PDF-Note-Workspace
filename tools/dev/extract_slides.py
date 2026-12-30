"""配布資料のスライドを左上から行順に分割するローカル検証用ツール。

Python + PyMuPDF (1.26), NumPy, OpenCV を使用。
python -B tools/dev/extract_slides.py 資料.pdf out/抽出
枠がない場合は --grid 2 3 で列数・行数を指定可能（空き枠も出力）。
preview.pdf の番号を確認し、必要なら layout.json の pages 内の
[左, 上, 右, 下]（左上原点、幅・高さを各1とする）を編集して
--layout out/抽出/layout.json で別の新規フォルダーへ再出力する。
slides.pdf は表示範囲を限定する。範囲外の情報の抹消には使えない。
リンク、注釈、フォームは転記しない。
"""
import argparse
from contextlib import contextmanager
import hashlib
import json
import os
from pathlib import Path
import tempfile

import cv2
import numpy as np
import pymupdf as pdf


def raster(page):
    scale = 1500 / max(page.rect.width, page.rect.height)
    pix = page.get_pixmap(matrix=pdf.Matrix(scale, scale), colorspace=pdf.csGRAY,
                          annots=False)
    return np.frombuffer(pix.samples, np.uint8).reshape(pix.height, pix.width)


def bands(mask, axis):
    # Bridge small gaps inside text, then discard isolated headers and folios.
    projection = mask.any(axis=axis).astype(np.uint8)
    length = len(projection)
    joined = cv2.morphologyEx(projection[:, None], cv2.MORPH_CLOSE,
                              np.ones((max(1, length // 30), 1), np.uint8))
    edges = np.flatnonzero(np.diff(np.r_[0, joined.ravel(), 0]))
    return [(a, b) for a, b in edges.reshape(-1, 2) if b - a > length * .1]


def detect(gray):
    height, width = gray.shape
    ink = (gray < 245).astype(np.uint8)
    edges = cv2.Canny(gray, 20, 60)
    contours, _ = cv2.findContours(cv2.morphologyEx(edges, cv2.MORPH_CLOSE,
                                    np.ones((3, 3), np.uint8)),
                                    cv2.RETR_LIST, cv2.CHAIN_APPROX_SIMPLE)
    boxes = []
    for contour in contours:
        x, y, w, h = cv2.boundingRect(contour)
        if (w > width * .18 and h > height * .09 and 1.1 < w / h < 2.2
                and cv2.contourArea(contour) > .94 * w * h):
            boxes.append((x, y, x + w, y + h))

    # Prefer the largest frame, suppress its inner edge and embedded charts.
    frames = []
    for box in sorted(boxes, key=lambda b: b[0] - b[2]):
        x, y, r, b = box
        if not any(l <= x + 4 and t <= y + 4 and u >= r - 4 and v >= b - 4
                   for l, t, u, v in frames):
            frames.append(box)

    if len(frames) < 2:
        # Borderless slides with continuous white gutters.
        rows = bands(ink, 1)
        content = np.zeros_like(ink)
        for top, bottom in rows:
            content[top:bottom] = ink[top:bottom]
        cols = bands(content, 0)
        cells = [(max(0, x-8), max(0, y-8), min(width, r+8), min(height, b+8))
                 for y, b in rows for x, r in cols
                 if 1.05 < (r-x)/(b-y) < 2.4 and ink[y:b, x:r].any()]
        if len(cells) > len(frames):
            frames = cells

    ordered = []
    while frames:
        top = min(box[1] for box in frames)
        row = [box for box in frames if box[1] <= top + height * .025]
        ordered.extend(sorted(row))
        frames = [box for box in frames if box not in row]
    return [[float(x/width), float(y/height), float(r/width), float(b/height)]
            for x, y, r, b in ordered]


COMMON_RATIOS = (16/9, 4/3, 16/10)


def slide_edges(page, boxes):
    """Match printed slide backgrounds and strokes to independent raster detections."""
    w, h = page.rect.width, page.rect.height
    candidates = []
    for path in page.get_drawings():
        if len(path["items"]) != 1 or path["items"][0][0] != "re":
            continue
        rect = path["rect"]
        if rect.width < .17*w or rect.height < .08*h:
            continue
        ratio = rect.width / rect.height
        error = min(abs(ratio/common-1) for common in COMMON_RATIOS)
        if error > .025 or not page.rect.contains(rect):
            continue
        stroke = path.get("width") or 0
        if stroke > .04*rect.height:
            continue
        candidates.append((rect, stroke, error))

    if not candidates:
        return {}
    words = page.get_text("words")
    borders = {}
    for i, (l, t, r, b) in enumerate(boxes):
        # A page number can extend the lower edge by about one line.
        matches = []
        for rect, stroke, error in candidates:
            delta = max(abs(l*w-rect.x0)/rect.width, abs(r*w-rect.x1)/rect.width,
                        abs(t*h-rect.y0)/rect.height, abs(b*h-rect.y1)/rect.height)
            if delta <= .18:
                matches.append((delta+error, rect, stroke))
        if not matches:
            continue
        _, rect, _ = min(matches, key=lambda entry: entry[0])
        # A fill and its outline may differ by a fraction of a point.
        outlines = [(width, other) for _, other, width in matches if width and
                    max(abs(a-b) for a, b in zip(rect, other)) <= 1]
        if outlines:
            stroke, rect = max(outlines, key=lambda entry: entry[0])
        else:
            stroke = 0

        def bounds(margin):
            # Keep the same physical inset on each edge so decorative strips survive.
            return [max(0, (rect.x0+margin)/w), max(0, (rect.y0+margin)/h),
                    min(1, (rect.x1-margin)/w), min(1, (rect.y1-margin)/h)]

        inset = stroke/2 + .15 if stroke else 0
        # An internal chart can have slide proportions. Do not sacrifice a title
        # or caption to fit it. Only allow isolated numbering below the slide.
        region = pdf.Rect(l*w, t*h, r*w, b*h)
        inner = rect + (inset, inset, -inset, -inset)
        cuts_text = False
        for x0, y0, x1, y1, text, *_ in words:
            center = pdf.Point((x0+x1)/2, (y0+y1)/2)
            if region.contains(center) and not inner.contains(center):
                if y0 >= rect.y1 and text.isdecimal():
                    continue
                cuts_text = True
                break
        if cuts_text:
            continue
        boxes[i] = bounds(inset)
        if stroke:
            borders[tuple(boxes[i])] = bounds(-inset)
    return borders


def detect_layout(doc):
    pages = [detect(raster(page)) for page in doc]
    # Recover missing borders only at occupied positions from a matching sheet.
    templates = {}
    for page, boxes in zip(doc, pages):
        size = tuple(page.rect)
        if len(boxes) > len(templates.get(size, [])):
            templates[size] = boxes
    for index, boxes in enumerate(pages):
        page = doc[index]
        template = templates.get(tuple(page.rect), [])
        if len(template) <= len(boxes) or not boxes:
            continue
        matches = {}
        for box in boxes:
            distances = np.max(np.abs(np.subtract(template, box)), axis=1)
            nearest = distances.argmin()
            if distances[nearest] < .015:
                matches[nearest] = box
        if len(matches) != len(boxes):
            continue
        gray = raster(page)
        h, w = gray.shape
        recovered = []
        for position, rect in enumerate(template):
            x, y, r, b = np.rint(np.multiply(rect, [w, h, w, h])).astype(int)
            if position in matches or np.count_nonzero(gray[y:b, x:r] < 225) > 50:
                recovered.append(matches.get(position, rect))
        pages[index] = recovered
    borders = [slide_edges(page, boxes) for page, boxes in zip(doc, pages)]
    return pages, borders


def auto_layout(doc):
    return detect_layout(doc)[0]


def grid_boxes(cols, rows):
    if not (1 <= cols <= 10 and 1 <= rows <= 10):
        raise ValueError("列数・行数は各1～10です")
    return [[x/cols, y/rows, (x+1)/cols, (y+1)/rows]
            for y in range(rows) for x in range(cols)]


def layout_for(doc, digest, grid, layout):
    if layout:
        data = json.loads(layout.read_text(encoding="utf-8-sig"))
        if not isinstance(data, dict) or data.get("sha256") != digest:
            raise ValueError("座標ファイルと原本が一致しません")
        pages = data.get("pages")
    elif grid:
        pages = [grid_boxes(*grid) for _ in doc]
    else:
        pages = auto_layout(doc)
    return validate_layout(doc, digest, pages)


def validate_layout(doc, digest, pages):
    if not isinstance(pages, list) or len(pages) != len(doc):
        raise ValueError("原本のページ数と一致しません")
    for number, boxes in enumerate(pages, 1):
        if not isinstance(boxes, list) or not 1 <= len(boxes) <= 100:
            raise ValueError(f"{number}ページの領域を確定できません。--grid を指定してください")
        for box in boxes:
            if not (isinstance(box, list) and len(box) == 4
                    and all(type(v) in (int, float) and 0 <= v <= 1 for v in box)
                    and box[2]-box[0] >= .01 and box[3]-box[1] >= .01):
                raise ValueError(f"{number}ページの領域が不正です")
    return {"sha256": digest, "pages": pages}


def render(doc, pages, folder):
    with pdf.open() as slides, pdf.open() as preview:
        for page, boxes in zip(doc, pages):
            w, h = page.rect.width, page.rect.height
            sheet = preview.new_page(width=w, height=h)
            sheet.show_pdf_page(sheet.rect, doc, page.number)
            for x, y, r, b in boxes:
                clip = pdf.Rect(x*w, y*h, r*w, b*h)
                slide = slides.new_page(width=clip.width, height=clip.height)
                slide.show_pdf_page(slide.rect, doc, page.number, clip=clip)
                sheet.draw_rect(clip, color=(1, 0, .2), width=2)
                label = clip.tl
                sheet.draw_rect(pdf.Rect(label, label + (32, 16)), fill=(1, 0, .2), color=None)
                sheet.insert_text(label + (2, 12), str(len(slides)), color=(1, 1, 1))
        for name, output in (("slides.pdf", slides), ("preview.pdf", preview)):
            path = folder / name
            output.save(path, deflate=True)
            with pdf.open(path) as check:
                if check.is_repaired or len(check) != len(output):
                    raise ValueError(f"{name} の検証に失敗しました")
                for page in check:
                    if not page.get_contents():
                        raise ValueError(f"{name} に描画内容がありません")
        return len(slides)


@contextmanager
def open_source(source):
    raw = source.read_bytes()
    with pdf.open(stream=raw, filetype="pdf") as doc:
        if not doc.is_pdf or doc.needs_pass or not len(doc):
            raise ValueError("未暗号化のPDFを指定してください")
        for page in doc:
            if page.rotation:
                page.remove_rotation()
        yield doc, hashlib.sha256(raw).hexdigest()


def publish(doc, target, data):
    if os.path.lexists(target):
        raise FileExistsError(f"新しい出力先を指定してください。{target}")
    with tempfile.TemporaryDirectory(dir=target.parent) as tmp:
        folder = Path(tmp)
        count = render(doc, data["pages"], folder)
        (folder / "layout.json").write_text(json.dumps(data, indent=2), encoding="utf-8")
        # Windows directory rename fails if another writer won the race.
        folder.rename(target)
    return count


def extract(source, target, grid=None, layout=None):
    if os.path.lexists(target):
        raise FileExistsError(f"新しい出力先を指定してください。{target}")
    with open_source(source) as (doc, digest):
        return publish(doc, target, layout_for(doc, digest, grid, layout))


if __name__ == "__main__":
    import sys
    if len(sys.argv) == 1:
        from slide_editor import main
        main()
        sys.exit()
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("source", type=Path)
    parser.add_argument("target", type=Path)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--grid", type=int, nargs=2, metavar=("列", "行"))
    mode.add_argument("--layout", type=Path)
    args = parser.parse_args()
    try:
        total = extract(args.source, args.target, args.grid, args.layout)
    except (OSError, ValueError, RuntimeError, pdf.FileDataError) as error:
        parser.exit(1, f"抽出失敗　{error}\n")
    print(f"{total}枚を出力しました。{args.target / 'preview.pdf'} で範囲を確認してください。")
