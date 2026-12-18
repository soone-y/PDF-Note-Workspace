// Actual PDF engine and direct-selection/embedded-URL input, with a clipboard API sink.
// Production allocation/encoding/ownership code runs; the user's OS clipboard
// is never opened. This is not an OS clipboard interoperability test.
#include <windows.h>
#include <string>
#include <cstring>
HGLOBAL clipboard_payload = nullptr;
bool clipboard_open = false;
bool clipboard_busy = false;
unsigned browser_menu_count = 0;
std::wstring browser_menu_label;
BOOL TestTrackPopupMenu(HMENU menu, UINT, int, int, int, HWND, const RECT*) {
    wchar_t label[128]{};
    GetMenuStringW(menu, 1, label, static_cast<int>(std::size(label)), MF_BYCOMMAND);
    browser_menu_label = label;
    ++browser_menu_count;
    return 0; // Cancel the command so Windows never launches a handler during the test.
}
BOOL TestOpenClipboard(HWND) {
    if (clipboard_busy)
        return FALSE;
    clipboard_open = true;
    return TRUE;
}
BOOL TestEmptyClipboard() {
    if (!clipboard_open)
        return FALSE;
    if (clipboard_payload)
        GlobalFree(clipboard_payload);
    clipboard_payload = nullptr;
    return TRUE;
}
HANDLE TestSetClipboardData(UINT format, HANDLE data) {
    if (!clipboard_open || format != CF_UNICODETEXT || !data)
        return nullptr;
    clipboard_payload = static_cast<HGLOBAL>(data);
    return data;
}
BOOL TestCloseClipboard() {
    clipboard_open = false;
    return TRUE;
}
#define OpenClipboard TestOpenClipboard
#define EmptyClipboard TestEmptyClipboard
#define SetClipboardData TestSetClipboardData
#define CloseClipboard TestCloseClipboard
#define TrackPopupMenu TestTrackPopupMenu
#include "readonly_viewer/pdf_search.cpp"
#undef OpenClipboard
#undef EmptyClipboard
#undef SetClipboardData
#undef CloseClipboard
#undef TrackPopupMenu
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <richedit.h>
#include "readonly_viewer/reader_chrome.h"
#include "readonly_viewer/reader_document.h"

namespace panel = readonly_viewer::pdf_panel;
using readonly_viewer::PdfTextGlyph;
using readonly_viewer::PdfTextSelection;

void Require(bool value, const char* label) {
    if (!value)
        throw std::runtime_error(label);
}

std::wstring ClipboardText(HWND owner) {
    (void)owner;
    HANDLE data = clipboard_payload;
    const wchar_t* text = data ? static_cast<const wchar_t*>(GlobalLock(data)) : nullptr;
    std::wstring value = text ? text : L"";
    if (text)
        GlobalUnlock(data);
    return value;
}

void PureSelectionTests() {
    PdfTextSelection selection;
    const std::vector<PdfTextGlyph> glyphs = {{'X', {0, 10, 9, 0}},        {'A', {10, 10, 19, 0}},
                                              {'B', {20, 10, 29, 0}},      {'C', {30, 10, 39, 0}},
                                              {'\r', {}, false},           {'\n', {}, false},
                                              {0x65e5, {10, -2, 19, -12}}, {0x1f600, {20, -2, 29, -12}}};
    Require(selection.SetPage(glyphs), "whole page prepared without a region");
    Require(selection.Begin(10, 5), "direct start on A");
    selection.Extend(39, 5);
    selection.Finish();
    Require(selection.SelectedText() == L"ABC", "direct exact substring");
    Require(selection.Begin(38, 5), "reverse start");
    selection.Extend(10, 5);
    selection.Finish();
    Require(selection.SelectedText() == L"ABC", "reverse preserves reading order");
    Require(selection.Begin(10, 5), "multiline start");
    selection.Extend(29, -7);
    selection.Finish();
    const std::wstring expected = L"ABC\r\n日" + std::wstring{wchar_t(0xd83d), wchar_t(0xde00)};
    Require(selection.SelectedText() == expected, "multiline Unicode and surrogate pair");
    Require(!selection.Begin(-100, 50), "blank page space has no text hit");
    Require(selection.SelectedText() == expected, "failed hit preserves selection values");
    Require(!selection.SetPage(std::vector<PdfTextGlyph>(PdfTextSelection::kMaxGlyphs + 1)),
            "bounded page rejected");
    Require(selection.SelectedText() == expected, "failed page preparation preserves previous snapshot");
    selection.ClearText();
    Require(!selection.HasText(), "selection clears in one step");
    Require(
        selection.SetPage({{0x05d0, {30, 10, 39, 0}}, {0x05d1, {20, 10, 29, 0}}, {0x05d2, {10, 10, 19, 0}}}),
        "RTL page");
    Require(selection.Begin(39, 5), "RTL start");
    selection.Extend(10, 5);
    selection.Finish();
    Require(selection.SelectedText() == L"אבג", "RTL follows source order");
    Require(
        selection.SetPage({{0x65e5, {0, 39, 10, 30}}, {0x672c, {0, 29, 10, 20}}, {0x8a9e, {0, 19, 10, 10}}}),
        "vertical page");
    Require(selection.Begin(5, 39), "vertical start");
    selection.Extend(5, 10);
    selection.Finish();
    Require(selection.SelectedText() == L"日本語", "vertical follows source order");
    Require(selection.SetPage({}), "empty page accepted");
    Require(!selection.Begin(0, 0), "image-only page has no synthetic text");
}

