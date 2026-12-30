#include "slides.h"
#include <fpdf_text.h>
#include <fpdf_transformpage.h>

namespace slides {
namespace {
struct Candidate {
    Box rect;
    double stroke;
};

[[nodiscard]] bool similar(Box a, Box b) {
    auto d = a - b;
    return std::max({std::abs(d.l), std::abs(d.t), std::abs(d.r), std::abs(d.b)}) < 1;
}

// Read rectangle vertices rather than stroke-expanded object bounds.
void collect(FPDF_PAGEOBJECT obj, const Sheet &s, std::vector<Candidate> &found) {
    if (!obj || FPDFPageObj_GetType(obj) != FPDF_PAGEOBJ_PATH)
        return;
    int n = FPDFPath_CountSegments(obj);
    FS_MATRIX m{};
    if ((n != 4 && n != 5) || !FPDFPageObj_GetMatrix(obj, &m))
        return;
    Box a{s.w, s.h, 0, 0};
    std::array<std::pair<double, double>, 5> pts{};
    for (int j = 0; j < n; ++j) {
        auto seg = FPDFPath_GetPathSegment(obj, j);
        float x = 0, y = 0;
        if (!seg || !FPDFPathSegment_GetPoint(seg, &x, &y) ||
            FPDFPathSegment_GetType(seg) != (j ? FPDF_SEGMENT_LINETO : FPDF_SEGMENT_MOVETO))
            return;
        double u = m.a * x + m.c * y + m.e, v = s.h - (m.b * x + m.d * y + m.f);
        if (!std::isfinite(u + v))
            return;
        pts[j] = {u, v};
        a = {std::min(a.l, u), std::min(a.t, v), std::max(a.r, u), std::max(a.b, v)};
    }
    if (!s.valid(a) || a.width() < s.w * .17 || a.height() < s.h * .08 ||
        a.width() * a.height() > .88 * s.w * s.h)
        return;
    for (int j = 0; j < 4; ++j) {
        auto [x, y] = pts[j];
        auto [u, v] = pts[(j + 1) % 4];
        if ((std::abs(x - u) < .01) == (std::abs(y - v) < .01))
            return;
    }
    double ratio = a.width() / a.height();
    if (std::min({std::abs(ratio - 16. / 9), std::abs(ratio - 1.6), std::abs(ratio - 4. / 3)}) > .04)
        return;
    int fill = 0, stroke = 0;
    float width = 0;
    if (!FPDFPath_GetDrawMode(obj, &fill, &stroke) || (!stroke && !fill))
        return;
    if (stroke && !FPDFPageObj_GetStrokeWidth(obj, &width))
        return;
    double line = stroke ? width * std::hypot(m.a, m.b) : 0;
    if (line > .04 * a.height())
        return;
    for (auto &c : found) {
        if (similar(c.rect, a)) {
            if (line > c.stroke)
                c = {a, line};
            return;
        }
    }
    require(found.size() < 1000);
    found.push_back({a, line});
}

using Band = std::pair<int, int>;
[[nodiscard]] std::vector<Band> bands(const std::vector<bool> &ink) {
    std::vector<Band> result;
    int n = int(ink.size());
    for (int i = 0; i < n; ++i)
        if (ink[i]) {
            if (result.empty() || i - result.back().second > n / 30)
                result.emplace_back(i, i + 1);
            else
                result.back().second = i + 1;
        }
    result.erase(std::remove_if(result.begin(), result.end(),
                                [n](Band b) { return b.second - b.first < n / 10; }), result.end());
    return result;
}

void gutters(FPDF_PAGE page, Sheet &s) {
    auto bmp = render(page, 1500);
    int w = FPDFBitmap_GetWidth(bmp.get()), h = FPDFBitmap_GetHeight(bmp.get());
    int pitch = FPDFBitmap_GetStride(bmp.get());
    auto data = static_cast<const unsigned char *>(FPDFBitmap_GetBuffer(bmp.get()));
    require(data && pitch >= 4 * w);
    auto ink = [&](int x, int y) {
        auto p = data + y * pitch + x * 4;
        return p[0] + p[1] + p[2] < 735;
    };
    std::vector<bool> rows(h), cols(w);
    for (int y = 0; y < h; ++y)
        for (int x = 0; x < w; ++x)
            if (ink(x, y)) {
                rows[y] = true;
                break;
            }
    auto stripes = bands(rows);
    for (auto [t, b] : stripes)
        for (int x = 0; x < w; ++x)
            for (int y = t; y < b; ++y)
                if (ink(x, y)) {
                    cols[x] = true;
                    break;
                }
    auto columns = bands(cols);
    for (auto [t, b] : stripes)
        for (auto [l, r] : columns) {
            double ratio = double(r - l) / (b - t);
            if (ratio < 1.05 || ratio > 2.4)
                continue;
            int count = 0;
            for (int y = t; y < b && count < 30; ++y)
                for (int x = l; x < r; ++x)
                    count += ink(x, y);
            if (count >= 30)
                s.boxes.push_back({s.w * std::max(0, l - 6) / w, s.h * std::max(0, t - 6) / h,
                                   s.w * std::min(w, r + 6) / w, s.h * std::min(h, b + 6) / h});
        }
}

struct Writer : FPDF_FILEWRITE {
    Bytes data;
    Writer() {
        version = 1;
        WriteBlock = [](FPDF_FILEWRITE *base, const void *block, unsigned long length) -> int {
            auto &bytes = static_cast<Writer *>(base)->data;
            auto p = static_cast<const unsigned char *>(block);
            if (length > 512 * 1024 * 1024 - bytes.size())
                return 0;
            try {
                bytes.insert(bytes.end(), p, p + length);
                return 1;
            } catch (...) {
                return 0;
            }
        };
    }
};
} // namespace

// Only offer a second layout when an isolated numeric line lies immediately
// below a frame. Never extend through another slide or into a caption.
std::vector<Box> withSlideNumbers(FPDF_PAGE page, const Sheet &detected) {
    using TextPage = std::unique_ptr<std::remove_pointer_t<FPDF_TEXTPAGE>, Release<FPDFText_ClosePage>>;
    TextPage text(FPDFText_LoadPage(page));
    if (!text || detected.boxes.empty())
        return {};
    int count = FPDFText_CountChars(text.get());
    if (count <= 0 || count > 100000)
        return {};
    auto boxes = detected.boxes;
    for (auto &box : boxes) {
        double limit = std::min(detected.h, box.b + std::min(32., box.height() * .2));
        for (auto other : detected.boxes)
            if (other.t >= box.b && other.l < box.r && other.r > box.l)
                limit = std::min(limit, other.t);
        double bottom = box.b;
        int digits = 0;
        for (int i = 0; i < count; ++i) {
            double l, r, b, t;
            if (!FPDFText_GetCharBox(text.get(), i, &l, &r, &b, &t))
                continue;
            double top = detected.h - t, end = detected.h - b;
            if (top < box.b || top >= limit || r <= box.l || l >= box.r)
                continue;
            auto ch = FPDFText_GetUnicode(text.get(), i);
            if (ch == ' ' || ch == '\r' || ch == '\n' || ch == '\t')
                continue;
            if (ch < '0' || ch > '9' || end > limit || ++digits > 5) {
                digits = 0;
                break;
            }
            bottom = std::max(bottom, end);
        }
        if (digits && bottom > box.b)
            box.b = std::min(limit, bottom + 3);
    }
    if (boxes == detected.boxes)
        return {};
    return boxes;
}

Layout detect(const Pdf &source, bool manualFallback) {
    Layout layout;
    int count = FPDF_GetPageCount(source.doc.get());
    require(count > 0 && count <= 2000);
    for (int i = 0; i < count; ++i) {
        auto page = source.page(i);
        Sheet s{FPDF_GetPageWidthF(page.get()), FPDF_GetPageHeightF(page.get()), {}};
        float l = 0, b = 0, r = 0, t = 0;
        require(FPDFPage_GetRotation(page.get()) == 0 && s.w > 0 && s.h > 0 &&
                FPDFPage_GetMediaBox(page.get(), &l, &b, &r, &t) && std::abs(l) < .01 && std::abs(b) < .01 &&
                std::abs(r - s.w) < .01 && std::abs(t - s.h) < .01);
        std::vector<Candidate> found;
        int objects = FPDFPage_CountObjects(page.get());
        for (int j = 0; j < objects; ++j)
            collect(FPDFPage_GetObject(page.get(), j), s, found);
        std::sort(found.begin(), found.end(), [](auto a, auto b) { return a.rect.width() > b.rect.width(); });
        for (const auto &candidate : found) {
            const auto &box = candidate.rect;
            double line = candidate.stroke;
            if (std::any_of(s.boxes.begin(), s.boxes.end(),
                            [&](Box c) { return c.l < box.r && c.r > box.l && c.t < box.b && c.b > box.t; }))
                continue;
            double d = line > 0 ? line / 2 + .15 : 0;
            s.boxes.push_back(box + Box{d, d, -d, -d});
            if (line > 0) {
                Box outer{std::max(0., box.l - d), std::max(0., box.t - d), std::min(s.w, box.r + d),
                          std::min(s.h, box.b + d)};
                s.outlines.emplace_back(s.boxes.back(), outer);
            }
        }
        if (s.boxes.empty())
            gutters(page.get(), s);
        require((manualFallback || !s.boxes.empty()) && s.boxes.size() <= 100);
        std::sort(s.boxes.begin(), s.boxes.end(), [](Box a, Box b) { return a.t < b.t; });
        for (auto start = s.boxes.begin(); start != s.boxes.end();) {
            auto end = std::find_if(start, s.boxes.end(), [&](Box x) { return x.t > start->t + s.h * .025; });
            std::sort(start, end, [](Box a, Box b) { return a.l < b.l; });
            start = end;
        }
        layout.push_back(std::move(s));
    }
    return layout;
}

namespace {
using Object = std::unique_ptr<std::remove_pointer_t<FPDF_PAGEOBJECT>, Release<FPDFPageObj_Destroy>>;

void mark(FPDF_DOCUMENT doc, FPDF_PAGE page, Box a, double height, int number) {
    Object edge(FPDFPageObj_CreateNewRect(a.l, height - a.b, a.width(), a.height()));
    require(edge && FPDFPageObj_SetStrokeColor(edge.get(), 210, 48, 23, 255) &&
            FPDFPageObj_SetStrokeWidth(edge.get(), 1.5f) &&
            FPDFPath_SetDrawMode(edge.get(), FPDF_FILLMODE_NONE, 1));
    require(FPDFPage_InsertObject(page, edge.release()));
    Object label(FPDFPageObj_NewTextObj(doc, "Helvetica-Bold", 11));
    auto digits = std::to_string(number);
    std::vector<unsigned short> text(digits.begin(), digits.end());
    text.push_back(0);
    require(label && FPDFText_SetText(label.get(), text.data()) &&
            FPDFPageObj_SetFillColor(label.get(), 210, 48, 23, 255));
    FPDFPageObj_Transform(label.get(), 1, 0, 0, 1, a.l + 2, height - a.t - 12);
    require(FPDFPage_InsertObject(page, label.release()));
}
Bytes compose(const Pdf &source, const Layout &layout, bool guide) {
    Document out(FPDF_CreateNewDocument());
    require(out && int(layout.size()) == FPDF_GetPageCount(source.doc.get()));
    int index = 0, number = 0;
    for (size_t i = 0; i < layout.size(); ++i) {
        const Sheet &s = layout[i];
        Form form(FPDF_NewXObjectFromPage(out.get(), source.doc.get(), int(i)));
        require(bool(form));
        auto append = [&](Box box) {
            require(s.valid(box));
            Page p(FPDFPage_New(out.get(), index++, box.width(), box.height()));
            require(bool(p));
            auto obj = FPDF_NewFormObjectFromXObject(form.get());
            require(obj != nullptr);
            FPDFPageObj_Transform(obj, 1, 0, 0, 1, -box.l, box.b - s.h);
            require(FPDFPage_InsertObject(p.get(), obj));
            if (guide)
                for (auto frame : s.boxes)
                    mark(out.get(), p.get(), frame, s.h, ++number);
            require(FPDFPage_GenerateContent(p.get()));
        };
        if (guide)
            append({0, 0, s.w, s.h});
        else
            for (auto frame : s.boxes)
                append(frame);
    }
    Writer writer;
    require(FPDF_SaveAsCopy(out.get(), &writer, FPDF_NO_INCREMENTAL) != 0);
    return std::move(writer.data);
}
} // namespace
Bytes generate(const Pdf &source, const Layout &layout) { return compose(source, layout, false); }
Bytes overview(const Pdf &source, const Layout &layout) { return compose(source, layout, true); }
} // namespace slides
