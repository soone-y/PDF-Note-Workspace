#include "pdf_view/worker_render.h"
#include "pdf_view/scroll_travel.h"
#include "pdf_view/text_coverage.h"
#include "fpdf_edit.h"
#include <cassert>
#include <iostream>
#include <filesystem>
#include <stdexcept>
#include <thread>
#include <vector>

static void CheckSourceReplacement() {
    // The runner owns a fresh directory containing only this executable.
    wchar_t path[32768]{};
    const auto size = GetModuleFileNameW(nullptr, path, 32768);
    assert(size && size < 32768);
    const auto root = std::filesystem::path(path).parent_path();
    const auto name = root / L"source.bin", moved = root / L"moved.bin";
    auto create = [&](char value) {
        HANDLE file = CreateFileW(name.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW, 0, nullptr);
        assert(file != INVALID_HANDLE_VALUE);
        DWORD count = 0;
        assert(WriteFile(file, &value, 1, &count, nullptr) && count == 1);
        assert(CloseHandle(file));
    };
    auto open = [&] {
        return CreateFileW(name.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED | FILE_FLAG_RANDOM_ACCESS, nullptr);
    };
    create('A');
    const HANDLE primary = open();
    assert(primary != INVALID_HANDLE_VALUE);
    assert(MoveFileW(name.c_str(), moved.c_str()));
    create('B');
    const HANDLE worker = pdf_worker_render::ReopenSource(primary);
    assert(worker != INVALID_HANDLE_VALUE);
    char value = 0;
    DWORD count = 0;
    assert(ReadFile(worker, &value, 1, &count, nullptr) && count == 1 && value == 'A');
    LARGE_INTEGER pos{};
    assert(SetFilePointerEx(primary, {}, &pos, FILE_CURRENT) && pos.QuadPart == 0);
    assert(CloseHandle(worker) && CloseHandle(primary));
    assert(DeleteFileW(moved.c_str()) && DeleteFileW(name.c_str()));
}

static void CheckBgraPixels() {
    // Every channel/alpha pair, mixed lanes, opaque blocks and all tails.
    for (size_t test = 0; test <= 32; ++test) {
        const size_t n = test == 32 ? 65536 : test;
        std::vector<uint8_t> pixels(n * 4);
        for (size_t i = 0; i < n; ++i) {
            pixels[i * 4] = static_cast<uint8_t>(i >> 8);
            pixels[i * 4 + 1] = static_cast<uint8_t>(255 - (i >> 8));
            pixels[i * 4 + 2] = static_cast<uint8_t>(i * 37);
            pixels[i * 4 + 3] = static_cast<uint8_t>(n < 32 && i < 4 ? 255 : i);
        }
        auto expected = pixels;
        std::vector<uint8_t> alpha(n);
        pdf_bgra::ExtractAlpha(pixels.data(), alpha.data(), n);
        for (size_t i = 0; i < n; ++i) {
            const int a = expected[i * 4 + 3];
            assert(alpha[i] == a);
            for (size_t c = i * 4; c < i * 4 + 3; ++c)
                expected[c] = static_cast<uint8_t>((expected[c] * a + 255 * (255 - a) + 127) / 255);
            expected[i * 4 + 3] = 255;
        }
        pdf_bgra::FlattenToWhite(pixels);
        assert(expected == pixels);
    }
}

