#pragma once
#include <fpdfview.h>
#include <fpdf_edit.h>
#include <fpdf_ppo.h>
#include <fpdf_save.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <stdexcept>
#include <vector>

namespace slides {
using Bytes = std::vector<unsigned char>;
template <auto close> struct Release {
    template <class T> void operator()(T *p) const { close(p); }
};
using Document = std::unique_ptr<std::remove_pointer_t<FPDF_DOCUMENT>, Release<FPDF_CloseDocument>>;
using Page = std::unique_ptr<std::remove_pointer_t<FPDF_PAGE>, Release<FPDF_ClosePage>>;
using Bitmap = std::unique_ptr<std::remove_pointer_t<FPDF_BITMAP>, Release<FPDFBitmap_Destroy>>;
using Form = std::unique_ptr<std::remove_pointer_t<FPDF_XOBJECT>, Release<FPDF_CloseXObject>>;

inline void require(bool ok) {
    if (!ok)
        throw std::runtime_error("slides");
}

struct Pdf {
    Bytes bytes; // PDFium borrows the buffer until the document closes.
    Document doc;
    explicit Pdf(Bytes input)
        : bytes(std::move(input)), doc(FPDF_LoadMemDocument64(bytes.data(), bytes.size(), nullptr)) {
        require(doc && FPDF_GetPageCount(doc.get()) > 0);
    }
    [[nodiscard]] Page page(int index) const {
        Page p(FPDF_LoadPage(doc.get(), index));
        require(bool(p));
        return p;
    }
};

[[nodiscard]] inline Bytes read(const std::filesystem::path &path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    auto length = in.tellg();
    require(length > 0 && length <= 512 * 1024 * 1024);
    Bytes bytes(static_cast<size_t>(length));
    require(bool(in.seekg(0).read(reinterpret_cast<char *>(bytes.data()), length)));
    return bytes;
}

// PDF points in display order, measured from the upper left corner.
struct Box {
    double l, t, r, b;
    bool operator==(const Box &other) const {
        return l == other.l && t == other.t && r == other.r && b == other.b;
    }
    [[nodiscard]] double width() const { return r - l; }
    [[nodiscard]] double height() const { return b - t; }
    [[nodiscard]] Box operator+(Box d) const { return {l + d.l, t + d.t, r + d.r, b + d.b}; }
    [[nodiscard]] Box operator-(Box d) const { return {l - d.l, t - d.t, r - d.r, b - d.b}; }
};
struct Sheet {
    double w, h;
    std::vector<Box> boxes;
    std::vector<std::pair<Box, Box>> outlines{};
    [[nodiscard]] bool valid(Box a) const {
        return std::isfinite(w) && std::isfinite(h) && w > 0 && h > 0 && a.l >= 0 && a.t >= 0 &&
               a.r <= w && a.b <= h && a.width() >= w * .01 && a.height() >= h * .01;
    }
};
using Layout = std::vector<Sheet>;

// Validate the actual rounded coordinates before publishing a candidate.
[[nodiscard]] inline bool validLayout(const Layout &layout) {
    return !layout.empty() && std::all_of(layout.begin(), layout.end(), [](const Sheet &s) {
        return !s.boxes.empty() && s.boxes.size() <= 100 &&
               std::all_of(s.boxes.begin(), s.boxes.end(), [&](Box a) { return s.valid(a); });
    });
}

[[nodiscard]] inline Bitmap render(FPDF_PAGE page, int limit) {
    double w = FPDF_GetPageWidthF(page), h = FPDF_GetPageHeightF(page);
    require(w > 0 && h > 0 && std::isfinite(w + h));
    double scale = limit / std::max(w, h);
    int x = std::max(1, int(std::round(w * scale))), y = std::max(1, int(std::round(h * scale)));
    Bitmap bmp(FPDFBitmap_Create(x, y, 0));
    require(bool(bmp));
    require(FPDFBitmap_FillRect(bmp.get(), 0, 0, x, y, 0xffffffff));
    FPDF_RenderPageBitmap(bmp.get(), page, 0, 0, x, y, 0, 0);
    return bmp;
}

[[nodiscard]] Layout detect(const Pdf &source, bool manualFallback = false);
[[nodiscard]] std::vector<Box> withSlideNumbers(FPDF_PAGE page, const Sheet &detected);
[[nodiscard]] Bytes generate(const Pdf &source, const Layout &layout);
[[nodiscard]] Bytes overview(const Pdf &source, const Layout &layout);
} // namespace slides
