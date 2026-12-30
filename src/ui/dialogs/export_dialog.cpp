#include "ui/listbox_presentation.h"
#include "app/readonly_viewer_launch.h"
#include "settings/settings.h"
#include "ui/dialogs/export_dialog.h"
#include "ui/dialogs/dialogs.h"
#include "ui/noop_nav_guard.h"
#include "ui/window_corners.h"
#include "ui/window_dpi.h"
#include "ui/transient_display.h"
#include "ui/themed_push_buttons.h"
#include "core/localization.h"
#include "core/explorer_path.h"
#include "core/save_operation_state.h"
#include "pdf_view/pdf_view.h"
#include "core/browser_handoff.h"
#include "workspace/workspace_config_io.h"
#include "workspace/workspace_actions.h"
#include "workspace/directory_labels.h"
#include "ui/core/main_window_api.h"

static std::wstring ExperimentalExportDialogTitle(const std::wstring& base) {
    if (base.find(L"試験的") != std::wstring::npos ||
        base.find(L"Experimental") != std::wstring::npos) {
        return base;
    }
    return base + localization::Text(L"dialog.export.experimental_suffix");
}

static bool ParsePositiveInt(const std::wstring& text, int& out) {
    std::wstring t = TrimWhitespace(text);
    if (t.empty()) return false;
    int value = 0;
    for (wchar_t c : t) {
        if (c < L'0' || c > L'9') return false;
        if (value > (std::numeric_limits<int>::max() - (c - L'0')) / 10) return false;
        value = value * 10 + (c - L'0');
    }
    if (value <= 0) return false;
    out = value;
    return true;
}
enum class ExportSizeMode { Half, One, Two, Custom };
static ExportSizeMode s_lastExportSizeMode = ExportSizeMode::One;
static double s_lastExportCustomPdfWPt = 0.0;
static double s_lastExportCustomPdfHPt = 0.0;
static int s_lastExportCustomPngWPx = 0;
static int s_lastExportCustomPngHPx = 0;
static std::vector<ExportDialogResult> s_pendingExportsAfterSave;
// The UI thread keeps the ordered inputs across visits to the merge page.
struct PdfMergeEntry {
    std::shared_ptr<const file_output::ReservedPdfSource> source;
    int pageCount = 0;
    std::wstring pageSpec;
};
static std::vector<PdfMergeEntry> s_pdfMergeEntries;
static bool s_pdfMergeIncludeAnnotations = true;
static bool SameOutputPath(const std::wstring& lhs, const std::wstring& rhs);

[[nodiscard]] static bool IsOriginalExportPath(const std::wstring& target) {
    return SameOutputPath(target, CurrentLogicalPdfPath()) || SameOutputPath(target, g_currentNotePath) ||
           std::any_of(s_pdfMergeEntries.begin(), s_pdfMergeEntries.end(), [&](const auto& entry) {
               return SameOutputPath(target, entry.source->path);
           });
}
static int s_lastExportCustomAxis = 0; // 0=width, 1=height
static int s_lastExportPaperPresetId = 0;
static bool s_lastNoteStripMarkup = false;
static pdf_annotation_export::TextColorOptions s_lastTextColor;
static bool s_lastNoteTitleHeading = false;
static bool s_lastNoteShiftHeadings = true;
static bool s_lastNoteIncludeComments = true;
static int s_lastNoteMarkupFormat = 0; // 0=md, 1=html
static std::optional<bool> s_lastNormalizeClroSyntax;
static std::wstring s_lastNormalizeWorkspace;

static std::wstring ReadDialogText(HWND hWnd);

static int ExportUiPixels(HWND window, int pixels) {
    return MulDiv(pixels, ui::WindowDpi(window), 96);
}

static SIZE ExportTextSize(HWND control, const std::wstring& text) {
    SIZE size{};
    if (HDC dc = GetDC(control)) {
        auto font = reinterpret_cast<HFONT>(SendMessageW(control, WM_GETFONT, 0, 0));
        if (!font) font = static_cast<HFONT>(GetStockObject(SYSTEM_FONT));
        const HGDIOBJ old = SelectObject(dc, font);
        GetTextExtentPoint32W(dc, text.c_str(), static_cast<int>(text.size()), &size);
        if (old) SelectObject(dc, old);
        ReleaseDC(control, dc);
    }
    return size;
}

static SIZE ExportButtonSize(HWND button, const std::wstring& alternate = {}) {
    const auto text = ExportTextSize(button, ReadDialogText(button));
    const auto other = ExportTextSize(button, alternate);
    const int width = std::max(std::max(text.cx, other.cx) + ExportUiPixels(button, 24),
                               static_cast<LONG>(ExportUiPixels(button, 68)));
    const int height = std::max(std::max(text.cy, other.cy) + ExportUiPixels(button, 10),
                                static_cast<LONG>(ExportUiPixels(button, 26)));
    return {width, height};
}

static int PlaceExportButtonRow(std::initializer_list<HWND> buttons, int x, int y, int gap) {
    int height = 0;
    for (HWND button : buttons) height = std::max(height, static_cast<int>(ExportButtonSize(button).cy));
    for (HWND button : buttons) {
        const int width = ExportButtonSize(button).cx;
        MoveWindow(button, x, y, width, height, FALSE);
        x += width + gap;
    }
    return height;
}

