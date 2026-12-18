#include "core/annotation_page_target.h"
#include "pdf_view/continuous_ink.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

int checks = 0;
void Check(bool value, const char* message) { ++checks; if (!value) throw std::runtime_error(message); }
bool Near(double a, double b) { return std::abs(a-b) < 1e-9; }

static void TestContinuousInk() {
    using namespace continuous_ink;
    for (bool vertical : {true, false}) for (int gap : {0, 17, 65}) {
        // Physical order can run against document order. The second page
        // has a different length, and a single event crosses the entire page.
        Sheet sheet{vertical, 2, {}};
        int cursor = 10;
        for (int index : {2, 1, 0}) {
            const int length = index == 1 ? 50 : 100;
            if (vertical) sheet.append({index, 20., double(cursor), 220., double(cursor+length*2), 100., double(length)});
            else sheet.append({index, double(cursor), 20., double(cursor+length*2), 220., double(length), 100.});
            cursor += length*2 + gap;
        }
        const auto sample = [&](int cross, int along, bool end) {
            return sheet.map(vertical ? POINT{cross,along} : POINT{along,cross}, end);
        };
        const auto a = sample(40, 110, true), b = sample(160, 410+gap*2, true);
        Check(a && b && Near(vertical ? b->y-a->y : b->x-a->x, 150), "gaps add no length");
        if (gap) {
            Check(!sample(90, 211, false), "ignore pointer motion inside the display gap");
            const auto seam = sample(90, 211, true);
            Check(seam && Near(vertical ? seam->y : seam->x, 100), "release in gap ends at seam");
        }
        Annotation pen;
        pen.type = Annotation::Type::MarkerFree;
        pen.blendMode = AnnotationBlendMode::Multiply;
        pen.alpha = 0.45;
        std::vector<Annotation> pieces;
        for (const auto& page : sheet.pages) appendStroke(sheet, page, pen, {*a,*b}, pieces);
        Check(pieces.size() == 3 && pieces[1].pageIndex == 1, "intermediate page receives ink");
        const auto& middle = pieces[1];
        Check(middle.path.size() == 2 && middle.blendMode == pen.blendMode && Near(middle.alpha,pen.alpha),
              "preserve marker style");
        Check(vertical ? Near(middle.x1,30) && Near(middle.y1,50) && Near(middle.x2,50) && Near(middle.y2,0)
                       : Near(middle.x1,0) && Near(middle.y1,70) && Near(middle.x2,50) && Near(middle.y2,50),
              "interpolate both boundaries in gapless coordinates");
        pieces.clear();
        const auto c = sample(140, 110, true);
        Check(c.has_value(), "return point");
        appendStroke(sheet, sheet.pages.front(), pen, {*a,*b,*c}, pieces);
        Check(pieces.size() == 2 && pieces.front().path.size() == 2 && pieces.back().path.size() == 2,
              "returning to a page must not leave a connecting line on its edge");

        for (auto type : {Annotation::Type::Line, Annotation::Type::Arrow, Annotation::Type::Wave,
                          Annotation::Type::Shape}) {
            Annotation style;
            style.type = type;
            pieces.clear();
            for (const auto& page : sheet.pages) appendPrimitive(sheet, page, style, *b, *a, pieces);
            Check(pieces.size() == 3, "reverse drag crosses three pages");
            for (const auto& piece : pieces) {
                Check(Near(vertical ? piece.y2-piece.y1 : piece.x1-piece.x2, 150),
                      "primitive retains its full extent instead of extra heads or borders");
                for (int turns=0; turns<4; ++turns) {
                    auto input = piece;
                    input.projectedCoordinates = true;
                    input.coordinateRotation = turns;
                    input.basisWidthPt = 100; input.basisHeightPt = 150;
                    input.basisOriginX = 7; input.basisOriginY = -3;
                    const auto original = annotation_rotation::Canonical(input);
                    Check(original && !original->projectedCoordinates, "stored in original PDF space");
                    const auto turned = annotation_rotation::InBasis(*original, turns+1, 100, 150, 7, -3);
                    Check(turned && Near(turned->x1,piece.y1) && Near(turned->x2,piece.y2) &&
                          Near(turned->y1-turned->y2,piece.x2-piece.x1), "turn with page content");
                    if (type == Annotation::Type::Shape)
                        Check(turned->contentRotation == 1, "shape turns with its own page");
                    const auto restored = annotation_rotation::InBasis(*turned, turns, 100, 150, 7, -3);
                    Check(restored && Near(restored->x1,piece.x1) && Near(restored->x2,piece.x2) &&
                          Near(restored->y1,piece.y1) && Near(restored->y2,piece.y2) &&
                          restored->contentRotation == 0, "restore original appearance");
                }
            }
        }
    }
}

