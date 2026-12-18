// Exercise the same private hit tests as WM_MOUSEMOVE / WM_LBUTTONDOWN.
// The isolated runner replaces the production PDF view object with this unit.
#include "pdf_view/pdf_view.cpp"
#include "clrop/bridge.h"
#include "fpdf_edit.h"
#include "fpdf_save.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

std::vector<DWORD> RenderAnnotationForPng(const Annotation& a, int width, int height);

namespace annotation_test {
constexpr int width = 200, height = 80;
void Require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

struct Writer : FPDF_FILEWRITE {
    std::ofstream file;
    explicit Writer(const std::filesystem::path& path) : file(path, std::ios::binary) {
        version = 1;
        WriteBlock = [](FPDF_FILEWRITE* self, const void* data, unsigned long n) -> int {
            return static_cast<Writer*>(self)->file.write(static_cast<const char*>(data), n).good();
        };
    }
};

void PreparePage(const std::filesystem::path& path) {
    Writer writer(path);
    auto doc = FPDF_CreateNewDocument();
    Require(doc != nullptr, "create PDF");
    auto page = FPDFPage_New(doc, 0, width, height);
    Require(page != nullptr, "add page");
    FPDF_ClosePage(page);
    Require(FPDF_SaveAsCopy(doc, &writer, 0) != 0, "write PDF");
    FPDF_CloseDocument(doc);
    g_config.autoSaveSeconds = kAutoSaveModeOff;
    g_config.freehandCorrection = L"off";
    g_config.pdfSinglePageMode = false;
    g_config.pdfFlowMode = L"v_ttb";
    g_config.newShapeBoundary = ShapeBoundary::None;
    g_config.newShapeBlendMode = AnnotationBlendMode::Normal;
    g_showAnnots = true;
    g_pdf.kind = DocKind::Pdf;
    g_pdf.scale = 72.0 / kDpi;
    g_pdf.pageCount = 1;
    g_pdf.pages.resize(1);
    auto& p = g_pdf.pages.front();
    p.geometryReady = true;
    p.pdfWidthPt = p.widthPt = width;
    p.pdfHeightPt = p.heightPt = height;
    UpdatePageLayout(nullptr);
    g_pdf.scrollX = g_pdf.scrollY = 0;
}

POINT Client(int x, int y) {
    return {std::lround(PageClientLeft(0)) + x, std::lround(PageClientTop(0)) + y};
}

std::vector<DWORD> Paint(bool preview) {
    const auto origin = Client(0, 0);
    const RECT area{origin.x, origin.y, origin.x + width, origin.y + height};
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = width;
    info.bmiHeader.biHeight = -height;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    auto dc = CreateCompatibleDC(nullptr);
    auto bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    Require(dc && bitmap && bits, "page DIB");
    auto old = SelectObject(dc, bitmap);
    SetViewportOrgEx(dc, -origin.x, -origin.y, nullptr);
    PatBlt(dc, origin.x, origin.y, width, height, WHITENESS);
    if (preview) DrawInProgress(dc, area);
    else DrawAnnotations(dc, area);
    GdiFlush();
    auto first = static_cast<DWORD*>(bits);
    std::vector<DWORD> result(first, first + width * height);
    SelectObject(dc, old);
    DeleteObject(bitmap);
    DeleteDC(dc);
    for (auto& pixel : result) pixel &= 0xffffff;
    return result;
}

void Reset() {
    ClearPdfAnnotationHistory();
    g_annots.clear();
    g_annotsDirty = true;
    ResetShapeRotation(nullptr);
}

void Begin(ToolMode mode, bool dashed) {
    Reset();
    g_toolMode = mode;
    g_lineDashStyle = dashed ? L"dash" : L"solid";
    g_arrowHead = ArrowHead::Double;
    g_shapeDrawMode = ShapeDrawMode::Outline;
    StoreToolWidthPtForMode(ToolMode::Line, 10);
    if (mode != ToolMode::Shape) StoreToolWidthPtForMode(mode, 10);
    StoreToolAlphaForMode(mode, 128.0 / 255);
    g_pdf.drawingAnnot = true;
    g_pdf.drawPageIndex = 0;
    g_pdf.drawStart = Client(20, mode == ToolMode::Shape ? 15 : 40);
    g_pdf.drawEnd = Client(176, mode == ToolMode::Shape ? 65 : 40);
    g_pdf.drawPath = {g_pdf.drawStart, g_pdf.drawEnd};
}

void Release(POINT end) {
    PdfViewProc(nullptr, WM_LBUTTONUP, 0, MAKELPARAM(end.x, end.y));
    Require(g_annots.size() == 1 && !g_pdf.drawingAnnot, "commit one annotation");
}

void CheckRendering(ToolMode mode, bool dashed) {
    Begin(mode, dashed);
    g_activeColor = RGB(240, 80, 20);
    const auto preview = Paint(true);
    Release(g_pdf.drawEnd);
    const auto shown = Paint(false);
    Require(shown == preview, "color or opacity changed at release");
    Require(shown == RenderAnnotationForPng(g_annots.front(), width, height), "PNG differs from display");
    const auto ink = std::count(shown.begin(), shown.end(), 0xf7a789u);
    Require(ink > 0 && ink + std::count(shown.begin(), shown.end(), 0xffffffu) == width * height,
            "nonuniform translucent stroke");
    if (dashed) {
        g_annots.front().dash.clear();
        Require(Paint(false) != shown, "dash gaps disappeared");
    }
}

void CheckShape(const std::wstring& source, ShapeKind kind) {
    Begin(ToolMode::Shape, true);
    g_shapeKind = kind;
    g_activeColor = RGB(0,0,0);
    Release(g_pdf.drawEnd);
    const auto expected = g_annots.front();
    Require(expected.dash == std::vector<double>{40,20}, "shape starts dashed");
    const auto pixels = Paint(false);
    const auto path = source + L".clrop";
    std::wstring error;
    Require(clrop_bridge::SaveAnnotations(path, source, g_annots, error), "shape save");
    g_annots.clear();
    bool mismatch = false;
    // KeepOriginal bypasses the load cache populated by SaveAnnotations.
    Require(clrop_bridge::LoadAnnotations(path, source, g_annots, mismatch, nullptr, error,
            clrop_bridge::LoadAnnotationsValidation::Strong, nullptr, clrop_bridge::CorruptFileHandling::KeepOriginal)
            && !mismatch && g_annots.size() == 1, "shape disk read");
    Require(g_annots.front().id == expected.id && g_annots.front().dash == expected.dash
            && pixels == Paint(false), "shape lost dash pattern on disk");
}

void CheckEndpoint(ToolMode mode, bool missingMove) {
    Begin(mode, false);
    if (missingMove) g_pdf.drawPath.back() = g_pdf.drawEnd = Client(124,40);
    Release(Client(176,40));
    const auto& a = g_annots.front();
    Require(a.path.size() == (missingMove ? 3u : 2u) && a.path.back().x == 176 && a.x2 == 176,
            "missing or duplicate final sample");
}

Annotation Line(const wchar_t* id, double y) {
    Annotation a;
    a.type = Annotation::Type::Line;
    a.pageIndex = 0;
    a.id = id;
    a.width = 2;
    a.alpha = 1;
    a.color = RGB(0,0,0);
    a.x1 = 20; a.x2 = 176; a.y1 = a.y2 = height - y;
    return a;
}

void CheckEraser(int radius, int y, int expected) {
    Reset();
    g_toolMode = ToolMode::Eraser;
    StoreToolWidthPtForMode(g_toolMode, radius);
    g_annots = {Line(L"A", 40), Line(L"B", 48)};
    const auto pt = Client(90, y);
    int index = -1, page = -1;
    Require(HitTestEraserTargetAtPoint(pt, index, page) == (expected >= 0) && index == expected, "eraser preview");
    Require(EraseAnnotationAtPoint(pt) == (expected >= 0), "eraser differs from preview");
    if (expected < 0) {
        Require(g_annots.size() == 2 && g_annotUndo.empty(), "eraser miss mutated history");
        return;
    }
    Require(g_annots.size() == 1 && g_annots.front().id == (expected ? L"A" : L"B"), "wrong line erased");
    Require(UndoAnnotCommand(nullptr) && g_annots.size() == 2 && g_annots[0].id == L"A"
            && g_annots[1].id == L"B" && RedoAnnotCommand(nullptr) && g_annots.size() == 1, "eraser undo/redo");
}

void CheckTarget(Annotation a, int x, int y) {
    Reset();
    StoreToolWidthPtForMode(ToolMode::Eraser, 4);
    g_annots = {a};
    const auto pt = Client(x,y);
    Require(Paint(false)[y * width + x] != 0xffffff, "target must be visible");
    int index = -1;
    Require(HitTestAnnotationForMove(pt, a.type, index) && index == 0, "visible stroke cannot move");
    Require(EraseAnnotationAtPoint(pt) && g_annots.empty(), "visible stroke cannot erase");
}

void Run() {
    std::error_code ec;
    const auto source = std::filesystem::absolute(L"annotation-interaction.pdf", ec);
    Require(!ec && !std::filesystem::exists(source, ec) && !ec, "use a fresh test directory");
    PreparePage(source);
    for (auto mode : {ToolMode::Line, ToolMode::Arrow, ToolMode::Wave})
        for (bool dashed : {false, true}) CheckRendering(mode, dashed);
    CheckRendering(ToolMode::Freehand, false);
    for (auto shape : {ShapeKind::Rectangle, ShapeKind::Ellipse, ShapeKind::Star, ShapeKind::Arc})
        CheckShape(source.wstring(), shape);
    for (auto mode : {ToolMode::Freehand, ToolMode::MarkerFree})
        for (bool missing : {false, true}) CheckEndpoint(mode, missing);
    CheckEraser(1,43,-1);
    CheckEraser(4,40,0);
    CheckEraser(12,40,1);
    auto a = Line(L"A",40);
    a.type = Annotation::Type::Arrow; a.width = 10; CheckTarget(a,150,53);
    a.type = Annotation::Type::Line; a.width = 20; CheckTarget(a,90,47);
    a.type = Annotation::Type::Wave; CheckTarget(a,50,57);
    a.path = {{20,40},{176,40}};
    a.type = Annotation::Type::MarkerFree; CheckTarget(a,90,47);
    a.type = Annotation::Type::Freehand; CheckTarget(a,90,47);
}
} // namespace annotation_test

int wmain() {
    FPDF_InitLibrary();
    try {
        annotation_test::Run();
        std::cout << "PASS annotation interactions: rendering=7 disk=4 endpoints=4 eraser=3 targets=5\n";
    } catch (const std::exception& e) {
        std::cerr << "FAIL annotation interactions: " << e.what() << '\n';
        FPDF_DestroyLibrary();
        return 1;
    }
    FPDF_DestroyLibrary();
    return 0;
}