static void ResizeExportClient(HWND window, int width, int height) {
    RECT outer{}, client{};
    GetWindowRect(window, &outer);
    GetClientRect(window, &client);
    SetWindowPos(window, nullptr, 0, 0, width + (outer.right - outer.left - client.right),
                 height + (outer.bottom - outer.top - client.bottom), SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void ClampExportPopupToWorkArea(HWND window, HWND owner) {
    RECT frame{};
    MONITORINFO monitor{sizeof(monitor)};
    if (!GetWindowRect(window, &frame) ||
        !GetMonitorInfoW(MonitorFromWindow(owner ? owner : window, MONITOR_DEFAULTTONEAREST), &monitor)) return;
    const auto& work = monitor.rcWork;
    const LONG x = std::max(work.left, std::min(frame.left, work.right - (frame.right - frame.left)));
    const LONG y = std::max(work.top, std::min(frame.top, work.bottom - (frame.bottom - frame.top)));
    SetWindowPos(window, nullptr, x, y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

static void PlaceExportPopup(HWND window, HWND owner) {
    PlaceOwnedPopupAtAppTopLeft(window, owner);
    ClampExportPopupToWorkArea(window, owner);
}
static bool s_lastNoteMarkupMathPlaceholder = false;
static std::wstring s_lastNoteMarkupMathPlaceholderText = L"[math]";

class ScopedExportDialogOwner {
public:
    explicit ScopedExportDialogOwner(HWND owner) : owner_(owner) {
        wasEnabled_ = owner_ && IsWindow(owner_) && IsWindowEnabled(owner_);
        if (wasEnabled_) EnableWindow(owner_, FALSE);
    }

    ~ScopedExportDialogOwner() {
        Restore();
    }

    void Restore() {
        if (wasEnabled_ && owner_ && IsWindow(owner_)) {
            wasEnabled_ = false;
            RestoreModalOwnerBeforeClose(owner_);
        }
    }

    ScopedExportDialogOwner(const ScopedExportDialogOwner&) = delete;
    ScopedExportDialogOwner& operator=(const ScopedExportDialogOwner&) = delete;

private:
    HWND owner_{};
    bool wasEnabled_ = false;
};

namespace {

constexpr int kExportResultsListId = 4901;
constexpr int kExportResultsOpenId = 4902;
constexpr int kExportResultsFolderId = 4903;
constexpr int kExportResultsCloseId = 4904;
constexpr int kExportResultsDefaultAppId = 4905;
constexpr ULONGLONG kExportResultsOutsideDismissDelayMs = 1800;

struct ExportResultsDialogState {
    HWND hwnd{};
    HWND list{};
    const std::vector<std::wstring>* paths{};
    bool done = false;
    ULONGLONG outsideDismissAfterTick = 0;
};

static bool IsMouseDownMessage(UINT message) {
    switch (message) {
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN:
    case WM_MBUTTONDOWN:
    case WM_XBUTTONDOWN:
    case WM_NCLBUTTONDOWN:
    case WM_NCRBUTTONDOWN:
    case WM_NCMBUTTONDOWN:
    case WM_NCXBUTTONDOWN:
        return true;
    default:
        return false;
    }
}

static bool IsOwnedWindowMessage(const MSG& message, HWND owner) {
    if (!owner || !message.hwnd) return false;
    return message.hwnd == owner || IsChild(owner, message.hwnd);
}

static bool IsPdfOutputPath(const std::wstring& path) {
    std::wstring extension = std::filesystem::path(path).extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
    return extension == L".pdf";
}

static bool IsMarkdownOutputPath(const std::wstring& path) {
    std::wstring extension = std::filesystem::path(path).extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
    return extension == L".md" || extension == L".markdown";
}

static bool IsReadOnlyViewerOutputPath(const std::wstring& path) {
    return IsPdfOutputPath(path) || IsMarkdownOutputPath(path);
}

static void ShowExportResultLaunchFailure(HWND owner, const std::wstring& path) {
    ShowSoftNotice(owner,
                   localization::Format(L"dialog.export.launch_failed", {{L"PATH", path}}),
                   SoftNoticeKind::Warning);
}

static void OpenExportResultInViewer(HWND owner, const std::wstring& path) {
    if (IsPdfOutputPath(path)) {
        (void)LaunchReadOnlyViewerForPdfAt(owner, path, -1, 0.0, false);
        return;
    }
    if (IsMarkdownOutputPath(path)) {
        (void)LaunchReadOnlyViewerForFile(owner, path);
    }
}

static void OpenExportResultFolder(HWND owner, const std::wstring& path) {
    if (path.empty()) return;
    const std::wstring params = L"/select,\"" + path + L"\"";
    const HINSTANCE result = ShellExecuteW(owner, L"open", WindowsExplorerPath().c_str(), params.c_str(), nullptr, SW_SHOWNORMAL);
    if (reinterpret_cast<INT_PTR>(result) <= 32) ShowExportResultLaunchFailure(owner, path);
}

static int SelectedExportResultIndex(const ExportResultsDialogState* ctx) {
    if (!ctx || !ctx->list) return LB_ERR;
    return static_cast<int>(SendMessageW(ctx->list, LB_GETCURSEL, 0, 0));
}

static void UpdateExportResultButtons(ExportResultsDialogState* ctx) {
    if (!ctx || !ctx->hwnd || !ctx->paths) return;
    const int selected = SelectedExportResultIndex(ctx);
    const bool valid = selected != LB_ERR && selected >= 0 && selected < static_cast<int>(ctx->paths->size());
    const bool viewer = valid && IsReadOnlyViewerOutputPath((*ctx->paths)[static_cast<size_t>(selected)]);
    const bool defaultApp = valid && browser_handoff::Enabled() &&
        browser_handoff::IsSupportedOutput((*ctx->paths)[static_cast<size_t>(selected)]);
    int x = 12;
    const int gap = ExportUiPixels(ctx->hwnd, 8);
    for (const auto& [id, show] : {std::pair{kExportResultsOpenId, viewer},
                                  std::pair{kExportResultsDefaultAppId, defaultApp},
                                  std::pair{kExportResultsFolderId, true}}) {
        HWND button = GetDlgItem(ctx->hwnd, id);
        ShowWindow(button, show ? SW_SHOWNA : SW_HIDE);
        EnableWindow(button, show && valid);
        if (!show) continue;
        RECT bounds{};
        GetWindowRect(button, &bounds);
        POINT top{bounds.left, bounds.top};
        ScreenToClient(ctx->hwnd, &top);
        SetWindowPos(button, nullptr, x, top.y, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        x += bounds.right - bounds.left + gap;
    }
}

static LRESULT CALLBACK ExportResultsDialogProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* ctx = reinterpret_cast<ExportResultsDialogState*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = reinterpret_cast<ExportResultsDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        ctx->hwnd = hWnd;
        const int margin = 12;
        HWND heading = CreateWindowExW(0, L"STATIC", localization::Text(L"dialog.export.57a695564262").c_str(),
                                         WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hWnd, nullptr, cs->hInstance, nullptr);
        ctx->list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_VSCROLL | WS_HSCROLL | LBS_NOINTEGRALHEIGHT,
                                    margin, 38, 580, 210, hWnd,
                                    reinterpret_cast<HMENU>(kExportResultsListId), cs->hInstance, nullptr);
        if (ctx->paths) {
            for (const auto& path : *ctx->paths) SendMessageW(ctx->list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(path.c_str()));
        }
        if (ctx->list) SendMessageW(ctx->list, LB_SETCURSEL, 0, 0);
        CreateWindowExW(0, L"BUTTON", localization::Text(L"dialog.export.154cf8fead5d").c_str(),
                        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                        margin, 262, 190, 28, hWnd, reinterpret_cast<HMENU>(kExportResultsOpenId), cs->hInstance, nullptr);
        CreateWindowExW(0, L"BUTTON", localization::Text(L"dialog.export.7494b10f0fa9").c_str(),
                        WS_CHILD | WS_TABSTOP | BS_PUSHBUTTON,
                        margin, 262, 190, 28, hWnd, reinterpret_cast<HMENU>(kExportResultsDefaultAppId), cs->hInstance, nullptr);
        CreateWindowExW(0, L"BUTTON", localization::Text(L"dialog.export.50541c9a3e31").c_str(),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
                        212, 262, 174, 28, hWnd, reinterpret_cast<HMENU>(kExportResultsFolderId), cs->hInstance, nullptr);
        CreateWindowExW(0, L"BUTTON", localization::Text(L"dialog.export.603bc62f3f34").c_str(),
                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
                        448, 262, 144, 28, hWnd, reinterpret_cast<HMENU>(kExportResultsCloseId), cs->hInstance, nullptr);
        for (int id : { kExportResultsListId, kExportResultsOpenId, kExportResultsDefaultAppId,
                        kExportResultsFolderId, kExportResultsCloseId }) {
            HWND child = GetDlgItem(hWnd, id);
            if (child && g_hUIFont) SendMessageW(child, WM_SETFONT, reinterpret_cast<WPARAM>(g_hUIFont), TRUE);
        }
        if (heading && g_hUIFont) SendMessageW(heading, WM_SETFONT, reinterpret_cast<WPARAM>(g_hUIFont), TRUE);
        ApplyThemeToDialog(hWnd);
        const HWND open = GetDlgItem(hWnd, kExportResultsOpenId);
        const HWND defaultApp = GetDlgItem(hWnd, kExportResultsDefaultAppId);
        const HWND folder = GetDlgItem(hWnd, kExportResultsFolderId);
        const HWND close = GetDlgItem(hWnd, kExportResultsCloseId);
        const SIZE openSize = ExportButtonSize(open);
        const SIZE defaultAppSize = ExportButtonSize(defaultApp);
        const SIZE folderSize = ExportButtonSize(folder);
        const SIZE closeSize = ExportButtonSize(close);
        const int gap = ExportUiPixels(hWnd, 8);
        const int width = std::max(ExportUiPixels(hWnd, 580),
            static_cast<int>(openSize.cx + defaultAppSize.cx + folderSize.cx + closeSize.cx + 4 * gap));
        const int height = std::max({openSize.cy, defaultAppSize.cy, folderSize.cy, closeSize.cy});
        const int headingHeight = std::max(22, static_cast<int>(ExportTextSize(heading, ReadDialogText(heading)).cy));
        const int listY = margin + headingHeight + gap;
        const int listHeight = ExportUiPixels(hWnd, 180);
        const int rowY = listY + listHeight + gap;
        MoveWindow(heading, margin, margin, width, headingHeight, FALSE);
        MoveWindow(ctx->list, margin, listY, width, listHeight, FALSE);
        ui::UpdateListBoxHorizontalExtent(ctx->list);
        MoveWindow(open, margin, rowY, openSize.cx, height, FALSE);
        MoveWindow(defaultApp, margin, rowY, defaultAppSize.cx, height, FALSE);
        MoveWindow(folder, margin, rowY, folderSize.cx, height, FALSE);
        MoveWindow(close, margin + width - closeSize.cx, rowY, closeSize.cx, height, FALSE);
        UpdateExportResultButtons(ctx);
        ResizeExportClient(hWnd, width + 2 * margin, rowY + height + margin);
        return 0;
    }
    case WM_THEMECHANGED:
        ApplyThemeToDialog(hWnd);
        return 0;
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN:
        return ThemeCtlColorPanel(reinterpret_cast<HWND>(lParam), reinterpret_cast<HDC>(wParam));
    case WM_DRAWITEM:
        if (DrawThemeButton(reinterpret_cast<LPDRAWITEMSTRUCT>(lParam))) return TRUE;
        break;
    case WM_COMMAND: {
        if (!ctx) break;
        const int id = LOWORD(wParam);
        if (id == kExportResultsListId && HIWORD(wParam) == LBN_SELCHANGE) {
            UpdateExportResultButtons(ctx);
            return 0;
        }
        const int selected = SelectedExportResultIndex(ctx);
        if ((id == kExportResultsOpenId || id == kExportResultsDefaultAppId || id == kExportResultsFolderId) &&
            ctx->paths && selected != LB_ERR &&
            selected >= 0 && selected < static_cast<int>(ctx->paths->size())) {
            const std::wstring& path = (*ctx->paths)[static_cast<size_t>(selected)];
            if (id == kExportResultsOpenId) OpenExportResultInViewer(hWnd, path);
            else if (id == kExportResultsFolderId) OpenExportResultFolder(hWnd, path);
            else if (browser_handoff::OpenOutput(hWnd, path) == browser_handoff::Result::Failed)
                ShowExportResultLaunchFailure(hWnd, path);
            return 0;
        }
        if (id == kExportResultsCloseId || id == IDCANCEL) {
            ctx->done = true;
            DestroyWindow(hWnd);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (ctx) {
            ctx->done = true;
            DestroyWindow(hWnd);
            return 0;
        }
        break;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

static void ShowExportResultsDialog(HWND owner, const std::vector<std::wstring>& paths) {
    if (paths.empty()) return;
    ExportResultsDialogState ctx{};
    ctx.paths = &paths;
    WNDCLASSW wc{};
    wc.lpfnWndProc = ExportResultsDialogProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = g_hThemePanelBrush ? g_hThemePanelBrush : reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"ExportResultsDialog";
    RegisterClassW(&wc);
    HWND dialog = CreateWindowExW(WS_EX_DLGMODALFRAME | WS_EX_CONTROLPARENT, wc.lpszClassName,
                                  localization::Text(L"dialog.export.dbb10e979b7d").c_str(),
                                  WS_CAPTION | WS_POPUPWINDOW,
                                  CW_USEDEFAULT, CW_USEDEFAULT, 620, 340, owner, nullptr, g_hInst, &ctx);
    if (!dialog) return;
    PlaceExportPopup(dialog, owner);
    // The result window only reports a completed export; it has no decision
    // that must block the main window.  Keep the owner interactive so, after
    // the grace period, an outside click can dismiss this transient window.
    ctx.outsideDismissAfterTick = GetTickCount64() + kExportResultsOutsideDismissDelayMs;
    ShowWindow(dialog, SW_SHOW);
    UpdateWindow(dialog);
    MSG msg{};
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (ShouldSkipImeMessageInLoop(msg)) continue;
        if (GetTickCount64() >= ctx.outsideDismissAfterTick &&
            IsMouseDownMessage(msg.message) && IsOwnedWindowMessage(msg, owner)) {
            // Consume the dismissing click.  It must not both close this
            // result window and invoke an unrelated command behind it.
            ctx.done = true;
            DestroyWindow(dialog);
            continue;
        }
        if (!IsDialogMessageW(dialog, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (owner && IsWindow(owner)) {
        SetActiveWindow(owner);
    }
}

static std::optional<std::wstring> ExecuteUnifiedExportAndGetPath(HWND hWnd, const ExportDialogResult& result,
                                                                 std::uint64_t revision, bool& stable) {
    const bool hasChosenOutputPath = !result.outputPath.empty();
    if (!hasChosenOutputPath && result.kind == ExportDialogKind::PdfAll && !result.pages.empty()) {
        // Full-document snapshots keep the Quick PDF filename convention.
        const std::filesystem::path source(CurrentLogicalPdfPath());
        if (source.empty()) return std::nullopt;
        auto target = file_output::PickExportDestination(hWnd, ExperimentalExportDialogTitle(GetUiText().menuExportPdf),
            source.parent_path(), source.stem().wstring() + L"_annotated.pdf", L"pdf");
        if (!target) return std::nullopt;
        auto chosen = result;
        chosen.outputPath = *target;
        return ExecuteUnifiedExportAndGetPath(hWnd, chosen, revision, stable);
    }

    if (hasChosenOutputPath && IsOriginalExportPath(result.outputPath)) {
        ShowSoftNotice(hWnd, localization::Text(L"export.output_original_forbidden"), SoftNoticeKind::Warning);
        return std::nullopt;
    }
    std::error_code existsError;
    const bool replaceExisting = hasChosenOutputPath && (result.zip ? PathExistsWin32(result.outputPath) :
        std::filesystem::exists(std::filesystem::path(result.outputPath), existsError) && !existsError);
    if (replaceExisting) {
        SilentDialogOptions overwrite;
        overwrite.title = localization::Text(L"export.overwrite_title");
        overwrite.message = localization::Text(L"export.overwrite_message");
        overwrite.kind = SoftNoticeKind::Warning;
        overwrite.buttons = SilentDialogButtons::YesNo;
        overwrite.yesLabel = localization::Text(L"export.overwrite_yes");
        overwrite.noLabel = localization::Text(L"export.overwrite_no");
        overwrite.defaultResult = SilentDialogResult::No;
        overwrite.escapeResult = SilentDialogResult::No;
        overwrite.paths = {{localization::Text(L"export.overwrite_path_label"), result.outputPath}};
        if (ShowSilentDialog(hWnd, overwrite) != SilentDialogResult::Yes) return std::nullopt;
    }

    // Both the picker and overwrite question pump messages. Recheck the
    // integrated revision before handing any destination to a writer.
    stable = file_output::IsExportStateStable(revision);
    if (!stable) return std::nullopt;
    if (result.zip) {
        const auto archive = workspace_zip::Write(*result.zip, result.outputPath, replaceExisting, file_output::StreamPdfWithClrop);
        if (archive.ok()) return result.outputPath;
        SilentDialogOptions warning;
        warning.title = localization::Text(L"export.zip.title");
        warning.message = localization::Text(archive.messageId);
        warning.kind = SoftNoticeKind::Warning;
        warning.paths = {{localization::Text(L"export.overwrite_path_label"), result.outputPath}};
        if (!archive.source.empty())
            warning.paths.insert(warning.paths.begin(), {localization::Text(L"export.source_label"), archive.source.wstring()});
        warning.additionalInformation = archive.detail;
        (void)ShowSilentDialog(hWnd, warning);
        return std::nullopt;
    }

    std::wstring path;
    bool ok = false;
    if (hasChosenOutputPath && (result.kind == ExportDialogKind::PdfAll || result.kind == ExportDialogKind::PdfPages)) {
        if (!result.pdfParts.empty()) {
            ok = file_output::ExportPdfParts(hWnd, result.pdfParts, result.outputPath);
        } else {
            auto pages = result.pages;
            if (pages.empty()) {
                for (int i = 0; i < static_cast<int>(g_pdf.pages.size()); ++i) pages.push_back({i, true});
            }
            ok = file_output::ExportPdfPages(hWnd, pages, result.outputPath, result.standardTextAnnots,
                                              result.pdfScale, result.matchPdfPaneTextLayout,
                                              result.textColor, result.embedEditableData);
        }
        return ok ? std::optional<std::wstring>(result.outputPath) : std::nullopt;
    }
    switch (result.kind) {
    case ExportDialogKind::PdfAll:
    case ExportDialogKind::PdfPages:
        ok = result.kind == ExportDialogKind::PdfAll && result.pages.empty()
                 ? file_output::ExportPdfWithAnnotations(hWnd, true, result.standardTextAnnots, result.pdfScale,
                                                         result.matchPdfPaneTextLayout, &path, result.textColor, result.embedEditableData)
                 : file_output::ExportPdfPages(hWnd, result.pages, result.standardTextAnnots, result.pdfScale,
                                               result.matchPdfPaneTextLayout, &path, result.textColor, result.embedEditableData);
        break;
    case ExportDialogKind::PdfPng:
        ok = hasChosenOutputPath
                 ? file_output::ExportPdfPagePng(hWnd, result.pageIndex, result.outputPath,
                                                 result.pngStyle, result.includeAnnots,
                                                 result.pngWidthPx, result.pngHeightPx)
                 : file_output::ExportPdfPagePng(hWnd, result.pageIndex, result.pngStyle, result.includeAnnots,
                                                 result.pngWidthPx, result.pngHeightPx, &path);
        break;
    case ExportDialogKind::NoteText:
        ok = hasChosenOutputPath
                 ? file_output::ExportNotePlainText(g_currentNotePath,
                                                    result.outputPath, result.textOptions)
                 : file_output::ExportNotePlainText(hWnd, result.textOptions, &path);
        break;
    case ExportDialogKind::NoteMarkup:
        ok = hasChosenOutputPath
                 ? file_output::ExportNoteMarkup(g_currentNotePath,
                                                 result.outputPath, result.noteMarkupOptions)
                 : file_output::ExportNoteMarkup(hWnd, result.noteMarkupOptions, &path);
        break;
    }
    if (!ok) return std::nullopt;
    return hasChosenOutputPath ? std::optional<std::wstring>(result.outputPath)
                               : (path.empty() ? std::nullopt : std::optional<std::wstring>(std::move(path)));
}

} // namespace

struct PdfMergeRow {
    std::wstring number;
    std::wstring name;
    std::wstring folder;
    std::wstring pages;
};

struct ExportDialogState {
    HWND hwnd{};
    ScopedExportDialogOwner* modalOwner{}; // Borrowed from the enclosing modal loop.
    bool ok = false;
    bool done = false;
    bool hasPdf = false;
    bool hasNote = false;
    std::optional<file_output::NoteExportApplicability> noteApplicability;
    bool updatingSize = false;
    bool outputTargetInitialized = false;
    ExportDialogKind preset = ExportDialogKind::PdfAll;
    ExportDialogPage startPage = ExportDialogPage::Auto;
    ExportDialogKind outputTargetKind = ExportDialogKind::PdfAll;
    ExportDialogPage outputTargetPage = ExportDialogPage::Pdf;
    std::wstring suggestedOutputName;
    std::wstring suggestedOutputFolder;
    HWND outputFolderTooltip{};
    std::wstring outputFolderTooltipText;
    std::wstring outputFileTooltipText;
    std::vector<ExportDialogResult> committedResults;

    HWND topPdf{};
    HWND topNote{};
    HWND topZip{};
    HWND topMerge{};
    HWND radioZipOpenFiles{};
    HWND radioZipLecture{};
    HWND radioZipSession{};
    HWND checkZipMergeAnnotations{};
    HWND listPdfMerge{};
    HWND labelPdfMergePages{};
    HWND editPdfMergePages{};
    HWND hintPdfMergePages{};
    std::vector<PdfMergeRow> mergeRows;
    int mergeTipIndex = -1;
    HWND btnPdfMergeAdd{};
    HWND btnPdfMergeAddCurrent{};
    HWND btnPdfMergeUp{};
    HWND btnPdfMergeDown{};
    HWND btnPdfMergeRemove{};
    HWND checkPdfMergeAnnotations{};
    HWND pdfAll{};
    HWND pdfPng{};
    HWND noteText{};
    HWND noteMarkup{};
    HWND labelOutputFolder{};
    HWND editOutputFolder{};
    HWND btnBrowseOutputFolder{};
    HWND labelOutputName{};
    HWND editOutputName{};
    HWND labelPageSpec{};
    HWND editPageSpec{};
    HWND labelPageExample{};
    HWND labelPageNumber{};
    HWND editPageNumber{};
    HWND labelAnnot{};
    HWND radioAnnotYes{};
    HWND radioAnnotNo{};
    HWND labelPngStyle{};
    HWND radioPngStylePdf{};
    HWND radioPngStyleViewer{};
    HWND checkKeepPageRotation{};
    HWND labelOutSize{};
    HWND radioOutSizeHalf{};
    HWND radioOutSizeOne{};
    HWND radioOutSizeTwo{};
    HWND radioOutSizeCustom{};
    HWND labelOutSizeW{};
    HWND editOutSizeW{};
    HWND labelOutSizeH{};
    HWND editOutSizeH{};
    HWND labelOutSizeMm{};
    HWND labelPaper{};
    HWND comboPaper{};
    HWND checkStandardText{};
    HWND checkEmbedEditableData{};
    HWND checkMatchPdfPaneTextLayout{};
    HWND labelTextColor{};
    HWND comboTextColor{};
    HWND editTextColorBackground{};
    HWND labelMath{};
    HWND radioMathKeep{};
    HWND radioMathReplace{};
    HWND labelMathPlaceholder{};
    HWND editMathPlaceholder{};
    HWND checkIncludeComments{};
    HWND checkStripMarkup{};
    HWND labelMarkupFormat{};
    HWND radioMarkupMd{};
    HWND radioMarkupHtml{};
    HWND checkTitleHeading{};
    HWND checkShiftHeadings{};
    HWND checkNormalizeClroSyntax{};
    HWND btnSaveClroNormalizationDefault{};
    HWND btnQuickActions{};
    HWND labelInlineError{};
    HWND headingContent{};
    HWND headingOptions{};
    HWND headingAppearance{};
    HWND headingDestination{};
    HFONT headingFont{};
    HWND inlineErrorTarget{};

    ~ExportDialogState() {
        if (headingFont) DeleteObject(headingFont);
    }
};

constexpr int kExportDlgIdKeepPageRotation = 4099;
constexpr int kExportDlgIdTopPdf = 4001;
constexpr int kExportDlgIdTopNote = 4002;
constexpr int kExportDlgIdTopZip = 4003;
constexpr int kExportDlgIdTopMerge = 4004;
constexpr int kExportDlgIdZipOpenFiles = 4301;
constexpr int kExportDlgIdZipLecture = 4302;
constexpr int kExportDlgIdZipSession = 4303;
constexpr int kExportDlgIdZipMergeAnnotations = 4304;
constexpr int kExportDlgIdPdfMergeList = 4311;
constexpr int kExportDlgIdPdfMergeAdd = 4312;
constexpr int kExportDlgIdPdfMergeAddCurrent = 4313;
constexpr int kExportDlgIdPdfMergeUp = 4314;
constexpr int kExportDlgIdPdfMergeDown = 4315;
constexpr int kExportDlgIdPdfMergeRemove = 4316;
constexpr int kExportDlgIdPdfMergeAnnotations = 4317;
constexpr int kExportDlgIdPdfMergePages = 4318;
constexpr int kExportDlgIdPdfAll = 4011;
constexpr int kExportDlgIdPdfPng = 4013;
constexpr int kExportDlgIdNoteText = 4021;
constexpr int kExportDlgIdNoteMarkup = 4022;
constexpr int kExportDlgIdPageSpec = 4031;
constexpr int kExportDlgIdPageNumber = 4032;
constexpr int kExportDlgIdAnnotYes = 4041;
constexpr int kExportDlgIdAnnotNo = 4042;
constexpr int kExportDlgIdMathKeep = 4051;
constexpr int kExportDlgIdMathReplace = 4052;
constexpr int kExportDlgIdMathPlaceholder = 4053;
constexpr int kExportDlgIdStripMarkup = 4054;
constexpr int kExportDlgIdMarkupMd = 4055;
constexpr int kExportDlgIdMarkupHtml = 4056;
constexpr int kExportDlgIdTitleHeading = 4057;
constexpr int kExportDlgIdShiftHeadings = 4058;
constexpr int kExportDlgIdIncludeComments = 4059;
constexpr int kExportDlgIdNormalizeClroSyntax = 4060;
constexpr int kExportDlgIdSaveClroNormalizationDefault = 4061;
constexpr int kExportDlgIdPngStyleLabel = 4061;
constexpr int kExportDlgIdPngStylePdf = 4062;
constexpr int kExportDlgIdPngStyleViewer = 4063;
constexpr int kExportDlgIdStandardText = 4071;
constexpr int kExportDlgIdMatchPdfPaneTextLayout = 4072;
constexpr int kExportDlgIdOutSizeHalf = 4081;
constexpr int kExportDlgIdOutSizeOne = 4082;
constexpr int kExportDlgIdOutSizeTwo = 4083;
constexpr int kExportDlgIdOutSizeCustom = 4084;
constexpr int kExportDlgIdOutSizeW = 4091;
constexpr int kExportDlgIdOutSizeH = 4092;
constexpr int kExportDlgIdPaperCombo = 4101;
constexpr int kExportDlgIdOutputFolder = 4111;
constexpr int kExportDlgIdBrowseOutputFolder = 4112;
constexpr int kExportDlgIdOutputName = 4113;
constexpr int kExportDlgIdTextColor = 4120;
constexpr int kExportDlgIdTextColorBackground = 4121;
constexpr int kExportDlgIdEmbedEditableData = 4122;
constexpr int kExportDlgIdSaveQuickPdf = 4202;
constexpr int kExportDlgIdSaveQuickNote = 4203;
constexpr int kExportDlgIdShowQuickSettings = 4211;
constexpr int kExportDlgIdQuickActions = 4214;
constexpr int kExportDlgIdHeadingContent = 4216;
constexpr int kExportDlgIdHeadingDestination = 4217;

static bool IsExportDlgChecked(HWND hWnd) {
    return hWnd && SendMessageW(hWnd, BM_GETCHECK, 0, 0) == BST_CHECKED;
}

static std::wstring ReadDialogText(HWND hWnd) {
    if (!hWnd) return L"";
    int len = GetWindowTextLengthW(hWnd);
    if (len <= 0) return L"";
    std::wstring text(static_cast<size_t>(len) + 1, L'\0');
    int copied = GetWindowTextW(hWnd, text.data(), len + 1);
    if (copied < 0) copied = 0;
    text.resize(static_cast<size_t>(copied));
    return text;
}

static ExportDialogKind GetExportDialogKind(const ExportDialogState* ctx);
static bool BuildExportDialogResult(ExportDialogState* ctx, ExportDialogResult& outResult);
static void UpdateExportDialogUi(ExportDialogState* ctx);
static void LayoutExportDialog(const ExportDialogState& ctx, ExportDialogKind kind);

static void UpdateOutputPathTooltips(ExportDialogState* ctx) {
    if (!ctx || !ctx->outputFolderTooltip || !ctx->editOutputFolder) return;
    // Cache on text changes only. Hover performs no path resolution or I/O.
    ctx->outputFolderTooltipText = ReadDialogText(ctx->editOutputFolder);
    ctx->outputFileTooltipText = (std::filesystem::path(ctx->outputFolderTooltipText) /
                                 ReadDialogText(ctx->editOutputName)).wstring();
    const auto& longest = ctx->outputFileTooltipText.size() >= ctx->outputFolderTooltipText.size()
        ? ctx->outputFileTooltipText : ctx->outputFolderTooltipText;
    if (!ui::ConfigureTransientTooltip(ctx->outputFolderTooltip, longest)) {
        DestroyWindow(ctx->outputFolderTooltip);
        ctx->outputFolderTooltip = nullptr;
        return;
    }
    TOOLINFOW tool{};
    tool.cbSize = TTTOOLINFOW_V2_SIZE;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = ctx->hwnd;
    tool.uId = reinterpret_cast<UINT_PTR>(ctx->editOutputFolder);
    tool.lpszText = ctx->outputFolderTooltipText.data();
    SendMessageW(ctx->outputFolderTooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    tool.uId = reinterpret_cast<UINT_PTR>(ctx->editOutputName);
    tool.lpszText = ctx->outputFileTooltipText.data();
    SendMessageW(ctx->outputFolderTooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}

static COLORREF BlendExportDialogColor(COLORREF a, COLORREF b, double t) {
    int ar = GetRValue(a), ag = GetGValue(a), ab = GetBValue(a);
    int br = GetRValue(b), bg = GetGValue(b), bb = GetBValue(b);
    int r = static_cast<int>(std::lround(ar + (br - ar) * t));
    int g = static_cast<int>(std::lround(ag + (bg - ag) * t));
    int b2 = static_cast<int>(std::lround(ab + (bb - ab) * t));
    return RGB(std::clamp(r, 0, 255), std::clamp(g, 0, 255), std::clamp(b2, 0, 255));
}

static COLORREF ExportDialogErrorTextColor() {
    return BlendExportDialogColor(g_theme.panelText, RGB(198, 58, 58), 0.78);
}

static bool ExportHighContrast() {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
           (contrast.dwFlags & HCF_HIGHCONTRASTON);
}

static bool DrawExportDialogButton(const DRAWITEMSTRUCT* item) {
    if (item->CtlID != IDOK || (item->itemState & ODS_DISABLED))
        return DrawThemeButton(item);
    const HDC dc = item->hDC;
    const int saved = SaveDC(dc);
    if (!saved) return DrawThemeButton(item);
    const bool highContrast = ExportHighContrast();
    const COLORREF text = highContrast ? GetSysColor(COLOR_HIGHLIGHTTEXT) : g_theme.selectionText;
    const COLORREF background = highContrast ? GetSysColor(COLOR_HIGHLIGHT) : g_theme.selectionBg;
    const bool pressed = (item->itemState & ODS_SELECTED) != 0;
    const HBRUSH fill = CreateSolidBrush(pressed && !highContrast ? BlendExportDialogColor(background, text, 0.12) : background);
    FillRect(dc, &item->rcItem, fill);
    DeleteObject(fill);
    if (const auto font = reinterpret_cast<HFONT>(SendMessageW(item->hwndItem, WM_GETFONT, 0, 0)))
        SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, text);
    RECT bounds = item->rcItem;
    const auto caption = ReadDialogText(item->hwndItem);
    DrawTextW(dc, caption.c_str(), -1, &bounds, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    if (item->itemState & ODS_FOCUS) {
        InflateRect(&bounds, -3, -3);
        DrawFocusRect(dc, &bounds);
    }
    RestoreDC(dc, saved);
    return true;
}

static void ApplyExportDialogTheme(HWND window) {
    // Register the primary button's renderer before the shared theme handles
    // the other controls. The button keeps the native dialog key handling.
    (void)ui::themed_push_buttons::Apply(window, g_config.ownerDrawUi, DrawExportDialogButton);
    ApplyThemeToDialog(window);
}

static void ClearExportDialogInlineError(ExportDialogState* ctx) {
    if (!ctx) return;
    ctx->inlineErrorTarget = nullptr;
    if (!ctx->labelInlineError) return;
    SetWindowTextW(ctx->labelInlineError, L"");
    ShowWindow(ctx->labelInlineError, SW_HIDE);
}

static void FocusExportDialogControl(HWND hWnd, bool selectAll) {
    if (!hWnd) return;
    SetFocus(hWnd);
    if (selectAll) {
        SendMessageW(hWnd, EM_SETSEL, 0, -1);
    }
}

static bool RejectExportDialogInput(ExportDialogState* ctx,
                                    const std::wstring& message,
                                    HWND focusCtrl = nullptr,
                                    bool selectAll = false) {
    if (!ctx) return false;
    ctx->inlineErrorTarget = focusCtrl;
    if (ctx->labelInlineError) {
        SetWindowTextW(ctx->labelInlineError, message.c_str());
        ShowWindow(ctx->labelInlineError, SW_SHOW);
        InvalidateRect(ctx->labelInlineError, nullptr, TRUE);
    }
    if (focusCtrl) {
        FocusExportDialogControl(focusCtrl, selectAll);
    } else {
        ShowSoftNotice(ctx->hwnd, message, SoftNoticeKind::Warning);
    }
    return false;
}

static LRESULT CALLBACK ExportDialogEditProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam,
                                             UINT_PTR idSubclass, DWORD_PTR refData) {
    auto* ctx = reinterpret_cast<ExportDialogState*>(refData);
    if (msg == WM_KEYDOWN) {
        MSG edgeNavMsg{};
        edgeNavMsg.hwnd = hWnd;
        edgeNavMsg.message = msg;
        edgeNavMsg.wParam = wParam;
        edgeNavMsg.lParam = lParam;
        if (ui::ConsumeNoOpEdgeNavKeyForMultilineEdit(edgeNavMsg)) return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_RETURN) {
        HWND parent = GetParent(hWnd);
        if (parent && ctx) {
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(IDOK, BN_CLICKED), 0);
        }
        return 0;
    }
    if (msg == WM_KEYDOWN && wParam == VK_ESCAPE) {
        HWND parent = GetParent(hWnd);
        if (parent && ctx) {
            SendMessageW(parent, WM_COMMAND, MAKEWPARAM(IDCANCEL, BN_CLICKED), 0);
        }
        return 0;
    }
    if (msg == WM_CHAR && (wParam == L'\r' || wParam == 27)) {
        return 0;
    }
    return DefSubclassProc(hWnd, msg, wParam, lParam);
}

static std::optional<int> ReadPositiveIntFromEdit(HWND hWnd) {
    std::wstring s = TrimWhitespace(ReadDialogText(hWnd));
    if (s.empty()) return std::nullopt;
    int v = 0;
    if (!ParsePositiveInt(s, v)) return std::nullopt;
    return v;
}

static void SetDialogInt(HWND hWnd, int v) {
    if (!hWnd) return;
    SetWindowTextW(hWnd, std::to_wstring(v).c_str());
}

static std::optional<double> ReadPositiveDoubleFromEdit(HWND hWnd) {
    std::wstring s = TrimWhitespace(ReadDialogText(hWnd));
    if (s.empty()) return std::nullopt;
    wchar_t* end = nullptr;
    double val = std::wcstod(s.c_str(), &end);
    if (end == s.c_str()) return std::nullopt;
    while (end && *end && std::iswspace(*end)) ++end;
    if (end && *end) return std::nullopt;
    if (!std::isfinite(val) || val <= 0.0) return std::nullopt;
    return val;
}

static std::wstring FormatDoubleCompact(double v, int decimals) {
    if (!std::isfinite(v)) return L"";
    wchar_t buf[64]{};
    swprintf_s(buf, L"%.*f", decimals, v);
    std::wstring s(buf);
    size_t dot = s.find(L'.');
    if (dot != std::wstring::npos) {
        while (!s.empty() && s.back() == L'0') s.pop_back();
        if (!s.empty() && s.back() == L'.') s.pop_back();
    }
    return s;
}

static void SetDialogDouble(HWND hWnd, double v, int decimals = 1) {
    if (!hWnd) return;
    std::wstring s = FormatDoubleCompact(v, decimals);
    if (s.empty()) s = L"0";
    SetWindowTextW(hWnd, s.c_str());
}

static constexpr double kPtPerInch = 72.0;
static constexpr double kMmPerInch = 25.4;

static double PtToMm(double pt) {
    return pt * kMmPerInch / kPtPerInch;
}

static double MmToPt(double mm) {
    return mm * kPtPerInch / kMmPerInch;
}

struct PaperPreset {
    int id = 0;
    const wchar_t* label = L""; // locale ID of the orientation follows
    const wchar_t* orientationId = L"";
    double wMm = 0.0;
    double hMm = 0.0;
};

static constexpr PaperPreset kPaperPresets[] = {
    { 101, L"A4 ", L"export.paper.portrait", 210.0, 297.0 },
    { 102, L"A4 ", L"export.paper.landscape", 297.0, 210.0 },
    { 111, L"A5 ", L"export.paper.portrait", 148.0, 210.0 },
    { 112, L"A5 ", L"export.paper.landscape", 210.0, 148.0 },
    { 121, L"B5 ", L"export.paper.portrait", 176.0, 250.0 },
    { 122, L"B5 ", L"export.paper.landscape", 250.0, 176.0 },
    { 131, L"Letter ", L"export.paper.portrait", 215.9, 279.4 },
    { 132, L"Letter ", L"export.paper.landscape", 279.4, 215.9 },
};

static bool LookupPaperPresetMm(int id, double& outWmm, double& outHmm) {
    for (const auto& p : kPaperPresets) {
        if (p.id != id) continue;
        outWmm = p.wMm;
        outHmm = p.hMm;
        return true;
    }
    return false;
}

static bool RatioClose(double a, double b, double relTol = 0.01) {
    if (!std::isfinite(a) || !std::isfinite(b) || a <= 0.0 || b <= 0.0) return false;
    double diff = std::abs(a - b);
    double base = std::max(a, b);
    return (diff / base) <= relTol;
}

static int GetComboItemData(HWND combo) {
    if (!combo) return 0;
    int sel = static_cast<int>(SendMessageW(combo, CB_GETCURSEL, 0, 0));
    if (sel == CB_ERR) return 0;
    return static_cast<int>(SendMessageW(combo, CB_GETITEMDATA, sel, 0));
}

static void PopulatePaperPresetCombo(ExportDialogState* ctx, double pageRatio) {
    if (!ctx || !ctx->comboPaper) return;

    SendMessageW(ctx->comboPaper, CB_RESETCONTENT, 0, 0);
    int idxNone = static_cast<int>(SendMessageW(ctx->comboPaper, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(localization::Text(L"note.assist.target.none").c_str())));
    SendMessageW(ctx->comboPaper, CB_SETITEMDATA, idxNone, 0);

    for (const auto& p : kPaperPresets) {
        double r = p.wMm / p.hMm;
        if (!RatioClose(pageRatio, r, 0.01)) continue;
        const std::wstring label = p.label + localization::Text(p.orientationId);
        int idx = static_cast<int>(SendMessageW(ctx->comboPaper, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str())));
        if (idx != CB_ERR) {
            SendMessageW(ctx->comboPaper, CB_SETITEMDATA, idx, p.id);
        }
    }

    int best = 0;
    int count = static_cast<int>(SendMessageW(ctx->comboPaper, CB_GETCOUNT, 0, 0));
    for (int i = 0; i < count; ++i) {
        int id = static_cast<int>(SendMessageW(ctx->comboPaper, CB_GETITEMDATA, i, 0));
        if (id == s_lastExportPaperPresetId) { best = i; break; }
    }
    SendMessageW(ctx->comboPaper, CB_SETCURSEL, best, 0);
    s_lastExportPaperPresetId = GetComboItemData(ctx->comboPaper);
}

static int ExportPageRotation(ExportDialogState* ctx, int pageIndex) {
    if (IsExportDlgChecked(ctx->checkKeepPageRotation) &&
        pageIndex >= 0 && pageIndex < static_cast<int>(g_pdf.pages.size()))
        return g_pdf.pages[static_cast<size_t>(pageIndex)].viewRotation;
    return 0;
}

static bool TryGetPageSizePt(int pageIndex, double& outWPt, double& outHPt, int rotation = 0) {
    outWPt = 0.0;
    outHPt = 0.0;
    if (!g_pdf.doc) return false;
    if (pageIndex >= 0 && pageIndex < static_cast<int>(g_pdf.pages.size())) {
        const auto& p = g_pdf.pages[static_cast<size_t>(pageIndex)];
        if (p.canonicalWidthPt > 0.0 && p.canonicalHeightPt > 0.0) {
            outWPt = p.canonicalWidthPt;
            outHPt = p.canonicalHeightPt;
            if (rotation % 2) std::swap(outWPt, outHPt);
            return true;
        }
    }
    {
        std::lock_guard<std::recursive_mutex> pdfiumLock(g_pdfiumMutex);
        if (FPDF_GetPageSizeByIndex(g_pdf.doc, pageIndex, &outWPt, &outHPt)) {
            if (rotation % 2) std::swap(outWPt, outHPt);
            return outWPt > 0.0 && outHPt > 0.0;
        }
    }
    return false;
}

static int ReferencePageIndexForSizePreview(ExportDialogState* ctx, ExportDialogKind kind) {
    if (!ctx || !g_pdf.doc) return 0;
    int count = 0;
    {
        std::lock_guard<std::recursive_mutex> pdfiumLock(g_pdfiumMutex);
        count = FPDF_GetPageCount(g_pdf.doc);
    }
    if (count <= 0) return 0;
    auto clampIndex = [&](int i) { return std::clamp(i, 0, std::max(0, count - 1)); };
    if (kind == ExportDialogKind::PdfPng) {
        auto v = ReadPositiveIntFromEdit(ctx->editPageNumber);
        if (v && *v >= 1) return clampIndex(*v - 1);
        return 0;
    }
    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
        std::wstring spec = TrimWhitespace(ReadDialogText(ctx->editPageSpec));
        std::wstring err;
        bool defaultAnnot = IsExportDlgChecked(ctx->radioAnnotYes);
        auto pages = file_output::ParsePdfPageSpec(spec, static_cast<int>(g_pdf.pages.size()), defaultAnnot, &err);
        if (!pages.empty()) return clampIndex(pages.front().pageIndex);
        return 0;
    }
    return 0;
}

static ExportSizeMode GetExportSizeMode(ExportDialogState* ctx) {
    if (!ctx) return ExportSizeMode::One;
    if (IsExportDlgChecked(ctx->radioOutSizeHalf)) return ExportSizeMode::Half;
    if (IsExportDlgChecked(ctx->radioOutSizeTwo)) return ExportSizeMode::Two;
    if (IsExportDlgChecked(ctx->radioOutSizeCustom)) return ExportSizeMode::Custom;
    return ExportSizeMode::One;
}

static void UpdateExportDialogSizeUi(ExportDialogState* ctx, int changedId) {
    if (!ctx) return;
    ExportDialogKind kind = GetExportDialogKind(ctx);
    bool showOutSize = (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages || kind == ExportDialogKind::PdfPng);
    if (!showOutSize) return;

    int refPage = ReferencePageIndexForSizePreview(ctx, kind);
    double wPt = 0.0, hPt = 0.0;
    if (!TryGetPageSizePt(refPage, wPt, hPt, kind == ExportDialogKind::PdfPng ? 0 : ExportPageRotation(ctx, refPage))) return;

    const bool isPdfOut = (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages);
    const bool isPngOut = (kind == ExportDialogKind::PdfPng);

    // PDF output sizes are scale choices; PNG output sizes are resolutions.
    if (ctx->labelOutSize) SetWindowTextW(ctx->labelOutSize, (isPngOut ? localization::Text(L"export.png_size_label") : localization::Text(L"export.output_size_label")).c_str());
    if (ctx->radioOutSizeHalf) SetWindowTextW(ctx->radioOutSizeHalf, (isPngOut ? localization::Text(L"export.png_dpi_72") : localization::Text(L"export.half")).c_str());
    if (ctx->radioOutSizeOne) SetWindowTextW(ctx->radioOutSizeOne, (isPngOut ? localization::Text(L"export.png_dpi_144") : localization::Text(L"export.original_recommended")).c_str());
    if (ctx->radioOutSizeTwo) SetWindowTextW(ctx->radioOutSizeTwo, (isPngOut ? localization::Text(L"export.png_dpi_288") : localization::Text(L"export.double")).c_str());
    if (ctx->radioOutSizeCustom) SetWindowTextW(ctx->radioOutSizeCustom, localization::Text(L"export.custom").c_str());
    if (ctx->labelOutSizeW) SetWindowTextW(ctx->labelOutSizeW, (isPdfOut ? localization::Text(L"export.width_pt_label") : localization::Text(L"export.width_px_label")).c_str());
    if (ctx->labelOutSizeH) SetWindowTextW(ctx->labelOutSizeH, (isPdfOut ? localization::Text(L"export.height_pt_label") : localization::Text(L"export.height_px_label")).c_str());

    if (isPdfOut) {
        double baseWPt = wPt;
        double baseHPt = hPt;
        double ratio = (baseHPt > 0.0) ? (baseWPt / baseHPt) : 0.0;
        if (changedId == 0 || changedId == kExportDlgIdPageSpec || changedId == kExportDlgIdPageNumber) {
            PopulatePaperPresetCombo(ctx, ratio);
        }

        ExportSizeMode mode = GetExportSizeMode(ctx);
        bool custom = (mode == ExportSizeMode::Custom);
        EnableWindow(ctx->editOutSizeW, custom ? TRUE : FALSE);
        EnableWindow(ctx->editOutSizeH, custom ? TRUE : FALSE);

        double outWPt = 0.0, outHPt = 0.0;
        double scale = 1.0;
        if (mode == ExportSizeMode::Half) scale = 0.5;
        else if (mode == ExportSizeMode::Two) scale = 2.0;

        if (!custom) {
            outWPt = baseWPt * scale;
            outHPt = baseHPt * scale;
            ctx->updatingSize = true;
            SetDialogDouble(ctx->editOutSizeW, outWPt, 1);
            SetDialogDouble(ctx->editOutSizeH, outHPt, 1);
            ctx->updatingSize = false;
        } else {
            if (changedId == kExportDlgIdOutSizeW) s_lastExportCustomAxis = 0;
            if (changedId == kExportDlgIdOutSizeH) s_lastExportCustomAxis = 1;

            double inW = ReadPositiveDoubleFromEdit(ctx->editOutSizeW).value_or(0.0);
            double inH = ReadPositiveDoubleFromEdit(ctx->editOutSizeH).value_or(0.0);
            if (inW <= 0.0 && inH <= 0.0) {
                if (s_lastExportCustomPdfWPt > 0.0) inW = s_lastExportCustomPdfWPt;
                if (s_lastExportCustomPdfHPt > 0.0) inH = s_lastExportCustomPdfHPt;
                if (inW <= 0.0 && inH <= 0.0) {
                    inW = baseWPt;
                    inH = baseHPt;
                }
            }

            if (s_lastExportCustomAxis == 0) {
                if (inW <= 0.0) inW = baseWPt * (inH / std::max(0.01, baseHPt));
                scale = inW / std::max(0.01, baseWPt);
            } else {
                if (inH <= 0.0) inH = baseHPt * (inW / std::max(0.01, baseWPt));
                scale = inH / std::max(0.01, baseHPt);
            }
            outWPt = baseWPt * scale;
            outHPt = baseHPt * scale;

            s_lastExportCustomPdfWPt = outWPt;
            s_lastExportCustomPdfHPt = outHPt;

            ctx->updatingSize = true;
            SetDialogDouble(ctx->editOutSizeW, outWPt, 1);
            SetDialogDouble(ctx->editOutSizeH, outHPt, 1);
            ctx->updatingSize = false;
        }

        if (ctx->labelOutSizeMm) {
            double baseWmm = PtToMm(baseWPt);
            double baseHmm = PtToMm(baseHPt);
            double outWmm = PtToMm(outWPt > 0.0 ? outWPt : baseWPt);
            double outHmm = PtToMm(outHPt > 0.0 ? outHPt : baseHPt);
            std::wstring msg = localization::Format(L"export.size.pdf_hint", {{L"base", FormatDoubleCompact(baseWmm, 1) + L"×" + FormatDoubleCompact(baseHmm, 1)}, {L"output", FormatDoubleCompact(outWmm, 1) + L"×" + FormatDoubleCompact(outHmm, 1)}});
            SetWindowTextW(ctx->labelOutSizeMm, msg.c_str());
        }
        return;
    }

    if (isPngOut) {
        constexpr double kBaseDpi = static_cast<double>(file_output::kPdfPngDefaultDpi);
        int baseW = std::max(1, static_cast<int>(std::lround(wPt * kBaseDpi / 72.0)));
        int baseH = std::max(1, static_cast<int>(std::lround(hPt * kBaseDpi / 72.0)));

        ExportSizeMode mode = GetExportSizeMode(ctx);
        bool custom = (mode == ExportSizeMode::Custom);
        EnableWindow(ctx->editOutSizeW, custom ? TRUE : FALSE);
        EnableWindow(ctx->editOutSizeH, custom ? TRUE : FALSE);

        int outW = 0, outH = 0;
        double scale = 1.0;
        if (mode == ExportSizeMode::Half) scale = 0.5;
        else if (mode == ExportSizeMode::Two) scale = 2.0;

        if (!custom) {
            outW = std::max(1, static_cast<int>(std::lround(baseW * scale)));
            outH = std::max(1, static_cast<int>(std::lround(baseH * scale)));
            ctx->updatingSize = true;
            SetDialogInt(ctx->editOutSizeW, outW);
            SetDialogInt(ctx->editOutSizeH, outH);
            ctx->updatingSize = false;
        } else {
            if (changedId == kExportDlgIdOutSizeW) s_lastExportCustomAxis = 0;
            if (changedId == kExportDlgIdOutSizeH) s_lastExportCustomAxis = 1;

            int wPx = ReadPositiveIntFromEdit(ctx->editOutSizeW).value_or(0);
            int hPx = ReadPositiveIntFromEdit(ctx->editOutSizeH).value_or(0);
            if (wPx <= 0 && hPx <= 0) {
                if (s_lastExportCustomPngWPx > 0) wPx = s_lastExportCustomPngWPx;
                if (s_lastExportCustomPngHPx > 0) hPx = s_lastExportCustomPngHPx;
                if (wPx <= 0 && hPx <= 0) {
                    wPx = baseW;
                    hPx = baseH;
                }
            }

            if (s_lastExportCustomAxis == 0) {
                if (wPx <= 0) wPx = std::max(1, static_cast<int>(std::lround(baseW * (static_cast<double>(hPx) / baseH))));
                scale = static_cast<double>(wPx) / baseW;
                outW = wPx;
                outH = std::max(1, static_cast<int>(std::lround(baseH * scale)));
            } else {
                if (hPx <= 0) hPx = std::max(1, static_cast<int>(std::lround(baseH * (static_cast<double>(wPx) / baseW))));
                scale = static_cast<double>(hPx) / baseH;
                outH = hPx;
                outW = std::max(1, static_cast<int>(std::lround(baseW * scale)));
            }

            s_lastExportCustomPngWPx = outW;
            s_lastExportCustomPngHPx = outH;

            ctx->updatingSize = true;
            SetDialogInt(ctx->editOutSizeW, outW);
            SetDialogInt(ctx->editOutSizeH, outH);
            ctx->updatingSize = false;
        }

        if (ctx->labelOutSizeMm) {
            const double dpi = (wPt > 0.0) ? (static_cast<double>(outW) * 72.0 / wPt) : kBaseDpi;
            const double megapixels = static_cast<double>(outW) * static_cast<double>(outH) / 1'000'000.0;
            std::wstring msg = localization::Format(L"export.size.png_hint", {{L"dpi", FormatDoubleCompact(dpi, 0)}, {L"size", FormatDoubleCompact(megapixels, 1)}, {L"limit", FormatDoubleCompact(static_cast<double>(file_output::kPdfPngMaxPixels) / 1'000'000.0, 0)}});
            SetWindowTextW(ctx->labelOutSizeMm, msg.c_str());
        }
    }
}

static ExportDialogKind GetExportDialogKind(const ExportDialogState* ctx) {
    if (!ctx) return ExportDialogKind::PdfAll;
    if (IsExportDlgChecked(ctx->topPdf)) {
        if (IsExportDlgChecked(ctx->pdfPng)) return ExportDialogKind::PdfPng;
        return ExportDialogKind::PdfAll;
    }
    if (IsExportDlgChecked(ctx->noteMarkup)) return ExportDialogKind::NoteMarkup;
    return ExportDialogKind::NoteText;
}

static bool IsPdfExportKind(ExportDialogKind kind) {
    return kind == ExportDialogKind::PdfAll ||
           kind == ExportDialogKind::PdfPages ||
           kind == ExportDialogKind::PdfPng;
}

static bool IsNoteExportKind(ExportDialogKind kind) {
    return kind == ExportDialogKind::NoteText ||
           kind == ExportDialogKind::NoteMarkup;
}

static ExportDialogPage GetExportDialogPage(const ExportDialogState* ctx) {
    if (!ctx) return ExportDialogPage::Pdf;
    if (IsExportDlgChecked(ctx->topZip)) return ExportDialogPage::Zip;
    if (IsExportDlgChecked(ctx->topMerge)) return ExportDialogPage::PdfMerge;
    if (IsExportDlgChecked(ctx->topNote)) return ExportDialogPage::Note;
    return ExportDialogPage::Pdf;
}

static bool IsPdfOrNotePage(ExportDialogPage page) {
    return page == ExportDialogPage::Pdf || page == ExportDialogPage::Note;
}

static void SelectExportDialogPage(ExportDialogState* ctx, ExportDialogPage page) {
    int id = kExportDlgIdTopPdf;
    if (page == ExportDialogPage::Note) id = kExportDlgIdTopNote;
    else if (page == ExportDialogPage::Zip) id = kExportDlgIdTopZip;
    else if (page == ExportDialogPage::PdfMerge) id = kExportDlgIdTopMerge;
    CheckRadioButton(ctx->hwnd, kExportDlgIdTopPdf, kExportDlgIdTopMerge, id);
}

enum class ExportZipScope { OpenFiles, Lecture, Session };

static std::vector<std::filesystem::path> ExportZipOpenFiles() {
    std::vector<std::filesystem::path> files;
    if (!CurrentLogicalPdfPath().empty()) files.emplace_back(CurrentLogicalPdfPath());
    if (!g_currentNotePath.empty()) files.emplace_back(g_currentNotePath);
    return files;
}

static bool HasExportZipSource(ExportZipScope scope) {
    switch (scope) {
    case ExportZipScope::Lecture: return !g_currentLecturePath.empty();
    case ExportZipScope::Session: return !g_currentSessionPath.empty();
    case ExportZipScope::OpenFiles: return !ExportZipOpenFiles().empty();
    }
    return false;
}

static bool HasAnyExportZipSource() {
    return HasExportZipSource(ExportZipScope::OpenFiles) || HasExportZipSource(ExportZipScope::Lecture) ||
           HasExportZipSource(ExportZipScope::Session);
}

static ExportZipScope GetExportZipScope(const ExportDialogState* ctx) {
    if (ctx && IsExportDlgChecked(ctx->radioZipLecture)) return ExportZipScope::Lecture;
    if (ctx && IsExportDlgChecked(ctx->radioZipSession)) return ExportZipScope::Session;
    return ExportZipScope::OpenFiles;
}

// The same scopes as the ZIP menu commands, read at the moment of output.
static std::optional<workspace_zip::Selection> BuildExportZipSelection(ExportZipScope scope) {
    workspace_zip::Selection source;
    source.workspace = g_workspaceRoot;
    if (scope == ExportZipScope::Lecture) {
        source.folder = g_currentLecturePath;
    } else if (scope == ExportZipScope::Session) {
        source.folder = g_currentSessionPath;
        source.directSession = IsDirectFilesSessionPath(g_currentSessionPath, g_currentLecturePath);
    } else {
        source.openFiles = ExportZipOpenFiles();
    }
    if (source.folder.empty() && source.openFiles.empty()) return std::nullopt;
    return source;
}

static std::pair<std::wstring, std::wstring> DefaultExportZipTarget(ExportZipScope scope) {
    const auto source = BuildExportZipSelection(scope);
    if (!source) return {g_workspaceRoot, L"export.zip"};
    const std::filesystem::path& anchor = source->folder.empty() ? source->openFiles.front() : source->folder;
    std::wstring name = source->folder.empty() ? localization::Text(L"export.zip.open_files_name")
                                               : source->folder.filename().wstring();
    if (source->directSession) name += L" - " + DirectFilesSessionLabel();
    return {anchor.parent_path().wstring(), name + L".zip"};
}

static std::pair<std::wstring, std::wstring> DefaultPdfMergeTarget() {
    if (s_pdfMergeEntries.empty()) {
        const std::filesystem::path current(CurrentLogicalPdfPath());
        return {current.parent_path().empty() ? g_workspaceRoot : current.parent_path().wstring(), L"merged.pdf"};
    }
    const std::filesystem::path first(s_pdfMergeEntries.front().source->path);
    return {first.parent_path().wstring(), first.stem().wstring() + L"_merged.pdf"};
}

static bool PdfMergeReady() {
    return s_pdfMergeEntries.size() >= 2;
}

static void DrawPdfMergeRow(HWND list, HDC dc, RECT bounds,
                            const PdfMergeRow& row, bool first, bool last, UINT state) {
    const int saved = SaveDC(dc);
    if (!saved) return;
    const auto px = [list](int dip) { return ExportUiPixels(list, dip); };
    const bool selected = (state & ODS_SELECTED) != 0;
    const bool high = ExportHighContrast();
    const COLORREF bg = high ? GetSysColor(COLOR_WINDOW) : g_theme.panelBg;
    const COLORREF fg = high ? GetSysColor(COLOR_WINDOWTEXT) : g_theme.panelText;
    const COLORREF border = high ? fg : g_theme.buttonBorder;
    const COLORREF link = high ? fg : BlendExportDialogColor(border, fg, 0.4);
    const COLORREF paper = !selected ? bg : high ? GetSysColor(COLOR_HIGHLIGHT) : g_theme.selectionBg;
    const COLORREF ink = !selected ? fg : high ? GetSysColor(COLOR_HIGHLIGHTTEXT) : g_theme.selectionText;
    const COLORREF muted = high || selected ? ink : BlendExportDialogColor(ink, paper, 0.28);
    const auto fill = [&](RECT rect, COLORREF color) {
        SetDCBrushColor(dc, color);
        FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
    };
    const auto draw = [&](const std::wstring& text, RECT rect, COLORREF color, UINT align) {
        if (rect.right <= rect.left) return;
        SetTextColor(dc, color);
        DrawTextW(dc, text.c_str(), -1, &rect, DT_NOPREFIX | DT_SINGLELINE | DT_VCENTER | DT_END_ELLIPSIS | align);
    };
    SetBkMode(dc, TRANSPARENT);
    if (auto font = reinterpret_cast<HFONT>(SendMessageW(list, WM_GETFONT, 0, 0)))
        SelectObject(dc, font);
    fill(bounds, bg);
    RECT frame = bounds;
    InflateRect(&frame, 0, -px(3));
    const int numberWidth = px(36);
    const int stroke = px(1);
    const int linkX = frame.left + (numberWidth - stroke) / 2;
    // Each row owns one half of each link, including at a scroll boundary.
    if (!first) fill({linkX, bounds.top, linkX + stroke, frame.top}, link);
    if (!last) fill({linkX, frame.bottom, linkX + stroke, bounds.bottom}, link);
    fill(frame, border);
    RECT inner = frame;
    InflateRect(&inner, -stroke, -stroke);
    fill(inner, paper);
    RECT number = inner;
    number.right = frame.left + numberWidth;
    draw(row.number, number, ink, DT_CENTER);
    fill({number.right, inner.top, number.right + stroke, inner.bottom}, border);

    RECT body = inner;
    body.left = number.right + px(7);
    body.right -= px(7);
    if (!row.pages.empty()) {
        SIZE size{};
        GetTextExtentPoint32W(dc, row.pages.c_str(), static_cast<int>(row.pages.size()), &size);
        RECT pages = body;
        pages.left = body.right - std::min(size.cx, (body.right - body.left) * 2 / 5);
        draw(row.pages, pages, ink, DT_RIGHT);
        body.right = pages.left - px(18);
    }
    draw(row.name, body, row.pages.empty() ? muted : ink, DT_LEFT);
    if (!row.folder.empty()) {
        SIZE size{};
        GetTextExtentPoint32W(dc, row.name.c_str(), static_cast<int>(row.name.size()), &size);
        body.left += size.cx + px(16);
        if (body.right - body.left >= px(60)) draw(row.folder, body, muted, DT_LEFT);
    }
    if ((state & ODS_FOCUS) && !(state & ODS_NOFOCUSRECT)) DrawFocusRect(dc, &inner);
    RestoreDC(dc, saved);
}

static void SetPdfMergeTip(ExportDialogState& ctx, int index) {
    if (!ctx.outputFolderTooltip || ctx.mergeTipIndex == index) return;
    ctx.mergeTipIndex = index;
    SendMessageW(ctx.outputFolderTooltip, TTM_POP, 0, 0);
    TOOLINFOW tool{};
    tool.cbSize = TTTOOLINFOW_V2_SIZE;
    tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
    tool.hwnd = ctx.hwnd;
    tool.uId = reinterpret_cast<UINT_PTR>(ctx.listPdfMerge);
    tool.lpszText = index < 0 ? const_cast<wchar_t*>(L"")
                              : const_cast<wchar_t*>(s_pdfMergeEntries[index].source->path.c_str());
    SendMessageW(ctx.outputFolderTooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
}

static LRESULT CALLBACK PdfMergeListProc(HWND list, UINT msg, WPARAM wp, LPARAM lp,
                                         UINT_PTR subclass, DWORD_PTR data) {
    auto& ctx = *reinterpret_cast<ExportDialogState*>(data);
    if (msg == WM_MOUSEMOVE) {
        const auto hit = SendMessageW(list, LB_ITEMFROMPOINT, 0, lp);
        const int index = LOWORD(hit);
        RECT rect{};
        const int y = static_cast<short>(HIWORD(lp));
        const bool overRow = !HIWORD(hit) && static_cast<size_t>(index) < s_pdfMergeEntries.size() &&
            SendMessageW(list, LB_GETITEMRECT, index, reinterpret_cast<LPARAM>(&rect)) != LB_ERR &&
            y >= rect.top && y < rect.bottom;
        SetPdfMergeTip(ctx, overRow ? index : -1);
    } else if (msg == WM_MOUSEWHEEL || msg == WM_VSCROLL || msg == WM_KEYDOWN || msg == WM_SHOWWINDOW) {
        SetPdfMergeTip(ctx, -1);
    } else if ((msg == WM_SETFOCUS || msg == WM_KILLFOCUS) && ctx.mergeRows.empty()) {
        InvalidateRect(list, nullptr, FALSE);
    } else if (msg == WM_PAINT && ctx.mergeRows.empty()) {
        // The example uses the real row geometry without creating selectable items.
        PAINTSTRUCT paint{};
        HDC dc = BeginPaint(list, &paint);
        RECT client{};
        GetClientRect(list, &client);
        FillRect(dc, &client, ExportHighContrast() || !g_hThemePanelBrush
            ? GetSysColorBrush(COLOR_WINDOW) : g_hThemePanelBrush);
        const int height = static_cast<int>(SendMessageW(list, LB_GETITEMHEIGHT, 0, 0));
        RECT area = client;
        area.top = (area.bottom - 2 * height) / 2;
        area.bottom = area.top + height;
        DrawPdfMergeRow(list, dc, area, {L"1", localization::Text(L"export.pdf_merge.empty_add"), {}, {}},
                        true, false, 0);
        OffsetRect(&area, 0, height);
        DrawPdfMergeRow(list, dc, area, {L"2", localization::Text(L"export.pdf_merge.empty_order"), {}, {}},
                        false, true, 0);
        if (GetFocus() == list) DrawFocusRect(dc, &client);
        EndPaint(list, &paint);
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(list, PdfMergeListProc, subclass);
    }
    return DefSubclassProc(list, msg, wp, lp);
}

static std::wstring PdfMergeRangeLabel(const PdfMergeEntry& entry) {
    auto spec = TrimWhitespace(entry.pageSpec);
    if (spec.empty()) return localization::Text(L"export.pdf_merge.unspecified");
    if (!localization::IsEnglishBuild()) {
        std::replace(spec.begin(), spec.end(), L'-', L'～');
        std::replace(spec.begin(), spec.end(), L'~', L'～');
    }
    return localization::Format(L"export.pdf_merge.pages", {{L"PAGES", spec}});
}

static void EditPdfMergePages(ExportDialogState& ctx) {
    const auto selected = SendMessageW(ctx.listPdfMerge, LB_GETCURSEL, 0, 0);
    if (selected < 0 || static_cast<size_t>(selected) >= ctx.mergeRows.size() ||
        static_cast<size_t>(selected) >= s_pdfMergeEntries.size()) return;
    auto& entry = s_pdfMergeEntries[selected];
    auto spec = ReadDialogText(ctx.editPdfMergePages);
    if (entry.pageSpec == spec) return; // Loading a selection also sends EN_CHANGE.
    entry.pageSpec = std::move(spec);
    ctx.mergeRows[selected].pages = PdfMergeRangeLabel(entry);
    ClearExportDialogInlineError(&ctx);
    InvalidateRect(ctx.listPdfMerge, nullptr, FALSE);
}

static void RefreshPdfMergeList(ExportDialogState* ctx, int selected) {
    if (!ctx || !ctx->listPdfMerge) return;
    ui::ListBoxUpdate update(ctx->listPdfMerge);
    SetPdfMergeTip(*ctx, -1);
    SendMessageW(ctx->listPdfMerge, LB_RESETCONTENT, 0, 0);
    ctx->mergeRows.clear();
    for (const auto& entry : s_pdfMergeEntries) {
        const std::filesystem::path path(entry.source->path);
        const auto pages = std::to_wstring(entry.pageCount);
        ctx->mergeRows.push_back({std::to_wstring(ctx->mergeRows.size() + 1), path.filename().wstring(),
                                  path.parent_path().filename().wstring(), PdfMergeRangeLabel(entry)});
        const auto label = localization::Format(L"export.pdf_merge.entry",
            {{L"NAME", ctx->mergeRows.back().name}, {L"PAGES", pages},
             {L"FOLDER", path.parent_path().wstring()}});
        SendMessageW(ctx->listPdfMerge, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(label.c_str()));
    }
    const int count = static_cast<int>(s_pdfMergeEntries.size());
    SendMessageW(ctx->listPdfMerge, LB_SETCURSEL,
                 selected >= 0 && selected < count ? static_cast<WPARAM>(selected) : static_cast<WPARAM>(-1), 0);
}

static void AddPdfMergeFiles(ExportDialogState* ctx, const std::vector<std::wstring>& paths) {
    if (!ctx) return;
    std::wstring firstFailure;
    int failures = 0;
    for (const auto& value : paths) {
        const std::filesystem::path path(value);
        std::wstring extension = path.extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
        std::wstring error;
        int pageCount = 0;
        std::shared_ptr<const file_output::ReservedPdfSource> source;
        if (extension != L".pdf") {
            error = localization::Text(L"export.pdf_merge.not_pdf");
        } else {
            source = file_output::CaptureReservedPdfFile(path, pageCount, error);
        }
        if (!source) {
            if (failures++ == 0) {
                firstFailure = localization::Format(L"export.pdf_merge.add_failed",
                    {{L"NAME", path.filename().wstring()}, {L"REASON", error}});
            }
            continue;
        }
        s_pdfMergeEntries.push_back({std::move(source), pageCount,
                                     pageCount > 1 ? L"1-" + std::to_wstring(pageCount) : L"1"});
    }
    RefreshPdfMergeList(ctx, static_cast<int>(s_pdfMergeEntries.size()) - 1);
    if (failures > 0) {
        if (failures > 1) {
            firstFailure += L"\n" + localization::Format(L"export.pdf_merge.more_failed",
                                                         {{L"COUNT", std::to_wstring(failures - 1)}});
        }
        RejectExportDialogInput(ctx, firstFailure, ctx->listPdfMerge);
    }
}

static bool BuildPdfMergeResult(ExportDialogState* ctx, ExportDialogResult& result) {
    if (!PdfMergeReady()) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.pdf_merge.need_two"), ctx->btnPdfMergeAdd);
    }
    const bool annotations = IsExportDlgChecked(ctx->checkPdfMergeAnnotations);
    result = {};
    result.kind = ExportDialogKind::PdfAll;
    for (size_t i = 0; i < s_pdfMergeEntries.size(); ++i) {
        const auto& entry = s_pdfMergeEntries[i];
        file_output::PdfExportPart part{};
        part.pages = file_output::ParsePdfMergePages(entry.pageSpec, entry.pageCount, annotations);
        if (part.pages.empty()) {
            SendMessageW(ctx->listPdfMerge, LB_SETCURSEL, i, 0);
            UpdateExportDialogUi(ctx);
            return RejectExportDialogInput(ctx, localization::Format(L"export.pdf_merge.invalid_pages",
                {{L"ROW", std::to_wstring(i + 1)}, {L"COUNT", std::to_wstring(entry.pageCount)}}),
                ctx->editPdfMergePages, true);
        }
        part.source = entry.source;
        result.pdfParts.push_back(std::move(part));
    }
    return true;
}

static std::wstring OutputExtensionForKind(const ExportDialogState* ctx, ExportDialogKind kind) {
    switch (kind) {
    case ExportDialogKind::PdfAll:
    case ExportDialogKind::PdfPages:
        return L".pdf";
    case ExportDialogKind::PdfPng:
        return L".png";
    case ExportDialogKind::NoteText:
        return L".txt";
    case ExportDialogKind::NoteMarkup:
        return IsExportDlgChecked(ctx ? ctx->radioMarkupHtml : nullptr) ? L".html" : L".md";
    }
    return L"";
}

static std::wstring OutputExtensionForResult(const ExportDialogState* ctx, const ExportDialogResult& result) {
    if (result.zip) return L".zip";
    if (result.kind == ExportDialogKind::NoteMarkup) {
        return result.noteMarkupOptions.format == file_output::NoteMarkupExportOptions::Format::Html
                   ? L".html"
                   : L".md";
    }
    return OutputExtensionForKind(ctx, result.kind);
}

static std::filesystem::path OutputSourcePathForKind(ExportDialogKind kind) {
    return IsPdfExportKind(kind) ? std::filesystem::path(CurrentLogicalPdfPath())
                                 : std::filesystem::path(g_currentNotePath);
}

static std::wstring DefaultOutputNameForKind(const ExportDialogState* ctx, ExportDialogKind kind) {
    const std::filesystem::path source = OutputSourcePathForKind(kind);
    std::wstring stem = source.stem().wstring();
    if (stem.empty()) stem = IsPdfExportKind(kind) ? L"document" : L"note";
    switch (kind) {
    case ExportDialogKind::PdfAll: return stem + L"_annotated.pdf";
    case ExportDialogKind::PdfPages: return stem + L"_pages.pdf";
    case ExportDialogKind::PdfPng: return stem + L"_page_1.png";
    case ExportDialogKind::NoteText: return stem + L".txt";
    case ExportDialogKind::NoteMarkup: return stem + OutputExtensionForKind(ctx, kind);
    }
    return stem;
}

static std::wstring DefaultOutputFolderForKind(ExportDialogKind kind) {
    const std::filesystem::path source = OutputSourcePathForKind(kind);
    if (!source.parent_path().empty()) return source.parent_path().wstring();
    return g_workspaceRoot;
}

static void ResetSuggestedOutputTarget(ExportDialogState* ctx, ExportDialogKind kind) {
    if (!ctx || !ctx->editOutputFolder || !ctx->editOutputName) return;
    const std::wstring folder = DefaultOutputFolderForKind(kind);
    const std::wstring name = DefaultOutputNameForKind(ctx, kind);
    SetWindowTextW(ctx->editOutputFolder, folder.c_str());
    SetWindowTextW(ctx->editOutputName, name.c_str());
    ctx->outputTargetInitialized = true;
    ctx->outputTargetKind = kind;
    ctx->outputTargetPage = IsPdfExportKind(kind) ? ExportDialogPage::Pdf : ExportDialogPage::Note;
    ctx->suggestedOutputName = name;
    ctx->suggestedOutputFolder = folder;
}

// ZIP and merge targets follow their scope or first PDF until the user edits a field.
static void SuggestDirectPageOutputTarget(ExportDialogState* ctx, ExportDialogPage page) {
    if (!ctx || !ctx->editOutputFolder || !ctx->editOutputName) return;
    const auto [folder, name] = page == ExportDialogPage::Zip ? DefaultExportZipTarget(GetExportZipScope(ctx))
                                                              : DefaultPdfMergeTarget();
    const bool reset = !ctx->outputTargetInitialized || ctx->outputTargetPage != page;
    if (reset || ReadDialogText(ctx->editOutputFolder) == ctx->suggestedOutputFolder) {
        SetWindowTextW(ctx->editOutputFolder, folder.c_str());
    }
    if (reset || ReadDialogText(ctx->editOutputName) == ctx->suggestedOutputName) {
        SetWindowTextW(ctx->editOutputName, name.c_str());
    }
    ctx->outputTargetInitialized = true;
    ctx->outputTargetPage = page;
    ctx->suggestedOutputFolder = folder;
    ctx->suggestedOutputName = name;
}

static bool BuildExportOutputTarget(ExportDialogState* ctx, ExportDialogResult& result) {
    if (!ctx || !ctx->editOutputFolder || !ctx->editOutputName) return false;
    const std::wstring folderText = TrimWhitespace(ReadDialogText(ctx->editOutputFolder));
    std::wstring name = TrimWhitespace(ReadDialogText(ctx->editOutputName));
    if (folderText.empty()) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.output_folder_required"),
                                       ctx->editOutputFolder, true);
    }
    if (name.empty()) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.output_name_required"),
                                       ctx->editOutputName, true);
    }
    const std::filesystem::path folder(folderText);
    std::error_code ec;
    if (!folder.is_absolute() || !std::filesystem::is_directory(folder, ec) || ec) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.output_folder_invalid"),
                                       ctx->editOutputFolder, true);
    }
    const std::filesystem::path fileName(name);
    if (fileName.has_parent_path() || fileName.has_root_name() || fileName.has_root_directory() ||
        fileName.filename() != fileName || name == L"." || name == L"..") {
        return RejectExportDialogInput(ctx, localization::Text(L"export.output_name_invalid"),
                                       ctx->editOutputName, true);
    }
    const std::wstring expectedExtension = OutputExtensionForResult(ctx, result);
    std::wstring extension = fileName.extension().wstring();
    std::transform(extension.begin(), extension.end(), extension.begin(), ::towlower);
    if (extension.empty()) {
        name += expectedExtension;
        SetWindowTextW(ctx->editOutputName, name.c_str());
    } else if (extension != expectedExtension) {
        return RejectExportDialogInput(ctx,
                                       localization::Format(L"export.output_extension_invalid",
                                                            {{L"EXT", expectedExtension}}),
                                       ctx->editOutputName, true);
    }
    result.outputPath = (folder / name).lexically_normal().wstring();
    if (IsOriginalExportPath(result.outputPath)) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.output_original_forbidden"),
                                       ctx->editOutputName, true);
    }
    return !result.outputPath.empty();
}

