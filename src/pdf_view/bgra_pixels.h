#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#if defined(__SSE2__) || defined(_M_X64)
#include <emmintrin.h>
#endif

namespace pdf_bgra {

// Source has four bytes per pixel, destination has one, without overlap.
inline void ExtractAlpha(const uint8_t* src, uint8_t* dst, size_t count) noexcept {
    size_t i = 0;
#if defined(__SSE2__) || defined(_M_X64)
    const auto alpha = [](const uint8_t* p) {
        return _mm_srli_epi32(_mm_loadu_si128(reinterpret_cast<const __m128i*>(p)), 24);
    };
    for (; count - i >= 16; i += 16) {
        const auto* p = src + i * 4;
        const auto lo = _mm_packs_epi32(alpha(p), alpha(p + 16));
        const auto hi = _mm_packs_epi32(alpha(p + 32), alpha(p + 48));
        _mm_storeu_si128(reinterpret_cast<__m128i*>(dst + i), _mm_packus_epi16(lo, hi));
    }
#endif
    for (; i < count; ++i) dst[i] = src[i * 4 + 3];
}

inline void FlattenToWhite(std::vector<uint8_t>& pixels) noexcept {
    size_t i = 0;
#if defined(__SSE2__) || defined(_M_X64)
    const auto white = _mm_set1_epi16(255);
    const auto blend = [white](__m128i channels) {
        const auto a = _mm_shufflehi_epi16(_mm_shufflelo_epi16(channels, 255), 255);
        // White minus rounded (255 - channel) * alpha / 255.
        // For products 0..65025 the shift/add division is exact.
        const auto product = _mm_mullo_epi16(_mm_sub_epi16(white, channels), a);
        const auto t = _mm_add_epi16(product, _mm_set1_epi16(128));
        return _mm_sub_epi16(white, _mm_srli_epi16(_mm_add_epi16(t, _mm_srli_epi16(t, 8)), 8));
    };
    const auto opaque = _mm_slli_epi32(_mm_set1_epi32(-1), 24);
    for (; pixels.size() - i >= 16; i += 16) {
        auto* p = reinterpret_cast<__m128i*>(pixels.data() + i);
        const auto bgra = _mm_loadu_si128(p);
        if ((_mm_movemask_epi8(_mm_cmpeq_epi8(bgra, opaque)) & 0x8888) == 0x8888) continue;
        const auto lo = blend(_mm_unpacklo_epi8(bgra, _mm_setzero_si128()));
        const auto hi = blend(_mm_unpackhi_epi8(bgra, _mm_setzero_si128()));
        _mm_storeu_si128(p, _mm_or_si128(_mm_packus_epi16(lo, hi), opaque));
    }
#endif
    for (; pixels.size() - i >= 4; i += 4) {
        const int a = pixels[i + 3];
        if (a == 255) continue;
        for (size_t c = i; c < i + 3; ++c)
            pixels[c] = static_cast<uint8_t>((pixels[c] * a + 255 * (255 - a) + 127) / 255);
        pixels[i + 3] = 255;
    }
}

} // namespace pdf_bgra
