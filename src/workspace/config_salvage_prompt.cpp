#include "workspace/config_salvage_prompt.h"

#include "app/startup_instance.h"
#include "core/app_core.h"
#include "core/localization.h"
#include "core/ui_notify.h"

#include <algorithm>

namespace config_salvage {
namespace {

std::wstring DescribeIssue(const Issue& issue) {
    const std::wstring line = std::to_wstring(issue.line);
    const std::wstring key = UTF8ToWide(issue.key);
    switch (issue.kind) {
    case IssueKind::Unknown:
        return localization::Format(L"config.salvage.issue.unknown", {{L"LINE", line}, {L"KEY", key}});
    case IssueKind::UnreadableValue:
        return issue.keptLine != 0
            ? localization::Format(L"config.salvage.issue.unreadable_kept",
                                   {{L"LINE", line}, {L"KEPT", std::to_wstring(issue.keptLine)}, {L"KEY", key}})
            : localization::Format(L"config.salvage.issue.unreadable", {{L"LINE", line}, {L"KEY", key}});
    case IssueKind::MissingComma:
        return localization::Format(L"config.salvage.issue.missing_comma", {{L"LINE", line}, {L"KEY", key}});
    case IssueKind::MissingOpenBrace:
        return localization::Format(L"config.salvage.issue.missing_open", {{L"LINE", line}});
    case IssueKind::Truncated:
        return localization::Format(L"config.salvage.issue.truncated", {{L"LINE", line}});
    case IssueKind::BrokenText:
        break;
    }
    return localization::Format(L"config.salvage.issue.broken", {{L"LINE", line}});
}

std::wstring Describe(const Report& report) {
    std::wstring text = localization::Format(L"config.salvage.intro", {{L"FILE", report.fileName}});
    text += L"\n\n";
    if (report.readFailed) {
        text += report.readError.empty()
            ? localization::Text(L"config.salvage.read_failed")
            : localization::Format(L"config.salvage.read_failed_detail", {{L"ERROR", report.readError}});
    } else {
        text += localization::Format(L"config.salvage.readable",
                                     {{L"COUNT", std::to_wstring(report.readableCount)}});
    }
    if (!report.issues.empty()) {
        text += L"\n\n" + localization::Format(L"config.salvage.issues_header", {{L"FILE", report.fileName}});
        constexpr std::size_t kShown = 12;
        const std::size_t shown = std::min(report.issues.size(), kShown);
        for (std::size_t i = 0; i < shown; ++i) text += L"\n- " + DescribeIssue(report.issues[i]);
        if (report.issues.size() > shown) {
            text += L"\n- " + localization::Format(L"config.salvage.issues_more",
                                                   {{L"COUNT", std::to_wstring(report.issues.size() - shown)}});
        }
    }
    if (!report.extraNote.empty()) text += L"\n\n" + report.extraNote;
    return text;
}

std::wstring DescribeChoices(const Report& report) {
    return localization::Format(L"config.salvage.rebuild_effect", {{L"FILE", report.fileName}}) +
           L"\n\n" + localization::Text(L"config.salvage.keep_effect");
}

} // namespace

void AddIssues(Report& report, const json_salvage::Result& salvaged,
               const std::vector<std::string>& unknownKeys) {
    for (const auto& found : salvaged.issues) {
        IssueKind kind = IssueKind::BrokenText;
        switch (found.kind) {
        case json_salvage::IssueKind::UnreadableValue: kind = IssueKind::UnreadableValue; break;
        case json_salvage::IssueKind::BrokenText: kind = IssueKind::BrokenText; break;
        case json_salvage::IssueKind::MissingComma: kind = IssueKind::MissingComma; break;
        case json_salvage::IssueKind::MissingOpenBrace: kind = IssueKind::MissingOpenBrace; break;
        case json_salvage::IssueKind::Truncated: kind = IssueKind::Truncated; break;
        }
        report.issues.push_back({kind, found.line, found.key, found.keptLine});
    }
    for (const auto& key : unknownKeys) {
        std::size_t line = 0;
        for (const auto& field : salvaged.fields) {
            if (field.key == key) {
                line = field.line;
                break;
            }
        }
        report.issues.push_back({IssueKind::Unknown, line, key, 0});
    }
    std::stable_sort(report.issues.begin(), report.issues.end(),
                     [](const Issue& a, const Issue& b) { return a.line < b.line; });
}

Choice Ask(const Report& report) {
    // The main window is not shown yet; waiting here is not an absent UI.
    ScopedStartupUserDecision waiting;
    const std::wstring title = localization::Text(L"config.salvage.title");
    if (IsUiAutomationEnabled()) {
        // Non-interactive runs must not block on a modal question.  Keep is
        // the answer that changes nothing.
        ShowConfigurationMessage(nullptr, title, Describe(report) + L"\n\n" +
                                 localization::Text(L"config.salvage.kept_automation"),
                                 SoftNoticeKind::Warning);
        return Choice::Keep;
    }
    SilentDialogOptions options;
    options.title = title;
    options.message = Describe(report);
    options.kind = SoftNoticeKind::Warning;
    options.buttons = SilentDialogButtons::YesNo;
    options.yesLabel = localization::Text(L"config.salvage.rebuild");
    options.noLabel = localization::Text(L"config.salvage.keep");
    options.defaultResult = SilentDialogResult::No;
    options.escapeResult = SilentDialogResult::No;
    options.paths.push_back({localization::Text(L"config.salvage.path_file"), report.path.wstring()});
    if (!report.backupPath.empty()) {
        options.paths.push_back({localization::Text(L"config.salvage.path_backup"), report.backupPath.wstring()});
    }
    options.additionalInformation = DescribeChoices(report);
    return ShowSilentDialog(nullptr, options) == SilentDialogResult::Yes ? Choice::Rebuild : Choice::Keep;
}

void ShowRebuildFailure(const Report& report, const std::filesystem::path& backup,
                        const std::wstring& reason) {
    std::wstring text = backup.empty()
        ? localization::Format(L"config.salvage.backup_failed", {{L"FILE", report.fileName}})
        : localization::Format(L"config.salvage.write_failed",
                               {{L"FILE", report.fileName}, {L"PATH", backup.wstring()}});
    if (!reason.empty()) text += L"\n\n" + reason;
    ShowConfigurationMessage(nullptr, localization::Text(L"config.salvage.title"), text, SoftNoticeKind::Warning);
}

} // namespace config_salvage