static void UpdateExportDialogUi(ExportDialogState* ctx) {
    if (!ctx) return;

    const bool hasZip = HasAnyExportZipSource();
    EnableWindow(ctx->topPdf, ctx->hasPdf);
    EnableWindow(ctx->topNote, ctx->hasNote);
    EnableWindow(ctx->topZip, hasZip);
    auto page = GetExportDialogPage(ctx);
    if ((page == ExportDialogPage::Pdf && !ctx->hasPdf) || (page == ExportDialogPage::Note && !ctx->hasNote) ||
        (page == ExportDialogPage::Zip && !hasZip)) {
        page = ctx->hasPdf ? ExportDialogPage::Pdf : ctx->hasNote ? ExportDialogPage::Note
                                                   : hasZip ? ExportDialogPage::Zip : ExportDialogPage::PdfMerge;
        SelectExportDialogPage(ctx, page);
    }
    const bool pdfOrNote = IsPdfOrNotePage(page);
    const bool zipPage = page == ExportDialogPage::Zip;
    const bool mergePage = page == ExportDialogPage::PdfMerge;

    bool isPdf = page == ExportDialogPage::Pdf;
    ShowWindow(ctx->pdfAll, isPdf ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->pdfPng, isPdf ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->noteText, page == ExportDialogPage::Note ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->noteMarkup, page == ExportDialogPage::Note ? SW_SHOW : SW_HIDE);

    // ZIP scopes follow what is selected now; an unavailable scope falls back.
    const std::pair<HWND, ExportZipScope> zipScopes[] = {
        {ctx->radioZipOpenFiles, ExportZipScope::OpenFiles},
        {ctx->radioZipLecture, ExportZipScope::Lecture},
        {ctx->radioZipSession, ExportZipScope::Session}};
    for (const auto& [radio, scope] : zipScopes) {
        EnableWindow(radio, HasExportZipSource(scope));
        ShowWindow(radio, zipPage ? SW_SHOW : SW_HIDE);
    }
    if (!HasExportZipSource(GetExportZipScope(ctx))) {
        for (const auto& [radio, scope] : zipScopes) {
            if (!HasExportZipSource(scope)) continue;
            CheckRadioButton(ctx->hwnd, kExportDlgIdZipOpenFiles, kExportDlgIdZipSession, GetDlgCtrlID(radio));
            break;
        }
    }
    ShowWindow(ctx->checkZipMergeAnnotations, zipPage ? SW_SHOW : SW_HIDE);

    const int mergeCount = static_cast<int>(s_pdfMergeEntries.size());
    const int mergeSelected = static_cast<int>(SendMessageW(ctx->listPdfMerge, LB_GETCURSEL, 0, 0));
    const bool hasMergeSelection = mergeSelected >= 0 && mergeSelected < mergeCount;
    for (HWND control : {ctx->listPdfMerge, ctx->btnPdfMergeAdd, ctx->btnPdfMergeAddCurrent, ctx->btnPdfMergeUp,
                         ctx->btnPdfMergeDown, ctx->btnPdfMergeRemove, ctx->checkPdfMergeAnnotations,
                         ctx->labelPdfMergePages, ctx->editPdfMergePages, ctx->hintPdfMergePages}) {
        ShowWindow(control, mergePage ? SW_SHOW : SW_HIDE);
    }
    if (mergePage) {
        const auto* entry = hasMergeSelection ? &s_pdfMergeEntries[mergeSelected] : nullptr;
        const auto label = entry ? localization::Format(L"export.pdf_merge.page_label",
            {{L"COUNT", std::to_wstring(entry->pageCount)}}) : localization::Text(L"export.page_spec_label");
        SetWindowTextW(ctx->labelPdfMergePages, label.c_str());
        EnableWindow(ctx->editPdfMergePages, hasMergeSelection);
        const auto spec = entry ? entry->pageSpec : std::wstring();
        if (ReadDialogText(ctx->editPdfMergePages) != spec)
            SetWindowTextW(ctx->editPdfMergePages, spec.c_str());
    }
    EnableWindow(ctx->btnPdfMergeAddCurrent, ctx->hasPdf && !CurrentLogicalPdfPath().empty());
    EnableWindow(ctx->btnPdfMergeUp, hasMergeSelection && mergeSelected > 0);
    EnableWindow(ctx->btnPdfMergeDown, hasMergeSelection && mergeSelected + 1 < mergeCount);
    EnableWindow(ctx->btnPdfMergeRemove, hasMergeSelection);

    if (isPdf) {
        if (!IsExportDlgChecked(ctx->pdfAll) &&
            !IsExportDlgChecked(ctx->pdfPng)) {
            CheckRadioButton(ctx->hwnd, kExportDlgIdPdfAll, kExportDlgIdPdfPng, kExportDlgIdPdfAll);
        }
    } else if (page == ExportDialogPage::Note) {
        if (!IsExportDlgChecked(ctx->noteText) &&
            !IsExportDlgChecked(ctx->noteMarkup)) {
            CheckRadioButton(ctx->hwnd, kExportDlgIdNoteText, kExportDlgIdNoteMarkup, kExportDlgIdNoteText);
        }
    }

    ExportDialogKind kind = GetExportDialogKind(ctx);
    const std::wstring suggestedName = DefaultOutputNameForKind(ctx, kind);
    if (!pdfOrNote) {
        SuggestDirectPageOutputTarget(ctx, page);
    } else if (!ctx->outputTargetInitialized || ctx->outputTargetPage != page || ctx->outputTargetKind != kind) {
        ResetSuggestedOutputTarget(ctx, kind);
    } else if (ReadDialogText(ctx->editOutputName) == ctx->suggestedOutputName &&
               suggestedName != ctx->suggestedOutputName) {
        SetWindowTextW(ctx->editOutputName, suggestedName.c_str());
        ctx->suggestedOutputName = suggestedName;
    }
    bool showPageSpec = pdfOrNote && (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages);
    bool showPageNumber = pdfOrNote && (kind == ExportDialogKind::PdfPng);
    bool showAnnots = pdfOrNote && IsPdfExportKind(kind);
    bool showMath = pdfOrNote && (kind == ExportDialogKind::NoteText || kind == ExportDialogKind::NoteMarkup);
    // The modal dialog owns the hints. Resolve the same source as export
    // once, when note options are first shown, including unsaved edits.
    if (showMath && !ctx->noteApplicability) {
        ctx->noteApplicability = file_output::GetNoteExportApplicability(g_currentNotePath);
    }
    bool showPlaceholder = showMath && IsExportDlgChecked(ctx->radioMathReplace);
    bool showIncludeComments = pdfOrNote && (kind == ExportDialogKind::NoteText ||
                                             kind == ExportDialogKind::NoteMarkup);
    bool showStripMarkup = pdfOrNote && (kind == ExportDialogKind::NoteText);
    bool showFormat = pdfOrNote && (kind == ExportDialogKind::NoteMarkup);
    bool showTitle = pdfOrNote && (kind == ExportDialogKind::NoteMarkup);
    bool showShiftHeadings = showTitle && IsExportDlgChecked(ctx->checkTitleHeading);
    bool showStandardText = pdfOrNote && (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages);
    bool showOutSize = pdfOrNote && (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages || kind == ExportDialogKind::PdfPng);
    bool showPaper = showStandardText;

    ShowWindow(ctx->labelPageSpec, showPageSpec ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editPageSpec, showPageSpec ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelPageNumber, showPageNumber ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editPageNumber, showPageNumber ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelPageExample, (showPageSpec || showPageNumber) ? SW_SHOW : SW_HIDE);

    ShowWindow(ctx->labelAnnot, showAnnots ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioAnnotYes, showAnnots ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioAnnotNo, showAnnots ? SW_SHOW : SW_HIDE);
    bool showPngStyle = pdfOrNote && (kind == ExportDialogKind::PdfPng);
    ShowWindow(ctx->labelPngStyle, showPngStyle ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioPngStylePdf, showPngStyle ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioPngStyleViewer, showPngStyle ? SW_SHOW : SW_HIDE);

    const bool showRotation = showStandardText;
    ShowWindow(ctx->checkKeepPageRotation, showRotation ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelOutSize, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioOutSizeHalf, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioOutSizeOne, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioOutSizeTwo, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioOutSizeCustom, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelOutSizeW, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editOutSizeW, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelOutSizeH, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editOutSizeH, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelOutSizeMm, showOutSize ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelPaper, showPaper ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->comboPaper, showPaper ? SW_SHOW : SW_HIDE);

    ShowWindow(ctx->checkStandardText, showStandardText ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkEmbedEditableData, showStandardText ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkMatchPdfPaneTextLayout, showStandardText ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelTextColor, showStandardText ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->comboTextColor, showStandardText ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editTextColorBackground, showStandardText ? SW_SHOW : SW_HIDE);
    EnableWindow(ctx->editTextColorBackground,
                 SendMessageW(ctx->comboTextColor, CB_GETCURSEL, 0, 0) == 3);

    ShowWindow(ctx->labelMath, showMath ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioMathKeep, showMath ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioMathReplace, showMath ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelMathPlaceholder, showPlaceholder ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->editMathPlaceholder, showPlaceholder ? SW_SHOW : SW_HIDE);

    ShowWindow(ctx->checkIncludeComments, showIncludeComments ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkStripMarkup, showStripMarkup ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->labelMarkupFormat, showFormat ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioMarkupMd, showFormat ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->radioMarkupHtml, showFormat ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkTitleHeading, showTitle ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkShiftHeadings, showShiftHeadings ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->checkNormalizeClroSyntax,
               showFormat && IsExportDlgChecked(ctx->radioMarkupMd) ? SW_SHOW : SW_HIDE);
    ShowWindow(ctx->btnSaveClroNormalizationDefault,
               showFormat && IsExportDlgChecked(ctx->radioMarkupMd) ? SW_SHOW : SW_HIDE);

    SetWindowTextW(ctx->radioMathKeep, localization::Text(
        kind == ExportDialogKind::NoteMarkup ? L"export.math_keep_markup" : L"export.keep").c_str());

    if (showPageSpec) {
        SetWindowTextW(ctx->labelPageExample, localization::Text(L"export.page_spec_example").c_str());
    } else if (showPageNumber) {
        SetWindowTextW(ctx->labelPageExample, localization::Text(L"export.page_number_example").c_str());
    }

    UpdateExportDialogSizeUi(ctx, /*changedId=*/0);
    ShowWindow(ctx->btnQuickActions, pdfOrNote ? SW_SHOW : SW_HIDE);
    const bool canRun = pdfOrNote ? (ctx->hasPdf || ctx->hasNote)
                                  : zipPage ? hasZip : PdfMergeReady();
    EnableWindow(GetDlgItem(ctx->hwnd, IDOK), canRun);
    LayoutExportDialog(*ctx, kind);
    if (IsWindowVisible(ctx->hwnd)) ClampExportPopupToWorkArea(ctx->hwnd, GetWindow(ctx->hwnd, GW_OWNER));

    InvalidateRect(ctx->hwnd, nullptr, TRUE);
    UpdateWindow(ctx->hwnd);
}

