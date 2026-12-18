#pragma once

#include <windows.h>

namespace ui {

enum class LayoutPass {
    Live,
    Commit,
};

struct LayoutState {
    int leftWidth{};
    int rightWidth{};
    int topHeight{};
    int leftSplit1{};
    int leftSplit2{};
    double pdfListRatio{0.5};
};

struct SplitBands {
    RECT vLeft{};
    RECT vRight{};
    RECT hMain{};
    RECT hLeftTop{};
    RECT hLeftMid{};
    RECT hPdfNoteLists{};
};

struct LayoutApplyResult {
    bool anyBoundsChanged{};
    bool anyVisibilityChanged{};
    bool hasRootDirtyRect{};
    RECT rootDirtyRect{};
    bool pdfViewBoundsChanged{};
    bool pdfToolbarBoundsChanged{};
    bool noteEditorBoundsChanged{};
    bool noteRenderBoundsChanged{};
    bool bottomPaneBoundsChanged{};
    bool annotPanelBoundsChanged{};
    bool shortcutPanelBoundsChanged{};
};

int SplitBandThickness();
[[nodiscard]] int ClampPdfListHeight(int pdfHeight, int listsHeight);
// Clamps the main horizontal split so both the top and bottom panes stay visible.
[[nodiscard]] int ClampTopHeight(int topHeight, int clientHeight);
// g_topHeight converted to the restored (non-maximized) window size saved with it.
[[nodiscard]] int TopHeightForSavedWindow();

LayoutState GetLayoutState();
void SetLayoutState(const LayoutState& state);

SplitBands GetSplitBands(HWND hWnd);

// Positions child HWNDs according to the current globals (g_leftWidth, ...),
// applies view-specific bounds notifications, and requests the necessary redraws.
LayoutApplyResult ApplyLayout(HWND hWnd, LayoutPass pass);

// Repaints the complete current layout, including child non-client frames.
// Use this for non-layout state changes that require a settled workspace redraw.
void RedrawLayoutTree(HWND hWnd);

} // namespace ui


