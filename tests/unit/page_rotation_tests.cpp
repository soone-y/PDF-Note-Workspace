#include "core/annotation_rotation.h"
#include "pdf_view/page_paint.h"
#include "pdf_view/scroll_frame.h"
#include "pdf_view/scroll_travel.h"
#include "ui/gdi_scoped.h"
#include "core/browser_handoff.h"
#include "pdf_view/embedded_pdf_link.h"
#include "pdf_view/view_rotation_record.h"
#include "clrop/rotation.h"
#include "core/shape_outline.h"
#include "file_output/shape_outline_pdf.h"
#include "ui/quarter_turn_bitmap.h"
#include "ui/alpha_polygon.h"
#include "ui/dashed_shape_outline.h"
#include "ui/vertical_text_gdi.h"
#include "ui/annotation_text_raster.h"
#include "readonly_viewer/annotation_text.h"
#include "fpdf_annot.h"
#include "fpdf_edit.h"
#include "fpdf_transformpage.h"
#include <cstdlib>
#include <iostream>

namespace {
int checks = 0;
void Expect(bool value, const char* message) {
    ++checks;
    if (!value) { std::cerr << "FAIL: " << message << '\n'; std::exit(1); }
}
bool Near(double x, double y) { return std::abs(x - y) < 1e-10; }
}

static void CheckScrollPrediction() {
    int w = 8192, h = 4096;
    pdf_scroll::LimitPreview(w,h,true,true);
    Expect(w*h <= 256*1024 && std::abs(w-2*h) <= 1, "bounded fast preview ahead");
    w = 8192; h = 8192;
    pdf_scroll::LimitPreview(w,h,true,false);
    Expect(w == h && w*h <= 512*1024 && w > 512, "more detail on visible fast preview");
    w = 1; h = (std::numeric_limits<int>::max)();
    pdf_scroll::LimitPreview(w,h,false,false);
    Expect(w == 1 && h <= 1024*1024, "thin page respects preview budget");
    w = 800; h = 1000;
    pdf_scroll::LimitPreview(w,h,false,false);
    Expect(w == 800 && h == 1000, "reading preview preserves ordinary dimensions");
    pdf_scroll::RecentTravel travel;
    travel.Observe(1000, 0, 40, 1, 0);
    travel.Observe(1010, 5, 40, 1, 0);
    travel.Observe(1011, 5, 40, 1, 0);
    Expect(pdf_scroll::Ahead(travel.Direction(), 50, 90, 5, 45) &&
           !pdf_scroll::Ahead(travel.Direction(), -40, 0, 5, 45), "prefetch ahead only");
    travel.Observe(1012, 4, 40, 1, 0);
    Expect(pdf_scroll::Ahead(travel.Direction(), -40, 0, 4, 44) &&
           !pdf_scroll::Ahead(travel.Direction(), 50, 90, 4, 44) &&
           !pdf_scroll::Ahead(travel.Direction(), 0, 10, 4, 44), "reverse immediately, exclude visible");
    travel.Observe(1013, 4, 40, 1, 1);
    Expect(travel.Direction() == 0, "flow change clears prediction");
}

static void CheckScrollPaint(HDC dc) {
    using namespace pdf_page_paint;
    ScrollFrame old;
    old.client = {0,0,40,40};
    old.count = 2;
    old.pages[0] = {0, *Make(-10, -20, 60, 40), 17};
    old.pages[1] = {1, *Make(-10, 24, 60, 40), 18};
    const auto color = [](int x, int y) { return RGB(x+40, y+40, (x+y+80) % 128); };
    for (POINT delta : {POINT{0,-3}, POINT{0,5}, POINT{-7,0}, POINT{1,0}}) {
        for (int y=0; y<40; ++y) for (int x=0; x<40; ++x) SetPixelV(dc, x, y, color(x,y));
        auto next = old;
        for (size_t i=0; i<next.count; ++i)
            OffsetRect(&next.pages[i].bounds.page, delta.x, delta.y);
        RECT strip{};
        Expect(next.CopyOverlap(dc, dc, old, strip), "copy scroll overlap");
        Expect((strip.right-strip.left)*(strip.bottom-strip.top) ==
               40*(std::abs(delta.x)+std::abs(delta.y)), "redraw only exposed strip");
        for (int y=strip.top; y<strip.bottom; ++y)
            for (int x=strip.left; x<strip.right; ++x)
                SetPixelV(dc, x, y, color(x-delta.x,y-delta.y));
        bool equal = true;
        for (int y=0; y<40; ++y) for (int x=0; x<40; ++x)
            equal &= GetPixel(dc,x,y) == color(x-delta.x,y-delta.y);
        Expect(equal, "incremental scroll matches full frame");
        next.pages[1].ticket++;
        Expect(!next.CopyOverlap(dc,dc,old,strip), "new worker pixels require repaint");
        next.pages[1].ticket--;
        OffsetRect(&next.pages[1].bounds.page, 0, 1);
        Expect(!next.CopyOverlap(dc,dc,old,strip), "different rounding requires repaint");
    }
    auto next = old;
    RECT strip{};
    next.current = 1;
    Expect(!next.CopyOverlap(dc,dc,old,strip), "changed page frame requires repaint");
    next = old;
    next.background = RGB(1,2,3);
    Expect(!next.CopyOverlap(dc,dc,old,strip), "theme change requires repaint");
}