static bool BuildExportDialogResult(ExportDialogState* ctx, ExportDialogResult& outResult) {
    if (!ctx) return false;
    ClearExportDialogInlineError(ctx);
    ExportDialogKind kind = GetExportDialogKind(ctx);
    if (IsPdfExportKind(kind) && !ctx->hasPdf) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.pdf_not_open"));
    }
    if (IsNoteExportKind(kind) && !ctx->hasNote) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.note_not_open"));
    }

    ExportDialogResult result{};
    result.kind = kind;
    result.standardTextAnnots = IsExportDlgChecked(ctx->checkStandardText);
    result.embedEditableData = IsExportDlgChecked(ctx->checkEmbedEditableData);
    result.matchPdfPaneTextLayout = IsExportDlgChecked(ctx->checkMatchPdfPaneTextLayout);
    result.textColor = s_lastTextColor;
    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
        const int mode = static_cast<int>(SendMessageW(ctx->comboTextColor, CB_GETCURSEL, 0, 0));
        if (mode < 0 || mode > 3) return RejectExportDialogInput(ctx, localization::Text(L"export.text_color_invalid"));
        result.textColor.mode = static_cast<pdf_annotation_export::TextColorMode>(mode);
        if (mode == 3) {
            const auto hex = TrimWhitespace(ReadDialogText(ctx->editTextColorBackground));
            unsigned rgb = 0;
            bool valid = hex.size() == 7 && hex[0] == L'#';
            for (size_t i = 1; valid && i < hex.size(); ++i) {
                const wchar_t c = hex[i];
                const int digit = c >= L'0' && c <= L'9' ? c - L'0' :
                                  c >= L'a' && c <= L'f' ? c - L'a' + 10 :
                                  c >= L'A' && c <= L'F' ? c - L'A' + 10 : -1;
                if (digit < 0) valid = false;
                else rgb = (rgb << 4) | static_cast<unsigned>(digit);
            }
            if (!valid) return RejectExportDialogInput(ctx, localization::Text(L"export.text_color_invalid"), ctx->editTextColorBackground, true);
            result.textColor.background = RGB((rgb >> 16) & 255, (rgb >> 8) & 255, rgb & 255);
        }
        s_lastTextColor = result.textColor;
    }
    result.pdfScale = 1.0;
    result.pngWidthPx = 0;
    result.pngHeightPx = 0;
    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
        int refPage = ReferencePageIndexForSizePreview(ctx, kind);
        double baseWPt = 0.0, baseHPt = 0.0;
        if (!TryGetPageSizePt(refPage, baseWPt, baseHPt, ExportPageRotation(ctx, refPage))) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_calculation_failed"));
        }
        ExportSizeMode mode = GetExportSizeMode(ctx);
        s_lastExportSizeMode = mode;
        double scale = 1.0;
        if (mode == ExportSizeMode::Half) scale = 0.5;
        else if (mode == ExportSizeMode::Two) scale = 2.0;
        else if (mode == ExportSizeMode::Custom) {
            double inWPt = ReadPositiveDoubleFromEdit(ctx->editOutSizeW).value_or(0.0);
            double inHPt = ReadPositiveDoubleFromEdit(ctx->editOutSizeH).value_or(0.0);
            if (inWPt <= 0.0 && inHPt <= 0.0) {
                return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_pt_required"), ctx->editOutSizeW, true);
            }
            if (s_lastExportCustomAxis == 0) {
                if (inWPt <= 0.0) inWPt = baseWPt * (inHPt / std::max(0.01, baseHPt));
                scale = inWPt / std::max(0.01, baseWPt);
            } else {
                if (inHPt <= 0.0) inHPt = baseHPt * (inWPt / std::max(0.01, baseWPt));
                scale = inHPt / std::max(0.01, baseHPt);
            }
        }
        if (!std::isfinite(scale) || scale < 0.125 || scale > 8.0) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_out_of_range"), ctx->editOutSizeW, true);
        }
        result.pdfScale = scale;
    } else if (kind == ExportDialogKind::PdfPng) {
        constexpr double kBaseDpi = static_cast<double>(file_output::kPdfPngDefaultDpi);
        int refPage = ReferencePageIndexForSizePreview(ctx, kind);
        double wPt = 0.0, hPt = 0.0;
        if (!TryGetPageSizePt(refPage, wPt, hPt)) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_calculation_failed"));
        }
        int baseW = std::max(1, static_cast<int>(std::lround(wPt * kBaseDpi / 72.0)));
        int baseH = std::max(1, static_cast<int>(std::lround(hPt * kBaseDpi / 72.0)));

        ExportSizeMode mode = GetExportSizeMode(ctx);
        s_lastExportSizeMode = mode;
        double scale = 1.0;
        if (mode == ExportSizeMode::Half) scale = 0.5;
        else if (mode == ExportSizeMode::Two) scale = 2.0;

        int outW = baseW;
        int outH = baseH;
        if (mode != ExportSizeMode::Custom) {
            outW = std::max(1, static_cast<int>(std::lround(baseW * scale)));
            outH = std::max(1, static_cast<int>(std::lround(baseH * scale)));
        } else {
            int wPx = ReadPositiveIntFromEdit(ctx->editOutSizeW).value_or(0);
            int hPx = ReadPositiveIntFromEdit(ctx->editOutSizeH).value_or(0);
            if (wPx <= 0 && hPx <= 0) {
                return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_px_required"), ctx->editOutSizeW, true);
            }
            if (s_lastExportCustomAxis == 0) {
                if (wPx <= 0) wPx = std::max(1, static_cast<int>(std::lround(baseW * (static_cast<double>(hPx) / baseH))));
                scale = static_cast<double>(wPx) / baseW;
                outW = wPx;
                outH = std::max(1, static_cast<int>(std::lround(baseH * scale)));
            } else {
                if (hPx <= 0) hPx = std::max(1, static_cast<int>(std::lround(baseH * (static_cast<double>(wPx) / baseW))));
                scale = static_cast<double>(hPx) / baseH;
                outH = hPx;
                outW = std::max(1, static_cast<int>(std::lround(baseW * scale)));
            }
            s_lastExportCustomPngWPx = outW;
            s_lastExportCustomPngHPx = outH;
        }

        if (!std::isfinite(scale) || scale < 0.125 || scale > 8.0) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.output_size_out_of_range"), ctx->editOutSizeW, true);
        }

        uint64_t total = static_cast<uint64_t>(outW) * static_cast<uint64_t>(outH);
        if (outW <= 0 || outH <= 0 ||
            outW > file_output::kPdfPngMaxDimensionPx ||
            outH > file_output::kPdfPngMaxDimensionPx ||
            total == 0 || total > file_output::kPdfPngMaxPixels) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.png_size_too_large"), ctx->editOutSizeW, true);
        }
        result.pngWidthPx = outW;
        result.pngHeightPx = outH;
    }
    if (!g_workspaceRoot.empty()) {
        g_config.exportStandardTextAnnots = result.standardTextAnnots;
        SaveWorkspaceConfig(g_workspaceRoot, g_config);
    }
    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
        std::wstring spec = TrimWhitespace(ReadDialogText(ctx->editPageSpec));
        if (spec.empty()) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.page_spec_empty"), ctx->editPageSpec, true);
        }
        bool defaultAnnot = IsExportDlgChecked(ctx->radioAnnotYes);
        std::wstring err;
        auto pages = file_output::ParsePdfPageSpec(spec, static_cast<int>(g_pdf.pages.size()), defaultAnnot, &err);
        if (pages.empty()) {
            std::wstring msg = err.empty() ? localization::Text(L"export.page_spec_invalid") : err;
            return RejectExportDialogInput(ctx, msg, ctx->editPageSpec, true);
        }
        result.pages = std::move(pages);
    } else if (kind == ExportDialogKind::PdfPng) {
        std::wstring input = ReadDialogText(ctx->editPageNumber);
        int pageNo = 0;
        if (!ParsePositiveInt(input, pageNo)) {
            return RejectExportDialogInput(ctx, localization::Text(L"export.page_number_invalid"), ctx->editPageNumber, true);
        }
        if (g_pdf.doc) {
            int count = 0;
            {
                std::lock_guard<std::recursive_mutex> pdfiumLock(g_pdfiumMutex);
                count = FPDF_GetPageCount(g_pdf.doc);
            }
            if (pageNo > count) {
                return RejectExportDialogInput(ctx, localization::Text(L"export.page_number_out_of_range"), ctx->editPageNumber, true);
            }
        }
        result.pageIndex = pageNo - 1;
        result.includeAnnots = IsExportDlgChecked(ctx->radioAnnotYes);
        result.pngStyle = IsExportDlgChecked(ctx->radioPngStyleViewer)
                               ? file_output::PdfPngStyle::ViewerLike
                               : file_output::PdfPngStyle::PdfLike;
    } else if (kind == ExportDialogKind::NoteText) {
        file_output::TextExportOptions options{};
        if (IsExportDlgChecked(ctx->radioMathReplace)) {
            std::wstring placeholder = TrimWhitespace(ReadDialogText(ctx->editMathPlaceholder));
            if (placeholder.empty()) placeholder = L"[math]";
            options.mathMode = file_output::MathMode::Placeholder;
            options.mathPlaceholder = WideToUTF8(placeholder);
        } else {
            options.mathMode = file_output::MathMode::Raw;
        }
        options.includeCommentLines = IsExportDlgChecked(ctx->checkIncludeComments);
        bool stripMarkup = IsExportDlgChecked(ctx->checkStripMarkup);
        options.markupMode = stripMarkup ? file_output::MarkupMode::Simplified : file_output::MarkupMode::Raw;
        s_lastNoteStripMarkup = stripMarkup;
        s_lastNoteIncludeComments = options.includeCommentLines;
        result.textOptions = options;
    } else if (kind == ExportDialogKind::NoteMarkup) {
        file_output::NoteMarkupExportOptions options{};
        options.format = IsExportDlgChecked(ctx->radioMarkupHtml)
                            ? file_output::NoteMarkupExportOptions::Format::Html
                            : file_output::NoteMarkupExportOptions::Format::Markdown;
        s_lastNoteMarkupFormat = (options.format == file_output::NoteMarkupExportOptions::Format::Html) ? 1 : 0;

        if (IsExportDlgChecked(ctx->radioMathReplace)) {
            std::wstring placeholder = TrimWhitespace(ReadDialogText(ctx->editMathPlaceholder));
            if (placeholder.empty()) placeholder = L"[math]";
            options.mathMode = file_output::NoteMarkupExportOptions::MathMode::Placeholder;
            options.mathPlaceholder = WideToUTF8(placeholder);
            s_lastNoteMarkupMathPlaceholder = true;
            s_lastNoteMarkupMathPlaceholderText = placeholder;
        } else {
            options.mathMode = file_output::NoteMarkupExportOptions::MathMode::Format;
            s_lastNoteMarkupMathPlaceholder = false;
        }
        options.includeCommentLines = IsExportDlgChecked(ctx->checkIncludeComments);
        options.includeTitleHeading = IsExportDlgChecked(ctx->checkTitleHeading);
        options.shiftHeadingLevels = IsExportDlgChecked(ctx->checkShiftHeadings);
        options.normalizeClroSyntax = IsExportDlgChecked(ctx->checkNormalizeClroSyntax);
        s_lastNormalizeClroSyntax = options.normalizeClroSyntax;
        s_lastNoteIncludeComments = options.includeCommentLines;
        s_lastNoteTitleHeading = options.includeTitleHeading;
        s_lastNoteShiftHeadings = options.shiftHeadingLevels;
        result.noteMarkupOptions = options;
    }
    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
        for (auto& page : result.pages) page.rotation = ExportPageRotation(ctx, page.pageIndex);
    }
    outResult = std::move(result);
    return true;
}

