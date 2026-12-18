// The isolated runner links this translation unit instead of file_output.o.
#include "file_output/file_output.cpp"

std::vector<DWORD> RenderAnnotationForPng(const Annotation& a, int width, int height) {
    std::vector<DWORD> pixels(static_cast<size_t>(width) * height, 0xffffffffu);
    if (!DrawAnnotationsToBuffer({a}, 0, height, 72, reinterpret_cast<uint8_t*>(pixels.data()),
                                 width, height, width * 4, AnnotationRenderMode::ViewerLike, nullptr)) return {};
    for (auto& pixel : pixels) pixel &= 0xffffff;
    return pixels;
}