static void CheckPreviewQuality() {
    using namespace pdf_scroll;
    assert(PreviewScale(1, 900000, 0) == 0.45);
    assert(PreviewScale(1, 900000, 0.25) == 0.80);
    assert(PreviewScale(1, 900000, 1) == 0.45);
    assert(PreviewScale(1, 4194304, 0.5) == 0.5);
    assert(PreviewScale(2, 4194304, 0.5) == 0.9);
    static_assert(PreviewCovers(800, 640, 450, 360));
    static_assert(!PreviewCovers(450, 360, 800, 640));
    std::vector<uint8_t> pixels{42};
    int stride = 7;
    bool cancel = false;
    auto draw = [&](uint8_t*, int w, int h, int pitch, int flags) {
        assert(w == 14 && h == 6 && pitch == 56 && flags == FPDF_ANNOT);
        cancel = true;
        return true;
    };
    assert(!pdf_worker_render::DisplayPixels(7, 3, false, draw, [&] { return cancel; }, pixels, stride));
    assert(pixels.size() == 1 && pixels[0] == 42 && stride == 7);
    for (bool coarse : {false, true}) {
        const int width = coarse ? 7 : 1281;
        assert(pdf_worker_render::DisplayPixels(width, 1024, coarse,
            [&](uint8_t*, int w, int h, int pitch, int flags) {
                return w == width && h == 1024 && pitch == width * 4 && flags == (FPDF_ANNOT | FPDF_LCD_TEXT);
            }, [] { return false; }, pixels, stride));
        assert(stride == width * 4 && pixels.size() == static_cast<size_t>(stride) * 1024);
    }
}

static void CheckDetail(FPDF_PAGE page, int rotation, std::unique_lock<std::recursive_mutex>& engine) {
    constexpr int width = 257, height = 193;
    std::vector<uint8_t> reference(width * height * 16, 255), pixels;
    auto bitmap = FPDFBitmap_CreateEx(width * 2, height * 2, FPDFBitmap_BGRA, reference.data(), width * 8);
    assert(bitmap);
    FPDF_RenderPageBitmap(bitmap, page, 0, 0, width * 2, height * 2, rotation, FPDF_ANNOT);
    FPDFBitmap_Destroy(bitmap);
    int stride = 0;
    assert(pdf_worker_render::DisplayPixels(width, height, false,
        [&](uint8_t* data, int w, int h, int pitch, int flags) {
            auto target = FPDFBitmap_CreateEx(w, h, FPDFBitmap_BGRA, data, pitch);
            assert(target);
            const bool ok = pdf_worker_render::Render(engine, target, page, w, h, rotation,
                                                     flags, [] { return false; }, [] {});
            FPDFBitmap_Destroy(target);
            return ok;
        }, [] { return false; }, pixels, stride));
    assert(stride == width * 4 && pixels.size() == width * height * 4);
    for (int y = 0; y < height; ++y)
        for (int x = 0; x < width; ++x)
            for (int c = 0; c < 4; ++c) {
                const auto* p = reference.data() + y * width * 16 + x * 8 + c;
                const auto* q = p + width * 8;
                assert(pixels[y * stride + x * 4 + c] == (p[0] + p[4] + q[0] + q[4] + 2) / 4);
            }
}