static bool SaveQuickPdfSettings(ExportDialogState* ctx) {
    ExportDialogResult result{};
    if (!BuildExportDialogResult(ctx, result)) return false;
    if (result.kind != ExportDialogKind::PdfAll) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.quick_pdf_requires"));
    }
    g_config.quickPdfKeepPageRotation = IsExportDlgChecked(ctx->checkKeepPageRotation);
    g_config.quickPdfEmbedEditableData = result.embedEditableData;
    g_config.quickPdfScalePercent = std::clamp(static_cast<int>(std::lround(result.pdfScale * 100.0)), 13, 800);
    g_config.quickPdfStandardTextAnnots = result.standardTextAnnots;
    g_config.quickPdfMatchPdfPaneTextLayout = result.matchPdfPaneTextLayout;
    g_config.quickPdfTextColorMode = static_cast<int>(result.textColor.mode);
    g_config.quickPdfTextColorBackground = result.textColor.background;
    if (!g_workspaceRoot.empty()) SaveWorkspaceConfig(g_workspaceRoot, g_config);
    if (IsConfigSavingHeld()) {
        ShowConfigSavingHeldNotice(ctx->hwnd);
    } else {
        ShowSoftNotice(ctx->hwnd, localization::Text(L"export.quick_settings_saved"), SoftNoticeKind::Info);
    }
    return true;
}

static bool SaveQuickNoteSettings(ExportDialogState* ctx) {
    ExportDialogResult result{};
    if (!BuildExportDialogResult(ctx, result)) return false;
    if (result.kind != ExportDialogKind::NoteText) {
        return RejectExportDialogInput(ctx, localization::Text(L"export.quick_note_requires"));
    }
    g_config.quickNoteStripMarkup = result.textOptions.markupMode == file_output::MarkupMode::Simplified;
    g_config.quickNoteIncludeComments = result.textOptions.includeCommentLines;
    g_config.quickNoteMathPlaceholder = result.textOptions.mathMode == file_output::MathMode::Placeholder;
    if (g_config.quickNoteMathPlaceholder) {
        std::wstring placeholder = TrimWhitespace(UTF8ToWide(result.textOptions.mathPlaceholder));
        if (placeholder.empty()) placeholder = L"[math]";
        if (placeholder.size() > 512) placeholder.resize(512);
        g_config.quickNoteMathPlaceholderText = std::move(placeholder);
    }
    if (!g_workspaceRoot.empty()) SaveWorkspaceConfig(g_workspaceRoot, g_config);
    if (IsConfigSavingHeld()) {
        ShowConfigSavingHeldNotice(ctx->hwnd);
    } else {
        ShowSoftNotice(ctx->hwnd, localization::Text(L"export.quick_settings_saved"), SoftNoticeKind::Info);
    }
    return true;
}

