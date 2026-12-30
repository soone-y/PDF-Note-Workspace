// Background only: a message-only owner and an in-memory DIB. No visible window or input injection.
#include "src/slide_editor/editor.cpp"
#include <iostream>
#define CHECK(v)                                                                                             \
    do {                                                                                                     \
        if (!(v)) {                                                                                          \
            std::cerr << "FAILED: " << __LINE__ << " " << #v << std::endl;                                   \
            return 1;                                                                                        \
        }                                                                                                    \
    } while (false)
int wmain(int argc, wchar_t **argv) {
    FPDF_InitLibrary();
    {
        Editor e;
        WNDCLASSW wc{};
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpfnWndProc = windowProc;
        wc.lpszClassName = L"SlideEditingChecks";
        CHECK(RegisterClassW(&wc));
        e.win =
            CreateWindowW(wc.lpszClassName, L"", 0, 0, 0, 1080, 790, HWND_MESSAGE, nullptr, wc.hInstance, &e);
        CHECK(e.win && (argc == 2 || argc == 3));
        CHECK(GetDlgItem(e.win, Adjust) != GetDlgItem(e.win, OutputList));
        e.files = {argv[1], argv[1]};
        e.command(Switch + 1);
        CHECK(e.fileIndex == 1);
        auto saveVisible = [&]() { return (GetWindowLongW(GetDlgItem(e.win, Save), GWL_STYLE) & WS_VISIBLE) != 0; };
        CHECK(!saveVisible() && !IsWindowEnabled(GetDlgItem(e.win, Save)));
        int count = 0;
        for (auto &s : e.original)
            count += int(s.boxes.size());
        CHECK(count >= 6);
        HDC dc = CreateCompatibleDC(nullptr);
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), 1080, -790, 1, 32, BI_RGB};
        void *bits = nullptr;
        HBITMAP bm = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
        auto old = SelectObject(dc, bm);
        auto paint = [&]() {
            e.paint(dc, {0, 0, 1080, 790});
            GdiFlush();
        };
        paint();
        auto whole = e.screen.sx;
        {
            auto start = e.current();
            SetDlgItemTextW(e.win, WidthInput, L"２００．５");
            SetDlgItemTextW(e.win, HeightInput, L"115.25");
            SendMessageW(e.win, WM_COMMAND, ResizeFrame, 0);
            auto resized = e.current();
            CHECK(resized.width() == 200.5 && resized.height() == 115.25);
            CHECK(std::abs(resized.l + resized.r - start.l - start.r) < 1e-6);
            CHECK(std::abs(resized.t + resized.b - start.t - start.b) < 1e-6);
            e.command(Apply);
            CHECK(std::abs(e.sheet().boxes[1].width() - 200.5) < .1);
            e.command(Undo);
            e.command(Undo);
            CHECK(e.current() == start);
            for (int i = 0; i < ratioCount; ++i) {
                auto [x, y] = ratios[i];
                e.command(RatioFirst + i);
                CHECK(e.current().width() == start.width());
                CHECK(std::abs(e.current().height() - start.width() * y / x) < 1e-6);
                if (!(e.current() == start))
                    e.command(Undo);
                e.command(RatioFirst + ratioCount + i);
                CHECK(e.current().height() == start.height());
                CHECK(std::abs(e.current().width() - start.height() * x / y) < 1e-6);
                if (!(e.current() == start))
                    e.command(Undo);
            }
            SetDlgItemTextW(e.win, WidthInput, L"500");
            e.command(Generate);
            CHECK(e.view && e.current().l == 0 && e.current().width() == 500);
            CHECK(FPDF_GetPageWidthF(e.output->page(0).get()) == 500);
            e.command(Generate);
            auto generated = e.output.get();
            for (auto bad : {L"", L"1", L"99999", L"-50", L"1.2.3", L"NaN", L"20pt"}) {
                SetDlgItemTextW(e.win, HeightInput, bad);
                e.command(Generate);
                CHECK(!e.view && e.output.get() == generated && e.history.size() == 1);
            }
            e.command(Undo);
            CHECK(e.current() == start && !e.output);
        }
        e.command(Detail);
        paint();
        CHECK(e.screen.sx > whole * 1.5);
        auto first = e.current();
        auto q = e.screen.pixels(first);
        auto cache = e.tile.bitmap.get();
        auto point = POINT{std::lround(q.l), std::lround((q.t + q.b) / 2)};
        e.press(point);
        CHECK(e.drag == 1);
        point.x += 9;
        e.motion(point);
        paint();
        CHECK(e.current() == first && e.draft.l > first.l && e.tile.bitmap.get() == cache);
        e.release(point);
        paint();
        CHECK(e.current().l > first.l && e.current().t == first.t && e.current().r == first.r);
        e.command(Compare);
        paint();
        int orange = 0;
        auto pixels = static_cast<unsigned *>(bits);
        for (int i = 0; i < 1080 * 790; ++i)
            orange += ((pixels[i] & 0xffffff) == 0xf58200);
        CHECK(orange > 50);
        e.command(Undo);
        paint();
        CHECK(e.current() == first);
        SendMessageW(e.win, WM_COMMAND, Adjust, 0);
        CHECK(e.delta().l == -.5);
        e.command(Undo);
        SendMessageW(e.win, WM_COMMAND, Adjust + 1, 0);
        paint();
        CHECK(e.delta().l == .5);
        e.command(Next);
        paint();
        CHECK(e.selected == 1 && e.delta().l == 0);
        e.command(Prev);
        paint();
        CHECK(e.selected == 0 && e.delta().l == .5);
        e.command(Apply);
        paint();
        for (size_t i = 0; i < e.original.size(); i++)
            for (size_t j = 0; j < e.original[i].boxes.size(); j++) {
                auto d = e.edit.pages[i].boxes[j] - e.original[i].boxes[j];
                CHECK(d.l == .5 && d.t == 0 && d.r == 0 && d.b == 0);
            }
        e.command(Undo);
        paint();
        CHECK(e.delta().l == .5);
        e.command(Clean);
        paint();
        CHECK(e.clean);
        e.command(Compare);
        paint();
        CHECK(!e.clean && e.compare);
        e.command(Generate);
        paint();
        CHECK(e.view && FPDF_GetPageCount(e.output->doc.get()) == count);
        CHECK(saveVisible() && IsWindowEnabled(GetDlgItem(e.win, Save)));
        auto *preview = e.output.get();
        auto before = e.current();
        POINT cursor{490, 421};
        double anchor = (cursor.x - e.camera.paper.l) / e.camera.paper.width();
        e.camera.wheel(cursor, 4 * WHEEL_DELTA);
        e.updateCamera();
        paint();
        CHECK(e.camera.zoom > 2 && e.previewTile.bitmap);
        CHECK(std::abs((cursor.x - e.camera.paper.l) / e.camera.paper.width() - anchor) < 1e-8);
        double center = e.camera.cx;
        e.camera.last = cursor;
        e.camera.moving = true;
        SendMessageW(e.win, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(430, 400));
        CHECK(e.camera.cx > center);
        SendMessageW(e.win, WM_CAPTURECHANGED, 0, 0);
        CHECK(!e.camera.moving);
        auto zoom = e.camera.zoom;
        SendMessageW(e.win, WM_KEYDOWN, VK_END, 0);
        paint();
        CHECK(e.result == count - 1 && e.camera.zoom == zoom && e.previewTile.page == e.result);
        SendMessageW(e.win, WM_KEYDOWN, VK_HOME, 0);
        paint();
        CHECK(e.result == 0 && e.output.get() == preview && e.current() == before);
        SendMessageW(e.win, WM_LBUTTONDBLCLK, 0, MAKELPARAM(430, 400));
        paint();
        CHECK(e.camera.zoom == 1 && e.camera.cx == .5 && e.camera.cy == .5);
        CHECK(SendDlgItemMessageW(e.win, OutputList, LB_GETCOUNT, 0, 0) == count);
        SendDlgItemMessageW(e.win, OutputList, LB_SETCURSEL, count - 1, 0);
        e.command(OutputList);
        CHECK(e.result == count - 1);
        HWND list = GetDlgItem(e.win, OutputList);
        CHECK(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0) == 124);
        DRAWITEMSTRUCT row{ODT_LISTBOX, OutputList, UINT(e.result), ODA_DRAWENTIRE,
                           ODS_SELECTED, list, dc, {0, 0, 190, 124}, 0};
        CHECK(SendMessageW(e.win, WM_DRAWITEM, OutputList, reinterpret_cast<LPARAM>(&row)));
        CHECK(e.thumbnails.contains(e.result));
        auto *cached = e.output.get();
        e.command(Detail);
        paint();
        CHECK(!e.view && e.detail && e.page == int(e.edit.pages.size()) - 1);
        CHECK(e.selected == int(e.sheet().boxes.size()) - 1 && e.output.get() == cached);
        e.command(Generate);
        CHECK(e.view && e.result == count - 1 && e.output.get() == cached);
        SendMessageW(list, LB_SETCURSEL, 0, 0);
        e.command(OutputList);
        e.command(Detail);
        CHECK(e.page == 0 && e.selected == 0);
        e.command(Generate);
        CHECK(e.result == 0 && e.view);
        if (argc == 3) {
            auto folder = saveBundle(argv[2], argv[1], *e.source, e.edit.pages, *e.output);
            CHECK(read(folder / L"slides.pdf") == e.output->bytes);
            auto second = saveBundle(argv[2], argv[1], *e.source, e.edit.pages, *e.output);
            CHECK(second != folder);
        }
        e.command(Generate);
        paint();
        CHECK(e.detail && !e.view);
        CHECK(!saveVisible() && !IsWindowEnabled(GetDlgItem(e.win, Save)));
        {
            auto current = e.sheet().boxes;
            auto previous = e.output.get();
            auto depth = e.history.size();
            e.command(Numbered);
            paint();
            CHECK(e.compare && e.candidate().size() == current.size());
            for (size_t i = 0; i < current.size(); ++i)
                CHECK(e.candidate()[i].b > e.original[0].boxes[i].b + 10);
            CHECK(e.sheet().boxes == current && e.output.get() == previous && e.history.size() == depth);
            e.command(Compare);
            CHECK(!e.compare && e.output.get() == previous);
            e.command(Standard);
            CHECK(e.compare && e.candidate() == e.original[0].boxes && e.output.get() == previous);
        }
        // A later invalid recipient must not change an earlier one or the cached PDF.
        {
            auto saved = e.edit;
            auto *generated = e.output.get();
            auto depth = e.history.size();
            e.edit.pages = {{600, 800, {{3, 0, 9, 80}, {30, 0, 120, 80}}},
                            {540, 800, {{0, 0, 100, 80}}}};
            CHECK(validLayout(e.edit.pages));
            e.edit.pending[{0, 0}] = {-0.5, 0, 0, 0};
            // 9/600*540 - 3/600*540 rounds below the 1% minimum.
            for (int id : {Apply, LayoutAll}) {
                bool refused = false;
                try {
                    e.command(id);
                } catch (const std::runtime_error &) {
                    refused = true;
                }
                CHECK(refused && e.history.size() == depth && e.output.get() == generated);
                CHECK(e.delta().l == -.5 && e.edit.pages[0].boxes[1].l == 30);
                CHECK(e.edit.pages[1].boxes.size() == 1 && e.edit.pages[1].boxes[0].l == 0);
            }
            e.edit = std::move(saved);
        }
        auto a = e.screen.pixels(e.current());
        POINT corner{std::lround(a.r), std::lround(a.b)};
        e.press(corner);
        CHECK(e.drag == 12);
        e.release({corner.x - 6, corner.y - 8});
        paint();
        CHECK(!e.output && e.thumbnails.empty() && e.current().b < first.b && e.current().r < first.r);
        e.command(Grid + 22);
        paint();
        CHECK(!e.detail && !e.output && e.sheet().boxes.size() == 4);
        e.command(Remove);
        CHECK(e.sheet().boxes.size() == 3);
        e.command(Add);
        e.press({300, 200});
        e.release({400, 300});
        CHECK(e.sheet().boxes.size() == 4);
        e.command(LayoutAll);
        CHECK(e.edit.pages.back().boxes.size() == 4);
        e.command(Reset);
        CHECK(e.sheet().boxes == e.original[0].boxes);
        auto other = e.edit.pages.back().boxes;
        e.command(Numbered);
        e.command(Reset);
        CHECK(!e.compare && e.sheet().boxes == e.candidate() && e.edit.pages.back().boxes == other);
        e.command(Generate);
        CHECK(e.view && FPDF_GetPageHeightF(e.output->page(0).get()) > e.original[0].boxes[0].height() + 10);
        e.command(Generate);
        e.command(Undo);
        CHECK(!e.output && e.sheet().boxes == e.original[0].boxes);
        e.command(Switch);
        CHECK(e.fileIndex == 1 && e.dirty);
        e.command(Switch);
        CHECK(e.fileIndex == 0 && !e.dirty);
        SelectObject(dc, old);
        DeleteObject(bm);
        DeleteDC(dc);
        DestroyWindow(e.win);
        std::cout << "PASS scale=" << whole << "->" << q.width() / first.width() << " orange=" << orange
                  << std::endl;
    }
    FPDF_DestroyLibrary();
    return 0;
}