std::uint64_t DrawFingerprint(const panel::PageLayout& page, HWND owner = nullptr) {
    BITMAPINFO info{};
    info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth = 1000;
    info.bmiHeader.biHeight = -700;
    info.bmiHeader.biPlanes = 1;
    info.bmiHeader.biBitCount = 32;
    void* pixels = nullptr;
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
    Require(dc && bitmap && pixels, "drawing buffer allocated");
    HGDIOBJ original = SelectObject(dc, bitmap);
    PatBlt(dc, 0, 0, 1000, 700, WHITENESS);
    panel::DrawTextSelection(dc, page);
    if (owner)
        panel::PaintEmbeddedLinkPreview(owner, dc);
    GdiFlush();
    std::uint64_t hash = 1469598103934665603ull;
    const auto* bytes = static_cast<const unsigned char*>(pixels);
    for (std::size_t i = 0; i < 1000 * 700 * 4; ++i)
        hash = (hash ^ bytes[i]) * 1099511628211ull;
    SelectObject(dc, original);
    DeleteObject(bitmap);
    DeleteDC(dc);
    return hash;
}

void ReaderColorTests() {
    RenderedDocument doc;
    for (uint32_t color = 0; color < 32762; ++color)
        AppendStyledText(doc, L"x", TextStyleNone, 0, color, color);
    AppendStyledText(doc, L"end", TextStyleNone, 0, 0, 256);
    const auto rtf = BuildReaderRtf(doc, 6000);
    Require(rtf.find("\\red0\\green1\\blue0;") != std::string::npos &&
            rtf.find("\\cf263 \\highlight263 ") != std::string::npos, "257th note colour registered");
    Require(rtf.find("\\cf32767 \\highlight32767 ") != std::string::npos &&
            rtf.find("\\cf32768") == std::string::npos && rtf.find("\\highlight32768") == std::string::npos &&
            rtf.find("\\cf7 \\highlight263 end") != std::string::npos, "bounded colours and reuse at capacity");
}