static bool SameOutputPath(const std::wstring& lhs, const std::wstring& rhs) {
    if (lhs.empty() || rhs.empty()) return false;
    const std::filesystem::path lhsPath(lhs), rhsPath(rhs);
    std::error_code identityError;
    if (std::filesystem::equivalent(lhsPath, rhsPath, identityError) && !identityError) return true;
    // New outputs do not have a file identity yet. Compare their existing
    // parent directories as well, so junction aliases cannot duplicate them.
    if (CompareStringOrdinal(lhsPath.filename().c_str(), -1, rhsPath.filename().c_str(), -1, TRUE) == CSTR_EQUAL) {
        identityError.clear();
        if (std::filesystem::equivalent(lhsPath.parent_path(), rhsPath.parent_path(), identityError) && !identityError) {
            return true;
        }
    }
    std::error_code lhsError, rhsError;
    const auto canonicalLhs = std::filesystem::weakly_canonical(lhs, lhsError);
    const auto canonicalRhs = std::filesystem::weakly_canonical(rhs, rhsError);
    const std::wstring normalizedLhs = lhsError ? std::filesystem::path(lhs).lexically_normal().wstring()
                                               : canonicalLhs.wstring();
    const std::wstring normalizedRhs = rhsError ? std::filesystem::path(rhs).lexically_normal().wstring()
                                               : canonicalRhs.wstring();
    return CompareStringOrdinal(normalizedLhs.c_str(), -1, normalizedRhs.c_str(), -1, TRUE) == CSTR_EQUAL;
}

static void DestroyExportDialog(HWND window, ExportDialogState* ctx) {
    if (ctx && ctx->modalOwner) ctx->modalOwner->Restore();
    DestroyWindow(window);
}

static void LayoutExportDialog(const ExportDialogState& ctx, ExportDialogKind kind) {
    const HWND window = ctx.hwnd;
    const auto px = [window](int dip) { return ExportUiPixels(window, dip); };
    const int margin = px(18), gap = px(8), columnGap = px(28);
    const HWND run = GetDlgItem(window, IDOK), close = GetDlgItem(window, IDCANCEL);
    const auto browse = ExportButtonSize(ctx.btnBrowseOutputFolder);
    const auto primary = ExportButtonSize(run);
    const auto closeSize = ExportButtonSize(close);
    MONITORINFO monitor{sizeof(monitor)};
    int preferred = px(700);
    if (GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor)) {
        preferred = std::min(preferred, static_cast<int>(monitor.rcWork.right - monitor.rcWork.left) -
                                       2 * margin - px(20));
    }
    const int width = std::max(px(540), preferred);
    const int edge = margin + width, half = (width - columnGap) / 2;
    const int right = edge - half;
    const int line = static_cast<int>(ExportTextSize(run, L"Ag").cy);
    const int row = std::max(px(24), line + px(7));
    const int title = std::max(px(24), line + px(8));
    const int sectionSpace = px(14);
    const auto move = [](HWND control, int x, int y, int w, int h) {
        MoveWindow(control, x, y, std::max(1, w), std::max(1, h), FALSE);
    };
    const auto labeled = [&](HWND label, HWND control, int x, int y, int available, int controlHeight) {
        const int offset = static_cast<int>(ExportTextSize(label, ReadDialogText(label)).cx) + gap;
        move(label, x, y + (row - line) / 2, offset - gap, line + px(2));
        move(control, x + offset, y, available - offset, controlHeight);
    };
    const auto radios = [&](std::initializer_list<HWND> controls, int x, int y, int available) {
        int offset = 0;
        for (HWND control : controls) {
            const auto textWidth = static_cast<int>(ExportTextSize(control, ReadDialogText(control)).cx);
            const int w = std::min(available, textWidth + px(24));
            if (offset && offset + w > available) {
                offset = 0;
                y += row;
            }
            move(control, x + offset, y, w, row);
            offset += w + gap;
        }
        return y + row;
    };
    const auto check = [&](HWND control, int x, int y, int available) {
        const auto textWidth = static_cast<int>(ExportTextSize(control, ReadDialogText(control)).cx);
        const int height = textWidth + px(24) > available ? std::max(row, 2 * line + px(6)) : row;
        move(control, x, y, available, height);
        return y + height;
    };
    const auto shown = [](HWND control) {
        return (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0;
    };
    const ExportDialogPage page = GetExportDialogPage(&ctx);
    const bool pdf = page == ExportDialogPage::Pdf;
    const bool png = kind == ExportDialogKind::PdfPng;
    const bool markup = kind == ExportDialogKind::NoteMarkup;

    int y = margin;
    move(ctx.headingContent, margin, y, width, title);
    y += title;
    const std::initializer_list<HWND> types = {ctx.topPdf, ctx.topNote, ctx.topZip, ctx.topMerge};
    int typeWidth = px(80), typeHeight = row;
    for (HWND type : types) {
        typeWidth = std::max(typeWidth, static_cast<int>(ExportButtonSize(type).cx));
        typeHeight = std::max(typeHeight, static_cast<int>(ExportButtonSize(type).cy));
    }
    int typeX = margin;
    for (HWND type : types) {
        move(type, typeX, y, typeWidth, typeHeight);
        typeX += typeWidth + gap / 2;
    }
    y += typeHeight + gap / 2;
    if (pdf) y = radios({ctx.pdfAll, ctx.pdfPng}, margin, y, width);
    else if (page == ExportDialogPage::Note) y = radios({ctx.noteText, ctx.noteMarkup}, margin, y, width);
    y += sectionSpace;

    const wchar_t* optionsHeading = L"export.heading_note_content";
    const wchar_t* appearanceHeading = L"export.heading_note_format";
    if (pdf) {
        optionsHeading = L"export.heading_page_size";
        appearanceHeading = L"export.heading_annotations";
    } else if (page == ExportDialogPage::Zip) {
        optionsHeading = L"export.zip.scope_heading";
        appearanceHeading = L"export.heading_annotations";
    } else if (page == ExportDialogPage::PdfMerge) {
        optionsHeading = L"export.pdf_merge.list_heading";
        appearanceHeading = nullptr;
    }
    SetWindowTextW(ctx.headingOptions, localization::Text(optionsHeading).c_str());
    SetWindowTextW(ctx.headingAppearance, appearanceHeading ? localization::Text(appearanceHeading).c_str() : L"");
    move(ctx.headingOptions, margin, y, appearanceHeading ? half : width, title);
    move(ctx.headingAppearance, right, y, appearanceHeading ? half : 1, title);
    y += title;
    int leftY = y, rightY = y;
    if (page == ExportDialogPage::Zip) {
        for (HWND scope : {ctx.radioZipOpenFiles, ctx.radioZipLecture, ctx.radioZipSession}) {
            move(scope, margin, leftY, half, row);
            leftY += row;
        }
        rightY = check(ctx.checkZipMergeAnnotations, right, rightY, half);
    } else if (page == ExportDialogPage::PdfMerge) {
        const int item = std::max(px(28), line + px(12));
        if (SendMessageW(ctx.listPdfMerge, LB_GETITEMHEIGHT, 0, 0) != item)
            SendMessageW(ctx.listPdfMerge, LB_SETITEMHEIGHT, 0, item);
        const int listHeight = 5 * item;
        move(ctx.listPdfMerge, margin, leftY, width, listHeight);
        leftY += listHeight + gap / 2;
        leftY += PlaceExportButtonRow({ctx.btnPdfMergeAdd, ctx.btnPdfMergeAddCurrent, ctx.btnPdfMergeUp,
                                       ctx.btnPdfMergeDown, ctx.btnPdfMergeRemove}, margin, leftY, gap);
        leftY += gap;
        const int annotationWidth = ExportTextSize(ctx.checkPdfMergeAnnotations,
                                                   ReadDialogText(ctx.checkPdfMergeAnnotations)).cx + px(28);
        const int hintWidth = ExportTextSize(ctx.hintPdfMergePages, ReadDialogText(ctx.hintPdfMergePages)).cx;
        const int hintX = edge - annotationWidth - hintWidth - 2 * gap;
        labeled(ctx.labelPdfMergePages, ctx.editPdfMergePages, margin, leftY, hintX - margin - gap, row);
        move(ctx.hintPdfMergePages, hintX, leftY + (row - line) / 2, hintWidth, line + px(2));
        leftY = check(ctx.checkPdfMergeAnnotations, edge - annotationWidth, leftY, annotationWidth);
        rightY = leftY;
    } else if (pdf) {
        labeled(png ? ctx.labelPageNumber : ctx.labelPageSpec,
                png ? ctx.editPageNumber : ctx.editPageSpec, margin, leftY,
                png ? std::min(half, px(182)) : half, row);
        leftY += row + px(3);
        const int hintHeight = static_cast<int>(ExportTextSize(
            ctx.labelPageExample, ReadDialogText(ctx.labelPageExample)).cx) > half ? 2 * line + px(3) : line + px(3);
        move(ctx.labelPageExample, margin, leftY, half, hintHeight);
        leftY += hintHeight + gap;
        move(ctx.labelOutSize, margin, leftY, half, line + px(3));
        leftY += line + px(3);
        leftY = radios({ctx.radioOutSizeHalf, ctx.radioOutSizeOne,
                        ctx.radioOutSizeTwo, ctx.radioOutSizeCustom}, margin, leftY, half);
        const int sizeField = (half - gap) / 2;
        labeled(ctx.labelOutSizeW, ctx.editOutSizeW, margin, leftY, sizeField, row);
        labeled(ctx.labelOutSizeH, ctx.editOutSizeH, margin + sizeField + gap, leftY,
                half - sizeField - gap, row);
        leftY += row + px(4);
        move(ctx.labelOutSizeMm, margin, leftY, half, line + px(3));
        leftY += line + px(3) + gap / 2;
        if (!png) {
            labeled(ctx.labelPaper, ctx.comboPaper, margin, leftY, half, px(200));
            leftY += row;
        }

        move(ctx.labelAnnot, right, rightY, half, line + px(3));
        rightY += line + px(3);
        rightY = radios({ctx.radioAnnotYes, ctx.radioAnnotNo}, right, rightY, half);
        if (png) {
            rightY += gap;
            move(ctx.labelPngStyle, right, rightY, half, line + px(3));
            rightY += line + px(3);
            rightY = radios({ctx.radioPngStylePdf, ctx.radioPngStyleViewer}, right, rightY, half);
        } else {
            for (HWND control : {ctx.checkEmbedEditableData, ctx.checkKeepPageRotation,
                                 ctx.checkStandardText, ctx.checkMatchPdfPaneTextLayout})
                rightY = check(control, right, rightY, half);
            rightY += gap / 2;
            move(ctx.labelTextColor, right, rightY, half, line + px(3));
            rightY += line + px(4);
            const int swatchWidth = px(76);
            move(ctx.comboTextColor, right, rightY, half - swatchWidth - gap, px(180));
            move(ctx.editTextColorBackground, edge - swatchWidth, rightY, swatchWidth, row);
            rightY += row;
        }
    } else {
        move(ctx.labelMath, margin, leftY, half, line + px(3));
        leftY += line + px(3);
        leftY = radios({ctx.radioMathKeep, ctx.radioMathReplace}, margin, leftY, half);
        if (shown(ctx.editMathPlaceholder)) {
            labeled(ctx.labelMathPlaceholder, ctx.editMathPlaceholder, margin, leftY, half, row);
            leftY += row;
        }
        leftY = check(ctx.checkIncludeComments, margin, leftY, half);
        if (markup) {
            move(ctx.labelMarkupFormat, right, rightY, half, line + px(3));
            rightY += line + px(3);
            rightY = radios({ctx.radioMarkupMd, ctx.radioMarkupHtml}, right, rightY, half);
            for (HWND control : {ctx.checkTitleHeading, ctx.checkShiftHeadings, ctx.checkNormalizeClroSyntax}) {
                if (shown(control)) rightY = check(control, right, rightY, half);
            }
            if (shown(ctx.btnSaveClroNormalizationDefault)) {
                rightY += gap / 2;
                const auto size = ExportButtonSize(ctx.btnSaveClroNormalizationDefault);
                move(ctx.btnSaveClroNormalizationDefault, right, rightY, std::min(half, static_cast<int>(size.cx)), size.cy);
                rightY += size.cy;
            }
        } else {
            rightY = check(ctx.checkStripMarkup, right, rightY, half);
        }
    }

    y = std::max(leftY, rightY) + sectionSpace;
    move(ctx.headingDestination, margin, y, width, title);
    y += title;
    const int fieldX = margin + std::max(px(115), static_cast<int>(std::max(
        ExportTextSize(ctx.labelOutputFolder, ReadDialogText(ctx.labelOutputFolder)).cx,
        ExportTextSize(ctx.labelOutputName, ReadDialogText(ctx.labelOutputName)).cx)) + gap);
    const int fieldHeight = std::max(row, static_cast<int>(browse.cy));
    move(ctx.labelOutputFolder, margin, y + (fieldHeight - line) / 2, fieldX - margin - gap, line + px(2));
    move(ctx.editOutputFolder, fieldX, y, edge - browse.cx - gap - fieldX, fieldHeight);
    move(ctx.btnBrowseOutputFolder, edge - browse.cx, y, browse.cx, fieldHeight);
    y += fieldHeight + px(4);
    move(ctx.labelOutputName, margin, y + (fieldHeight - line) / 2, fieldX - margin - gap, line + px(2));
    move(ctx.editOutputName, fieldX, y, edge - fieldX, fieldHeight);
    y += fieldHeight + px(3);
    const int errorHeight = 2 * line + px(2);
    move(ctx.labelInlineError, fieldX, y, edge - fieldX, errorHeight);
    y += errorHeight + px(3);

    const auto quick = ExportButtonSize(ctx.btnQuickActions);
    const int actionHeight = std::max({static_cast<int>(quick.cy), static_cast<int>(primary.cy),
                                       static_cast<int>(closeSize.cy), px(32)});
    const int primaryWidth = std::max(px(116), static_cast<int>(primary.cx));
    move(ctx.btnQuickActions, margin, y, quick.cx, actionHeight);
    move(run, edge - closeSize.cx - gap - primaryWidth, y, primaryWidth, actionHeight);
    move(close, edge - closeSize.cx, y, closeSize.cx, actionHeight);
    ResizeExportClient(window, width + 2 * margin, y + actionHeight + margin);
}

static void ShowQuickExportMenu(const ExportDialogState& ctx) {
    const HWND button = ctx.btnQuickActions;
    if (!IsWindowEnabled(button)) return;
    RECT anchor{};
    if (!GetWindowRect(button, &anchor)) return;
    HMENU menu = CreatePopupMenu();
    if (!menu) return;
    auto add = [menu](int command, const wchar_t* textId) {
        AppendMenuW(menu, MF_STRING, command, localization::Text(textId).c_str());
    };
    const auto kind = GetExportDialogKind(&ctx);
    if (kind == ExportDialogKind::PdfAll && ctx.hasPdf) add(kExportDlgIdSaveQuickPdf, L"export.save_quick_pdf");
    if (kind == ExportDialogKind::NoteText && ctx.hasNote) add(kExportDlgIdSaveQuickNote, L"export.save_quick_note");
    add(kExportDlgIdShowQuickSettings, L"export.show_quick_settings");
    TPMPARAMS placement{sizeof(TPMPARAMS), anchor};
    const int command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN | TPM_TOPALIGN,
                                         anchor.left, anchor.bottom, ctx.hwnd, &placement);
    DestroyMenu(menu);
    if (command) SendMessageW(ctx.hwnd, WM_COMMAND, MAKEWPARAM(command, 0), 0);
}

