#include "editor.h"
#include "detail.h"
#ifndef SLIDE_EDITOR_STANDALONE
#include "diagnostics/write_checks.h"
#endif
#include "export.h"
#include <map>
#include "theme/built_in_theme.h"
#include "core/localization.h"
#include "ui/window_corners.h"
#include <commdlg.h>
#include <shellapi.h>
#include <iomanip>
#include <sstream>

namespace {
using namespace slides;
using localization::Text;
namespace fs = std::filesystem;

[[nodiscard]] std::vector<fs::path> choose(HWND owner, bool save) {
    ui::ScopedAuxiliaryWindowCorners corners;
    wchar_t file[32768]{};
    OPENFILENAMEW o{};
    o.lStructSize = sizeof(o);
    o.hwndOwner = owner;
    o.lpstrFilter = L"PDF\0*.pdf\0";
    o.lpstrDefExt = L"pdf";
    o.lpstrFile = file;
    o.nMaxFile = std::size(file);
    o.Flags = OFN_EXPLORER | OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_DONTADDTORECENT |
              (save ? OFN_NOTESTFILECREATE : OFN_FILEMUSTEXIST | OFN_ALLOWMULTISELECT);
    if (save ? GetSaveFileNameW(&o) : GetOpenFileNameW(&o)) {
        fs::path first = file;
        if (save || o.nFileOffset <= first.native().size())
            return {first};
        std::vector<fs::path> paths;
        for (const wchar_t *name = file + o.nFileOffset; *name; name += wcslen(name) + 1) {
            fs::path leaf = name;
            require(leaf == leaf.filename());
            paths.push_back(first / leaf);
        }
        return paths;
    }
    require(!CommDlgExtendedError());
    return {};
}

struct Edit {
    Layout pages;
    std::map<std::pair<int, int>, Box> pending{};
    [[nodiscard]] Box delta(int page, int selected) const {
        auto iter = pending.find({page, selected});
        return iter == pending.end() ? Box{} : iter->second;
    }
    int ownerPage = 0, ownerSlide = 0;
};
enum Id {
    Open = 1,
    Generate,
    Save,
    Undo,
    Detection,
    Compare,
    Standard,
    Numbered,
    Apply,
    Prev,
    Next,
    Step,
    Detail,
    Clean,
    Tools,
    Add,
    Remove,
    Reset,
    LayoutAll,
    Borders,
    Files,
    Bundle,
    OutputList,
    WidthInput,
    HeightInput,
    ResizeFrame,
    RatioMenu,
    Adjust,
    RatioFirst = 50,
    Grid = 100,
    Switch = 1000
};
constexpr std::array<std::pair<int, int>, 6> ratios{{{16, 9}, {4, 3}, {16, 10}, {1, 1}, {3, 4}, {9, 16}}};
constexpr int ratioCount = int(ratios.size());

[[nodiscard]] std::wstring dimensionText(double value) {
    std::wostringstream text;
    text.imbue(std::locale::classic());
    text << std::fixed << std::setprecision(3) << value;
    auto result = text.str();
    while (result.back() == L'0')
        result.pop_back();
    if (result.back() == L'.')
        result.pop_back();
    return result;
}

struct Editor {
    ThemeColors colors = theme::BuiltInThemeOrDefault(theme::kDefaultBuiltInThemeId);
    HWND win{};
    std::vector<fs::path> files;
    int fileIndex = 0;
    std::unique_ptr<Pdf> source, output;
    Bitmap image;
    std::map<int, Bitmap> thumbnails;
    void dropOutput() {
        previewTile = {};
        thumbnails.clear();
        output.reset();
    }
    void paintSlide(const DRAWITEMSTRUCT &item);
    Edit edit;
    Layout original;
    struct Alternative {
        std::vector<Box> boxes;
        bool selected = false;
    };
    std::map<int, Alternative> alternatives;
    [[nodiscard]] const std::vector<Box> &candidate() const {
        auto it = alternatives.find(page);
        return it != alternatives.end() && it->second.selected ? it->second.boxes : original.at(page).boxes;
    }
    std::vector<Edit> history;
    int page = 0, selected = 0, result = 0, confirm = 0;
    bool compare = false, view = false, dirty = false, detail = false;
    int drag = 0;
    POINT down{};
    Box initial{}, draft{};
    double step = .5;
    bool clean = false, adding = false;
    Mapping screen;
    DetailTile tile, previewTile;
    PreviewCamera camera;
    void updateCamera() {
        camera.layout(camera.viewport.width(), camera.viewport.height(),
                      FPDFBitmap_GetWidth(image.get()), FPDFBitmap_GetHeight(image.get()));
        invalidate();
    }
    [[nodiscard]] Box delta() const { return edit.delta(page, selected); }
    [[nodiscard]] std::wstring hint() const {
        return detail ? Text(L"slides.prototype.fine_hint") : Text(L"slides.prototype.hint");
    }
    std::wstring status = Text(L"slides.prototype.start");