void SearchOverviewTests(HWND parent) {
    using Overview = reader_next::SearchOverview;
    HMODULE library = LoadLibraryExW(L"Msftedit.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    Require(library != nullptr, "load RichEdit");
    HWND edit = CreateWindowExW(0, MSFTEDIT_CLASS, L"", WS_CHILD | ES_MULTILINE, 0, 0, 600, 300,
                                parent, nullptr, GetModuleHandleW(nullptr), nullptr);
    Require(edit != nullptr, "create search editor");
    std::wstring text(8190, L' ');
    text += L"needle\r";
    for (int i = 0; i < 2000; ++i) text += std::wstring(50, L'x') + L"\r";
    Require(SetWindowTextW(edit, text.c_str()), "set dense text");
    Overview scan;
    Require(scan.Reset(edit, L"x", 300), "start dense search");
    Require(scan.Step(edit) == Overview::Result::Pending && !scan.Lines().empty() &&
            !scan.Complete() && scan.Count() == 0 && scan.Starts().empty(), "partial rows before final count");
    Require(scan.Reset(edit, L"needle", 300) && scan.Lines().empty(), "discard superseded rows");
    while (scan.Step(edit) == Overview::Result::Pending) {}
    Require(scan.Complete() && scan.Count() == 1 && scan.Starts().size() == 1 &&
            scan.Starts().front() == 8190, "window boundary hit");
    Require(scan.Reset(edit, L"x", 300), "restart dense search");
    while (scan.Step(edit) == Overview::Result::Pending) {}
    Require(scan.Complete() && scan.Count() == 100000 && scan.Starts().size() == 100000 &&
            scan.Lines().size() <= 300, "all dense matches counted once");
    DestroyWindow(edit);
    FreeLibrary(library);
}

int wmain(int argc, wchar_t** argv) {
    HWND parent = nullptr, viewer = nullptr;
    bool pdfium = false;
    try {
        Require(argc == 3, "normal and copy-restricted owned fixtures required");
        PureSelectionTests();
        FPDF_InitLibrary();
        pdfium = true;
        parent = CreateWindowW(L"STATIC", L"Owned selection test", WS_OVERLAPPEDWINDOW, 0, 0, 1100, 800,
                               nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        Require(parent, "owned test parent");
        SearchOverviewTests(parent);
        ReaderColorTests();
        viewer = readonly_viewer::CreatePdfPreviewPanel(parent, GetModuleHandleW(nullptr), 1002);
        Require(viewer, "actual PDF panel");
        Require(MoveWindow(viewer, 0, 0, 1000, 700, FALSE), "viewport established");
        readonly_viewer::PdfPreviewPanel_OpenPdf(viewer, argv[1]);
        Require(reader_next::FitPdfReadingWidth(viewer), "fixture opened");
        panel::PageLayout page{};
        auto refresh = [&] { Require(panel::PageLayoutForIndex(viewer, 0, page), "page layout"); };
        refresh();
        auto point = [&](double x, double y) {
            POINT p{};
            panel::ScopedPdfPage native(0);
            Require(panel::PdfNativePointToClient(native.page, page, x, y, p), "native point maps to client");
            return p;
        };
        auto mouse = [&](UINT message, POINT p, WPARAM keys = MK_LBUTTON) {
            SendMessageW(viewer, message, keys, MAKELPARAM(p.x, p.y));
        };
        auto drag = [&](POINT a, POINT b) {
            mouse(WM_LBUTTONDOWN, a);
            mouse(WM_MOUSEMOVE, b);
            mouse(WM_LBUTTONUP, b, 0);
        };
        auto glyph = [&](std::uint32_t c, std::size_t from = 0) {
            const auto& glyphs = panel::g_state.textSelection.Glyphs();
            for (std::size_t i = from; i < glyphs.size(); ++i)
                if (glyphs[i].unicode == c)
                    return i;
            throw std::runtime_error("fixture character missing");
        };
        auto selectBeta = [&] {
            Require(panel::PreparePageTextSelection(0), "whole-page snapshot ready");
            const auto begin = glyph('B'), end = glyph('A', begin + 1);
            const auto first = panel::g_state.textSelection.Glyphs()[begin].bounds;
            const auto last = panel::g_state.textSelection.Glyphs()[end].bounds;
            const auto a =
                point(first.left + (first.right - first.left) * 0.15, (first.top + first.bottom) / 2);
            const auto b = point(last.right - (last.right - last.left) * 0.15, (last.top + last.bottom) / 2);
            drag(a, b);
            return std::make_pair(a, b);
        };
        const auto blank = DrawFingerprint(page);
        const auto beta = selectBeta();
        Require(panel::g_state.textSelection.SelectedText() == L"BETA",
                "one direct drag selects BETA without framing");
        Require(DrawFingerprint(page) != blank, "glyph highlight visible");
        SendMessageW(viewer, WM_COPY, 0, 0);
        Require(ClipboardText(viewer) == L"BETA", "copy only the substring");
        Require(panel::CopyUnicodeTextToClipboard(viewer, L"previous-copy"), "clipboard sentinel");
        clipboard_busy = true;
        SendMessageW(viewer, WM_COPY, 0, 0);
        clipboard_busy = false;
        Require(ClipboardText(viewer) == L"previous-copy" &&
                    panel::g_state.textSelection.SelectedText() == L"BETA",
                "busy clipboard preserves payload and selection");
        BYTE originalKeys[256]{}, keys[256]{};
        Require(GetKeyboardState(originalKeys), "keyboard snapshot");
        memcpy(keys, originalKeys, sizeof(keys));
        keys[VK_CONTROL] = 0x80;
        Require(SetKeyboardState(keys), "thread Ctrl+C state");
        SendMessageW(viewer, WM_KEYDOWN, 'C', 0);
        Require(SetKeyboardState(originalKeys), "restore keyboard state");
        Require(ClipboardText(viewer) == L"BETA", "Ctrl+C copy");
        drag(beta.second, beta.first);
        Require(panel::g_state.textSelection.SelectedText() == L"BETA", "direct reverse drag");
        mouse(WM_MBUTTONDOWN, point(200, 730));
        mouse(WM_MOUSEMOVE, point(210, 730));
        mouse(WM_MBUTTONUP, point(210, 730), 0);
        Require(panel::g_state.textSelection.SelectedText() == L"BETA", "pan preserves text");
        Require(MoveWindow(viewer, 0, 0, 850, 650, FALSE), "resize");
        refresh();
        Require(panel::g_state.textSelection.SelectedText() == L"BETA", "resize preserves native selection");
        const auto beforeScroll = selectBeta();
        mouse(WM_LBUTTONDOWN, beforeScroll.first);
        Require(panel::g_state.selectingText, "direct drag begins on a character");
        panel::ScrollHorizontalBy(viewer, 36);
        panel::ScrollContinuousBy(viewer, 36);
        refresh();
        const auto scrollLast = panel::g_state.textSelection.Glyphs()[glyph('A', glyph('B') + 1)].bounds;
        const auto scrollEnd = point(scrollLast.right - (scrollLast.right - scrollLast.left) * 0.15,
                                     (scrollLast.top + scrollLast.bottom) / 2);
        mouse(WM_MOUSEMOVE, scrollEnd);
        mouse(WM_LBUTTONUP, scrollEnd, 0);
        Require(panel::g_state.textSelection.SelectedText() == L"BETA",
                "scroll during direct drag preserves the character anchor");
        SendMessageW(viewer, WM_KEYDOWN, VK_ESCAPE, 0);
        Require(!panel::g_state.textSelection.HasText(), "one Escape clears selection");
        SendMessageW(viewer, WM_COPY, 0, 0);
        Require(ClipboardText(viewer) == L"BETA", "empty copy preserves previous clipboard");
        Require(panel::PreparePageTextSelection(0), "Japanese page snapshot");
        const auto jpFirst = panel::g_state.textSelection.Glyphs()[glyph(0x65e5)].bounds;
        const auto jpLast = panel::g_state.textSelection.Glyphs()[glyph(0x8a9e)].bounds;
        drag(point(jpFirst.left + (jpFirst.right - jpFirst.left) * 0.15, (jpFirst.top + jpFirst.bottom) / 2),
             point(jpLast.right - (jpLast.right - jpLast.left) * 0.15, (jpLast.top + jpLast.bottom) / 2));
        SendMessageW(viewer, WM_COPY, 0, 0);
        Require(ClipboardText(viewer) == L"日本語", "direct Japanese copy");

        const std::wstring uri = L"https"
                                 L"://example.invalid/reader-target?q=1";
        const auto linkPoint = point(180, 740);
        const auto setup = browser_handoff::SetupPath(std::filesystem::path(argv[1]).parent_path());
        std::error_code setupError;
        Require(!std::filesystem::exists(setup, setupError) && !setupError,
                "owned fixture starts without browser handoff setup");
        const auto rightClick = [&](POINT p) {
            mouse(WM_RBUTTONDOWN, p, MK_RBUTTON);
            mouse(WM_RBUTTONUP, p, 0);
        };
        rightClick(linkPoint);
        Require(browser_menu_count == 0, "disabled browser handoff hides the right-click command");
        auto writeBrowserSetting = [&](bool enabled) {
            std::ofstream file(setup, std::ios::binary | std::ios::trunc);
            file << "{\"allowBrowserHandoff\":" << (enabled ? "true" : "false") << "}";
            file.close();
            Require(file.good(), "write the isolated viewer setup fixture");
        };
        writeBrowserSetting(true);
        rightClick(linkPoint);
        Require(browser_menu_count == 1 && browser_menu_label == localization::Text(L"pdf.link.open_browser"),
                "enabled handoff offers the browser command on an embedded web link");
        mouse(WM_RBUTTONDOWN, linkPoint, MK_RBUTTON);
        mouse(WM_MOUSEMOVE, point(320, 640), MK_RBUTTON);
        mouse(WM_RBUTTONUP, linkPoint, 0);
        Require(browser_menu_count == 1 && !panel::g_state.panning, "right drag pans without opening the menu");
        panel::g_state.panX = panel::g_state.panStartX;
        panel::g_state.scrollY = panel::g_state.panStartY;
        refresh();
        writeBrowserSetting(false);
        rightClick(linkPoint);
        Require(browser_menu_count == 1, "viewer reads changed browser setting without a restart");
        const auto withoutPreview = DrawFingerprint(page, viewer);
        mouse(WM_MOUSEMOVE, linkPoint, 0);
        mouse(WM_MOUSEHOVER, linkPoint, 0);
        Require(panel::g_state.uriPreview.text == uri, "hover shows the complete embedded URL");
        Require(DrawFingerprint(page, viewer) != withoutPreview, "URL preview is actually painted");
        auto& preview = panel::g_state.uriPreview;
        preview.text.append(16384, L'x');
        preview.area = embedded_pdf_link::PreviewArea(viewer, static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT)),
            GetDpiForWindow(viewer), preview.text, linkPoint, preview.scroll);
        const auto prefix = DrawFingerprint(page, viewer);
        const auto pageY = panel::g_state.scrollY;
        SendMessageW(viewer, WM_MOUSEWHEEL, MAKEWPARAM(0, -WHEEL_DELTA), 0);
        Require(preview.scroll.offset > 0 && panel::g_state.scrollY == pageY &&
                DrawFingerprint(page, viewer) != prefix, "wheel scrolls overflowing URL only");
        SendMessageW(viewer, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA), 0);
        Require(preview.scroll.offset == 0 && DrawFingerprint(page, viewer) == prefix, "URL prefix restored");
        mouse(WM_MOUSELEAVE, linkPoint, 0);
        Require(panel::g_state.uriPreview.text.empty(), "leave dismisses preview");
        Require(DrawFingerprint(page, viewer) == withoutPreview,
                "dismissed URL preview leaves no painted box");
        auto click = [&](POINT p, UINT down = WM_LBUTTONDOWN, WPARAM flags = 0) {
            mouse(down, p, flags);
            mouse(WM_LBUTTONUP, p, flags);
        };
        Require(panel::CopyUnicodeTextToClipboard(viewer, L"sentinel"), "URL sentinel");
        panel::g_state.uriClicks = {};
        click(linkPoint);
        click(linkPoint, WM_LBUTTONDBLCLK);
        Require(ClipboardText(viewer) == L"sentinel", "single and double click do not copy URLs");
        click(linkPoint);
        Require(ClipboardText(viewer) == uri, "three clicks copy the entire actual URL");
        Require(panel::CopyUnicodeTextToClipboard(viewer, L"sentinel"), "busy URL sentinel");
        clipboard_busy = true;
        panel::g_state.uriClicks = {};
        click(linkPoint);
        click(linkPoint, WM_LBUTTONDBLCLK);
        click(linkPoint);
        clipboard_busy = false;
        Require(ClipboardText(viewer) == L"sentinel" &&
                    panel::g_state.status == localization::Text(L"pdf.link.copy_failed"),
                "busy clipboard refuses a URL copy without losing the previous payload");
        SendMessageW(viewer, WM_COMMAND, 1108, 0);
        panel::g_state.uriClicks = {};
        click(linkPoint);
        click(linkPoint, WM_LBUTTONDBLCLK);
        click(linkPoint);
        Require(ClipboardText(viewer) == uri && !panel::g_state.panning,
                "Pan mode supports the same URL copy gesture");
        SendMessageW(viewer, WM_COMMAND, 1107, 0);
        panel::g_state.uriClicks = {};
        Require(panel::CopyUnicodeTextToClipboard(viewer, L"sentinel"), "drag sentinel");
        mouse(WM_LBUTTONDOWN, linkPoint);
        mouse(WM_MOUSEMOVE, point(300, 700));
        mouse(WM_LBUTTONUP, point(300, 700), 0);
        click(linkPoint);
        click(linkPoint, WM_LBUTTONDBLCLK);
        Require(ClipboardText(viewer) == L"sentinel", "a selection drag cannot count as a URL click");
        panel::g_state.uriClicks = {};
        click(linkPoint, WM_LBUTTONDOWN, MK_CONTROL);
        click(linkPoint, WM_LBUTTONDBLCLK, MK_CONTROL);
        click(linkPoint, WM_LBUTTONDOWN, MK_CONTROL);
        Require(ClipboardText(viewer) == L"sentinel", "modified clicks cannot copy the URL");
        const auto imagePoint = point(360, 602);
        panel::g_state.uriClicks = {};
        click(imagePoint);
        click(imagePoint, WM_LBUTTONDBLCLK);
        click(imagePoint);
        Require(ClipboardText(viewer) == uri, "link on non-text content also copies its target");
        panel::g_state.uriClicks = {};
        click(linkPoint);
        SendMessageW(viewer, WM_SIZE, 0, MAKELPARAM(850, 650));
        click(linkPoint);
        click(linkPoint, WM_LBUTTONDBLCLK);
        Require(panel::g_state.uriClicks.count == 4, "viewport change cancels the click sequence");

        for (int turns = 0; turns < 4; ++turns) {
            readonly_viewer::PdfPreviewPanel_SetRotation(viewer, turns);
            refresh();
            selectBeta();
            Require(panel::g_state.textSelection.SelectedText() == L"BETA",
                    "direct text selection follows display rotation");
            panel::g_state.uriClicks = {};
            const auto p = point(180, 740);
            click(p);
            click(p, WM_LBUTTONDBLCLK);
            click(p);
            Require(ClipboardText(viewer) == uri, "URL hit-test follows display rotation");
        }

        readonly_viewer::PdfPreviewPanel_OpenPdf(viewer, argv[2]);
        refresh();
        selectBeta();
        Require(pdf_permissions::BlockMessage(panel::g_state.pdf->document,
                                              pdf_permissions::Operation::CopyText) != nullptr,
                "fixture copy is restricted");
        Require(panel::CopyUnicodeTextToClipboard(viewer, L"restricted-sentinel"), "restricted sentinel");
        SendMessageW(viewer, WM_COPY, 0, 0);
        Require(ClipboardText(viewer) == L"restricted-sentinel", "restricted text never reaches clipboard");
        const auto restrictedPoint = point(180, 740);
        click(restrictedPoint);
        click(restrictedPoint, WM_LBUTTONDBLCLK);
        click(restrictedPoint);
        Require(ClipboardText(viewer) == L"restricted-sentinel", "restricted URL never reaches clipboard");
        Require(panel::g_state.status == localization::Text(L"pdf.link.copy_denied"),
                "restricted URL gives a quiet visual notice");
        DestroyWindow(parent);
        parent = viewer = nullptr;
        FPDF_DestroyLibrary();
        pdfium = false;
        if (clipboard_payload)
            GlobalFree(clipboard_payload);
        clipboard_payload = nullptr;
        std::cout << "PASS: direct text/Unicode/copy/Escape/pan/rotation; embedded URL "
                     "hover/triple-click/browser menu/negative gestures/permissions; fixtures=2/2; rotations=4/4; "
                     "clipboard API sink (OS clipboard unverified)\n";
        return 0;
    } catch (const std::exception& error) {
        if (parent)
            DestroyWindow(parent);
        if (pdfium)
            FPDF_DestroyLibrary();
        if (clipboard_payload)
            GlobalFree(clipboard_payload);
        std::cerr << "FAIL: " << error.what() << " (Win32=" << GetLastError() << ")\n";
        return 1;
    }
}