static LRESULT CALLBACK ExportDialogProc(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    ExportDialogState* ctx = reinterpret_cast<ExportDialogState*>(GetWindowLongPtrW(hWnd, GWLP_USERDATA));
    switch (msg) {
    case WM_CREATE: {
        auto cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
        ctx = reinterpret_cast<ExportDialogState*>(cs->lpCreateParams);
        SetWindowLongPtrW(hWnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(ctx));
        ctx->hwnd = hWnd;

        ctx->topPdf = CreateWindowExW(0, L"BUTTON", L"PDF",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                                      0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdTopPdf),
                                      cs->hInstance, nullptr);
        ctx->topNote = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.note").c_str(),
                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                                       0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdTopNote),
                                       cs->hInstance, nullptr);
        ctx->topZip = CreateWindowExW(0, L"BUTTON", L"ZIP",
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                                      0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdTopZip),
                                      cs->hInstance, nullptr);
        ctx->topMerge = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.pdf_merge").c_str(),
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON | BS_PUSHLIKE,
                                        0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdTopMerge),
                                        cs->hInstance, nullptr);
        const auto child = [&](const wchar_t* className, const std::wstring& text, DWORD style, int id,
                               DWORD exStyle = 0) {
            return CreateWindowExW(exStyle, className, text.c_str(), WS_CHILD | style, 0, 0, 0, 0, hWnd,
                                   reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), cs->hInstance, nullptr);
        };
        ctx->radioZipOpenFiles = child(L"BUTTON", localization::Text(L"export.zip.open_files_name"),
                                       WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON, kExportDlgIdZipOpenFiles);
        ctx->radioZipLecture = child(L"BUTTON", localization::Text(L"export.zip.scope_lecture"),
                                     WS_TABSTOP | BS_AUTORADIOBUTTON, kExportDlgIdZipLecture);
        ctx->radioZipSession = child(L"BUTTON", localization::Text(L"export.zip.scope_session"),
                                     WS_TABSTOP | BS_AUTORADIOBUTTON, kExportDlgIdZipSession);
        ctx->checkZipMergeAnnotations = child(L"BUTTON", localization::Text(L"export.zip.merge_check"),
                                              WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                              kExportDlgIdZipMergeAnnotations);
        ctx->listPdfMerge = child(L"LISTBOX", L"", WS_TABSTOP | WS_GROUP | LBS_NOTIFY | LBS_NOINTEGRALHEIGHT |
                                  WS_VSCROLL | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS, kExportDlgIdPdfMergeList);
        ctx->labelPdfMergePages = child(L"STATIC", L"", SS_NOPREFIX, -1);
        ctx->editPdfMergePages = child(L"EDIT", L"", WS_TABSTOP | ES_AUTOHSCROLL,
                                       kExportDlgIdPdfMergePages, WS_EX_CLIENTEDGE);
        ctx->hintPdfMergePages = child(L"STATIC", localization::Text(L"export.pdf_merge.page_hint"), SS_NOPREFIX, -1);
        ctx->btnPdfMergeAdd = child(L"BUTTON", localization::Text(L"export.pdf_merge.add"),
                                    WS_TABSTOP | WS_GROUP, kExportDlgIdPdfMergeAdd);
        ctx->btnPdfMergeAddCurrent = child(L"BUTTON", localization::Text(L"export.pdf_merge.add_current"),
                                           WS_TABSTOP, kExportDlgIdPdfMergeAddCurrent);
        ctx->btnPdfMergeUp = child(L"BUTTON", localization::Text(L"export.move_up"), WS_TABSTOP,
                                   kExportDlgIdPdfMergeUp);
        ctx->btnPdfMergeDown = child(L"BUTTON", localization::Text(L"export.move_down"), WS_TABSTOP,
                                     kExportDlgIdPdfMergeDown);
        ctx->btnPdfMergeRemove = child(L"BUTTON", localization::Text(L"export.remove_selected"), WS_TABSTOP,
                                       kExportDlgIdPdfMergeRemove);
        ctx->checkPdfMergeAnnotations = child(L"BUTTON", localization::Text(L"export.pdf_merge.include_annotations"),
                                              WS_TABSTOP | WS_GROUP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                              kExportDlgIdPdfMergeAnnotations);
        SendMessageW(ctx->checkPdfMergeAnnotations, BM_SETCHECK,
                     s_pdfMergeIncludeAnnotations ? BST_CHECKED : BST_UNCHECKED, 0);
        SendMessageW(ctx->checkZipMergeAnnotations, BM_SETCHECK, BST_UNCHECKED, 0);
        CheckRadioButton(hWnd, kExportDlgIdZipOpenFiles, kExportDlgIdZipSession, kExportDlgIdZipOpenFiles);

        ctx->pdfAll = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.annotated_pdf").c_str(),
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                      0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPdfAll),
                                      cs->hInstance, nullptr);
        ctx->pdfPng = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.single_page_png").c_str(),
                                      WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                      0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPdfPng),
                                      cs->hInstance, nullptr);

        ctx->noteText = CreateWindowExW(0, L"BUTTON", L"txt",
                                        WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                        0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdNoteText),
                                        cs->hInstance, nullptr);
        ctx->noteMarkup = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.markup").c_str(),
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                          0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdNoteMarkup),
                                          cs->hInstance, nullptr);

        ctx->labelPageSpec = CreateWindowExW(0, L"STATIC", localization::Text(L"export.page_spec_label").c_str(),
                                             WS_CHILD | WS_VISIBLE,
                                             0, 0, 0, 0, hWnd, nullptr,
                                             cs->hInstance, nullptr);
        ctx->editPageSpec = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                            0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPageSpec),
                                            cs->hInstance, nullptr);

        ctx->labelPageNumber = CreateWindowExW(0, L"STATIC", localization::Text(L"export.page_number_label").c_str(),
                                               WS_CHILD | WS_VISIBLE,
                                               0, 0, 0, 0, hWnd, nullptr,
                                               cs->hInstance, nullptr);
        ctx->editPageNumber = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"1",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_NUMBER,
                                              0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPageNumber),
                                              cs->hInstance, nullptr);

        ctx->labelPageExample = CreateWindowExW(0, L"STATIC", L"",
                                                WS_CHILD | WS_VISIBLE,
                                                0, 0, 0, 0, hWnd, nullptr,
                                                cs->hInstance, nullptr);

        ctx->labelOutSize = CreateWindowExW(0, L"STATIC", localization::Text(L"export.output_size_label").c_str(),
                                            WS_CHILD | WS_VISIBLE,
                                            0, 0, 0, 0, hWnd, nullptr,
                                            cs->hInstance, nullptr);
        ctx->radioOutSizeHalf = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.half").c_str(),
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                                0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeHalf),
                                                cs->hInstance, nullptr);
        ctx->radioOutSizeOne = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.original_recommended").c_str(),
                                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                               0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeOne),
                                               cs->hInstance, nullptr);
        ctx->radioOutSizeTwo = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.double").c_str(),
                                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                               0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeTwo),
                                               cs->hInstance, nullptr);
        ctx->radioOutSizeCustom = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.custom").c_str(),
                                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                                  0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeCustom),
                                                  cs->hInstance, nullptr);

        ctx->labelOutSizeW = CreateWindowExW(0, L"STATIC", localization::Text(L"export.width_label").c_str(),
                                             WS_CHILD | WS_VISIBLE,
                                             0, 0, 0, 0, hWnd, nullptr,
                                             cs->hInstance, nullptr);
        ctx->editOutSizeW = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                            0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeW),
                                            cs->hInstance, nullptr);
        ctx->labelOutSizeH = CreateWindowExW(0, L"STATIC", localization::Text(L"export.height_label").c_str(),
                                             WS_CHILD | WS_VISIBLE,
                                             0, 0, 0, 0, hWnd, nullptr,
                                             cs->hInstance, nullptr);
        ctx->editOutSizeH = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                            0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdOutSizeH),
                                            cs->hInstance, nullptr);

        ctx->labelOutSizeMm = CreateWindowExW(0, L"STATIC", L"",
                                              WS_CHILD | WS_VISIBLE,
                                              0, 0, 0, 0, hWnd, nullptr,
                                              cs->hInstance, nullptr);

        ctx->labelPaper = CreateWindowExW(0, L"STATIC", localization::Text(L"export.paper_label").c_str(),
                                          WS_CHILD | WS_VISIBLE,
                                          0, 0, 0, 0, hWnd, nullptr,
                                          cs->hInstance, nullptr);
        ctx->comboPaper = CreateWindowExW(0, L"COMBOBOX", L"",
                                          WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                                          0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPaperCombo),
                                          cs->hInstance, nullptr);

        ctx->labelAnnot = CreateWindowExW(0, L"STATIC", localization::Text(L"export.annotation_label").c_str(),
                                          WS_CHILD | WS_VISIBLE,
                                          0, 0, 0, 0, hWnd, nullptr,
                                          cs->hInstance, nullptr);
        ctx->radioAnnotYes = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.include").c_str(),
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                             0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdAnnotYes),
                                             cs->hInstance, nullptr);
        ctx->radioAnnotNo = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.exclude").c_str(),
                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                            0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdAnnotNo),
                                            cs->hInstance, nullptr);

        ctx->checkEmbedEditableData = CreateWindowExW(0, L"BUTTON",
            localization::Text(L"export.embed_editable_annotation_data").c_str(),
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE, 0, 0, 0, 0,
            hWnd, reinterpret_cast<HMENU>(kExportDlgIdEmbedEditableData), cs->hInstance, nullptr);
        SendMessageW(ctx->checkEmbedEditableData, BM_SETCHECK, BST_CHECKED, 0);

        ctx->labelPngStyle = CreateWindowExW(0, L"STATIC", localization::Text(L"export.image_style_label").c_str(),
                                             WS_CHILD | WS_VISIBLE,
                                             0, 0, 0, 0, hWnd, nullptr,
                                             cs->hInstance, nullptr);
        ctx->radioPngStylePdf = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.image_style_pdf").c_str(),
                                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                                 0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPngStylePdf),
                                                 cs->hInstance, nullptr);
        ctx->radioPngStyleViewer = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.image_style_viewer").c_str(),
                                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                                    0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdPngStyleViewer),
                                                    cs->hInstance, nullptr);

        ctx->checkKeepPageRotation = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.rotation.preserve").c_str(),
            WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE, 0, 0, 0, 0,
            hWnd, reinterpret_cast<HMENU>(kExportDlgIdKeepPageRotation), cs->hInstance, nullptr);
        SendMessageW(ctx->checkKeepPageRotation, BM_SETCHECK, BST_CHECKED, 0);

        ctx->checkStandardText = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.standard_text_annotation").c_str(),
                                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                 0, 0, 0, 0, hWnd,
                                                 reinterpret_cast<HMENU>(kExportDlgIdStandardText),
                                                 cs->hInstance, nullptr);
        ctx->checkMatchPdfPaneTextLayout = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.match_pdf_text_layout").c_str(),
                                                            WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                            0, 0, 0, 0, hWnd,
                                                            reinterpret_cast<HMENU>(kExportDlgIdMatchPdfPaneTextLayout),
                                                            cs->hInstance, nullptr);

        ctx->labelTextColor = CreateWindowExW(0, L"STATIC", localization::Text(L"export.text_color_label").c_str(),
            WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hWnd, nullptr, cs->hInstance, nullptr);
        ctx->comboTextColor = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
            0, 0, 0, 0, hWnd,
            reinterpret_cast<HMENU>(kExportDlgIdTextColor), cs->hInstance, nullptr);
        for (const auto* id : {L"export.text_color_marker", L"export.text_color_transparent",
                              L"export.text_color_auto", L"export.text_color_specified"}) {
            SendMessageW(ctx->comboTextColor, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(localization::Text(id).c_str()));
        }
        SendMessageW(ctx->comboTextColor, CB_SETCURSEL, static_cast<int>(s_lastTextColor.mode), 0);
        wchar_t backgroundHex[8]{};
        swprintf_s(backgroundHex, L"#%02X%02X%02X", GetRValue(s_lastTextColor.background),
                   GetGValue(s_lastTextColor.background), GetBValue(s_lastTextColor.background));
        ctx->editTextColorBackground = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", backgroundHex,
            WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, 0, 0, hWnd,
            reinterpret_cast<HMENU>(kExportDlgIdTextColorBackground), cs->hInstance, nullptr);
        SendMessageW(ctx->editTextColorBackground, EM_SETLIMITTEXT, 7, 0);

        ctx->labelMath = CreateWindowExW(0, L"STATIC", localization::Text(L"export.math_label").c_str(),
                                         WS_CHILD | WS_VISIBLE,
                                         0, 0, 0, 0, hWnd, nullptr,
                                         cs->hInstance, nullptr);
        ctx->radioMathKeep = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.keep").c_str(),
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                             0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdMathKeep),
                                             cs->hInstance, nullptr);
        ctx->radioMathReplace = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.replace").c_str(),
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                                0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdMathReplace),
                                                cs->hInstance, nullptr);
        ctx->labelMathPlaceholder = CreateWindowExW(0, L"STATIC", localization::Text(L"export.replacement_label").c_str(),
                                                    WS_CHILD | WS_VISIBLE,
                                                    0, 0, 0, 0, hWnd, nullptr,
                                                    cs->hInstance, nullptr);
        ctx->editMathPlaceholder = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"[math]",
                                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                                   0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(kExportDlgIdMathPlaceholder),
                                                   cs->hInstance, nullptr);

        ctx->checkIncludeComments = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.include_comments").c_str(),
                                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                    0, 0, 0, 0, hWnd,
                                                    reinterpret_cast<HMENU>(kExportDlgIdIncludeComments),
                                                    cs->hInstance, nullptr);

        ctx->checkStripMarkup = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.strip_markup").c_str(),
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                0, 0, 0, 0, hWnd,
                                                reinterpret_cast<HMENU>(kExportDlgIdStripMarkup),
                                                cs->hInstance, nullptr);

        ctx->labelMarkupFormat = CreateWindowExW(0, L"STATIC", localization::Text(L"export.format_label").c_str(),
                                                 WS_CHILD | WS_VISIBLE,
                                                 0, 0, 0, 0, hWnd, nullptr,
                                                 cs->hInstance, nullptr);
        ctx->radioMarkupMd = CreateWindowExW(0, L"BUTTON", L"md",
                                             WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP | BS_AUTORADIOBUTTON,
                                             0, 0, 0, 0, hWnd,
                                             reinterpret_cast<HMENU>(kExportDlgIdMarkupMd),
                                             cs->hInstance, nullptr);
        ctx->radioMarkupHtml = CreateWindowExW(0, L"BUTTON", L"html",
                                               WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTORADIOBUTTON,
                                               0, 0, 0, 0, hWnd,
                                               reinterpret_cast<HMENU>(kExportDlgIdMarkupHtml),
                                               cs->hInstance, nullptr);

        ctx->checkTitleHeading = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.note_title_heading").c_str(),
                                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                 0, 0, 0, 0, hWnd,
                                                 reinterpret_cast<HMENU>(kExportDlgIdTitleHeading),
                                                 cs->hInstance, nullptr);
        ctx->checkShiftHeadings = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.shift_headings").c_str(),
                                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                  0, 0, 0, 0, hWnd,
                                                  reinterpret_cast<HMENU>(kExportDlgIdShiftHeadings),
                                                  cs->hInstance, nullptr);

        ctx->checkNormalizeClroSyntax = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.normalize_clro_syntax").c_str(),
                                                       WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX | BS_MULTILINE,
                                                       0, 0, 0, 0, hWnd,
                                                       reinterpret_cast<HMENU>(kExportDlgIdNormalizeClroSyntax), cs->hInstance, nullptr);
        ctx->btnSaveClroNormalizationDefault = CreateWindowExW(0, L"BUTTON",
            localization::Text(L"export.save_clro_normalization_default").c_str(), WS_CHILD | WS_VISIBLE | WS_TABSTOP,
            0, 0, 0, 0, hWnd,
            reinterpret_cast<HMENU>(kExportDlgIdSaveClroNormalizationDefault), cs->hInstance, nullptr);

        ctx->labelOutputFolder = CreateWindowExW(0, L"STATIC", localization::Text(L"export.output_folder_label").c_str(),
                                                 WS_CHILD | WS_VISIBLE,
                                                 0, 0, 0, 0, hWnd, nullptr,
                                                 cs->hInstance, nullptr);
        ctx->editOutputFolder = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                                0, 0, 0, 0, hWnd,
                                                reinterpret_cast<HMENU>(kExportDlgIdOutputFolder),
                                                cs->hInstance, nullptr);
        // This is an editable path: keep the complete value for selection/copy,
        // and expose it on hover without changing the actual output target.
        SendMessageW(ctx->editOutputFolder, EM_SETLIMITTEXT, 32767, 0);
        ctx->btnBrowseOutputFolder = CreateWindowExW(0, L"BUTTON", localization::Text(L"export.browse").c_str(),
                                                     WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                                                     0, 0, 0, 0, hWnd,
                                                     reinterpret_cast<HMENU>(kExportDlgIdBrowseOutputFolder),
                                                     cs->hInstance, nullptr);
        ctx->labelOutputName = CreateWindowExW(0, L"STATIC", localization::Text(L"export.output_name_label").c_str(),
                                               WS_CHILD | WS_VISIBLE,
                                               0, 0, 0, 0, hWnd, nullptr,
                                               cs->hInstance, nullptr);
        ctx->editOutputName = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                                              0, 0, 0, 0, hWnd,
                                              reinterpret_cast<HMENU>(kExportDlgIdOutputName),
                                              cs->hInstance, nullptr);

        ctx->outputFolderTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
            WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP,
            CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT, CW_USEDEFAULT,
            hWnd, nullptr, cs->hInstance, nullptr);
        if (ctx->outputFolderTooltip) {
            for (HWND control : {ctx->editOutputFolder, ctx->editOutputName, ctx->listPdfMerge}) {
                TOOLINFOW tool{};
                tool.cbSize = TTTOOLINFOW_V2_SIZE;
                tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                tool.hwnd = hWnd;
                tool.uId = reinterpret_cast<UINT_PTR>(control);
                tool.lpszText = ctx->outputFolderTooltipText.data();
                SendMessageW(ctx->outputFolderTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
            }
            SendMessageW(ctx->outputFolderTooltip, TTM_SETMAXTIPWIDTH, 0, 640);
            UpdateOutputPathTooltips(ctx);
        }
        SetWindowSubclass(ctx->listPdfMerge, PdfMergeListProc, 1, reinterpret_cast<DWORD_PTR>(ctx));

        auto heading = [&](const wchar_t* key, int id = 0) {
            return CreateWindowExW(0, L"STATIC", key ? localization::Text(key).c_str() : L"",
                WS_CHILD | WS_VISIBLE | SS_NOPREFIX, 0, 0, 0, 0, hWnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), cs->hInstance, nullptr);
        };
        ctx->headingContent = heading(L"export.heading_content", kExportDlgIdHeadingContent);
        ctx->headingOptions = heading(nullptr);
        ctx->headingAppearance = heading(nullptr);
        ctx->headingDestination = heading(L"export.heading_destination", kExportDlgIdHeadingDestination);
        auto action = [&](int id, const wchar_t* textId) {
            return CreateWindowExW(0, L"BUTTON", localization::Text(textId).c_str(),
                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_GROUP |
                                       (id == IDOK ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON),
                                   0, 0, 0, 0, hWnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                   cs->hInstance, nullptr);
        };
        ctx->btnQuickActions = action(kExportDlgIdQuickActions, L"export.quick_actions");
        HWND okBtn = action(IDOK, L"export.execute");
        ctx->labelInlineError = CreateWindowExW(0, L"STATIC", L"",
                                                WS_CHILD, 0, 0, 0, 0, hWnd, nullptr,
                                                cs->hInstance, nullptr);
        HWND cancelBtn = action(IDCANCEL, L"common.close");

        auto applyFont = [&](HWND h) {
            if (h && g_hUIFont) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(g_hUIFont), TRUE);
        };
        applyFont(ctx->topPdf);
        applyFont(ctx->topNote);
        for (HWND control : {ctx->topZip, ctx->topMerge, ctx->radioZipOpenFiles, ctx->radioZipLecture,
                             ctx->radioZipSession, ctx->checkZipMergeAnnotations, ctx->listPdfMerge,
                             ctx->btnPdfMergeAdd, ctx->btnPdfMergeAddCurrent, ctx->btnPdfMergeUp,
                             ctx->btnPdfMergeDown, ctx->btnPdfMergeRemove, ctx->checkPdfMergeAnnotations,
                             ctx->labelPdfMergePages, ctx->editPdfMergePages, ctx->hintPdfMergePages}) {
            applyFont(control);
        }
        applyFont(ctx->pdfAll);
        applyFont(ctx->pdfPng);
        applyFont(ctx->noteText);
        applyFont(ctx->noteMarkup);
        applyFont(ctx->labelOutputFolder);
        applyFont(ctx->editOutputFolder);
        applyFont(ctx->btnBrowseOutputFolder);
        applyFont(ctx->labelOutputName);
        applyFont(ctx->editOutputName);
        applyFont(ctx->labelPageSpec);
        applyFont(ctx->editPageSpec);
        applyFont(ctx->labelPageNumber);
        applyFont(ctx->editPageNumber);
        applyFont(ctx->labelPageExample);
        applyFont(ctx->labelAnnot);
        applyFont(ctx->radioAnnotYes);
        applyFont(ctx->radioAnnotNo);
        applyFont(ctx->labelPngStyle);
        applyFont(ctx->radioPngStylePdf);
        applyFont(ctx->radioPngStyleViewer);
        applyFont(ctx->checkKeepPageRotation);
        applyFont(ctx->labelOutSize);
        applyFont(ctx->radioOutSizeHalf);
        applyFont(ctx->radioOutSizeOne);
        applyFont(ctx->radioOutSizeTwo);
        applyFont(ctx->radioOutSizeCustom);
        applyFont(ctx->labelOutSizeW);
        applyFont(ctx->editOutSizeW);
        applyFont(ctx->labelOutSizeH);
        applyFont(ctx->editOutSizeH);
        applyFont(ctx->labelOutSizeMm);
        applyFont(ctx->labelPaper);
        applyFont(ctx->comboPaper);
        applyFont(ctx->checkStandardText);
        applyFont(ctx->checkEmbedEditableData);
        applyFont(ctx->checkMatchPdfPaneTextLayout);
        applyFont(ctx->labelTextColor);
        applyFont(ctx->comboTextColor);
        applyFont(ctx->editTextColorBackground);
        applyFont(ctx->labelMath);
        applyFont(ctx->radioMathKeep);
        applyFont(ctx->radioMathReplace);
        applyFont(ctx->labelMathPlaceholder);
        applyFont(ctx->editMathPlaceholder);
        applyFont(ctx->checkIncludeComments);
        applyFont(ctx->checkStripMarkup);
        applyFont(ctx->labelMarkupFormat);
        applyFont(ctx->radioMarkupMd);
        applyFont(ctx->radioMarkupHtml);
        applyFont(ctx->checkTitleHeading);
        applyFont(ctx->checkShiftHeadings);
        applyFont(ctx->checkNormalizeClroSyntax);
        applyFont(ctx->btnSaveClroNormalizationDefault);
        applyFont(ctx->btnQuickActions);
        applyFont(ctx->labelInlineError);
        applyFont(okBtn);
        applyFont(cancelBtn);
        LOGFONTW headings{};
        if (g_hUIFont && GetObjectW(g_hUIFont, sizeof(headings), &headings)) {
            headings.lfWeight = FW_BOLD;
            ctx->headingFont = CreateFontIndirectW(&headings);
        }
        for (HWND control : {ctx->headingContent, ctx->headingOptions, ctx->headingAppearance,
                             ctx->headingDestination, okBtn}) {
            if (ctx->headingFont)
                SendMessageW(control, WM_SETFONT, reinterpret_cast<WPARAM>(ctx->headingFont), FALSE);
            else
                applyFont(control);
        }

        auto attachSilentEdit = [&](HWND h) {
            if (h) SetWindowSubclass(h, ExportDialogEditProc, 1, reinterpret_cast<DWORD_PTR>(ctx));
        };
        attachSilentEdit(ctx->editPageSpec);
        attachSilentEdit(ctx->editPdfMergePages);
        attachSilentEdit(ctx->editPageNumber);
        attachSilentEdit(ctx->editOutputFolder);
        attachSilentEdit(ctx->editOutputName);
        attachSilentEdit(ctx->editOutSizeW);
        attachSilentEdit(ctx->editOutSizeH);
        attachSilentEdit(ctx->editMathPlaceholder);

        if (ctx->comboPaper) {
            SendMessageW(ctx->comboPaper, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), 18);
            SendMessageW(ctx->comboPaper, CB_SETITEMHEIGHT, 0, 18);
        }

        bool preferPdf = (ctx->preset == ExportDialogKind::PdfAll ||
                          ctx->preset == ExportDialogKind::PdfPages ||
                          ctx->preset == ExportDialogKind::PdfPng);
        if (!ctx->hasPdf && ctx->hasNote) preferPdf = false;
        if (ctx->hasPdf && !ctx->hasNote) preferPdf = true;

        ExportDialogPage startPage = ctx->startPage;
        if (startPage == ExportDialogPage::Auto) {
            startPage = (ctx->hasPdf || ctx->hasNote) ? (preferPdf ? ExportDialogPage::Pdf : ExportDialogPage::Note)
                        : HasAnyExportZipSource() ? ExportDialogPage::Zip : ExportDialogPage::PdfMerge;
        }
        SelectExportDialogPage(ctx, startPage);
        RefreshPdfMergeList(ctx, 0);
        if (preferPdf) {
            int detail = kExportDlgIdPdfAll;
            if (ctx->preset == ExportDialogKind::PdfPng) detail = kExportDlgIdPdfPng;
            CheckRadioButton(hWnd, kExportDlgIdPdfAll, kExportDlgIdPdfPng, detail);
        } else {
            int detail = kExportDlgIdNoteText;
            if (ctx->preset == ExportDialogKind::NoteMarkup) detail = kExportDlgIdNoteMarkup;
            CheckRadioButton(hWnd, kExportDlgIdNoteText, kExportDlgIdNoteMarkup, detail);
        }

        CheckRadioButton(hWnd, kExportDlgIdAnnotYes, kExportDlgIdAnnotNo, kExportDlgIdAnnotYes);
        const int pageCount = static_cast<int>(g_pdf.pages.size());
        const std::wstring allPages = pageCount > 1 ? L"1-" + std::to_wstring(pageCount) : L"1";
        SetWindowTextW(ctx->editPageSpec, allPages.c_str());
        CheckRadioButton(hWnd, kExportDlgIdMathKeep, kExportDlgIdMathReplace, kExportDlgIdMathKeep);
        CheckRadioButton(hWnd, kExportDlgIdPngStylePdf, kExportDlgIdPngStyleViewer, kExportDlgIdPngStylePdf);
        CheckRadioButton(hWnd, kExportDlgIdMarkupMd, kExportDlgIdMarkupHtml,
                         (s_lastNoteMarkupFormat == 1) ? kExportDlgIdMarkupHtml : kExportDlgIdMarkupMd);
        if (ctx->checkStripMarkup) {
            SendMessageW(ctx->checkStripMarkup, BM_SETCHECK, s_lastNoteStripMarkup ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (ctx->checkIncludeComments) {
            SendMessageW(ctx->checkIncludeComments, BM_SETCHECK,
                         s_lastNoteIncludeComments ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (ctx->checkTitleHeading) {
            SendMessageW(ctx->checkTitleHeading, BM_SETCHECK, s_lastNoteTitleHeading ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (ctx->checkShiftHeadings) {
            SendMessageW(ctx->checkShiftHeadings, BM_SETCHECK, s_lastNoteShiftHeadings ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        SendMessageW(ctx->checkNormalizeClroSyntax, BM_SETCHECK,
            s_lastNormalizeClroSyntax.value_or(g_config.exportNormalizeClroSyntax) ? BST_CHECKED : BST_UNCHECKED, 0);
        if (s_lastNoteMarkupMathPlaceholder) {
            CheckRadioButton(hWnd, kExportDlgIdMathKeep, kExportDlgIdMathReplace, kExportDlgIdMathReplace);
            if (ctx->editMathPlaceholder) {
                SetWindowTextW(ctx->editMathPlaceholder, s_lastNoteMarkupMathPlaceholderText.c_str());
            }
        }
        {
            int id = kExportDlgIdOutSizeOne;
            if (s_lastExportSizeMode == ExportSizeMode::Half) id = kExportDlgIdOutSizeHalf;
            else if (s_lastExportSizeMode == ExportSizeMode::Two) id = kExportDlgIdOutSizeTwo;
            else if (s_lastExportSizeMode == ExportSizeMode::Custom) id = kExportDlgIdOutSizeCustom;
            CheckRadioButton(hWnd, kExportDlgIdOutSizeHalf, kExportDlgIdOutSizeCustom, id);
        }
        if (ctx->checkStandardText) {
            SendMessageW(ctx->checkStandardText, BM_SETCHECK,
                         g_config.exportStandardTextAnnots ? BST_CHECKED : BST_UNCHECKED, 0);
        }
        if (ctx->checkMatchPdfPaneTextLayout) {
            SendMessageW(ctx->checkMatchPdfPaneTextLayout, BM_SETCHECK, BST_CHECKED, 0);
        }

        UpdateExportDialogUi(ctx);
        ApplyExportDialogTheme(hWnd);
        return 0;
    }
    case WM_THEMECHANGED:
        ApplyExportDialogTheme(hWnd);
        return 0;
    case WM_DPICHANGED: {
        const auto& suggested = *reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hWnd, nullptr, suggested.left, suggested.top, 0, 0,
                     SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        if (ctx) LayoutExportDialog(*ctx, GetExportDialogKind(ctx));
        ClampExportPopupToWorkArea(hWnd, GetWindow(hWnd, GW_OWNER));
        return 0;
    }
    case WM_ERASEBKGND: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        RECT rc{};
        GetClientRect(hWnd, &rc);
        HBRUSH bg = g_hThemeWindowBrush ? g_hThemeWindowBrush : reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
        FillRect(hdc, &rc, bg);
        return 1;
    }
    case WM_CTLCOLORSTATIC:
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORLISTBOX:
    case WM_CTLCOLORBTN: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        HWND ctl = reinterpret_cast<HWND>(lParam);
        if (ctx && ctl == ctx->labelInlineError) {
            SetTextColor(hdc, ExportDialogErrorTextColor());
            SetBkColor(hdc, g_theme.panelBg);
            SetBkMode(hdc, TRANSPARENT);
            return reinterpret_cast<LRESULT>(g_hThemePanelBrush ? g_hThemePanelBrush : GetSysColorBrush(COLOR_WINDOW));
        }
        const LRESULT brush = ThemeCtlColorPanel(ctl, hdc);
        if (ctx && (ctl == ctx->labelPageExample || ctl == ctx->hintPdfMergePages))
            SetTextColor(hdc, BlendExportDialogColor(g_theme.panelText, g_theme.panelBg, 0.25));
        if (ctx && ctx->noteApplicability) {
            const auto& applicability = *ctx->noteApplicability;
            const bool mathControl = ctl == ctx->labelMath || ctl == ctx->radioMathKeep ||
                ctl == ctx->radioMathReplace || ctl == ctx->labelMathPlaceholder ||
                ctl == ctx->editMathPlaceholder;
            const bool muted = (mathControl && !applicability.math) ||
                (ctl == ctx->checkNormalizeClroSyntax && !applicability.normalizeClroSyntax) ||
                (ctl == ctx->checkShiftHeadings && !applicability.shiftHeadingLevels);
            // Keep the native control enabled so its value can still be edited
            // and saved. Tint only the text, preserving the selection marker.
            if (muted) SetTextColor(hdc, BlendExportDialogColor(g_theme.panelText, g_theme.panelBg, 0.4));
        }
        return brush;
    }
    case WM_MEASUREITEM: {
        auto* measure = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
        if (measure->CtlType == ODT_LISTBOX && measure->CtlID == kExportDlgIdPdfMergeList) {
            measure->itemHeight = ExportUiPixels(hWnd, 28);
            return TRUE;
        }
        break;
    }
    case WM_DRAWITEM: {
        auto* dis = reinterpret_cast<LPDRAWITEMSTRUCT>(lParam);
        if (ctx && dis->CtlType == ODT_LISTBOX && dis->CtlID == kExportDlgIdPdfMergeList) {
            if (dis->itemID < ctx->mergeRows.size()) {
                DrawPdfMergeRow(dis->hwndItem, dis->hDC, dis->rcItem, ctx->mergeRows[dis->itemID],
                                dis->itemID == 0, dis->itemID + 1 == ctx->mergeRows.size(), dis->itemState);
            }
            return TRUE;
        }
        if (DrawThemeButton(dis)) return TRUE;
        break;
    }
    case WM_COMMAND: {
        int id = LOWORD(wParam);
        if (ctx && id == kExportDlgIdPdfMergePages && HIWORD(wParam) == EN_CHANGE) {
            EditPdfMergePages(*ctx);
            return 0;
        }
        if (ctx && id == kExportDlgIdSaveClroNormalizationDefault) {
            if (!IsWindowVisible(ctx->btnSaveClroNormalizationDefault) ||
                !IsWindowEnabled(ctx->btnSaveClroNormalizationDefault)) return 0;
            const bool previous = g_config.exportNormalizeClroSyntax;
            g_config.exportNormalizeClroSyntax = IsExportDlgChecked(ctx->checkNormalizeClroSyntax);
            if (!TryPersistConfig()) {
                g_config.exportNormalizeClroSyntax = previous;
                ShowSoftNotice(hWnd, localization::Text(L"export.preference_save_failed"), SoftNoticeKind::Warning);
            } else {
                s_lastNormalizeClroSyntax = g_config.exportNormalizeClroSyntax;
                if (IsConfigSavingHeld()) {
                    ShowConfigSavingHeldNotice(hWnd);
                } else {
                    ShowSoftNotice(hWnd, localization::Text(L"export.preference_saved"));
                }
            }
            return 0;
        }
        if ((id == kExportDlgIdOutputFolder || id == kExportDlgIdOutputName) && HIWORD(wParam) == EN_CHANGE) {
            UpdateOutputPathTooltips(ctx);
        }
        if (id == IDOK) {
            if (!ctx) return 0;
            const auto page = GetExportDialogPage(ctx);
            ExportDialogResult current{};
            if (page == ExportDialogPage::Zip) {
                ClearExportDialogInlineError(ctx);
                auto selection = BuildExportZipSelection(GetExportZipScope(ctx));
                if (!selection) {
                    RejectExportDialogInput(ctx, localization::Text(L"export.zip.no_files"));
                    return 0;
                }
                selection->mergeAnnotations = IsExportDlgChecked(ctx->checkZipMergeAnnotations);
                current.zip = std::move(selection);
                if (!BuildExportOutputTarget(ctx, current)) return 0;
            } else if (page == ExportDialogPage::PdfMerge) {
                ClearExportDialogInlineError(ctx);
                if (!BuildPdfMergeResult(ctx, current) || !BuildExportOutputTarget(ctx, current)) return 0;
                s_pdfMergeIncludeAnnotations = IsExportDlgChecked(ctx->checkPdfMergeAnnotations);
            } else {
                if (!ctx->hasPdf && !ctx->hasNote) return 0;
                if (!BuildExportDialogResult(ctx, current) || !BuildExportOutputTarget(ctx, current)) return 0;
            }
            ctx->committedResults.push_back(std::move(current));
            ctx->ok = true;
            ctx->done = true;
            DestroyExportDialog(hWnd, ctx);
            return 0;
        }
        if (id == kExportDlgIdQuickActions) {
            if (ctx && IsPdfOrNotePage(GetExportDialogPage(ctx))) ShowQuickExportMenu(*ctx);
            return 0;
        }
        if (id == kExportDlgIdPdfMergeAdd || id == kExportDlgIdPdfMergeAddCurrent) {
            if (!ctx) return 0;
            ClearExportDialogInlineError(ctx);
            std::vector<std::wstring> paths;
            if (id == kExportDlgIdPdfMergeAddCurrent) {
                if (!CurrentLogicalPdfPath().empty()) paths.push_back(CurrentLogicalPdfPath());
            } else {
                std::filesystem::path initial = s_pdfMergeEntries.empty()
                    ? std::filesystem::path(CurrentLogicalPdfPath()).parent_path()
                    : std::filesystem::path(s_pdfMergeEntries.back().source->path).parent_path();
                if (initial.empty()) initial = std::filesystem::path(g_workspaceRoot);
                paths = PickFilesUnder(hWnd, initial, localization::Text(L"export.pdf_merge.add_title"),
                                       localization::Text(L"export.pdf_merge.add_confirm"));
            }
            if (!paths.empty()) AddPdfMergeFiles(ctx, paths);
            UpdateExportDialogUi(ctx);
            return 0;
        }
        if (id == kExportDlgIdPdfMergeUp || id == kExportDlgIdPdfMergeDown || id == kExportDlgIdPdfMergeRemove) {
            if (!ctx) return 0;
            ClearExportDialogInlineError(ctx);
            const int selected = static_cast<int>(SendMessageW(ctx->listPdfMerge, LB_GETCURSEL, 0, 0));
            const int count = static_cast<int>(s_pdfMergeEntries.size());
            if (selected < 0 || selected >= count) return 0;
            int next = selected;
            if (id == kExportDlgIdPdfMergeUp && selected > 0) {
                std::swap(s_pdfMergeEntries[static_cast<size_t>(selected)],
                          s_pdfMergeEntries[static_cast<size_t>(selected - 1)]);
                next = selected - 1;
            } else if (id == kExportDlgIdPdfMergeDown && selected + 1 < count) {
                std::swap(s_pdfMergeEntries[static_cast<size_t>(selected)],
                          s_pdfMergeEntries[static_cast<size_t>(selected + 1)]);
                next = selected + 1;
            } else if (id == kExportDlgIdPdfMergeRemove) {
                s_pdfMergeEntries.erase(s_pdfMergeEntries.begin() + selected);
                next = std::min(selected, count - 2);
            }
            RefreshPdfMergeList(ctx, next);
            UpdateExportDialogUi(ctx);
            return 0;
        }
        if (id == kExportDlgIdPdfMergeList && HIWORD(wParam) == LBN_SELCHANGE) {
            ClearExportDialogInlineError(ctx);
            UpdateExportDialogUi(ctx);
            return 0;
        }
        if (id == kExportDlgIdBrowseOutputFolder) {
            if (!ctx) return 0;
            const auto page = GetExportDialogPage(ctx);
            const auto kind = GetExportDialogKind(ctx);
            std::filesystem::path initial(TrimWhitespace(ReadDialogText(ctx->editOutputFolder)));
            std::wstring name = TrimWhitespace(ReadDialogText(ctx->editOutputName));
            std::wstring extension;
            if (!IsPdfOrNotePage(page)) {
                const auto [folder, defaultName] = page == ExportDialogPage::Zip
                    ? DefaultExportZipTarget(GetExportZipScope(ctx)) : DefaultPdfMergeTarget();
                if (initial.empty()) initial = std::filesystem::path(folder);
                if (name.empty()) name = defaultName;
                extension = page == ExportDialogPage::Zip ? L".zip" : L".pdf";
            } else {
                if (initial.empty()) initial = std::filesystem::path(DefaultOutputFolderForKind(kind));
                if (name.empty()) name = DefaultOutputNameForKind(ctx, kind);
                extension = OutputExtensionForKind(ctx, kind);
            }
            auto picked = file_output::PickExportDestination(hWnd, localization::Text(L"export.select_output_path"),
                                                             initial, name, extension.substr(1));
            if (picked) {
                const std::filesystem::path output(*picked);
                SetWindowTextW(ctx->editOutputFolder, output.parent_path().c_str());
                SetWindowTextW(ctx->editOutputName, output.filename().c_str());
            }
            return 0;
        }
        if (id == kExportDlgIdSaveQuickPdf) {
            (void)SaveQuickPdfSettings(ctx);
            return 0;
        }
        if (id == kExportDlgIdSaveQuickNote) {
            (void)SaveQuickNoteSettings(ctx);
            return 0;
        }
        if (id == kExportDlgIdShowQuickSettings) {
            ShowOutputSettingsDialog(hWnd, GetExportDialogKind(ctx) == ExportDialogKind::NoteText || GetExportDialogKind(ctx) == ExportDialogKind::NoteMarkup);
            return 0;
        }
        if (id == IDCANCEL) {
            ctx->ok = false;
            ctx->done = true;
            DestroyExportDialog(hWnd, ctx);
            return 0;
        }
        if (HIWORD(wParam) == CBN_SELCHANGE) {
            ClearExportDialogInlineError(ctx);
            if (id == kExportDlgIdTextColor) {
                UpdateExportDialogUi(ctx);
                return 0;
            }
            if (id == kExportDlgIdPaperCombo) {
                s_lastExportPaperPresetId = GetComboItemData(ctx->comboPaper);
                if (s_lastExportPaperPresetId != 0) {
                    double wmm = 0.0, hmm = 0.0;
                    if (LookupPaperPresetMm(s_lastExportPaperPresetId, wmm, hmm)) {
                        CheckRadioButton(ctx->hwnd, kExportDlgIdOutSizeHalf, kExportDlgIdOutSizeCustom, kExportDlgIdOutSizeCustom);
                        ctx->updatingSize = true;
                        SetDialogDouble(ctx->editOutSizeW, MmToPt(wmm), 1);
                        SetDialogDouble(ctx->editOutSizeH, MmToPt(hmm), 1);
                        ctx->updatingSize = false;
                        UpdateExportDialogSizeUi(ctx, kExportDlgIdPaperCombo);
                    }
                } else {
                    UpdateExportDialogSizeUi(ctx, kExportDlgIdPaperCombo);
                }
                return 0;
            }
        }
        if (HIWORD(wParam) == BN_CLICKED) {
            ClearExportDialogInlineError(ctx);
            UpdateExportDialogUi(ctx);
            UpdateExportDialogSizeUi(ctx, id);
        } else if (HIWORD(wParam) == EN_CHANGE) {
            ClearExportDialogInlineError(ctx);
            if (ctx && ctx->updatingSize) return 0;
            if (id == kExportDlgIdOutSizeW || id == kExportDlgIdOutSizeH ||
                id == kExportDlgIdPageNumber || id == kExportDlgIdPageSpec) {
                if ((id == kExportDlgIdOutSizeW || id == kExportDlgIdOutSizeH) && ctx && ctx->comboPaper) {
                    ExportDialogKind kind = GetExportDialogKind(ctx);
                    if (kind == ExportDialogKind::PdfAll || kind == ExportDialogKind::PdfPages) {
                        if (GetComboItemData(ctx->comboPaper) != 0) {
                            s_lastExportPaperPresetId = 0;
                            SendMessageW(ctx->comboPaper, CB_SETCURSEL, 0, 0);
                        }
                    }
                }
                UpdateExportDialogSizeUi(ctx, id);
            }
        }
        break;
    }
    case WM_CLOSE:
        if (!ctx) return 0;
        ctx->ok = false;
        ctx->done = true;
        DestroyExportDialog(hWnd, ctx);
        return 0;
    case WM_DESTROY:
        if (ctx && ctx->outputFolderTooltip) {
            DestroyWindow(ctx->outputFolderTooltip);
            ctx->outputFolderTooltip = nullptr;
        }
        UnregisterAppExitDialog(hWnd);
        return 0;
    }
    return DefWindowProcW(hWnd, msg, wParam, lParam);
}

bool ShowUnifiedExportDialog(HWND owner, ExportDialogKind preset, std::vector<ExportDialogResult>& out,
                             ExportDialogPage page) {
    if (s_lastNormalizeWorkspace != g_workspaceRoot) {
        s_lastNormalizeWorkspace = g_workspaceRoot;
        s_lastNormalizeClroSyntax.reset();
    }
    ExportDialogState ctx;
    ctx.preset = preset;
    ctx.startPage = page;
    ctx.hasPdf = (g_pdf.doc != nullptr);
    ctx.hasNote = !g_currentNotePath.empty();

    WNDCLASSW wc{};
    wc.lpfnWndProc = ExportDialogProc;
    wc.hInstance = g_hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_WINDOW + 1);
    wc.lpszClassName = L"UnifiedExportDialog";
    RegisterClassW(&wc);
    const std::wstring dialogTitle = ExperimentalExportDialogTitle(GetUiText().menuExport);
    ScopedExportDialogOwner modalOwner(owner);
    ctx.modalOwner = &modalOwner;
    HWND w = CreateWindowExW(WS_EX_DLGMODALFRAME, wc.lpszClassName, dialogTitle.c_str(),
                             WS_CAPTION | WS_POPUPWINDOW,
                             CW_USEDEFAULT, CW_USEDEFAULT, 580, 752,
                             owner, nullptr, g_hInst, &ctx);
    if (!w) return false;
    RegisterAppExitBlockingDialog(w);
    PlaceExportPopup(w, owner);
    ShowWindow(w, SW_SHOW);
    UpdateWindow(w);
    MSG msg;
    while (!ctx.done && GetMessageW(&msg, nullptr, 0, 0)) {
        if (ShouldSkipImeMessageInLoop(msg)) continue;
        if (ui::ConsumeNoOpEdgeNavKeyForMultilineEdit(msg, g_hNoteEdit)) continue;
        if (!IsDialogMessageW(w, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (ctx.ok) {
        out = std::move(ctx.committedResults);
        return !out.empty();
    }
    return false;
}

// Only the UI thread dispatches outputs. Both synchronous and asynchronous
// saves converge here after the final pass.
static void ExportAfterIntegration(HWND owner, const std::vector<ExportDialogResult>& results) {
    const auto revision = CurrentEditRevision();
    bool stable = file_output::IsExportStateStable(revision);
    std::vector<std::wstring> savedPaths;
    for (const auto& result : results) {
        if (!stable) break;
        if (auto path = ExecuteUnifiedExportAndGetPath(owner, result, revision, stable))
            savedPaths.push_back(std::move(*path));
    }
    if (!stable) ShowSoftNotice(owner, localization::Text(L"export.unstable"), SoftNoticeKind::Warning);
    ShowExportResultsDialog(owner, savedPaths);
}

void ExecuteUnifiedExports(HWND hWnd, const std::vector<ExportDialogResult>& results) {
    if (results.empty()) return;
    if (!s_pendingExportsAfterSave.empty()) {
        ShowSoftNotice(hWnd,
                       localization::Text(L"dialog.export.641e268761e7").c_str(),
                       SoftNoticeKind::Info);
        return;
    }

    // Finish the active annotation just as for manual save, only once the
    // user has requested output. Never force an unfinished IME composition.
    if (IsSaveOperationInProgress() || IsSaveTransactionRunning() || g_pdf.imeComposing || IsNoteImeComposing()) {
        ShowSoftNotice(hWnd, localization::Text(L"export.unstable"), SoftNoticeKind::Warning);
        return;
    }
    CommitActiveTextEditing(true);
    if (g_pdf.editingText) {
        ShowSoftNotice(hWnd, localization::Text(L"export.unstable"), SoftNoticeKind::Warning);
        return;
    }
    const file_output::SaveTransactionStartResult start =
        file_output::StartBackgroundSaveAndIntegrateTransaction(hWnd);
    if (start == file_output::SaveTransactionStartResult::Failed) {
        return;
    }
    if (start == file_output::SaveTransactionStartResult::Started) {
        s_pendingExportsAfterSave = results;
        ShowSoftNotice(hWnd,
                       localization::Text(L"dialog.export.c74d6b71c5de").c_str(),
                       SoftNoticeKind::Info);
        return;
    }

    FinalizeManualSaveUi(hWnd, /*updateWindowTitleAfterSave=*/true);
    ExportAfterIntegration(hWnd, results);
}

void CompleteUnifiedExportsAfterSave(HWND hWnd, bool saveSucceeded, bool saveRestarted) {
    if (s_pendingExportsAfterSave.empty()) return;
    if (!saveSucceeded) {
        s_pendingExportsAfterSave.clear();
        ShowSoftNotice(hWnd,
                       localization::Text(L"dialog.export.e434d92fc856").c_str(),
                       SoftNoticeKind::Warning);
        return;
    }
    // A newer edit arrived while saving; wait for the restarted transaction so the
    // output always reflects the final integrated state.
    if (saveRestarted) return;

    std::vector<ExportDialogResult> results = std::move(s_pendingExportsAfterSave);
    s_pendingExportsAfterSave.clear();
    ExportAfterIntegration(hWnd, results);
}