    Sheet &sheet() { return edit.pages.at(page); }
    Box &current() { return sheet().boxes.at(selected); }
    void invalidate() { InvalidateRect(win, nullptr, FALSE); }
    void syncDimensions() {
        if (!source || view)
            return;
        SetDlgItemTextW(win, WidthInput, dimensionText(current().width()).c_str());
        SetDlgItemTextW(win, HeightInput, dimensionText(current().height()).c_str());
    }
    void buttons() {
        syncDimensions();
        for (int id : {WidthInput, HeightInput, ResizeFrame, RatioMenu}) {
            auto child = GetDlgItem(win, id);
            ShowWindow(child, view ? SW_HIDE : SW_SHOW);
            EnableWindow(child, source && !view && !adding);
        }
        EnableWindow(GetDlgItem(win, Generate), bool(source));
        EnableWindow(GetDlgItem(win, Save), view && output);
        ShowWindow(GetDlgItem(win, Save), view ? SW_SHOW : SW_HIDE);
        placePreviewButton();
        ShowWindow(GetDlgItem(win, Bundle), view ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(win, OutputList), view ? SW_SHOW : SW_HIDE);
        if (view)
            SendDlgItemMessageW(win, OutputList, LB_SETCURSEL, result, 0);
        for (int id : {Step, Apply})
            ShowWindow(GetDlgItem(win, id), view ? SW_HIDE : SW_SHOW);
        for (int i = 0; i < 8; ++i) {
            auto button = GetDlgItem(win, Adjust + i);
            ShowWindow(button, view ? SW_HIDE : SW_SHOW);
            EnableWindow(button, source && !view);
        }
        SetDlgItemTextW(win, Generate,
                        Text(view ? L"slides.prototype.back" : L"slides.prototype.generate").c_str());
        auto d = delta();
        bool fine = detail && !view;
        SetDlgItemTextW(win, Detail,
                        Text(view ? L"slides.prototype.edit_result" :
                             fine ? L"slides.prototype.whole" : L"slides.prototype.detail").c_str());
        SetDlgItemTextW(win, Clean,
                        Text(clean ? L"slides.prototype.show" : L"slides.prototype.clean").c_str());
        SetDlgItemTextW(win, Prev, Text(fine ? L"slides.prototype.prior" : L"slides.prototype.prev").c_str());
        SetDlgItemTextW(win, Next,
                        Text(fine ? L"slides.prototype.following" : L"slides.prototype.next").c_str());
        EnableWindow(GetDlgItem(win, Detail), bool(source));
        for (int id : {Undo, Detection, Tools})
            ShowWindow(GetDlgItem(win, id), view ? SW_HIDE : SW_SHOW);
        EnableWindow(GetDlgItem(win, Tools), source && !view);
        ShowWindow(GetDlgItem(win, Files), files.size() > 1 ? SW_SHOW : SW_HIDE);
        ShowWindow(GetDlgItem(win, Clean), fine ? SW_SHOW : SW_HIDE);
        bool changed = d.l != 0 || d.t != 0 || d.r != 0 || d.b != 0;
        EnableWindow(GetDlgItem(win, Detection), source && !view && !original.at(page).boxes.empty());
        for (int id : {Undo, Apply, Step})
            EnableWindow(GetDlgItem(win, id),
                         source && !view && (id != Undo || !history.empty()) && (id != Apply || changed));
        int index = view ? result : page;
        int n = view ? FPDF_GetPageCount(output->doc.get()) : int(edit.pages.size());
        if (fine) {
            index = selected;
            n = int(sheet().boxes.size());
        }
        EnableWindow(GetDlgItem(win, Prev), index > 0);
        EnableWindow(GetDlgItem(win, Next), index + 1 < n);
        invalidate();
    }
    void placePreviewButton() {
        RECT client{};
        GetClientRect(win, &client);
        MoveWindow(GetDlgItem(win, Generate), client.right - 248, 10, view ? 112 : 232, 31, TRUE);
    }
    void layout() {
        RECT client{};
        GetClientRect(win, &client);
        int right = client.right - 232;
        auto place = [&](int id, int x, int y, int w) { MoveWindow(GetDlgItem(win, id), x, y, w, 31, TRUE); };
        place(Open, 14, 10, 118);
        place(Undo, 142, 10, 110);
        place(Detection, 262, 10, 132);
        place(Detail, 404, 10, 132);
        place(Tools, 546, 10, 106);
        place(Clean, right, 594, 210);
        place(Bundle, right, 136, 210);
        MoveWindow(GetDlgItem(win, OutputList), right, 179, 210, std::max(100L, client.bottom - 236), TRUE);
        place(Files, right, client.bottom - 37, 210);
        placePreviewButton();
        place(Save, right + 104, 10, 112);
        place(Prev, right, 68, 100);
        place(Next, right + 110, 68, 100);
        place(WidthInput, right, 284, 100);
        place(HeightInput, right + 110, 284, 100);
        place(RatioMenu, right, 320, 100);
        place(ResizeFrame, right + 110, 320, 100);
        place(Step, right, 355, 210);
        for (int i = 0; i < 8; ++i)
            place(Adjust + i, right + 63 + (i % 2) * 76, 410 + (i / 2) * 35, 70);
        place(Apply, right, 553, 210);
    }
    void create() {
        auto add = [&](int id, std::wstring label) {
            HWND button =
                CreateWindowW(L"BUTTON", label.c_str(), WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, win,
                              reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            require(button != nullptr);
        };
        for (int id : {WidthInput, HeightInput}) {
            auto field = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                         WS_CHILD | ES_CENTER | ES_AUTOHSCROLL, 0, 0, 0, 0, win,
                                         reinterpret_cast<HMENU>(INT_PTR(id)), GetModuleHandleW(nullptr), nullptr);
            require(field != nullptr);
            SendMessageW(field, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
            SendMessageW(field, EM_SETLIMITTEXT, 32, 0);
        }
        add(RatioMenu, Text(L"slides.prototype.ratios"));
        add(ResizeFrame, Text(L"slides.prototype.resize"));
        add(Bundle, Text(L"slides.prototype.bundle"));
        auto list = CreateWindowW(
            L"LISTBOX", nullptr, WS_CHILD | WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOTIFY |
                                     LBS_NOINTEGRALHEIGHT, 0, 0, 0, 0, win,
            reinterpret_cast<HMENU>(INT_PTR(OutputList)), GetModuleHandleW(nullptr), nullptr);
        require(list != nullptr);
        SendMessageW(list, WM_SETFONT, reinterpret_cast<WPARAM>(GetStockObject(DEFAULT_GUI_FONT)), FALSE);
        add(Files, Text(L"slides.prototype.files"));
        add(Detail, Text(L"slides.prototype.detail"));
        add(Clean, Text(L"slides.prototype.clean"));
        add(Tools, Text(L"slides.prototype.tools"));
        add(Open, Text(L"slides.prototype.open"));
        add(Undo, Text(L"slides.prototype.undo"));
        add(Detection, Text(L"slides.prototype.compare"));
        add(Generate, Text(L"slides.prototype.generate"));
        add(Save, Text(L"slides.prototype.save"));
        add(Prev, Text(L"slides.prototype.prev"));
        add(Next, Text(L"slides.prototype.next"));
        add(Apply, Text(L"slides.prototype.apply"));
        add(Step, Text(L"slides.prototype.step") + L"   0.5 pt");
        for (int i = 0; i < 8; ++i)
            add(Adjust + i, i % 2 ? L"+" : L"−");
        layout();
        buttons();
    }
    [[nodiscard]] bool discard(int action) {
        if (dirty && confirm != action) {
            confirm = action;
            status = Text(L"slides.prototype.discard");
            invalidate();
            return false;
        }
        confirm = 0;
        return true;
    }
    void commit(Edit next) {
        require(validLayout(next.pages));
        edit.ownerPage = page;
        edit.ownerSlide = selected;
        history.push_back(edit);
        if (history.size() > 80)
            history.erase(history.begin());
        edit = std::move(next);
        dirty = true;
        dropOutput();
        confirm = 0;
        status = hint();
    }
    void adjust(Box box) {
        require(sheet().valid(box));
        Edit next = edit;
        next.pending[{page, selected}] = delta() + (box - current());
        next.pages[page].boxes[selected] = box;
        commit(std::move(next));
    }
    [[nodiscard]] double dimension(int id, double exact) const {
        wchar_t buffer[34]{};
        GetDlgItemTextW(win, id, buffer, int(std::size(buffer)));
        std::wstring value(buffer);
        if (value == dimensionText(exact))
            return exact; // Preserve the untouched edge despite display rounding.
        for (auto &ch : value) {
            if (ch >= L'０' && ch <= L'９')
                ch = wchar_t(ch - L'０' + L'0');
            if (ch == L'．')
                ch = L'.';
            if ((ch < L'0' || ch > L'9') && ch != L'.')
                return 0;
        }
        std::wistringstream input(value);
        input.imbue(std::locale::classic());
        double result = 0;
        if (!(input >> result) || !input.eof() || !std::isfinite(result))
            return 0;
        return result;
    }
    [[nodiscard]] bool resizeFrame(int id) {
        Box old = current();
        double w = dimension(WidthInput, old.width()), h = dimension(HeightInput, old.height());
        if (id != ResizeFrame) {
            int index = id - RatioFirst;
            auto [x, y] = ratios.at(index % ratioCount);
            if (index < ratioCount)
                h = w * y / x;
            else
                w = h * x / y;
        }
        auto invalid = [&]() {
            status = Text(L"slides.prototype.size_error");
            invalidate();
            return false;
        };
        if (!(w > 0 && w <= sheet().w && h > 0 && h <= sheet().h))
            return invalid();
        Box box = old;
        if (w != old.width()) {
            box.l = std::clamp(old.l + (old.width() - w) / 2, 0., sheet().w - w);
            box.r = std::min(sheet().w, box.l + w);
        }
        if (h != old.height()) {
            box.t = std::clamp(old.t + (old.height() - h) / 2, 0., sheet().h - h);
            box.b = std::min(sheet().h, box.t + h);
        }
        if (!sheet().valid(box))
            return invalid();
        if (!(box == old))
            adjust(box);
        status = hint();
        return true;
    }
    void ratioMenu() {
        HMENU menu = CreatePopupMenu();
        require(menu != nullptr);
        int cmd = RatioFirst;
        for (auto key : {L"slides.prototype.keep_width", L"slides.prototype.keep_height"}) {
            if (cmd != RatioFirst)
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(menu, MF_GRAYED, 0, Text(key).c_str());
            for (auto [w, h] : ratios) {
                auto title = std::to_wstring(w) + L" : " + std::to_wstring(h);
                AppendMenuW(menu, MF_STRING, cmd++, title.c_str());
            }
        }
        popup(menu, RatioMenu);
    }
    void command(int id) {
        if (drag || camera.moving)
            return;
        if (source && !view && !adding) {
            if (id == RatioMenu) {
                ratioMenu();
                return;
            }
            if (id == ResizeFrame || (id >= RatioFirst && id < RatioFirst + 2 * ratioCount)) {
                if (resizeFrame(id))
                    buttons();
                return;
            }
            if (id == Generate && !resizeFrame(ResizeFrame))
                return;
        }
        if (id == Files) {
            HMENU popup = CreatePopupMenu();
            require(popup != nullptr);
            for (int i = 0; i < int(files.size()); ++i) {
                auto title = files[i].filename().wstring();
                for (size_t p = 0; (p = title.find(L'&', p)) != std::wstring::npos; p += 2)
                    title.insert(p, L"&");
                AppendMenuW(popup, MF_STRING | (i == fileIndex ? MF_CHECKED : 0), Switch + i, title.c_str());
            }
            RECT rect{};
            GetWindowRect(GetDlgItem(win, Files), &rect);
            int cmd = TrackPopupMenu(popup, TPM_RETURNCMD | TPM_NONOTIFY | TPM_BOTTOMALIGN, rect.left,
                                     rect.top, 0, win, nullptr);
            DestroyMenu(popup);
            if (cmd && cmd != Switch + fileIndex)
                command(cmd);
            return;
        }
        if (id != Open && id < Switch)
            confirm = 0;
        if (id == Open || id >= Switch) {
            if (!discard(id))
                return;
            auto paths = id == Open ? choose(win, false) : files;
            if (paths.empty())
                return;
            int position = id == Open ? 0 : id - Switch;
#ifndef SLIDE_EDITOR_STANDALONE
            require(write_checks::IsSafeLocalPath(paths.at(position)));
#endif
            auto pdf = std::make_unique<Pdf>(read(paths.at(position)));
            auto pages = detect(*pdf, true);
            auto bmp = render(pdf->page(0).get(), 2200);
            auto detected = pages;
            bool missing = false;
            for (auto &s : pages)
                if (s.boxes.empty()) {
                    s.boxes.push_back({0, 0, s.w, s.h});
                    missing = true;
                }
            require(validLayout(pages));
            auto caption = Text(L"slides.prototype.title") + L"   —   " + paths[position].filename().wstring();
            alternatives.clear();
            compare = false;
            original = std::move(detected);
            fileIndex = position;
            files = std::move(paths);
            SetWindowTextW(win, caption.c_str());
            tile = {};
            clean = adding = false;
            edit = {std::move(pages), {}};
            source = std::move(pdf);
            image = std::move(bmp);
            page = selected = result = 0;
            view = dirty = detail = false;
            history.clear();
            dropOutput();
            status = missing ? Text(L"slides.prototype.missing") : hint();
        } else if (!source)
            return;
        else if (id == Bundle && view) {
            ui::ScopedAuxiliaryWindowCorners corners;
            auto parent = selectDirectory(win, Text(L"slides.prototype.destination"));
            if (parent.empty())
                return;
#ifndef SLIDE_EDITOR_STANDALONE
            require(write_checks::IsSafeLocalPath(parent));
#endif
            auto path = saveBundle(parent, files.at(fileIndex), *source, edit.pages, *output);
            dirty = false;
            status = Text(L"slides.prototype.saved") + L"   " + path.filename().wstring();
        } else if (id == Save && view && output) {
            auto path = choose(win, true);
            if (path.empty())
                return;
#ifndef SLIDE_EDITOR_STANDALONE
            require(write_checks::IsSafeLocalPath(path.front()));
#endif
            saveNew(path.front(), output->bytes);
            dirty = false;
            status = Text(L"slides.prototype.saved");
        } else if (id == Detail && view) {
            int local = result;
            int owner = 0;
            while (local >= int(edit.pages.at(owner).boxes.size())) {
                local -= int(edit.pages.at(owner).boxes.size());
                ++owner;
            }
            image = render(source->page(owner).get(), 2200);
            page = owner;
            selected = local;
            tile = {};
            view = clean = adding = false;
            detail = true;
            status = hint();
        } else if (id == Generate) {
            if (view) {
                image = render(source->page(page).get(), 2200);
                view = false;
                status = hint();
            } else {
                if (!output)
                    output = std::make_unique<Pdf>(generate(*source, edit.pages));
                int start = selected;
                for (int i = 0; i < page; ++i)
                    start += int(edit.pages.at(i).boxes.size());
                auto preview = render(output->page(start).get(), 2200);
                SendDlgItemMessageW(win, OutputList, LB_RESETCONTENT, 0, 0);
                int n = 0;
                for (size_t i = 0; i < edit.pages.size(); ++i)
                    for (size_t j = 0; j < edit.pages[i].boxes.size(); ++j) {
                        auto text = localization::Format(
                            L"slides.prototype.entry",
                            {{L"slide", std::to_wstring(++n)}, {L"page", std::to_wstring(i + 1)}});
                        require(SendDlgItemMessageW(win, OutputList, LB_ADDSTRING, 0,
                                                    reinterpret_cast<LPARAM>(text.c_str())) >= 0);
                    }
                image = std::move(preview);
                camera = {};
                result = start;
                view = true;
                status = Text(L"slides.prototype.ready");
            }
        } else if (!view && (id == Detail || id == Clean)) {
            if (id == Detail) {
                detail = !detail;
                clean = false;
            } else if (detail)
                clean = !clean;
            adding = false;
            status = hint();
        } else if (!view && detail && (id == Prev || id == Next)) {
            int next = selected + (id == Prev ? -1 : 1);
            if (next < 0 || next >= int(sheet().boxes.size()))
                return;
            selected = next;
            tile = {};
            status = hint();
        } else if (id == OutputList && view) {
            auto index = int(SendDlgItemMessageW(win, OutputList, LB_GETCURSEL, 0, 0));
            if (index < 0 || index == result)
                return;
            image = render(output->page(index).get(), 2200);
            result = index;
        } else if (id == Prev || id == Next) {
            int i = (view ? result : page) + (id == Prev ? -1 : 1);
            Pdf &pdf = view ? *output : *source;
            if (i < 0 || i >= FPDF_GetPageCount(pdf.doc.get()))
                return;
            image = render(pdf.page(i).get(), 2200);
            if (view)
                result = i;
            else {
                page = i;
                selected = 0;
                detail = false;
                tile = {};
            }
        } else if (view)
            return;
        else if (id == Undo && !history.empty()) {
            edit = std::move(history.back());
            history.pop_back();
            page = edit.ownerPage;
            selected = edit.ownerSlide;
            dropOutput();
            dirty = true;
            image = render(source->page(page).get(), 2200);
        } else if (id == Detection) {
            detectionMenu();
            return;
        } else if (id == Compare || id == Standard || id == Numbered) {
            if (original.at(page).boxes.empty())
                return;
            if (id != Compare) {
                auto &alt = alternative();
                if (id == Numbered && alt.boxes.empty())
                    return;
                alt.selected = id == Numbered;
            }
            compare = id != Compare || clean || !compare;
            clean = false;
            status = compare ? Text(L"slides.prototype.comparing") : hint();
            InvalidateRect(GetDlgItem(win, Detection), nullptr, FALSE);
        } else if (id == Step) {
            step = step == .5 ? 1 : step == 1 ? .1 : .5;
            std::wostringstream label;
            label << Text(L"slides.prototype.step") << L"   " << step << L" pt";
            SetDlgItemTextW(win, Step, label.str().c_str());
        } else if (id == Tools) {
            menu();
            return;
        } else if ((id >= Add && id <= Borders) || id >= Grid) {
            changeLayout(id);
        } else if (id == Apply) {
            Edit next = edit;
            for (size_t i = 0; i < next.pages.size(); ++i) {
                auto &s = next.pages[i];
                for (size_t j = 0; j < s.boxes.size(); ++j) {
                    if (int(i) == page && int(j) == selected)
                        continue;
                    auto a = s.boxes[j] + delta();
                    require(s.valid(a));
                    s.boxes[j] = a;
                }
            }
            next.pending.erase({page, selected});
            commit(std::move(next));
            status = Text(L"slides.prototype.applied");
        } else if (id >= Adjust && id < Adjust + 8) {
            double d = ((id - Adjust) % 2 ? step : -step);
            const Box offsets[] = {{d, 0, 0, 0}, {0, d, 0, 0}, {0, 0, -d, 0}, {0, 0, 0, -d}};
            adjust(current() + offsets[(id - Adjust) / 2]);
        }
        buttons();
    }

    [[nodiscard]] bool hasInner() const {
        for (size_t i = 0; i < original.size(); ++i)
            for (auto &pair : original[i].outlines)
                for (auto a : edit.pages[i].boxes)
                    if (a == pair.first)
                        return true;
        return false;
    }
    Alternative &alternative() {
        auto it = alternatives.find(page);
        if (it != alternatives.end())
            return it->second;
        auto boxes = withSlideNumbers(source->page(page).get(), original.at(page));
        return alternatives.emplace(page, Alternative{std::move(boxes), false}).first->second;
    }
    void detectionMenu() {
        if (original.at(page).boxes.empty())
            return;
        const auto &alt = alternative();
        HMENU m = CreatePopupMenu();
        require(m != nullptr);
        AppendMenuW(m, MF_STRING | (compare && !clean ? MF_CHECKED : 0), Compare,
                    Text(L"slides.prototype.display").c_str());
        AppendMenuW(m, MF_STRING, Reset, Text(L"slides.prototype.reset").c_str());
        if (!alt.boxes.empty()) {
            AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(m, MF_STRING, Standard, Text(L"slides.prototype.standard").c_str());
            AppendMenuW(m, MF_STRING, Numbered, Text(L"slides.prototype.numbered").c_str());
            CheckMenuRadioItem(m, Standard, Numbered, alt.selected ? Numbered : Standard, MF_BYCOMMAND);
        }
        popup(m, Detection);
    }
    void menu() {
        HMENU m = CreatePopupMenu();
        require(m != nullptr);
        AppendMenuW(m, MF_STRING, Add, Text(L"slides.prototype.add").c_str());
        AppendMenuW(m, MF_STRING | (sheet().boxes.size() < 2 ? MF_GRAYED : 0), Remove,
                    Text(L"slides.prototype.remove").c_str());
        AppendMenuW(m, MF_STRING, LayoutAll, Text(L"slides.prototype.layout").c_str());
        AppendMenuW(m, MF_STRING, Borders,
                    Text(hasInner() ? L"slides.prototype.borders" : L"slides.prototype.trim").c_str());
        AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(m, MF_GRAYED, 0, Text(L"slides.prototype.grid").c_str());
        for (int code : {11, 12, 13, 21, 22, 23, 32, 24, 33, 34}) {
            auto title = std::to_wstring(code / 10) + L" × " + std::to_wstring(code % 10);
            AppendMenuW(m, MF_STRING, Grid + code, title.c_str());
        }
        popup(m, Tools);
    }
    void popup(HMENU m, int id) {
        RECT button{};
        GetWindowRect(GetDlgItem(win, id), &button);
        int cmd =
            TrackPopupMenu(m, TPM_RETURNCMD | TPM_NONOTIFY, button.left, button.bottom, 0, win, nullptr);
        DestroyMenu(m);
        if (cmd)
            command(cmd);
    }
    void changeLayout(int id) {
        adding = false;
        Edit next = edit;
        auto &boxes = next.pages[page].boxes;
        if (id == Add) {
            require(boxes.size() < 100);
            detail = clean = false;
            adding = true;
            status = Text(L"slides.prototype.draw");
            return;
        }
        if (id == Borders) {
            bool include = hasInner(), changed = false;
            for (size_t i = 0; i < next.pages.size(); ++i)
                for (auto &box : next.pages[i].boxes)
                    for (auto [inner, outer] : original[i].outlines)
                        if (box == (include ? inner : outer)) {
                            box = include ? outer : inner;
                            changed = true;
                            break;
                        }
            if (!changed)
                return;
        } else if (id == LayoutAll) {
            auto src = sheet();
            for (auto &dest : next.pages) {
                dest.boxes.clear();
                for (auto a : src.boxes)
                    dest.boxes.push_back({a.l / src.w * dest.w, a.t / src.h * dest.h, a.r / src.w * dest.w,
                                          a.b / src.h * dest.h});
            }
            next.pending.clear();
        } else {
            if (id == Remove) {
                if (boxes.size() <= 1)
                    return;
                boxes.erase(boxes.begin() + selected);
                for (int j = selected; j < int(boxes.size()); ++j)
                    next.pending[{page, j}] = edit.delta(page, j + 1);
                next.pending.erase({page, int(boxes.size())});
            } else {
                for (auto it = next.pending.begin(); it != next.pending.end();)
                    it = it->first.first == page ? next.pending.erase(it) : std::next(it);
                if (id == Reset) {
                    if (original[page].boxes.empty())
                        return;
                    boxes = candidate();
                } else {
                    int cols = (id - Grid) / 10, rows = (id - Grid) % 10;
                    require(cols >= 1 && cols <= 3 && rows >= 1 && rows <= 4);
                    boxes.clear();
                    for (int y = 0; y < rows; y++)
                        for (int x = 0; x < cols; x++)
                            boxes.push_back({sheet().w * (double(x) / cols), sheet().h * (double(y) / rows),
                                             sheet().w * (double(x + 1) / cols),
                                             sheet().h * (double(y + 1) / rows)});
                }
            }
        }
        commit(std::move(next));
        if (id == Reset)
            compare = false;
        selected = std::min(selected, int(sheet().boxes.size()) - 1);
        if (id != Borders) {
            detail = clean = false;
            status = hint();
        }
        tile = {};
    }
    [[nodiscard]] bool onPaper(POINT p) {
        RECT rc{};
        GetClientRect(win, &rc);
        return p.x >= 0 && p.x < rc.right - 248 && p.y >= 52 && p.y < rc.bottom - 42;
    }
    void press(POINT p) {
        if (!source || view || !onPaper(p))
            return;
        if (clean) {
            command(Clean);
            return;
        }
        confirm = 0;
        if (adding) {
            double x = (p.x - screen.x) / screen.sx, y = (p.y - screen.y) / screen.sy;
            if (x < 0 || y < 0 || x > sheet().w || y > sheet().h)
                return;
            initial = draft = {x, y, x, y};
            drag = 16;
        } else {
            drag = screen.hit(current(), p.x, p.y);
            if (!drag && !detail)
                for (int i = 0; i < int(sheet().boxes.size()); i++) {
                    drag = screen.hit(sheet().boxes[i], p.x, p.y);
                    if (drag) {
                        selected = i;
                        tile = {};
                        break;
                    }
                }
            if (!drag)
                return;
            initial = draft = current();
        }
        down = p;
        SetCapture(win);
        buttons();
    }
    void motion(POINT p) {
        if (!drag)
            return;
        double dx = (p.x - down.x) / screen.sx, dy = (p.y - down.y) / screen.sy;
        if (drag == 16) {
            auto x = std::clamp(initial.l + dx, 0., sheet().w), y = std::clamp(initial.t + dy, 0., sheet().h);
            draft = {std::min(x, initial.l), std::min(y, initial.t), std::max(x, initial.l),
                     std::max(y, initial.t)};
        } else {
            if (drag == 15) {
                dx = std::clamp(dx, -initial.l, sheet().w - initial.r);
                dy = std::clamp(dy, -initial.t, sheet().h - initial.b);
            }
            auto a =
                initial + Box{drag & 1 ? dx : 0, drag & 2 ? dy : 0, drag & 4 ? dx : 0, drag & 8 ? dy : 0};
            if (sheet().valid(a))
                draft = a;
        }
        invalidate();
    }
    void release(POINT pt) {
        if (!drag)
            return;
        motion(pt);
        bool create = drag == 16;
        drag = 0;
        ReleaseCapture();
        if (create) {
            adding = false;
            if (sheet().valid(draft)) {
                Edit next = edit;
                next.pages[page].boxes.push_back(draft);
                commit(std::move(next));
                selected = int(sheet().boxes.size()) - 1;
            }
        } else if (!(initial == draft))
            adjust(draft);
        buttons();
    }
    void paint(HDC dc, RECT rc);
};

void fill(HDC dc, RECT r, COLORREF color) {
    SetDCBrushColor(dc, color);
    FillRect(dc, &r, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
}
void label(HDC dc, RECT r, const std::wstring &text, COLORREF color) {
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, color);
    DrawTextW(dc, text.c_str(), -1, &r,
              DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static void draw(HDC dc, FPDF_BITMAP bmp, Box src, RECT dst) {
    BITMAPINFO info{};
    auto &b = info.bmiHeader;
    b.biSize = sizeof(b);
    b.biWidth = FPDFBitmap_GetWidth(bmp);
    b.biHeight = -FPDFBitmap_GetHeight(bmp);
    b.biPlanes = 1;
    b.biBitCount = 32;
    int l = std::lround(src.l), t = std::lround(src.t);
    StretchDIBits(dc, dst.left, dst.top, dst.right - dst.left, dst.bottom - dst.top, l, t,
                  std::max(1, int(std::lround(src.r)) - l), std::max(1, int(std::lround(src.b)) - t),
                  FPDFBitmap_GetBuffer(bmp), &info, DIB_RGB_COLORS, SRCCOPY);
}
[[nodiscard]] static RECT fit(double iw, double ih, int x, int y, int width, int height) {
    double factor = std::min(width / iw, height / ih);
    int pw = std::max(1, int(std::round(iw * factor))), ph = std::max(1, int(std::round(ih * factor)));
    int left = x + (width - pw) / 2, top = y + (height - ph) / 2;
    return RECT{left, top, left + pw, top + ph};
}

void Editor::paintSlide(const DRAWITEMSTRUCT &item) {
    int index = int(item.itemID);
    auto dc = item.hDC;
    RECT row = item.rcItem;
    bool active = (item.itemState & ODS_SELECTED) != 0;
    fill(dc, row, active ? colors.buttonPressed : colors.panelBg);
    if (active)
        fill(dc, {row.left, row.top, row.left + 4, row.bottom}, colors.panelText);
    auto length = SendMessageW(item.hwndItem, LB_GETTEXTLEN, index, 0);
    if (length < 0)
        return;
    std::wstring caption(size_t(length) + 1, L'\0');
    SendMessageW(item.hwndItem, LB_GETTEXT, index, reinterpret_cast<LPARAM>(caption.data()));
    caption.resize(size_t(length));
    label(dc, {row.left, row.bottom - 26, row.right, row.bottom}, caption,
          active ? colors.buttonText : colors.panelText);
    // Render visible rows only, from the PDF bytes used by Save.
    try {
        if (thumbnails.find(index) == thumbnails.end()) {
            auto bmp = render(output->page(index).get(), 300);
            if (thumbnails.size() >= 24)
                thumbnails.clear();
            thumbnails.emplace(index, std::move(bmp));
        }
        auto bmp = thumbnails.at(index).get();
        double w = FPDFBitmap_GetWidth(bmp), h = FPDFBitmap_GetHeight(bmp);
        int saved = SaveDC(dc);
        SetStretchBltMode(dc, HALFTONE);
        SetBrushOrgEx(dc, 0, 0, nullptr);
        draw(dc, bmp, {0, 0, w, h}, fit(w, h, row.left + 9, row.top + 6, row.right - row.left - 18, 92));
        if (saved)
            RestoreDC(dc, saved);
    } catch (...) {
        label(dc, row, Text(L"slides.prototype.error"), colors.panelText);
    }
}

void Editor::paint(HDC dc, RECT rc) {
    int w = rc.right - 248, h = rc.bottom - 94;
    fill(dc, rc, colors.panelBg);
    fill(dc, {0, 0, rc.right, 52}, colors.toolbarBg);
    fill(dc, {0, 52, w, 52 + h}, colors.pdfBg);
    label(dc, {6, rc.bottom - 40, rc.right - (files.size() > 1 ? 240 : 6), rc.bottom}, status,
          colors.panelText);
    int x = w + 16;
    if (!view) {
        label(dc, {x, 262, x + 100, 284}, Text(L"slides.prototype.width"), colors.panelText);
        label(dc, {x + 110, 262, x + 210, 284}, Text(L"slides.prototype.height"), colors.panelText);
    }
    std::wstring edges[] = {Text(L"slides.prototype.left"), Text(L"slides.prototype.top"),
                            Text(L"slides.prototype.right"), Text(L"slides.prototype.bottom")};
    Box offset = delta();
    if (drag && !adding)
        offset = offset + (draft - current());
    double amounts[] = {offset.l, offset.t, 0 - offset.r, 0 - offset.b};
    for (int i = 0; i < 4 && !view; ++i) {
        label(dc, {x, 409 + i * 35, x + 60, 426 + i * 35}, edges[i], colors.panelText);
        std::wostringstream value;
        value << std::fixed << std::showpos << std::setprecision(2) << amounts[i];
        label(dc, {x, 426 + i * 35, x + 60, 443 + i * 35}, value.str(), colors.panelText);
    }
    if (!image || w < 50 || h < 50)
        return;
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    int pos = view ? result : page;
    int count = view ? FPDF_GetPageCount(output->doc.get()) : int(edit.pages.size());
    if (detail && !view) {
        pos = selected;
        count = int(sheet().boxes.size());
    }
    label(dc, {x, 103, x + 210, 133}, std::to_wstring(pos + 1) + L" / " + std::to_wstring(count),
          colors.panelText);
    auto bitmap = image.get();
    if (detail && !view) {
        tile.ensure(*source, page, sheet(), current());
        bitmap = tile.bitmap.get();
    }
    double iw = FPDFBitmap_GetWidth(bitmap), ih = FPDFBitmap_GetHeight(bitmap);
    if (view) {
        label(dc, {134, 10, 402, 41}, Text(L"slides.prototype.zoom_hint"), colors.panelText);
        label(dc, {546, 10, 652, 41}, std::to_wstring(std::lround(camera.zoom * 100)) + L"%",
              colors.panelText);
        camera.layout(w, h, iw, ih);
        auto visible = camera.visible(iw, ih);
        auto src = visible;
        if (camera.zoom > 1.5 && !camera.moving) {
            previewTile.ensure(*output, result, Sheet{iw, ih, {}}, visible);
            bitmap = previewTile.bitmap.get();
            src = previewTile.raster.pixels(visible);
        }
        draw(dc, bitmap, src, fit(visible.width(), visible.height(), 0, 52, w, h));
        return;
    }
    Mapping raster = detail ? tile.raster : Mapping{0, 0, iw / sheet().w, ih / sheet().h};
    Box active = drag && sheet().valid(draft) ? draft : current();
    Box area = clean ? raster.pixels(active) : Box{0, 0, iw, ih};
    auto dst = fit(area.width(), area.height(), 16, 68, w - 32, h - 32);
    draw(dc, bitmap, area, dst);
    double sx = (dst.right - dst.left) / area.width(), sy = (dst.bottom - dst.top) / area.height();
    screen = {dst.left + (raster.x - area.l) * sx, dst.top + (raster.y - area.t) * sy, raster.sx * sx,
              raster.sy * sy};
    auto rect = [&](Box a) {
        auto q = screen.pixels(a);
        return RECT{std::lround(q.l), std::lround(q.t), std::lround(q.r), std::lround(q.b)};
    };
    auto outline = [&](Box a, COLORREF color, int style) {
        auto p = rect(a);
        HPEN pen = CreatePen(style, style == PS_DASH ? 1 : 2, color);
        auto old = SelectObject(dc, pen);
        auto brush = SelectObject(dc, GetStockObject(NULL_BRUSH));
        Rectangle(dc, p.left, p.top, p.right, p.bottom);
        SelectObject(dc, brush);
        SelectObject(dc, old);
        DeleteObject(pen);
    };
    if (!clean) {
        int saved = SaveDC(dc);
        IntersectClipRect(dc, 0, 52, w, 52 + h);
        RECT p = rect(active);
        if (detail) {
            auto shade = CreateHatchBrush(HS_DIAGCROSS, RGB(123, 137, 149));
            auto region = CreateRectRgnIndirect(&dst);
            auto hole = CreateRectRgnIndirect(&p);
            CombineRgn(region, region, hole, RGN_DIFF);
            FillRgn(dc, region, shade);
            DeleteObject(hole);
            DeleteObject(region);
            DeleteObject(shade);
        } else {
            for (int i = 0; i < int(sheet().boxes.size()); ++i) {
                auto box = sheet().boxes[i];
                if (i != selected || drag == 16)
                    outline(box, RGB(202, 68, 47), PS_SOLID);
                auto q = rect(i == selected && drag != 16 ? active : box);
                RECT tag{q.left + 4, q.top + 4, q.left + 30, q.top + 22};
                fill(dc, tag, i == selected ? colors.accent : RGB(202, 68, 47));
                label(dc, tag, std::to_wstring(i + 1), RGB(255, 255, 255));
            }
        }
        outline(active, colors.accent, PS_SOLID);
        if (compare)
            for (auto a : candidate())
                outline(a, RGB(245, 130, 0), PS_DASH);
        for (auto u : {p.left, (p.left + p.right) / 2, p.right})
            for (auto v : {p.top, (p.top + p.bottom) / 2, p.bottom})
                if (u == p.left || u == p.right || v == p.top || v == p.bottom) {
                    fill(dc, {u - 5, v - 5, u + 5, v + 5}, colors.accent);
                    fill(dc, {u - 3, v - 3, u + 3, v + 3}, RGB(255, 255, 255));
                }
        if (drag == 16)
            outline(draft, colors.accent, PS_DASH);
        RestoreDC(dc, saved);
    }
    auto preview = raster.pixels(active);
    if (detail && !tile.covers(page, active)) {
        bitmap = image.get();
        Mapping fallback{0, 0, FPDFBitmap_GetWidth(bitmap) / sheet().w,
                         FPDFBitmap_GetHeight(bitmap) / sheet().h};
        preview = fallback.pixels(active);
    }
    draw(dc, bitmap, preview, fit(active.width(), active.height(), x, 135, 210, 105));

    std::wostringstream msg;
    msg << std::fixed << std::setprecision(2) << active.width() << L" × " << active.height() << L" pt";
    label(dc, {x, 240, x + 210, 262}, Text(L"slides.prototype.live") + L" " +
          std::to_wstring(selected + 1) + L"   " + msg.str(), colors.panelText);
    label(dc, {x, 386, x + 210, 409}, Text(L"slides.prototype.adjust"), colors.panelText);
}

LRESULT CALLBACK windowProc(HWND win, UINT msg, WPARAM wp, LPARAM lp) {
    auto e = reinterpret_cast<Editor *>(GetWindowLongPtrW(win, GWLP_USERDATA));
    if (msg == WM_NCCREATE) {
        e = static_cast<Editor *>(reinterpret_cast<CREATESTRUCTW *>(lp)->lpCreateParams);
        SetWindowLongPtrW(win, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(e));
        e->win = win;
    }
    if (!e)
        return DefWindowProcW(win, msg, wp, lp);
    POINT pt{short(LOWORD(lp)), short(HIWORD(lp))};
    try {
        switch (msg) {
        case WM_CREATE:
            e->create();
            return 0;
        case WM_GETMINMAXINFO:
            reinterpret_cast<MINMAXINFO *>(lp)->ptMinTrackSize = {956, 730};
            return 0;
        case WM_SIZE:
            if (e->drag || e->camera.moving)
                ReleaseCapture();
            e->layout();
            e->invalidate();
            return 0;
        case WM_COMMAND:
            if (LOWORD(wp) == WidthInput || LOWORD(wp) == HeightInput)
                return 0;
            if (LOWORD(wp) == OutputList && HIWORD(wp) != LBN_SELCHANGE)
                return 0;
            SetFocus(win);
            e->command(LOWORD(wp));
            return 0;
        case WM_MOUSEWHEEL:
            if (e->view && !e->camera.moving && ScreenToClient(win, &pt)) {
                if (e->camera.contains(pt)) {
                    e->previewTile = {};
                    e->camera.wheel(pt, GET_WHEEL_DELTA_WPARAM(wp));
                    e->updateCamera();
                } else {
                    HWND list = GetDlgItem(win, OutputList);
                    RECT bounds{};
                    if (GetWindowRect(list, &bounds) && PtInRect(&bounds, {short(LOWORD(lp)), short(HIWORD(lp))}))
                        SendMessageW(list, WM_VSCROLL, GET_WHEEL_DELTA_WPARAM(wp) > 0 ? SB_LINEUP : SB_LINEDOWN, 0);
                }
            }
            return 0;
        case WM_LBUTTONDOWN:
            SetFocus(win);
            if (e->view && e->camera.contains(pt) && e->camera.zoom > 1) {
                SetCapture(win);
                e->camera.moving = GetCapture() == win;
                e->camera.last = pt;
                return 0;
            }
            e->press(pt);
            return 0;
        case WM_MOUSEMOVE:
            if (e->camera.moving) {
                e->camera.move(pt);
                e->updateCamera();
            } else
                e->motion(pt);
            return 0;
        case WM_LBUTTONDBLCLK:
            if (e->view && e->camera.contains(pt)) {
                e->camera = {};
                e->invalidate();
                return 0;
            }
            if (e->source && !e->view && e->onPaper(pt) && !e->adding &&
                (e->detail || e->screen.hit(e->current(), pt.x, pt.y)))
                e->command(Detail);
            return 0;
        case WM_LBUTTONUP:
            if (e->camera.moving) {
                e->camera.move(pt);
                e->updateCamera();
                ReleaseCapture();
            } else
                e->release(pt);
            return 0;
        case WM_CAPTURECHANGED:
            e->camera.moving = false;
            e->drag = 0;
            e->invalidate();
            return 0;
        case WM_KEYDOWN:
            if (e->camera.moving) {
                if (wp == VK_ESCAPE)
                    ReleaseCapture();
                return 0;
            }
            if (e->view && (wp == VK_HOME || wp == VK_END)) {
                int last = FPDF_GetPageCount(e->output->doc.get()) - 1;
                SendDlgItemMessageW(win, OutputList, LB_SETCURSEL, wp == VK_HOME ? 0 : last, 0);
                e->command(OutputList);
                return 0;
            }
            if (wp == VK_ESCAPE) {
                if (e->drag || e->adding) {
                    e->adding = false;
                    ReleaseCapture();
                    e->status = e->hint();
                    e->invalidate();
                } else if (e->view)
                    e->command(Generate);
                else if (e->clean)
                    e->command(Clean);
                else if (e->detail)
                    e->command(Detail);
                return 0;
            }
            if (!e->source || e->drag)
                return 0;
            if (wp == VK_SPACE && !e->view && !(lp & (1L << 30))) {
                e->command(e->detail ? Clean : Detail);
                return 0;
            }
            if (wp == VK_DELETE && !e->view)
                e->command(Remove);
            if (wp == VK_PRIOR || wp == VK_NEXT)
                e->command(wp == VK_PRIOR ? Prev : Next);
            if (wp == 'Z' && GetKeyState(VK_CONTROL) < 0)
                e->command(Undo);
            if (wp >= VK_LEFT && wp <= VK_DOWN) {
                if (e->view)
                    e->command(wp == VK_LEFT || wp == VK_UP ? Prev : Next);
                else {
                    double d = (e->detail ? e->step : .1) * (GetKeyState(VK_SHIFT) < 0 ? 10 : 1);
                    double dx = (wp == VK_RIGHT ? d : wp == VK_LEFT ? -d : 0);
                    double dy = (wp == VK_DOWN ? d : wp == VK_UP ? -d : 0);
                    e->adjust(e->current() + Box{dx, dy, dx, dy});
                    e->buttons();
                }
            }
            return 0;
        case WM_MEASUREITEM:
            if (wp == OutputList) {
                reinterpret_cast<MEASUREITEMSTRUCT *>(lp)->itemHeight = 124;
                return TRUE;
            }
            break;
        case WM_DRAWITEM: {
            auto &item = *reinterpret_cast<DRAWITEMSTRUCT *>(lp);
            if (item.CtlID == OutputList) {
                if (e->view && item.itemID != UINT(-1))
                    e->paintSlide(item);
                return TRUE;
            }
            auto &c = e->colors;
            wchar_t text[160]{};
            GetWindowTextW(item.hwndItem, text, 160);
            bool on = (item.itemState & ODS_SELECTED) || (item.CtlID == Detection && e->compare && !e->clean);
            fill(item.hDC, item.rcItem, c.buttonBorder);
            RECT rect = item.rcItem;
            InflateRect(&rect, -1, -1);
            fill(item.hDC, rect, on ? c.buttonPressed : c.buttonBg);
            label(item.hDC, rect, text, (item.itemState & ODS_DISABLED) ? c.buttonBorder : c.buttonText);
            return TRUE;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            auto dc = BeginPaint(win, &ps);
            RECT rc{};
            GetClientRect(win, &rc);
            auto buffer = CreateCompatibleDC(dc);
            auto bitmap = CreateCompatibleBitmap(dc, rc.right, rc.bottom);
            if (buffer && bitmap) {
                auto old = SelectObject(buffer, bitmap);
                SelectObject(buffer, GetStockObject(DEFAULT_GUI_FONT));
                try {
                    e->paint(buffer, rc);
                } catch (...) {
                    fill(buffer, rc, e->colors.panelBg);
                    label(buffer, rc, Text(L"slides.prototype.error"), e->colors.panelText);
                }
                BitBlt(dc, 0, 0, rc.right, rc.bottom, buffer, 0, 0, SRCCOPY);
                SelectObject(buffer, old);
            }
            if (bitmap)
                DeleteObject(bitmap);
            if (buffer)
                DeleteDC(buffer);
            EndPaint(win, &ps);
            return 0;
        }
        case WM_CLOSE:
            if (e->discard(WM_CLOSE))
                DestroyWindow(win);
            return 0;
        case WM_DESTROY:
            PostQuitMessage(0);
            return 0;
        }
    } catch (...) {
        if (msg == WM_CREATE)
            return -1;
        e->status = Text(L"slides.prototype.error");
        e->buttons();
        return 0;
    }
    return DefWindowProcW(win, msg, wp, lp);
}

int run(HINSTANCE instance) {
#ifdef SLIDE_EDITOR_STANDALONE
    int argc = 0;
    auto args = CommandLineToArgvW(GetCommandLineW(), &argc);
    require(args != nullptr);
    std::vector<std::wstring> cmd(args, args + argc);
    LocalFree(args);
    if (argc > 1) {
        require(argc == 4 && cmd[1] == L"--extract");
        Pdf source(read(cmd[2]));
        auto layout = detect(source);
        Pdf output(generate(source, layout));
        saveNew(cmd[3], output.bytes);
        return 0;
    }
#endif
    Editor editor;
    WNDCLASSW wc{};
    wc.style = CS_DBLCLKS;
    wc.hInstance = instance;
    wc.lpfnWndProc = windowProc;
    wc.lpszClassName = L"SlideNativeTrial";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    require(RegisterClassW(&wc) != 0);
    HWND win = CreateWindowW(wc.lpszClassName, Text(L"slides.prototype.title").c_str(),
                             WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1080, 790,
                             nullptr, nullptr, instance, &editor);
    require(win != nullptr);
    ShowWindow(win, SW_SHOW);
    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && (msg.hwnd == GetDlgItem(win, WidthInput) ||
                                         msg.hwnd == GetDlgItem(win, HeightInput))) {
            if (msg.wParam == VK_TAB) {
                auto next = GetDlgItem(win, GetDlgCtrlID(msg.hwnd) == WidthInput ? HeightInput : WidthInput);
                SetFocus(next);
                SendMessageW(next, EM_SETSEL, 0, -1);
                continue;
            }
            if (msg.wParam == VK_RETURN || msg.wParam == VK_ESCAPE) {
                SetFocus(win);
                if (msg.wParam == VK_RETURN)
                    SendMessageW(win, WM_COMMAND, ResizeFrame, 0);
                else {
                    editor.syncDimensions();
                    editor.status = editor.hint();
                    editor.invalidate();
                }
                continue;
            }
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
} // namespace

// The editor owns its PDFium lifetime and unsaved changes. It must survive
// the workspace closing. Never forward paths or inherit workspace handles.
bool slide_editor::Launch() noexcept {
    try {
        std::wstring exe(32768, L'\0');
        DWORD n = GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size()));
        if (!n || n >= exe.size())
            return false;
        exe.resize(n);
        auto cmd = L"\"" + exe + L"\" " + mode;
        auto dir = std::filesystem::path(exe).parent_path();
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(exe.c_str(), cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                            dir.c_str(), &startup, &process))
            return false;
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    } catch (...) {
        return false;
    }
}

#ifdef SLIDE_EDITOR_STANDALONE
int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    return slide_editor::Run(instance);
}
#endif

int slide_editor::Run(HINSTANCE instance) {
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED)))
        return 1;
    FPDF_InitLibrary();
    int code = 1;
    try {
        code = run(instance);
    } catch (...) {
        code = 1;
    }
    FPDF_DestroyLibrary();
    CoUninitialize();
    return code;
}