int main() {
    CheckPreviewQuality();
    CheckBgraPixels();
    constexpr int maxWidth = (std::numeric_limits<int>::max)() / 4;
    static_assert(pdf_worker_render::BitmapStride(maxWidth, 1) == maxWidth * 4);
    static_assert(pdf_worker_render::BitmapStride(maxWidth + 1, 1) == 0);
    static_assert(pdf_worker_render::BitmapStride(1, 0) == 0);
    CheckSourceReplacement();
    FPDF_InitLibrary();
    FPDF_DOCUMENT document = FPDF_CreateNewDocument(); assert(document);
    FPDF_PAGE page = FPDFPage_New(document, 0, 256, 192); assert(page);
    for (int i = 0; i < 2400; ++i) {
        const float x = (i * 29) % 248, y = (i * 17) % 184;
        FPDF_PAGEOBJECT object = FPDFPageObj_CreateNewRect(x, y, 8, 8); assert(object);
        assert(FPDFPageObj_SetFillColor(object, (i * 7) % 256, (i * 13) % 256, (i * 23) % 256, 127));
        assert(FPDFPath_SetDrawMode(object, FPDF_FILLMODE_WINDING, false));
        FPDFPage_InsertObject(page, object);
    }
    FPDF_PAGEOBJECT text = FPDFPageObj_NewTextObj(document, "Helvetica", 18); assert(text);
    const unsigned short label[] = {'T','h','r','e','a','d',0};
    assert(FPDFText_SetText(text, label));
    FPDFPageObj_Transform(text, 1, 0, 0, 1, 20, 90); FPDFPage_InsertObject(page, text);
    assert(FPDFPage_GenerateContent(page));
    const int objects = FPDFPage_CountObjects(page);
    std::recursive_mutex mutex;
    size_t yields = 0;
    for (int rotation = 0; rotation < 4; ++rotation) {
        std::vector<uint8_t> expected(256 * 192 * 4, 255), actual(expected.size(), 255);
        FPDF_BITMAP reference = FPDFBitmap_CreateEx(256, 192, FPDFBitmap_BGRA, expected.data(), 256 * 4);
        FPDF_BITMAP progressive = FPDFBitmap_CreateEx(256, 192, FPDFBitmap_BGRA, actual.data(), 256 * 4);
        assert(reference && progressive);
        FPDF_RenderPageBitmap(reference, page, 0, 0, 256, 192, rotation, FPDF_ANNOT | FPDF_LCD_TEXT);
        std::unique_lock<std::recursive_mutex> engine(mutex);
        bool uiAcquired = false;
        auto yield = [&] {
            ++yields;
            assert(!engine.owns_lock());
            if (!uiAcquired) {
                std::thread ui([&] { std::lock_guard<std::recursive_mutex> lock(mutex); uiAcquired = true; });
                ui.join(); // Completion proves another engine user acquired the released lock.
            }
        };
        assert(pdf_worker_render::Render(engine, progressive, page, 256, 192, rotation,
            FPDF_ANNOT | FPDF_LCD_TEXT, [] { return false; }, yield, 0));
        assert(uiAcquired && engine.owns_lock() && actual == expected);
        CheckDetail(page, rotation, engine);
        bool canceled = false;
        assert(!pdf_worker_render::Render(engine, progressive, page, 256, 192, rotation,
            0, [&] { return canceled; }, [&] { canceled = true; }, 0));
        assert(canceled && engine.owns_lock());
        bool caught = false;
        try {
            (void)pdf_worker_render::Render(engine, progressive, page, 256, 192, rotation,
                0, [] { return false; }, [] { throw std::runtime_error("yield fault"); }, 0);
        } catch (const std::runtime_error&) { caught = true; }
        assert(caught && engine.owns_lock());
        std::fill(actual.begin(), actual.end(), 255);
        assert(pdf_worker_render::Render(engine, progressive, page, 256, 192, rotation,
            FPDF_ANNOT | FPDF_LCD_TEXT, [] { return false; }, yield, 0) && actual == expected);
        std::vector<uint8_t> coverage, progressiveCoverage;
        assert(pdf_text_coverage::Render(document, 0, 256, 192, rotation, coverage));
        assert(pdf_text_coverage::RenderWith(document, 0, 256, 192, rotation, progressiveCoverage,
            [&](FPDF_BITMAP bitmap, FPDF_PAGE copied, int w, int h, int rotate) {
                return pdf_worker_render::Render(engine, bitmap, copied, w, h, rotate, 0, [] { return false; }, yield, 0);
            }));
        assert(coverage == progressiveCoverage && FPDFPage_CountObjects(page) == objects);
        FPDFBitmap_Destroy(progressive); FPDFBitmap_Destroy(reference);
    }
    assert(yields > 0);
    FPDF_ClosePage(page); FPDF_CloseDocument(document); FPDF_DestroyLibrary();
    std::cout << "PASS pdf_worker_render rotations=4 pixels_equal=1 coverage_equal=1 engine_yield=1 cancel=1 exception_cleanup=1 source_replaced=1\n";
}