static void CheckPagePaint() {
    constexpr auto p = page_rotation::ToCanonical({1,2}, 10, 20, (std::numeric_limits<int>::min)());
    static_assert(p.x == 1 && p.y == 2, "inverse must not negate INT_MIN");
    using namespace pdf_page_paint;
    static_assert(WaitingForBitmap(true,true,0,0));
    static_assert(WaitingForBitmap(true,false,0,100));
    static_assert(!WaitingForBitmap(true,false,100,100));
    static_assert(!WaitingForBitmap(false,true,0,0));
    Range pages{10000,0};
    const double anchor = ReadingPosition(true,100,100);
    pages.Include(7340,200,300,anchor);
    pages.Include(7341,100,200,anchor);
    pages.Include(7342,0,100,anchor);
    Expect(pages.first == 7340 && pages.end == 7343 && pages.current == 7341,
           "reuse retained pages in reverse flow");
    Range gap{100,0};
    gap.Include(10,0,40,ReadingPosition(false,0,100));
    Expect(gap.current == -1, "reading anchor in a gap uses nearest-page fallback");
    Expect(!Make((std::numeric_limits<LONG>::max)() - 5., 0, 2, 1) &&
           !Make(0, (std::numeric_limits<LONG>::min)(), 1, 1) &&
           !Make(std::numeric_limits<double>::quiet_NaN(), 0, 1, 1),
           "reject unrepresentable frame coordinates");
    const auto bounds = Make(9.5, 10.25, 20, 20);
    Expect(bounds && bounds->page.left == 10 && bounds->page.top == 10, "rounded page");
    HDC dc = CreateCompatibleDC(nullptr);
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 40;
    info.bmiHeader.biHeight = -40;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* bits = nullptr;
    ui::ScopedBitmap surface(CreateDIBSection(dc, &info, DIB_RGB_COLORS, &bits, nullptr, 0));
    Expect(dc && surface && bits, "page paint surface");
    {
        ui::ScopedSelectObject selected(dc, surface.get());
        Expect(selected.selected(), "select page surface");
        CheckScrollPaint(dc);
        const RECT full{0,0,40,40};
        constexpr COLORREF accent = RGB(0,120,255);
        const auto draw = [&](const RECT& clip) {
            const int saved = SaveDC(dc);
            Expect(saved && IntersectClipRect(dc,clip.left,clip.top,clip.right,clip.bottom) != ERROR, "clip");
            ui::FillSolidRect(dc, full, RGB(255,255,255));
            if (bounds->Intersects(clip,true))
                ui::FrameSolidRect(dc, bounds->Expanded(frameOffset), penWidth, accent);
            Expect(RestoreDC(dc,saved), "restore clip");
        };
        draw(full);
        int outside = 0;
        for (int y=0; y<40; ++y) for (int x=0; x<40; ++x) {
            if (GetPixel(dc,x,y) != accent || PtInRect(&bounds->page,{x,y})) continue;
            ++outside;
            const RECT pixel{x,y,x+1,y+1};
            Expect(!bounds->Intersects(pixel,false), "ordinary page excludes outer pixel");
            draw(pixel);
            Expect(GetPixel(dc,x,y) == accent, "partial redraw erased the current page frame");
        }
        Expect(outside > 0, "full redraw produced an outer frame");
    }
    DeleteDC(dc);
}