int main() {
    using namespace annotation_page_target;
    try {
        TestContinuousInk();
        Check(Parse(L"1", 17, 2) == 0 && Parse(L" 2\t", 17, 2) == 1, "one-based page input maps to zero-based model pages");
        Check(Parse(L"18", 17, 2) == 17, "unchanged hidden source page is retained");
        for (const auto* text : {L"", L" ", L"0", L"-1", L"+1", L"1.5", L"1e0", L"3", L"2147483649", L"999999999999999999"})
            Check(!Parse(text, 17, 2), "invalid or new nonexistent page is rejected");
        Check(Parse(L"2147483648", std::numeric_limits<int>::max(), 2) == std::numeric_limits<int>::max(), "largest retained legacy index does not overflow");
        Check(!Parse(L"1", 17, 0), "missing PDF page range is rejected");
        for (auto type : {Annotation::Type::TextBox, Annotation::Type::MathBox, Annotation::Type::MarkerText,
            Annotation::Type::TextColor, Annotation::Type::MarkerFree, Annotation::Type::Freehand,
            Annotation::Type::Line, Annotation::Type::Arrow, Annotation::Type::Wave,
            Annotation::Type::LinkMarker, Annotation::Type::Shape}) {
            Annotation original; original.type = type; original.pageIndex = 17; original.id = L"stable-id";
            original.text = L"keep source"; original.linkId = L"keep-link"; original.width = 3; original.alpha = 0.7;
            original.x1 = 30; original.y1 = 120; original.x2 = 180; original.y2 = 80;
            original.path = {{40, 50}, {70, 110}}; original.quads = {30, 120, 180, 120, 180, 80, 30, 80};
            original.contentRotation = 2;
            for (int rotation = 0; rotation < 4; ++rotation) {
                const auto projected = annotation_rotation::InBasis(original, rotation, 600, 800, 20, -10);
                Check(projected.has_value(), "prepare a real projected coordinate basis");
                const auto moved = Retarget(*projected, 0, 2);
                Check(moved && moved->pageIndex == 0 && !moved->projectedCoordinates, "move canonicalizes the old page basis");
                Check(moved->id == original.id && moved->text == original.text && moved->linkId == original.linkId &&
                    moved->width == original.width && moved->alpha == original.alpha, "page move preserves identity, content and style");
                Check(Near(moved->x1,original.x1) && Near(moved->x2,original.x2) &&
                    Near(moved->y1,original.y1) && Near(moved->y2,original.y2), "page move preserves original PDF-space bounds");
                Check(moved->path.size() == original.path.size() && Near(moved->path[0].x, original.path[0].x) &&
                    Near(moved->path[0].y,original.path[0].y), "path coordinates survive page retargeting");
                for (size_t i=0;i<original.quads.size();++i) Check(Near(moved->quads[i],original.quads[i]), "text-marker quad order and coordinates are retained");
                Check(moved->contentRotation == original.contentRotation, "content orientation is retained");
                Check(!Retarget(*projected, 2, 2), "new out-of-range destination is refused");
                Check(projected->pageIndex == 17, "retargeting never mutates the source value");
            }
        }
        Annotation invalid; invalid.pageIndex = 17; invalid.projectedCoordinates = true; invalid.basisWidthPt = 0;
        Check(!Retarget(invalid, 0, 2), "invalid coordinate basis fails without relocating data");
        std::cout << "PASS: annotation page targeting / " << checks << " checks\n"; return 0;
    } catch (const std::exception& error) { std::cerr << "FAIL: " << error.what() << '\n'; return 1; }
}
