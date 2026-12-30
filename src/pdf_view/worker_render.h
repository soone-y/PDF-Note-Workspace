#pragma once
#include <windows.h>
#include "fpdf_progressive.h"
#include <mutex>
#include <limits>
#include <cstddef>
#include <cstdint>
#include <vector>
#include <new>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace pdf_worker_render {
// Open the same file object with an independent synchronous file position.
// A fresh path lookup can silently bind the worker to a replacement PDF.
[[nodiscard]] inline HANDLE ReopenSource(HANDLE source) noexcept {
    return ReOpenFile(source, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE,
                      FILE_FLAG_RANDOM_ACCESS);
}

// The UI fallback must reject the same invalid dimensions as the worker.
[[nodiscard]] constexpr int BitmapStride(int width, int height) noexcept {
    if (width <= 0 || height <= 0 || width > (std::numeric_limits<int>::max)() / 4) return 0;
    const int stride = width * 4;
    return static_cast<std::size_t>(height) <= (std::numeric_limits<std::size_t>::max)() / stride
        ? stride : 0;
}

// Average a pair of BGRA scanlines at half width, with one rounding step.
inline void ReduceRow(const uint8_t* top, const uint8_t* bottom, uint8_t* dst, int width) noexcept {
#if defined(__SSE2__) || defined(_M_X64)
    const auto sum = [](__m128i a, __m128i b) {
        const auto vertical = _mm_add_epi16(a, b);
        return _mm_add_epi16(vertical, _mm_srli_si128(vertical, 8));
    };
    for (; width >= 2; width -= 2, top += 16, bottom += 16, dst += 8) {
        const auto a = _mm_loadu_si128(reinterpret_cast<const __m128i*>(top));
        const auto b = _mm_loadu_si128(reinterpret_cast<const __m128i*>(bottom));
        const auto zero = _mm_setzero_si128();
        const auto lo = sum(_mm_unpacklo_epi8(a, zero), _mm_unpacklo_epi8(b, zero));
        const auto hi = sum(_mm_unpackhi_epi8(a, zero), _mm_unpackhi_epi8(b, zero));
        const auto totals = _mm_unpacklo_epi64(lo, hi);
        const auto avg = _mm_srli_epi16(_mm_add_epi16(totals, _mm_set1_epi16(2)), 2);
        _mm_storel_epi64(reinterpret_cast<__m128i*>(dst), _mm_packus_epi16(avg, zero));
    }
#endif
    for (; width > 0; --width, top += 8, bottom += 8, dst += 4)
        for (int c = 0; c < 4; ++c)
            dst[c] = static_cast<uint8_t>((top[c] + top[c+4] + bottom[c] + bottom[c+4] + 2) / 4);
}

// Supersample only full display pages. At most 20 MiB of temporary pixels
// on the single worker. Only the requested size enters the result queue.
template<class Draw, class Canceled>
[[nodiscard]] bool DisplayPixels(int width, int height, bool coarse, Draw draw, Canceled canceled,
                                 std::vector<uint8_t>& output, int& outStride) {
    const int stride = BitmapStride(width, height);
    if (!stride || canceled()) return false;
    const auto bytes = static_cast<size_t>(stride) * height;
    std::vector<uint8_t> pixels(bytes, 255);
    std::vector<uint8_t> detail;
    if (!coarse && bytes <= 5 * 1024 * 1024) {
        try { detail.resize(bytes * 4, 255); }
        catch (const std::bad_alloc&) { /* Use the normal display buffer. */ }
    }
    if (!detail.empty()) {
        // Grayscale antialiasing avoids mixing LCD subpixels when reducing.
        if (!draw(detail.data(), width * 2, height * 2, stride * 2, FPDF_ANNOT)) return false;
        for (int y = 0; y < height; ++y) {
            if (canceled()) return false;
            const auto offset = static_cast<size_t>(y) * stride;
            const auto* top = detail.data() + offset * 4;
            ReduceRow(top, top + stride * 2, pixels.data() + offset, width);
        }
    } else if (!draw(pixels.data(), width, height, stride, FPDF_ANNOT | FPDF_LCD_TEXT)) {
        return false;
    }
    if (canceled()) return false;
    output = std::move(pixels);
    outStride = stride;
    return true;
}

// The page/bitmap belong exclusively to this worker. All PDFium calls stay
// serialized, but the caller's engine lock is released between continuations.
// Pause is cooperative: an individual PDFium call has no hard time bound.
template<class Canceled, class Yield>
[[nodiscard]] bool Render(std::unique_lock<std::recursive_mutex>& engine,
    FPDF_BITMAP bitmap, FPDF_PAGE page, int width, int height, int rotation, int flags,
    Canceled canceled, Yield yield, unsigned sliceMilliseconds = 8) {
    struct Pause {
        IFSDK_PAUSE api{};
        ULONGLONG deadline = 0;
        Canceled& canceled;
        explicit Pause(Canceled& callback) : canceled(callback) {
            api.version = 1; api.user = this;
            api.NeedToPauseNow = [](IFSDK_PAUSE* self) -> FPDF_BOOL {
                const auto& state = *static_cast<Pause*>(self->user);
                return state.canceled() || GetTickCount64() >= state.deadline;
            };
        }
    } pause(canceled);
    if (canceled()) return false;
    struct Close {
        FPDF_PAGE page;
        ~Close() { FPDF_RenderPage_Close(page); }
    } close{page}; // caller keeps/reacquires engine lock before unwinding
    pause.deadline = GetTickCount64() + sliceMilliseconds;
    int status = FPDF_RenderPageBitmap_Start(bitmap, page, 0, 0, width, height, rotation, flags, &pause.api);
    while (status == FPDF_RENDER_TOBECONTINUED) {
        engine.unlock();
        try { yield(); } catch (...) { engine.lock(); throw; }
        engine.lock();
        if (canceled()) return false;
        pause.deadline = GetTickCount64() + sliceMilliseconds;
        status = FPDF_RenderPage_Continue(page, &pause.api);
    }
    return status == FPDF_RENDER_DONE && !canceled();
}
} // namespace pdf_worker_render