int main() {
    CheckScrollPrediction();
    CheckPagePaint();
    FPDF_InitLibrary();
    Expect(!browser_handoff::EnabledInSetup("{}"), "existing setups default to browser handoff off");
    Expect(browser_handoff::EnabledInSetup(R"({"allowBrowserHandoff": true})"),
           "browser handoff requires explicit true");
    for (const char* json : {R"({"allowBrowserHandoff": false})", R"({"allowBrowserHandoff": "true"})",
                             R"({"readonlyViewer": {"allowBrowserHandoff": true}})", R"({"allowBrowserHandoff": true)"}) {
        Expect(!browser_handoff::EnabledInSetup(json), "invalid or disabled browser handoff stays off");
    }
    for (const auto* uri : {L"http:" L"//example.test/a", L"HTTPS:" L"//example.test/a?b=c&d=e",
                            L"https:" L"//[::1]:443/"}) {
        Expect(browser_handoff::IsWebUrl(uri), "absolute HTTP and HTTPS locations can be handed off");
    }
    for (const auto* uri : {L"file:///test.pdf", L"mailto:a@example.test", L"urn:example:a",
                            L"https:" L"///path", L"https:" L"//?a", L"https:" L"//",
                            L"https:" L"//example.test/a b", L"https:" L"//example.test\\path"}) {
        Expect(!browser_handoff::IsWebUrl(uri), "non-web, missing-host and malformed URLs are unavailable");
    }
    Expect(browser_handoff::IsSupportedOutput(L"C:\\output\\paper.PDF") &&
           browser_handoff::IsSupportedOutput(L"C:\\output\\archive.zip") &&
           !browser_handoff::IsSupportedOutput(L"paper.pdf") &&
           !browser_handoff::IsSupportedOutput(L"C:\\output\\program.exe"),
           "only absolute paths with supported output extensions can be handed off");
    const auto vertical = vertical_text::Build(L"甲乙丙丁", 3);
    Expect(vertical.columns.size() == 2 && vertical.rows == 3 && vertical.glyphs.size() == 4 &&
           vertical.columns[1].start == 2,
           "a wrapping column keeps its last cell for hanging marks and reports the full height");
    Expect(vertical_text::Caret(vertical, 2).column == 1 && vertical_text::Caret(vertical, 2).row == 0,
           "vertical wrap caret starts the next column");
    Expect(vertical_text::Hit(vertical, 0, 2) == 2 && vertical_text::Hit(vertical, 1, 0.9) == 3,
           "vertical hit uses insertion stops including a wrapped column end");
    const auto breaks = vertical_text::Build(L"甲\r\n乙\n", 10);
    Expect(breaks.columns.size() == 3 && breaks.glyphs.size() == 2 &&
           vertical_text::Caret(breaks, 3).column == 1 && vertical_text::Caret(breaks, 5).column == 2,
           "vertical CRLF and trailing newline keep original UTF16 indices");
    const auto clusters = vertical_text::Build(L"\xd83d\xde00か\x3099", 1);
    Expect(clusters.glyphs.size() == 2 && clusters.glyphs[0].length == 2 && clusters.glyphs[1].length == 2 &&
           vertical_text::Hit(clusters, 0, 0.25) == 0 && vertical_text::Hit(clusters, 1, 0.8) == 4,
           "vertical layout never splits surrogate pairs or combining kana into separate cells");
    Expect(vertical_text::Build(L"", 0).columns.size() == 1,
           "empty vertical input has a valid first caret even with no available height");
    const auto hanging = vertical_text::Build(L"甲乙。丙丁", 3);
    Expect(hanging.columns.size() == 2 && hanging.columns[1].start == 3 &&
           hanging.glyphs[2].position.column == 0 && hanging.glyphs[2].position.row == 2,
           "a full stop that would start a column stays in the last cell of the column");
    const auto closing = vertical_text::Build(L"甲乙。」丙", 3);
    Expect(closing.columns.size() == 2 && closing.columns[1].start == 4 &&
           closing.glyphs[3].position.column == 0 && closing.glyphs[3].position.row == 2,
           "a full stop and closing bracket share the last cell like one square of manuscript paper");
    const auto smallKana = vertical_text::Build(L"甲乙ちょっと", 3);
    Expect(smallKana.columns.size() == 3 && smallKana.columns[1].start == 2 && smallKana.columns[2].start == 4,
           "small kana may start a column, as on manuscript paper");
    const auto opening = vertical_text::Build(L"甲「乙丙", 3);
    Expect(opening.columns.size() == 2 && opening.columns[1].start == 2,
           "an opening bracket may end a column: no character is pushed to the next column");
    const auto unbreakable = vertical_text::Build(L"。。。。", 2);
    Expect(unbreakable.columns.size() == 2 && unbreakable.columns[1].start == 3,
           "a run of marks still wraps at the box height after two hanging marks");
    const auto legacyFill = vertical_text::Build(L"甲乙丙丁", 3, false);
    Expect(legacyFill.columns.size() == 2 && legacyFill.columns[1].start == 3,
           "boxes sized before the hanging cell fill every cell so their text still fits");
    const auto shortColumn = vertical_text::Build(L"甲乙丙", 3);
    Expect(shortColumn.columns.size() == 1 && shortColumn.rows == 3,
           "a column that fits needs no hanging cell");
    using annotation_text::MeasuredLineEnd;
    Expect(MeasuredLineEnd(L"あい うえお", {8, 16, 20, 28, 36, 44}, 0, 28) == 4 &&
           MeasuredLineEnd(L"A BCD", {8, 12, 20, 28, 36}, 0, 28) == 2,
           "Japanese breaks at the overflowing character while Latin words back up to a space");
    Expect(MeasuredLineEnd(L"あい」」」う", {8, 16, 24, 32, 40, 48}, 0, 16) == 4 &&
           MeasuredLineEnd(L"あい」う", {8, 16, 24, 32}, 0, 16) == 3,
           "closing brackets hang at the line end, at most two marks");
    {
        // Natural advances: あ 80, a 50, space 30, 、 60.
        std::vector<int> cumulative{80, 130, 160, 220};
        std::vector<int> offsets;
        annotation_text::ApplyGrid(L"あa 、", cumulative, 100, &offsets);
        Expect(cumulative == std::vector<int>({100, 150, 200, 300}) &&
               offsets[0] == 10 && offsets[3] == 20,
               "the grid gives full-width characters one centred square, a space half and Latin its width");
        Expect(text_grid::LinePitch(130, 100) == 150 && text_grid::RowPitch(130, 100) == 100 &&
               text_grid::GlyphTopInLine(130, 100) == 10 && text_grid::LinePitch(130, 0) == 130 &&
               text_grid::GlyphTopInLine(130, 0) == 0,
               "grid lines are one and a half squares apart whatever the font's line height");
    }
    const auto paragraphs = vertical_text::Build(L"甲乙\n。丙", 3);
    Expect(paragraphs.columns.size() == 2 && paragraphs.columns[1].start == 3,
           "an explicit line break may start with punctuation");
    HDC verticalDc = CreateCompatibleDC(nullptr);
    BITMAPINFO verticalInfo{};
    verticalInfo.bmiHeader = {sizeof(BITMAPINFOHEADER), 64, -64, 1, 32, BI_RGB, 0, 0, 0, 0, 0};
    void* verticalBits = nullptr;
    HBITMAP verticalBitmap = CreateDIBSection(verticalDc, &verticalInfo, DIB_RGB_COLORS, &verticalBits, nullptr, 0);
    Expect(verticalDc && verticalBitmap && verticalBits, "vertical text native canvas allocation");
    auto verticalOldBitmap = SelectObject(verticalDc, verticalBitmap);
    HFONT verticalFont = CreateFontW(-10, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"Arial");
    auto verticalOldFont = SelectObject(verticalDc, verticalFont);
    SetBkMode(verticalDc, TRANSPARENT); SetTextColor(verticalDc, RGB(255,255,255));
    std::fill_n(static_cast<DWORD*>(verticalBits), 64 * 64, 0);
    vertical_text::Draw(verticalDc, {4,4,60,52}, L"HHHH", 16);
    const auto hasInk = [&](int left, int top, int right, int bottom) {
        for(int y=top;y<bottom;++y) for(int x=left;x<right;++x)
            if(static_cast<DWORD*>(verticalBits)[y*64+x] & 0xffffff) return true;
        return false;
    };
    Expect(hasInk(44,4,60,20) && hasInk(44,20,60,36) && !hasInk(44,36,60,52) &&
           hasInk(28,4,44,20) && hasInk(28,20,44,36) && !hasInk(28,36,44,52) && !hasInk(0,0,4,64),
           "GDI vertical text paints two downward cells, keeps the hanging cell empty, then continues to the left, with clipping");
    SelectObject(verticalDc,verticalOldFont); DeleteObject(verticalFont);
    HFONT japaneseFont = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, NONANTIALIASED_QUALITY, DEFAULT_PITCH, L"MS Gothic");
    verticalOldFont = SelectObject(verticalDc, japaneseFont);
    if (HFONT twin = vertical_text::CreateVerticalFace(verticalDc)) {
        DeleteObject(twin);
        TEXTMETRICW japaneseMetrics{};
        GetTextMetricsW(verticalDc, &japaneseMetrics);
        const int pitch = std::max(1, static_cast<int>(japaneseMetrics.tmHeight));
        std::fill_n(static_cast<DWORD*>(verticalBits), 64 * 64, 0);
        vertical_text::Draw(verticalDc, {0,0,64,64}, L"。", pitch);
        const int half = pitch / 2;
        Expect(hasInk(64 - half, 0, 64, half) && !hasInk(64 - pitch, half, 64 - half, pitch),
               "a vertical full stop sits in the upper right of its cell");
    }
    SelectObject(verticalDc,verticalOldFont); DeleteObject(japaneseFont);
    SelectObject(verticalDc,verticalOldBitmap); DeleteObject(verticalBitmap); DeleteDC(verticalDc);
    const double quarter=shape_rotation::kPi/2;
    const double pi=shape_rotation::kPi;
    const double starH=100*(1+std::cos(pi/5))/(2*std::sin(2*pi/5));
    const auto star=shape_outline::Build(ShapeKind::Star,0,0,100,starH);
    const auto pentagram=shape_outline::Build(ShapeKind::Star,0,0,100,starH,0,ShapeDrawMode::Line);
    Expect(star.size()==11 && pentagram.size()==6,"star outline has ten edges; line mode has five segments");
    Expect(Near(pentagram.front().x,pentagram.back().x) && Near(pentagram.front().y,pentagram.back().y),"pentagram closes after five segments");
    double minX=100,maxX=0,minY=starH,maxY=0;
    const double edge=std::hypot(pentagram[1].x-pentagram[0].x,pentagram[1].y-pentagram[0].y);
    for(size_t i=0;i<5;++i) {
        Expect(Near(std::hypot(pentagram[i+1].x-pentagram[i].x,pentagram[i+1].y-pentagram[i].y),edge),"regular pentagram has five equal straight edges");
        minX=std::min(minX,pentagram[i].x);maxX=std::max(maxX,pentagram[i].x);
        minY=std::min(minY,pentagram[i].y);maxY=std::max(maxY,pentagram[i].y);
        const auto& outer=star[(4*i)%10];
        Expect(Near(outer.x,pentagram[i].x) && Near(outer.y,pentagram[i].y),"line mode joins every second outer vertex");
    }
    Expect(Near(minX,0) && Near(maxX,100) && Near(minY,0) && Near(maxY,starH),"regular star exactly fits fixed aspect bounds");
    for(auto mode:{ShapeDrawMode::Fill,ShapeDrawMode::Outline,ShapeDrawMode::Line}) {
        Expect(ParseShapeKind(ShapeKindToString(ShapeKind::Star))==ShapeKind::Star && ParseShapeDrawMode(ShapeDrawModeToString(mode))==mode,"star metadata round trips");
        for(int turn=0;turn<4;++turn) {
            const auto kind=ShapeKind::Star;
            const auto paper=shape_outline::BuildOriented(kind,0,0,turn%2?starH:100,turn%2?100:starH,0,turn,0.37,mode);
            const auto pdf=shape_outline::BuildOriented(kind,0,starH,100,0,0,0,0.37,mode);
            Expect(paper.size()==(mode==ShapeDrawMode::Line?6u:11u) && pdf.size()==paper.size(),"all star modes survive page and whole-shape rotation");
        }
        const auto pdf=shape_outline::CreateDashedPdfPath(ShapeKind::Star,0,starH,100,0,0,{},0.37,mode);
        Expect(pdf && FPDFPath_CountSegments(pdf)==(mode==ShapeDrawMode::Line?6:11),"PDF output retains star topology after rotation");
        FPDFPageObj_Destroy(pdf);
    }

    const auto rotated=shape_outline::BuildOriented(ShapeKind::Rectangle,0,0,120,40,0,0,quarter);
    Expect(rotated.size()==5 && Near(rotated[0].x,80) && Near(rotated[0].y,-40),"whole-shape rotation preserves the pivot and dimensions");
    Expect(shape_rotation::HitBox(60,70,0,0,120,40,quarter) && !shape_rotation::HitBox(110,20,0,0,120,40,quarter),"rotated move/erase hit box follows the shape");
    Expect(Near(shape_rotation::Drag(0,0,-100,100,0),quarter),"handle drag clockwise quarter turn");
    Expect(Near(shape_rotation::Drag(0.7,0,-100,0,0),0.7),"dragging over pivot retains the starting angle");
    Expect(std::abs(shape_rotation::Drag(0,-100,-1,-100,1))<0.03,"handle drag crosses the angle seam without a full turn");
    const auto oldEllipse=shape_outline::BuildOriented(ShapeKind::RotatedEllipse,0,0,120,40,0.4,0);
    const auto retainedEllipse=shape_outline::BuildOriented(ShapeKind::RotatedEllipse,0,0,120,40,0.4,0,0);
    bool same=oldEllipse.size()==retainedEllipse.size();
    for(size_t i=0;i<oldEllipse.size() && same;++i)same=oldEllipse[i].x==retainedEllipse[i].x && oldEllipse[i].y==retainedEllipse[i].y;
    Expect(same,"old rotated ellipse retains its fitted outline with no whole-shape angle");
    const auto oddView=shape_outline::BuildOriented(ShapeKind::Rectangle,0,0,40,120,0,1,quarter);
    Expect(Near(oddView[0].x,80) && Near(oddView[0].y,80),"whole-shape angle follows an odd page orientation");
    {
        HDC dc=CreateCompatibleDC(nullptr);BITMAPINFO info{};void* bits=nullptr;
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=200;info.bmiHeader.biHeight=-200;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        Expect(dc && bitmap && bits,"rotated outline DIB");auto old=SelectObject(dc,bitmap);
        auto* pixels=static_cast<uint32_t*>(bits);std::fill_n(pixels,40000,0x00808080u);
        ui::DrawDashedShapeOutline(dc,ShapeKind::Rectangle,RECT{60,80,140,120},0,3,RGB(255,0,0),255,{},1,0,quarter);
        GdiFlush();
        Expect((pixels[60*200+100]&0xffffff)==0x00ff0000u && (pixels[100*200+100]&0xffffff)==0x00808080u,
            "rotated outline paints beyond its old box without filling its interior");
        SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    }
    for(const auto size : {std::pair<double,double>{20,100},{80,100},{80,30}}) {
        const auto arc=shape_outline::Build(ShapeKind::Arc,0,0,size.first,size.second);
        Expect(arc.size()==65 && Near(arc.front().x,size.first) && Near(arc.back().x,size.first) &&
            Near(arc.front().y,0) && Near(arc.back().y,size.second) && Near(arc[32].x,0) && Near(arc[32].y,size.second/2),
            "arc drag width sets bow depth and height sets the endpoint span");
    }
    {
        Annotation arc;arc.type=Annotation::Type::Shape;arc.shapeKind=ShapeKind::Arc;
        arc.x1=0;arc.x2=80;arc.y1=100;arc.y2=0;arc.dash={8,4};
        NormalizeOpenShapeStyle(arc);
        Expect(arc.shapeDrawMode==ShapeDrawMode::Outline && arc.dash==std::vector<double>({8,4}),"arc keeps a line-style dash without filling");
        const auto leftAngle=shape_rotation::ArcAngleFromDrag(10,90),rightAngle=shape_rotation::ArcAngleFromDrag(90,10);
        const auto left=shape_outline::BuildOriented(ShapeKind::Arc,0,0,80,100,0,0,leftAngle);
        const auto right=shape_outline::BuildOriented(ShapeKind::Arc,0,0,80,100,0,0,rightAngle);
        Expect(Near(left[32].x,0) && Near(right[32].x,80) && Near(right.front().x,0),"drag direction selects opposite parentheses");
        arc.shapeAngle=rightAngle;
        Expect(shape_outline::HitOpenStroke(arc,80,50,2) && !shape_outline::HitOpenStroke(arc,0,50,2),"reversed arc hit follows its curve");
        arc.shapeAngle=0;
        Expect(shape_outline::HitOpenStroke(arc,0,50,2) && !shape_outline::HitOpenStroke(arc,80,50,2),"arc hit follows its stroke instead of the empty opening");
        arc.shapeAngle=quarter;
        Expect(shape_outline::HitOpenStroke(arc,40,90,2) && !shape_outline::HitOpenStroke(arc,40,10,2),"arc hit follows whole-shape rotation");
        HDC dc=CreateCompatibleDC(nullptr);BITMAPINFO info{};void* bits=nullptr;
        info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);info.bmiHeader.biWidth=200;info.bmiHeader.biHeight=-200;
        info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;
        auto bitmap=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
        Expect(dc && bitmap && bits,"arc DIB");auto old=SelectObject(dc,bitmap);
        auto* pixels=static_cast<uint32_t*>(bits);std::fill_n(pixels,40000,0x00808080u);
        ui::DrawDashedShapeOutline(dc,ShapeKind::Arc,RECT{30,40,150,160},0,3,RGB(255,0,0),255,{},1);
        GdiFlush();
        Expect((pixels[100*200+30]&0xffffff)==0x00ff0000u && (pixels[100*200+150]&0xffffff)==0x00808080u &&
            (pixels[100*200+100]&0xffffff)==0x00808080u,"arc drawing leaves its interior and opening unpainted");
        const auto inkCount=[&](){return std::count_if(pixels,pixels+40000,[](auto p){return (p&0xffffff)==0x00ff0000u;});};
        const auto solidInk=inkCount();std::fill_n(pixels,40000,0x00808080u);
        ui::DrawDashedShapeOutline(dc,ShapeKind::Arc,RECT{30,40,150,160},0,3,RGB(255,0,0),255,{8,4},1);
        GdiFlush();Expect(inkCount()>0 && inkCount()<solidInk,"dashed arc leaves real gaps");
        std::fill_n(pixels,40000,0x00808080u);
        ui::DrawDashedShapeOutline(dc,ShapeKind::Arc,RECT{30,40,150,160},0,3,RGB(255,0,0),255,{},1,0,rightAngle);
        GdiFlush();Expect((pixels[100*200+150]&0xffffff)==0x00ff0000u &&
            (pixels[100*200+30]&0xffffff)==0x00808080u,"reversed arc paints the other side with an open gap");
        SelectObject(dc,old);DeleteObject(bitmap);DeleteDC(dc);
    }
    const std::vector<int> turns{0, 1, 2, 3, 0};
    const auto encoded = view_rotation_record::Encode(turns);
    std::vector<int> decoded{3};
    Expect(encoded && *encoded == "R1:01230", "rotation state suffix uses quarter turns");
    Expect(view_rotation_record::Decode(*encoded, decoded) && decoded == turns, "page rotations round trip");
    for (const auto invalid : {"R2:0123", "R1:4", "R1:-1", "R1:0junk", "0123"}) {
        const auto before = decoded;
        Expect(!view_rotation_record::Decode(invalid, decoded) && decoded == before, "invalid suffix preserves output");
    }
    Expect(!view_rotation_record::Encode(std::vector<int>{-1}) && !view_rotation_record::Encode(std::vector<int>{4}),
        "only normalized rotation states can be written");
    Expect(!view_rotation_record::Decode(std::string("R1:") + std::string(view_rotation_record::kMaxPages + 1, '0'), decoded),
        "rotation input is bounded");
    constexpr double width = 595.276, height = 841.89;
    const page_rotation::Point p{23.125, 701.75};
    for (int turn = 0; turn < 4; ++turn) {
        const auto projected = page_rotation::FromCanonical(p, width, height, turn);
        const auto restored = page_rotation::ToCanonical(projected, width, height, turn);
        Expect(Near(p.x, restored.x) && Near(p.y, restored.y), "non-square point inverse");
        const auto extent = page_rotation::Extent(width, height, turn);
        Expect(Near(extent.width, turn % 2 ? height : width), "odd turns exchange extent");
        Annotation text;
        text.type = Annotation::Type::TextBox;
        text.x1 = p.x; text.y1 = p.y; text.x2 = p.x + 123; text.y2 = p.y - 45;
        text.text = L"日本語 test";
        const auto view = annotation_rotation::InBasis(text, turn, width, height);
        Expect(view.has_value() && view->contentRotation == turn, "text stays attached to paper");
        const auto logical = annotation_rotation::ContentExtent(*view);
        Expect(Near(logical.width, 123) && Near(logical.height, 45), "local text dimensions preserved");
        const auto canonical = annotation_rotation::Canonical(*view);
        Expect(canonical && canonical->contentRotation == 0 &&
            Near(std::min(canonical->x1, canonical->x2), text.x1) &&
            Near(std::max(canonical->y1, canonical->y2), text.y1), "view text returns to paper coordinates");
        Annotation input = *view;
        input.contentRotation = 0;
        const auto saved = annotation_rotation::Canonical(input);
        const auto reopened = annotation_rotation::InBasis(*saved, turn, width, height);
        Expect(reopened && reopened->contentRotation == 0, "text created in rotated view reopens upright there");
        for (const int nextTurn : {0, 1, 2, 3, 0}) {
            const auto copy = annotation_rotation::InBasis(text, nextTurn, width, height);
            Expect(copy && text.x1 == p.x && text.y1 == p.y, "repeated view changes never mutate original geometry");
        }
    }
    Annotation path;
    path.type = Annotation::Type::Freehand;
    path.path = {{1.25, 2.5}, {34.5, 67.25}};
    path.quads = {1, 2, 3, 4, 5, 6, 7, 8};
    for (int turn = 0; turn < 4; ++turn) {
        const auto view = annotation_rotation::InBasis(path, turn, width, height);
        const auto restored = annotation_rotation::Canonical(*view);
        Expect(restored && Near(restored->path[1].x, 34.5) && Near(restored->quads[7], 8), "path and quad share exact basis");
    }
    for (int native = 0; native < 4; ++native) for (int view = 0; view < 4; ++view) {
        Annotation text;
        text.type=Annotation::Type::TextBox;text.x1=125;text.y1=630;text.x2=305;text.y2=585;
        const auto p = annotation_rotation::InBasis(text,native+view,500,700,20,30);
        const auto restored = annotation_rotation::Canonical(*p);
        Expect(restored && Near(std::min(restored->x1,restored->x2),125) &&
            Near(std::max(restored->y1,restored->y2),630), "native rotation and crop offset round trip");
        clrop::Item item;item.kind=clrop::Item::Kind::Text;item.bbox=std::array<double,4>{125,630,180,45};
        const auto projected=clrop::ProjectItem(item,500,700,native+view,20,30);
        Expect(projected.bbox && Near((*projected.bbox)[0],std::min(p->x1,p->x2)) &&
               projected.contentRotation==p->contentRotation*90,"readonly and editable projection agree");
    }
    for (int turn=0;turn<4;++turn) {
        const auto triangle=shape_outline::BuildOriented(ShapeKind::Triangle,10,20,turn%2?50:110,turn%2?120:60,0,turn);
        Expect(triangle.size()==4,"triangle remains a closed polygon");
        const auto expected=page_rotation::FromCanonical({50,40},100,40,turn);
        Expect(Near(triangle[0].x,10+expected.x) && Near(triangle[0].y,(turn%2?120:60)-expected.y),
               "asymmetric triangle apex rotates with paper");
    }
    HDC dc=CreateCompatibleDC(nullptr);
    BITMAPINFO info{}; info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=3;info.bmiHeader.biHeight=-2;info.bmiHeader.biPlanes=1;
    info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void* bits=nullptr;HBITMAP source=CreateDIBSection(dc,&info,DIB_RGB_COLORS,&bits,nullptr,0);
    Expect(dc && source && bits,"pixel test DIB allocation");
    const uint32_t values[]={0xff010203,0xff111213,0xff212223,0xff313233,0xff414243,0xff515253};
    std::copy(std::begin(values),std::end(values),static_cast<uint32_t*>(bits));
    for (int turn=0;turn<4;++turn) {
        int w=0,h=0;HBITMAP rotated=ui::RotateTopDownDibQuarterTurns(dc,source,turn,&w,&h);
        Expect(rotated && w==(turn%2?2:3) && h==(turn%2?3:2),"pixel extent rotates exactly");
        int rw=0,rh=0;HBITMAP restored=ui::RotateTopDownDibQuarterTurns(dc,rotated,-turn,&rw,&rh);
        DIBSECTION section{};GetObjectW(restored,sizeof(section),&section);
        Expect(restored && rw==3 && rh==2 && std::equal(std::begin(values),std::end(values),
            static_cast<uint32_t*>(section.dsBm.bmBits)),"quarter-turn raster is exactly reversible");
        DeleteObject(restored);DeleteObject(rotated);
    }
    const auto old=SelectObject(dc,source);
    Expect(ui::DrawQuarterTurnBox(dc,RECT{0,0,3,2},1,[](HDC local,const RECT& rect){
        Expect(rect.right==2 && rect.bottom==3,"rotated drawing receives logical extent");
        SetPixelV(local,0,0,RGB(254,100,20));
    }),"rotated GDI composition succeeds");
    Expect(GetPixel(dc,2,0)==RGB(254,100,20),"content top-left maps to rotated corner");
    PatBlt(dc,0,0,3,2,WHITENESS);
    ui::FillPolygonAlpha(dc,{{0,0},{3,0},{3,2},{0,2}},RGB(255,0,0),128);
    const COLORREF blended=GetPixel(dc,1,1);
    Expect(GetRValue(blended)==255 && std::abs(int(GetGValue(blended))-127)<=1 &&
           std::abs(int(GetBValue(blended))-127)<=1,"readonly shape fill retains the stored translucency");
    SelectObject(dc,old);DeleteObject(source);DeleteDC(dc);

    // The reader consumes the current editor's saved lines and physical sizes.
    HDC textDc=CreateCompatibleDC(nullptr);
    BITMAPINFO textInfo{};textInfo.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    textInfo.bmiHeader.biWidth=320;textInfo.bmiHeader.biHeight=-320;
    textInfo.bmiHeader.biPlanes=1;textInfo.bmiHeader.biBitCount=32;textInfo.bmiHeader.biCompression=BI_RGB;
    void* textBits=nullptr;
    HBITMAP textBitmap=CreateDIBSection(textDc,&textInfo,DIB_RGB_COLORS,&textBits,nullptr,0);
    Expect(textDc && textBitmap && textBits,"reader text surface allocation");
    const auto previousTextBitmap=SelectObject(textDc,textBitmap);
    for (double pointSize:{6.0,10.0626,18.0,36.0}) for (bool vertical:{false,true}) {
        clrop::Item item;item.kind=clrop::Item::Kind::Text;item.id=L"saved-text-id";
        item.pt=pointSize;item.font=L"Arial";item.color="#2040C0";
        item.content=L"MMMM　WWWW";item.lines={L"MMMM",L"",L"WWWW"};
        item.writingMode=vertical ? "vertical_rl" : "horizontal";
        int inkWidth=0,inkHeight=0;
        for (int turn=0;turn<4;++turn) {
            const int w=turn%2 ? 100 : 240,h=turn%2 ? 240 : 100;
            item.contentRotation=turn*90;item.bbox=std::array<double,4>{0,double(h),double(w),double(h)};
            PatBlt(textDc,0,0,320,320,WHITENESS);
            Expect(readonly_viewer::DrawAnnotationText(textDc,RECT{0,0,w,h},item),"reader draws current saved text at every font and rotation");
            GdiFlush();int l=320,t=320,r=-1,b=-1;
            const auto* pixels=static_cast<const DWORD*>(textBits);
            for(int y=0;y<320;++y)for(int x=0;x<320;++x)if((pixels[y*320+x]&0xffffff)!=0xffffff) {
                l=std::min(l,x);r=std::max(r,x);t=std::min(t,y);b=std::max(b,y);
            }
            Expect(r>=l && b>=t && r<w && b<h,"reader text stays inside its saved physical box");
            const int iw=r-l+1,ih=b-t+1;
            if (!turn) {inkWidth=iw;inkHeight=ih;}
            else Expect(std::abs(iw-(turn%2?inkHeight:inkWidth))<=2 &&
                        std::abs(ih-(turn%2?inkWidth:inkHeight))<=2,"rotation retains the exact text size and line arrangement");
            Expect(item.id==L"saved-text-id" && item.lines.size()==3,"reader painting retains source IDs and saved line breaks");
        }
    }
    Expect(annotation_text::FontHeight(10.0626)==81,"reader uses the editor's 576-DPI font-height rounding");
    Expect(annotation_text::FontHeight(1e300)==0,"unrepresentable font sizes fail before integer conversion");
    clrop::Item invalidText;invalidText.bbox=std::array<double,4>{0,1,1e200,1};
    Expect(!readonly_viewer::DrawAnnotationText(textDc,RECT{0,0,100,100},invalidText),"oversized annotation rasters fail locally");
    readonly_viewer::ClearAnnotationTextCache();
    SelectObject(textDc,previousTextBitmap);DeleteObject(textBitmap);DeleteDC(textDc);

    FPDF_DOCUMENT document=FPDF_CreateNewDocument();
    FPDF_PAGE page=FPDFPage_New(document,0,600,800);
    Expect(document && page,"native rotation fixture allocation");
    FPDFPage_SetCropBox(page,20,30,520,730);
    FPDF_PAGEOBJECT rectangle=FPDFPageObj_CreateNewRect(80,650,20,30);
    Expect(rectangle && FPDFPageObj_SetFillColor(rectangle,255,0,0,255) &&
           FPDFPath_SetDrawMode(rectangle,FPDF_FILLMODE_ALTERNATE,0),"native rotation coloured rectangle");
    FPDFPage_InsertObject(page,rectangle);Expect(FPDFPage_GenerateContent(page),"native rotation fixture content");
    const auto addLink = [&](const FS_RECTF& bounds, const char* uri) {
        FPDF_ANNOTATION link = FPDFPage_CreateAnnot(page, FPDF_ANNOT_LINK);
        Expect(link && FPDFAnnot_SetRect(link, &bounds) && (!uri || FPDFAnnot_SetURI(link, uri)),
               "create embedded link annotation");
        FPDFPage_CloseAnnot(link);
    };
    constexpr char uri[] = "urn:example:embedded%20link?a=1&b=2#part";
    addLink({80, 680, 100, 650}, uri);
    addLink({100, 680, 120, 650}, uri);
    addLink({120, 680, 140, 650}, nullptr);
    FS_RECTF crop{};
    Expect(FPDF_GetPageBoundingBox(page,&crop) && crop.left==20 && crop.bottom==30 && crop.right==520 && crop.top==730,
           "PDF engine exposes original crop coordinates");
    for (int native=0;native<4;++native) for (int view=0;view<4;++view) {
        FPDFPage_SetRotation(page,native);
        const int turn=page_rotation::Normalize(native+view);
        const int w=turn%2?700:500,h=turn%2?500:700;
        FPDF_BITMAP bitmap=FPDFBitmap_Create(w,h,1);Expect(bitmap!=nullptr,"native raster allocation");
        FPDFBitmap_FillRect(bitmap,0,0,w,h,0xffffffff);
        FPDF_RenderPageBitmap(bitmap,page,0,0,w,h,view,0);
        const auto* buffer=static_cast<const uint8_t*>(FPDFBitmap_GetBuffer(bitmap));
        const int stride=FPDFBitmap_GetStride(bitmap);
        double sumX=0,sumY=0;size_t count=0;
        for (int y=0;y<h;++y) for (int x=0;x<w;++x) {
            const auto* pixel=buffer+static_cast<size_t>(y)*stride+x*4;
            if (pixel[2]>200 && pixel[0]<30 && pixel[1]<30) {sumX+=x+0.5;sumY+=y+0.5;++count;}
        }
        const auto point=page_rotation::FromCanonical({90-20,665-30},500,700,turn);
        Expect(count>500 && std::abs(sumX/count-point.x)<1 && std::abs(sumY/count-(h-point.y))<1,
               "PDF engine native rotation and view rotation match projected crop coordinates");
        FPDFBitmap_Destroy(bitmap);

        const embedded_pdf_link::PageView linkView{0, -16, 27, w, h, view};
        const auto clientPoint = [&](double x, double y) {
            const auto projected = page_rotation::FromCanonical({x - 20, y - 30}, 500, 700, turn);
            return POINT{linkView.left + std::lround(projected.x),
                         linkView.top + std::lround(h - projected.y)};
        };
        const POINT linked = clientPoint(90, 665);
        const POINT noAction = clientPoint(130, 665);
        const POINT same[] = {linked, clientPoint(91, 665)};
        const POINT mixed[] = {linked, clientPoint(110, 665)};
        Expect(embedded_pdf_link::ReadUri(document, linkView, same, 2) ==
                   L"urn:example:embedded%20link?a=1&b=2#part",
               "points on the same linked graphic preserve the URI with crop and both rotations");
        Expect(embedded_pdf_link::ReadUri(document, linkView, mixed, 2).empty(),
               "different links with the same URI do not form one gesture");
        Expect(embedded_pdf_link::ReadUri(document, linkView, &noAction, 1).empty(),
               "link without a URI action has no preview or copy text");
    }
    {
        const embedded_pdf_link::PageView view{0, 0, 0, 500, 700, 0};
        const POINT hit{100, 100};
        embedded_pdf_link::ClickSequence clicks;
        for (DWORD tick : {100, 200, 300}) {
            clicks.Begin(view, hit, tick, 500);
            Expect(clicks.End(view, hit, tick + 20, 500) == (tick == 300),
                   "only the third completed click triggers copy");
        }
        clicks.Begin(view, hit, 500, 500);
        clicks.Drag({400, 600});
        Expect(!clicks.End(view, hit, 510, 500) && clicks.count == 0, "drag cancels the gesture");
        clicks.Begin(view, hit, 600, 500);
        Expect(!clicks.End(view, hit, 1200, 500) && clicks.count == 0, "held click is not counted");
        clicks.Begin(view, hit, 1300, 500);
        auto scrolled = view;
        --scrolled.top;
        Expect(!clicks.End(scrolled, hit, 1350, 500) && clicks.count == 0, "viewport change cancels the gesture");
        clicks.Begin(view, hit, 1400, 500);
        Expect(!clicks.End(view, hit, 1410, 500), "first click starts a new sequence");
        clicks.Begin(view, hit, 2000, 500);
        Expect(!clicks.End(view, hit, 2010, 500) && clicks.count == 2, "timeout starts a new sequence");
    }
    {
        // The hover preview shows the whole URL: a long one wraps instead of being shortened.
        HWND window = CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 420, 300, nullptr, nullptr,
                                      GetModuleHandleW(nullptr), nullptr);
        Expect(window != nullptr, "preview test window");
        const HFONT font = static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
        RECT client{};
        GetClientRect(window, &client);
        const std::wstring shortUri = L"https" L"://example.invalid/a";
        std::wstring longUri = L"https" L"://example.invalid/reader-target?q=";
        longUri.append(400, L'x');
        embedded_pdf_link::PreviewScroll scroll;
        const RECT one = embedded_pdf_link::PreviewArea(window, font, 96, shortUri, {20, 20}, scroll);
        const RECT many = embedded_pdf_link::PreviewArea(window, font, 96, longUri, {20, 20}, scroll);
        Expect(scroll.limit == 0, "URLs fitting the view do not capture wheel input");
        Expect(!IsRectEmpty(&one) && one.bottom - one.top == MulDiv(24, 96, 96),
               "a short URL keeps the one-line preview");
        Expect(many.bottom - many.top > 2 * (one.bottom - one.top), "a long URL wraps onto more lines");
        Expect(many.left >= 0 && many.top >= 0 && many.right <= client.right && many.bottom <= client.bottom,
               "the wrapped preview stays inside the view");
        const embedded_pdf_link::PreviewMetrics metrics(96);
        HDC dc = GetDC(window);
        const HGDIOBJ old = SelectObject(dc, font);
        RECT needed{0, 0, (many.right - many.left) - 2 * metrics.padX, 0};
        DrawTextW(dc, longUri.c_str(), static_cast<int>(longUri.size()), &needed,
                  embedded_pdf_link::kPreviewTextFormat | DT_CALCRECT);
        SelectObject(dc, old);
        ReleaseDC(window, dc);
        Expect(needed.bottom <= (many.bottom - many.top) - 2 * metrics.padY,
               "every wrapped line of the URL fits in the preview");
        longUri.append(4096, L'x');
        const RECT tall = embedded_pdf_link::PreviewArea(window, font, 96, longUri, {20, 20}, scroll);
        Expect(scroll.limit > 0 && scroll.offset == 0, "overflow starts at the URL prefix");
        dc = GetDC(window);
        const HGDIOBJ previous = SelectObject(dc, font);
        RECT full{0, 0, tall.right - tall.left - 2 * metrics.padX, 0};
        DrawTextW(dc, longUri.c_str(), static_cast<int>(longUri.size()), &full,
                  embedded_pdf_link::kPreviewTextFormat | DT_CALCRECT);
        SelectObject(dc, previous);
        ReleaseDC(window, dc);
        scroll.Wheel(-1, 60);
        scroll.Wheel(-1, 60);
        Expect(scroll.offset == 1, "fractional wheel movement accumulates");
        for (int i = 0; i < 100; ++i) scroll.Wheel(-WHEEL_DELTA, 60);
        Expect(scroll.offset == scroll.limit && full.bottom - scroll.offset == tall.bottom - tall.top - 2 * metrics.padY,
               "the final wrapped line is reachable");
        for (int i = 0; i < 100; ++i) scroll.Wheel(WHEEL_DELTA, 60);
        Expect(scroll.offset == 0, "scrolling back stops at the prefix");
        DestroyWindow(window);
    }
    FPDF_ClosePage(page);FPDF_CloseDocument(document);FPDF_DestroyLibrary();
    path.coordinateRotation = 1;
    path.projectedCoordinates = true;
    Expect(!annotation_rotation::Canonical(path), "missing input basis fails instead of saving wrong coordinates");
    std::cout << "Page rotation geometry: " << checks << " checks passed\n";
}
