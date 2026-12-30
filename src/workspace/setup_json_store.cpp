#include "core/app_core.h"

#include "core/atomic_write.h"
#include "core/browser_handoff.h"
#include "core/config_json_values.h"
#include "core/fault_injection.h"
#include "core/json_fields.h"
#include "core/json_salvage.h"
#include "core/json_string.h"
#include "core/localization.h"
#include "core/path_safety.h"
#include "core/preview_trace.h"
#include "core/setup_json_policy.h"
#include "core/text_encoding.h"
#include "core/ui_notify.h"
#include "core/utf8_file_read.h"
#include "core/workspace_layout.h"
#include "diagnostics/normal_operations.h"
#include "lecture_order/priority_policy.h"
#include "workspace/config_salvage_prompt.h"
#include "workspace/managed_config_write.h"
#include "workspace/setup_workspace_path.h"
#include "workspace/workspace_config_io.h"
#include "workspace/workspace_config_json.h"
#include "workspace/workspace_write_lock.h"

#include <algorithm>
#include <fstream>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <utility>

using config_json_values::ParseJsonIntField;
using json_fields::FindJsonFieldValueRange;
using json_fields::ParseJsonArrayElements;
using json_fields::ParseJsonStringArrayField;
using json_fields::ParseJsonStringField;
using json_fields::ParseJsonStringToken;
using json_fields::ParseJsonValueLite;
using json_fields::ReplaceOrInsertJsonArrayField;
using json_fields::ReplaceOrInsertJsonStringField;
using json_fields::SkipJsonWhitespace;

static constexpr std::uint64_t kMaxSetupJsonBytes = browser_handoff::kSetupMaxBytes;

namespace {
static std::wstring g_pendingStartupNoticeText;
static SoftNoticeKind g_pendingStartupNoticeKind = SoftNoticeKind::Info;
}

static void QueuePendingStartupNotice(const std::wstring& text, SoftNoticeKind kind) {
    g_pendingStartupNoticeText = text;
    g_pendingStartupNoticeKind = kind;
}

static std::string ReadTextFileUtf8(const std::filesystem::path& p) {
    std::ifstream ifs(p, std::ios::binary);
    if (!ifs) return {};
    ifs.seekg(0, std::ios::end);
    std::streamsize size = ifs.tellg();
    ifs.seekg(0, std::ios::beg);
    std::string buf(static_cast<size_t>(size), '\0');
    ifs.read(buf.data(), size);
    if (buf.size() >= 3 && static_cast<unsigned char>(buf[0]) == 0xEF &&
        static_cast<unsigned char>(buf[1]) == 0xBB && static_cast<unsigned char>(buf[2]) == 0xBF) {
        buf.erase(0, 3);
    }
    return text_encoding::DecodeUtf8Strict(buf).has_value() ? buf : std::string{};
}

static std::filesystem::path SetupBackupName(const std::filesystem::path& source, unsigned int index) {
    const auto name = source.filename().wstring() + L".unreadable";
    return source.parent_path() / (index == 0 ? name : name + L"." + std::to_wstring(index));
}

// Where BackupCorruptSetupJson would put its copy now (display only).
static std::filesystem::path PlannedSetupBackupPath(const std::filesystem::path& setup) {
    const auto source = setup.lexically_normal();
    for (unsigned int index = 0; index <= 999; ++index) {
        auto dest = SetupBackupName(source, index);
        if (!PathExistsWin32(dest)) return dest;
    }
    return {};
}

[[nodiscard]] static std::filesystem::path BackupCorruptSetupJson(const std::filesystem::path& exeDir,
                                                                 const std::filesystem::path& setup) {
    // Runs only after the user chose to rebuild.  Copies a local setup beside
    // the exe; the original stays in place until the rebuilt file replaces it
    // atomically.  No directory creation and no replacement of old recovery
    // files.  An empty result means no copy was made.
    try {
        if (!exeDir.is_absolute() || !setup.is_absolute() ||
            IsUncPath(exeDir) || IsUncPath(setup)) return {};
        const auto dir = exeDir.lexically_normal();
        const auto source = setup.lexically_normal();
        if (source.parent_path() != dir || source.filename().empty()) return {};
        for (auto ancestor = dir; !ancestor.empty(); ancestor = ancestor.parent_path()) {
            DWORD attrs = INVALID_FILE_ATTRIBUTES;
            if (!TryGetPathAttributesWin32(ancestor, &attrs) ||
                (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0 ||
                (attrs & FILE_ATTRIBUTE_REPARSE_POINT) != 0) return {};
            if (ancestor == ancestor.parent_path()) break;
        }
        DWORD attrs = INVALID_FILE_ATTRIBUTES;
        if (!TryGetPathAttributesWin32(source, &attrs) ||
            (attrs & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) != 0) return {};
        std::string original;
        if (!ReadFileBytesWin32(source, original)) return {};
        const auto sourceWin32 = ToExtendedWin32PathIfAbsoluteLocal(source);
        for (unsigned int index = 0; index <= 999; ++index) {
            auto dest = SetupBackupName(source, index);
            const auto destWin32 = ToExtendedWin32PathIfAbsoluteLocal(dest);
            // bFailIfExists decides collisions, including concurrent creators,
            // so an earlier recovery copy is never replaced.
            if (!CopyFileW(sourceWin32.c_str(), destWin32.c_str(), TRUE)) {
                const DWORD error = GetLastError();
                if (error != ERROR_ALREADY_EXISTS && error != ERROR_FILE_EXISTS) return {};
                continue;
            }
            HANDLE copy = CreateFileW(destWin32.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                                      FILE_ATTRIBUTE_NORMAL, nullptr);
            if (copy == INVALID_HANDLE_VALUE) return {};
            const bool flushed = FlushFileBuffers(copy) != FALSE;
            CloseHandle(copy);
            std::string copied;
            if (!flushed || !ReadFileBytesWin32(dest, copied) || copied != original) return {};
            return dest;
        }
    } catch (const std::exception&) {
        return {};
    }
    return {};
}

static bool SetupJsonHasUnknownTopLevelFields(const std::string& json,
                                               std::vector<std::string>* outUnknown = nullptr) {
    if (outUnknown) outUnknown->clear();
    bool found = false;
    for (const auto& key : json_fields::CollectTopLevelJsonObjectKeys(json)) {
        if (setup_json_policy::IsKnownTopLevelField(key)) continue;
        found = true;
        if (outUnknown) outUnknown->push_back(key);
    }
    return found;
}

static std::wstring SetupJsonAutoUpdateBlockedReason(
    setup_json_policy::AutoUpdateDecision decision,
    const std::wstring& readErr = L"",
    const std::vector<std::string>& unknownFields = {}) {
    switch (decision) {
    case setup_json_policy::AutoUpdateDecision::Allow:
        return L"";
    case setup_json_policy::AutoUpdateDecision::BlockReadFailure:
        return readErr.empty()
                   ? localization::Text(L"setup.auto_update.read_failed")
                   : localization::Format(L"setup.auto_update.read_failed_detail", {{L"ERROR", readErr}});
    case setup_json_policy::AutoUpdateDecision::BlockInvalidJson:
        return localization::Text(L"setup.auto_update.invalid_json");
    case setup_json_policy::AutoUpdateDecision::BlockMissingWorkspaceRoot:
        return localization::Text(L"setup.auto_update.workspace_root_missing");
    case setup_json_policy::AutoUpdateDecision::BlockUnknownTopLevelField: {
        std::wstring reason = localization::Text(L"setup.auto_update.unknown_fields");
        const size_t limit = std::min<size_t>(unknownFields.size(), 8);
        for (size_t i = 0; i < limit; ++i) {
            reason += L"\n- " + UTF8ToWide(unknownFields[i]);
        }
        if (unknownFields.size() > limit) reason += L"\n- ...";
        return reason;
    }
    }
    return localization::Text(L"setup.auto_update.blocked");
}

static setup_json_policy::AutoUpdateDecision ResolveSetupJsonAutoUpdateDecision(
    bool readOk,
    const std::string& json,
    const std::optional<std::string>& workspaceRoot,
    std::vector<std::string>* outUnknownFields = nullptr) {
    if (outUnknownFields) outUnknownFields->clear();
    if (!readOk) {
        return setup_json_policy::AutoUpdateDecision::BlockReadFailure;
    }
    const bool validJson = json_fields::IsSyntacticallyValidJsonLite(json);
    std::vector<std::string> unknownFields;
    const bool hasUnknown = validJson && SetupJsonHasUnknownTopLevelFields(json, &unknownFields);
    if (outUnknownFields) *outUnknownFields = unknownFields;
    return setup_json_policy::ResolveAutoUpdateDecision(
        readOk, validJson, workspaceRoot.has_value(), hasUnknown);
}

static bool ReadExistingSetupJsonForAutoUpdate(const std::filesystem::path& setup,
                                               std::string* outJson,
                                               std::wstring* outBlockedReason) {
    if (outJson) outJson->clear();
    if (outBlockedReason) outBlockedReason->clear();
    std::wstring readErr;
    std::string json;
    const bool readOk = utf8_file::ReadLimited(setup, kMaxSetupJsonBytes, &json, &readErr);
    const auto workspaceRoot = readOk ? ParseJsonStringField(json, "workspaceRoot")
                                      : std::optional<std::string>{};
    std::vector<std::string> unknownFields;
    const auto decision = ResolveSetupJsonAutoUpdateDecision(
        readOk, json, workspaceRoot, &unknownFields);
    if (!setup_json_policy::AllowsAutoUpdate(decision)) {
        if (outBlockedReason) {
            *outBlockedReason = SetupJsonAutoUpdateBlockedReason(decision, readErr, unknownFields);
        }
        return false;
    }
    if (outJson) *outJson = std::move(json);
    return true;
}

static std::filesystem::path DefaultWorkspaceRootPath(const std::filesystem::path& exeDir) {
    return exeDir / L"workspace";
}

static std::filesystem::path ResolveSetupJsonPath(const std::filesystem::path& exeDir) {
    return browser_handoff::SetupPath(exeDir);
}

// Keep the former name readable during the one-way migration.  Never remove it:
// an older installed app may still rely on it, and preserving it avoids losing a
// user's last known-good setup if the new file cannot be written.
static std::filesystem::path LegacySetupJsonPath(const std::filesystem::path& exeDir) {
    return exeDir / L"pdf_workspace_setup.json";
}

static std::optional<std::filesystem::path> CurrentExecutableDirectoryForSetup() {
    std::vector<wchar_t> buffer(512, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return std::nullopt;
        if (length < buffer.size() - 1) {
            return std::filesystem::path(std::wstring(buffer.data(), length)).parent_path();
        }
        if (buffer.size() >= 32768) return std::nullopt;
        buffer.resize(buffer.size() * 2, L'\0');
    }
}

static bool ValidateSetupJsonForWrite(const std::string& json) {
    if (!json_fields::IsSyntacticallyValidJsonLite(json)) return false;
    const auto workspaceRoot = ParseJsonStringField(json, "workspaceRoot");
    std::vector<std::string> unknownFields;
    const auto decision = ResolveSetupJsonAutoUpdateDecision(
        true, json, workspaceRoot, &unknownFields);
    return setup_json_policy::AllowsAutoUpdate(decision);
}

static bool AtomicWriteSetupJsonIfValid(const std::filesystem::path& setup,
                                        const std::string& json,
                                        std::wstring* outErr = nullptr,
                                        const std::filesystem::path& workspaceRoot = {}) {
    if (outErr) outErr->clear();
    if (!ValidateSetupJsonForWrite(json)) {
        if (outErr) *outErr = localization::Text(L"setup.json.unsafe_content");
        return false;
    }
    auto observationRoot = workspaceRoot;
    if (observationRoot.empty()) if (const auto configured = ParseJsonStringField(json, "workspaceRoot")) {
        observationRoot = UTF8ToWide(*configured);
        // Evidence is written below this root, so a network root must not become
        // a local folder of the same name. Without a root nothing is recorded there.
        if (HasNetworkOrDevicePrefix(observationRoot.native())) observationRoot.clear();
        else if (observationRoot.is_relative()) observationRoot = setup.parent_path() / observationRoot;
    }
    write_checks::NormalOperation observation(observationRoot, setup);
    std::wstring err;
    if (!atomic_write::AtomicWriteUtf8(setup, json, /*preferredTempDir=*/setup.parent_path(), &err)) {
        if (outErr) *outErr = err;
        return false;
    }
    std::wstring readErr;
    std::string reread;
    if (!utf8_file::ReadLimited(setup, kMaxSetupJsonBytes, &reread, &readErr) || reread != json ||
        !ValidateSetupJsonForWrite(reread)) {
        if (outErr) {
            *outErr = readErr.empty() ? localization::Text(L"setup.json.verify_failed")
                                      : localization::Text(L"setup.json.verify_failed_detail") + readErr;
        }
        return false;
    }
    observation.Success();
    return true;
}


static bool WriteSetupJsonFile(const std::filesystem::path& setup,
                              const std::filesystem::path& exeDir,
                              const std::filesystem::path& workspaceRoot) {
    const auto storedRoot = setup_workspace_path::ForStorage(exeDir, workspaceRoot);
    std::ostringstream oss;
    oss << "{\n";
    oss << "  \"workspaceRootMode\": \"" << storedRoot.Mode() << "\",\n";
    oss << "  \"workspaceRoot\": \"" << json_string::Escape(WideToUTF8(storedRoot.path.wstring())) << "\",\n";
    oss << "  \"tempExternalLectureDirs\": [],\n";
    oss << DefaultAnnotToolUiSetupJsonFields();
    oss << "}\n";
    std::string json = oss.str();
    SaveOperationGuard guard;
    std::wstring err;
    return AtomicWriteSetupJsonIfValid(setup, json, &err, workspaceRoot);
}

static std::wstring ToExtendedWin32PathIfAbsolute(const std::filesystem::path& p) {
    std::wstring s = p.wstring();
    if (s.empty()) return s;
    if (s.rfind(L"\\\\?\\", 0) == 0) return s;
    if (s.size() >= 2 && s[1] == L':') {
        return L"\\\\?\\" + s;
    }
    if (s.rfind(L"\\\\", 0) == 0) {
        // UNC: \\server\share -> \\?\UNC\server\share
        return L"\\\\?\\UNC\\" + s.substr(2);
    }
    return s;
}

static bool VerifySetupJsonStillExistsReadableImpl(const std::filesystem::path& setupPath, std::wstring* outErr) {
    if (outErr) outErr->clear();
    if (setupPath.empty()) {
        if (outErr) *outErr = L"invalid path";
        return false;
    }
    std::error_code ec;
    if (!std::filesystem::exists(setupPath, ec) || ec || !std::filesystem::is_regular_file(setupPath, ec) || ec) {
        if (outErr) *outErr = L"file not found";
        return false;
    }
    std::wstring openPath = ToExtendedWin32PathIfAbsolute(setupPath);
    HANDLE h = CreateFileW(openPath.c_str(),
                           GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr,
                           OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL,
                           nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = atomic_write::Win32ErrorMessage(GetLastError());
        return false;
    }
    CloseHandle(h);
    return true;
}

static bool g_hasPendingSetupJsonExistenceCheck = false;
static std::wstring g_pendingSetupJsonExistenceCheckPath;

std::optional<std::wstring> ConsumePendingSetupJsonExistenceCheckPath() {
    if (!g_hasPendingSetupJsonExistenceCheck || g_pendingSetupJsonExistenceCheckPath.empty()) return std::nullopt;
    g_hasPendingSetupJsonExistenceCheck = false;
    std::wstring out = g_pendingSetupJsonExistenceCheckPath;
    g_pendingSetupJsonExistenceCheckPath.clear();
    return out;
}

bool VerifySetupJsonStillExistsReadable(const std::filesystem::path& setupPath, std::wstring* outErr) {
    return VerifySetupJsonStillExistsReadableImpl(setupPath, outErr);
}

static bool EnsureDefaultSetupJson(const std::filesystem::path& exeDir,
                                   const std::filesystem::path& setup,
                                   std::wstring* outError) {
    std::error_code setupEc;
    if (std::filesystem::exists(setup, setupEc) && !setupEc) return true;
    if (setupEc) {
        if (outError) {
            *outError = localization::Text(L"setup.json.check_failed") + setup.wstring() +
                        localization::Text(L"setup.json.reason_label") + UTF8ToWide(setupEc.message());
        }
        return false;
    }
    const std::filesystem::path legacy = LegacySetupJsonPath(exeDir);
    std::error_code legacyEc;
    if (std::filesystem::exists(legacy, legacyEc) && !legacyEc) {
        std::string legacyJson;
        std::wstring legacyReason;
        if (!ReadExistingSetupJsonForAutoUpdate(legacy, &legacyJson, &legacyReason) ||
            !AtomicWriteSetupJsonIfValid(setup, legacyJson, &legacyReason)) {
            if (outError) {
                *outError = localization::Text(L"setup.json.migrate_failed");
                *outError += localization::Text(L"setup.json.old_file") + legacy.wstring();
                *outError += localization::Text(L"setup.json.new_file") + setup.wstring();
                if (!legacyReason.empty()) *outError += localization::Text(L"setup.json.reason_label") + legacyReason;
            }
            return false;
        }
        return true;
    }
    {
        std::wstring perr;
        if (!TryWriteTempDeleteOnCloseFile(exeDir, &perr)) {
            if (outError) {
                *outError = localization::Text(L"setup.json.folder_not_writable");
                *outError += exeDir.wstring();
                *outError += localization::Text(L"setup.json.check_access");
                *outError += localization::Text(L"setup.json.antivirus_hint");
                if (!perr.empty()) *outError += L"\n\n" + perr;
            }
            return false;
        }
    }
    std::filesystem::path root = DefaultWorkspaceRootPath(exeDir);
    std::error_code ec;
    if (!std::filesystem::exists(root, ec)) {
        std::filesystem::create_directories(root, ec);
    }
    if (ec || !std::filesystem::exists(root, ec)) {
        if (outError) {
            *outError = g_config.studentMode ? localization::Text(L"setup.json.lecture_folder_failed")
                                             : localization::Text(L"setup.json.parent_folder_failed");
            *outError += root.wstring();
            *outError += localization::Text(L"setup.json.check_access");
        }
        return false;
    }
    if (!WriteSetupJsonFile(setup, exeDir, root)) {
        if (outError) {
            *outError = localization::Text(L"setup.json.create_failed") + L"\n\n";
            *outError += setup.wstring();
            *outError += localization::Text(L"setup.json.check_access");
        }
        return false;
    }
    // Best-effort: remember for delayed verification on the main window.
    g_hasPendingSetupJsonExistenceCheck = true;
    g_pendingSetupJsonExistenceCheckPath = setup.wstring();
    std::filesystem::path wsjson = root / L"workspace.json";
    if (!std::filesystem::exists(wsjson, ec)) {
        WorkspaceConfig cfg = DefaultWorkspaceConfig();
        cfg.classesDir = root.filename().wstring();
        SaveWorkspaceConfig(root.wstring(), cfg);
    }
    return true;
}

static bool ReplaceOrInsertJsonStringFieldAfter(std::string& json,
                                                const std::string& key,
                                                const std::string& value,
                                                const std::string& anchorKey);
static bool ReplaceOrInsertJsonArrayFieldAfter(std::string& json,
                                               const std::string& key,
                                               const std::string& newArrayJson,
                                               const std::string& anchorKey);

bool ConsumePendingStartupNotice(std::wstring* outText, SoftNoticeKind* outKind) {
    if (g_pendingStartupNoticeText.empty()) return false;
    if (outText) *outText = g_pendingStartupNoticeText;
    if (outKind) *outKind = g_pendingStartupNoticeKind;
    g_pendingStartupNoticeText.clear();
    g_pendingStartupNoticeKind = SoftNoticeKind::Info;
    return true;
}

std::optional<std::wstring> LoadSetupWorkspaceRoot() {
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) {
        QueuePendingStartupNotice(localization::Text(L"setup.json.exe_path_failed"), SoftNoticeKind::Error);
        return std::nullopt;
    }
    std::filesystem::path setup = ResolveSetupJsonPath(*exeDir);
    const std::filesystem::path defaultRoot = DefaultWorkspaceRootPath(*exeDir);
    std::wstring setupErr;
    if (!EnsureDefaultSetupJson(*exeDir, setup, &setupErr)) {
        if (setupErr.empty()) {
            setupErr = localization::Text(L"setup.json.create_failed");
        }
        QueuePendingStartupNotice(setupErr, SoftNoticeKind::Error);
        return std::nullopt;
    }
    write_checks::NormalOperation setupRead(defaultRoot, setup, write_checks::Kind::SetupRead, setup);
    setupRead.Failure(ERROR_INVALID_DATA);
    std::wstring readErr;
    std::string json;
    const bool readOk = utf8_file::ReadLimited(setup, kMaxSetupJsonBytes, &json, &readErr);

    // Read what can be read.  The file is never moved or rewritten here
    // without the user's decision.
    config_salvage::Report report;
    report.fileName = setup.filename().wstring();
    report.path = setup;
    std::string usable;
    bool needsDecision = false;
    if (!readOk) {
        setupRead.Failure(ERROR_READ_FAULT);
        report.readFailed = true;
        report.readError = readErr;
        needsDecision = true;
    }
    // Read field by field to know where each field and problem is.
    const auto salvaged = json_salvage::SalvageTopLevelObject(json);
    if (readOk) {
        if (json_fields::IsSyntacticallyValidJsonLite(json)) {
            usable = json;
        } else {
            usable = json_salvage::BuildObject(salvaged.fields);
            needsDecision = true;
        }
    }
    std::vector<std::string> setupUnknownFields;
    if (!usable.empty() && SetupJsonHasUnknownTopLevelFields(usable, &setupUnknownFields)) needsDecision = true;
    if (!usable.empty()) {
        const std::size_t fieldCount = json_fields::CollectTopLevelJsonObjectKeys(usable).size();
        report.readableCount = fieldCount - std::min(fieldCount, setupUnknownFields.size());
        config_salvage::AddIssues(report, salvaged, setupUnknownFields);
    }
    if (!ParseJsonStringField(usable, "workspaceRoot")) {
        needsDecision = true;
        report.extraNote = localization::Format(L"config.salvage.setup_default_root",
                                                {{L"ROOT", defaultRoot.wstring()}});
    }

    bool setupAutoUpdateAllowed = !needsDecision;
    if (needsDecision) {
        report.backupPath = PlannedSetupBackupPath(setup);
        if (config_salvage::Ask(report) == config_salvage::Choice::Rebuild) {
            // Keep the known fields that were read; record the default
            // workspace when workspaceRoot itself could not be read.
            std::vector<json_salvage::Field> kept;
            const bool hasRoot = ParseJsonStringField(usable, "workspaceRoot").has_value();
            for (auto& field : json_salvage::SalvageTopLevelObject(usable).fields) {
                if (!setup_json_policy::IsKnownTopLevelField(field.key)) continue;
                if (!hasRoot && field.key == "workspaceRootMode") continue;
                kept.push_back(std::move(field));
            }
            if (!hasRoot) {
                const auto storedRoot = setup_workspace_path::ForStorage(*exeDir, defaultRoot);
                kept.insert(kept.begin(), {
                    {"workspaceRootMode", "\"" + std::string(storedRoot.Mode()) + "\""},
                    {"workspaceRoot", "\"" + json_string::Escape(WideToUTF8(storedRoot.path.wstring())) + "\""}});
            }
            const std::string rebuilt = json_salvage::BuildObject(kept);
            const auto backup = BackupCorruptSetupJson(*exeDir, setup);
            std::wstring writeErr;
            if (backup.empty()) {
                config_salvage::ShowRebuildFailure(report, {}, L"");
            } else if (!AtomicWriteSetupJsonIfValid(setup, rebuilt, &writeErr)) {
                config_salvage::ShowRebuildFailure(report, backup, writeErr);
            } else {
                usable = rebuilt;
                setupAutoUpdateAllowed = true;
            }
        }
    }
    json = usable;

    if (!json.empty()) {
        LoadAnnotToolUiConfigFromSetupJson(json);
    }
    auto ws = ParseJsonStringField(json, "workspaceRoot");
    if (!ws) {
        // The user was told that the default workspace is used this time.
        return defaultRoot.wstring();
    }
    std::filesystem::path root = UTF8ToWide(*ws);

    // Judge the stored text before joining it or calling any file function: an
    // existence check may contact a server, and joining would turn it into an
    // unrelated local folder. The setup file itself is left as it is.
    if (HasNetworkOrDevicePrefix(root.native())) {
        QueuePendingStartupNotice(localization::Text(L"ui.layout.7f0f004af1ba"), SoftNoticeKind::Warning);
        return defaultRoot.wstring();
    }
    if (root.is_relative()) {
        root = *exeDir / root;
    }
    // ディレクトリが存在しなくても作成しない（ここでcreate_directoriesしない）
    std::error_code ec;
    std::filesystem::path canonical = std::filesystem::weakly_canonical(root, ec);
    if (!ec && !canonical.empty()) {
        root = canonical;
    }

    std::error_code existsEc;
    bool rootExists = std::filesystem::exists(root, existsEc);
    if (existsEc) rootExists = false;
    if (!rootExists) {
        if (auto fallback = setup_workspace_path::FindFallback(*exeDir, root)) {
            std::wstring message = g_config.studentMode
                ? localization::Text(L"setup.json.lecture_folder_switched")
                : localization::Text(L"setup.json.parent_folder_switched");
            message += localization::Text(L"setup.json.configured_label") + root.wstring() + L"\n";
            message += localization::Text(L"setup.json.used_label") + fallback->wstring();
            QueuePendingStartupNotice(message, SoftNoticeKind::Warning);
            root = *fallback;
        } else {
            std::wstring message = g_config.studentMode ? localization::Text(L"setup.json.lecture_folder_missing")
                                                        : localization::Text(L"setup.json.parent_folder_missing");
            message += root.wstring();
            QueuePendingStartupNotice(message, SoftNoticeKind::Warning);
        }
    }

    setupRead.SetWorkspaceRoot(root);
    setupRead.Success(); // Parsed setup, not merely a successful fallback startup.

    // setup.jsonのworkspaceRootを相対/絶対で自動更新
    const auto storedRoot = setup_workspace_path::ForStorage(*exeDir, root);
    const auto desiredPath = WideToUTF8(storedRoot.path.wstring());
    const char* desiredMode = storedRoot.Mode();
    std::string newJson = json;
    bool changed = false;
    if (*ws != desiredPath) {
        changed |= ReplaceOrInsertJsonStringField(newJson, "workspaceRoot", desiredPath);
    }
    changed |= ReplaceOrInsertJsonStringFieldAfter(newJson, "workspaceRootMode", desiredMode, "workspaceRoot");
    if (changed && setupAutoUpdateAllowed) {
        SaveOperationGuard guard;
        std::wstring werr;
        if (!newJson.empty()) {
            AtomicWriteSetupJsonIfValid(setup, newJson, &werr);
        }
    }

    // workspace.jsonのclassdirチェック・更新
    std::filesystem::path wsjson = root / L"workspace.json";
    if (std::filesystem::exists(wsjson)) {
        std::wstring workspaceReadErr;
        std::string wsjson_str;
        // A workspace.json that is not fully readable, or holds fields this
        // version cannot interpret, is left as it is: loading the workspace
        // shows it to the user, who decides whether it is rebuilt.
        if (!utf8_file::ReadLimited(wsjson, workspace_config_json::kMaxWorkspaceJsonBytes, &wsjson_str, &workspaceReadErr) ||
            !workspace_config_json::LooksLikeWorkspaceJson(wsjson_str) ||
            workspace_config_json::WorkspaceJsonHasUnknownTopLevelFields(wsjson_str, nullptr)) {
            return root.wstring();
        }
        auto classdir = ParseJsonStringField(wsjson_str, "classesDir");
        std::wstring setupClassdir = root.filename();
        if (classdir && UTF8ToWide(*classdir) != setupClassdir) {
            // workspace.jsonのclassesDirをsetupのディレクトリ名に更新
            std::string newWsjson = wsjson_str;
            if (ReplaceOrInsertJsonStringField(newWsjson, "classesDir", WideToUTF8(setupClassdir)) &&
                json_fields::IsSyntacticallyValidJsonLite(newWsjson)) {
                std::wstring werr;
                if (workspace_config::AtomicWriteUtf8WithWorkspaceDirs(wsjson, newWsjson, root, &werr)) {
                    ShowSoftNotice(g_hMainWnd,
                                      localization::Text(L"setup.workspace.classes_dir_updated"),
                                      SoftNoticeKind::Info);
                }
            }
        }
    }

    return root.wstring();
}

// ワークスペースを開く時にsetup.jsonを書き換える関数
void UpdateSetupJsonWorkspaceRoot(const std::wstring& newRoot) {
    if (newRoot.empty()) return;
    // No-network requirement: never persist UNC/device-prefix workspace roots.
    if (HasNetworkOrDevicePrefix(newRoot)) return;
    bool isReparse = false;
    if (TryIsReparsePointNoFollow(std::filesystem::path(newRoot), isReparse) && isReparse) return;
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) return;
    std::filesystem::path setup = ResolveSetupJsonPath(*exeDir);
    std::error_code setupEc;
    if (!std::filesystem::exists(setup, setupEc) && !setupEc) {
        // This also performs the no-delete legacy migration before updating
        // workspaceRoot below.
        if (!EnsureDefaultSetupJson(*exeDir, setup, nullptr)) return;
    }
    std::string json;
    std::wstring blockedReason;
    if (!ReadExistingSetupJsonForAutoUpdate(setup, &json, &blockedReason)) {
        if (!blockedReason.empty()) {
            blockedReason += localization::Text(L"setup.json.keep_workspace");
            ShowSoftNotice(g_hMainWnd, blockedReason, SoftNoticeKind::Warning);
        }
        return;
    }
    auto ws = ParseJsonStringField(json, "workspaceRoot");
    const auto storedRoot = setup_workspace_path::ForStorage(*exeDir, std::filesystem::path(newRoot));
    const auto desiredPath = WideToUTF8(storedRoot.path.wstring());
    const char* desiredMode = storedRoot.Mode();
    if (!ws || *ws != desiredPath) {
        std::string newJson = json;
        ReplaceOrInsertJsonStringField(newJson, "workspaceRoot", desiredPath);
        ReplaceOrInsertJsonStringFieldAfter(newJson, "workspaceRootMode", desiredMode, "workspaceRoot");
        if (!newJson.empty()) {
            SaveOperationGuard guard;
            std::wstring werr;
            AtomicWriteSetupJsonIfValid(setup, newJson, &werr);
        }
        return;
    }
    std::string newJson = json;
    if (ReplaceOrInsertJsonStringFieldAfter(newJson, "workspaceRootMode", desiredMode, "workspaceRoot")) {
        if (!newJson.empty()) {
            SaveOperationGuard guard;
            std::wstring werr;
            AtomicWriteSetupJsonIfValid(setup, newJson, &werr);
        }
    }
}

std::vector<std::wstring> LoadSetupTempExternalLectureDirs() {
    std::vector<std::wstring> result;
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) return result;
    std::filesystem::path setup = ResolveSetupJsonPath(*exeDir);
    std::error_code setupEc;
    if (!std::filesystem::exists(setup, setupEc) && !setupEc) {
        const std::filesystem::path legacy = LegacySetupJsonPath(*exeDir);
        std::error_code legacyEc;
        if (!std::filesystem::exists(legacy, legacyEc) || legacyEc) return result;
        setup = legacy;
    }
    std::string json = ReadTextFileUtf8(setup);
    if (json.empty()) return result;
    auto entries = ParseJsonStringArrayField(json, "tempExternalLectureDirs");
    result.reserve(entries.size());
    for (const auto& item : entries) {
        if (item.empty()) continue;
        std::filesystem::path p = UTF8ToWide(item);
        if (HasNetworkOrDevicePrefix(p.native())) continue; // before joining: see path_safety.h
        if (p.is_relative()) {
            p = *exeDir / p;
        }
        std::wstring w = p.wstring();
        if (HasNetworkOrDevicePrefix(w)) continue; // block UNC/device paths
        bool isReparse = false;
        if (TryIsReparsePointNoFollow(p, isReparse) && isReparse) continue;
        result.push_back(std::move(w));
    }
    return result;
}

static std::string BuildSetupPathArrayJson(const std::filesystem::path& exeDir,
                                           const std::vector<std::wstring>& dirs) {
    std::ostringstream oss;
    oss << "[";
    bool first = true;
    for (const auto& w : dirs) {
        if (w.empty()) continue;
        if (HasNetworkOrDevicePrefix(w)) continue; // block UNC/device paths
        std::filesystem::path p = w;
        bool isReparse = false;
        if (TryIsReparsePointNoFollow(p, isReparse) && isReparse) continue;
        std::string s = WideToUTF8(setup_workspace_path::ForStorage(exeDir, p).path.wstring());
        if (!first) oss << ",";
        oss << "\n    "; // One path per line for direct editing in setup JSON.
        first = false;
        oss << "\"" << json_string::Escape(s) << "\"";
    }
    if (!first) oss << "\n  ";
    oss << "]";
    return oss.str();
}

// The registration list and its priorities are one atomic setup-file update.
// Invalid metadata and capacity exhaustion leave both disk and runtime intact.
[[nodiscard]] static std::optional<lecture_priority::Priorities> ReadTempPriorities(
    const std::string& json, const std::filesystem::path& exeDir) {
    lecture_priority::Priorities result;
    size_t start = 0, end = 0;
    if (FindJsonFieldValueRange(json, "tempExternalLecturePriorities", &start, &end)) {
        if (json[start] != '[') return std::nullopt;
        for (const auto& item : ParseJsonArrayElements(json, "tempExternalLecturePriorities")) {
            const auto path = ParseJsonStringField(item, "path");
            const auto priority = ParseJsonIntField(item, "priority");
            if (!path || path->empty() || !priority || *priority < 0 || *priority > lecture_priority::maximum)
                return std::nullopt;
            auto full = std::filesystem::path(UTF8ToWide(*path));
            if (full.is_relative()) full = exeDir / full;
            if (!result.emplace(lecture_priority::PathKey(full.lexically_normal().wstring()), *priority).second)
                return std::nullopt;
        }
    } else {
        // Legacy registrations receive stable defaults in their stored order.
        for (const auto& path : ParseJsonStringArrayField(json, "tempExternalLectureDirs")) {
            auto full = std::filesystem::path(UTF8ToWide(path));
            if (full.is_relative()) full = exeDir / full;
            const auto key = lecture_priority::PathKey(full.lexically_normal().wstring());
            if (result.count(key)) continue;
            const auto next = lecture_priority::Next(g_config.lecturePriorities, result);
            // Keep legacy rows editable even if their count exceeds the new
            // default range; only new registrations require a free value.
            if (!next) continue;
            result.emplace(key, *next);
        }
    }
    return result;
}

std::map<std::wstring, int> LoadSetupTempExternalLecturePriorities() {
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) return {};
    auto path = ResolveSetupJsonPath(*exeDir);
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) && !ec) path = LegacySetupJsonPath(*exeDir);
    const auto parsed = ReadTempPriorities(ReadTextFileUtf8(path), *exeDir);
    return parsed.value_or(lecture_priority::Priorities{});
}

bool PersistSetupTempExternalLectureDirs(const std::vector<std::wstring>& dirs,
                                         std::wstring* outError,
                                         const std::map<std::wstring, int>* priorities) {
    if (outError) outError->clear();
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) {
        if (outError) *outError = localization::Text(L"setup.json.exe_folder_failed");
        return false;
    }
    std::filesystem::path setup = ResolveSetupJsonPath(*exeDir);
    std::string json;
    std::error_code existsEc;
    const bool setupExists = std::filesystem::exists(setup, existsEc) && !existsEc;
    if (setupExists) {
        std::wstring blockedReason;
        if (!ReadExistingSetupJsonForAutoUpdate(setup, &json, &blockedReason)) {
            if (!blockedReason.empty()) {
                blockedReason += localization::Text(L"setup.json.keep_temp_paths");
                ShowSoftNotice(g_hMainWnd, blockedReason, SoftNoticeKind::Warning);
            }
            if (outError) *outError = blockedReason.empty()
                ? localization::Text(L"setup.json.update_unsafe") : blockedReason;
            return false;
        }
    } else {
        std::wstring migrationError;
        if (!EnsureDefaultSetupJson(*exeDir, setup, &migrationError)) {
            if (outError) *outError = migrationError;
            return false;
        }
        json = ReadTextFileUtf8(setup);
        if (json.empty()) {
            if (outError) *outError = localization::Text(L"setup.json.read_new_failed");
            return false;
        }
    }

    auto storedPriorities = ReadTempPriorities(json, *exeDir);
    if (!storedPriorities) {
        if (outError) *outError = localization::Text(L"lecture_order.invalid_stored_priorities");
        return false;
    }
    lecture_priority::Priorities retained;
    const auto& sourcePriorities = priorities ? *priorities : *storedPriorities;
    const auto keyForPath = [&](const std::wstring& value) {
        auto full = std::filesystem::path(value);
        if (full.is_relative()) full = *exeDir / full;
        return lecture_priority::PathKey(full.lexically_normal().wstring());
    };
    std::set<std::wstring> before;
    for (const auto& path : ParseJsonStringArrayField(json, "tempExternalLectureDirs")) {
        auto full = std::filesystem::path(UTF8ToWide(path));
        if (full.is_relative()) full = *exeDir / full;
        before.insert(lecture_priority::PathKey(full.lexically_normal().wstring()));
    }
    // Retain all assigned values before allocating, including paths later in
    // the input. Existing registrations and explicit manual ties are preserved.
    for (const auto& path : dirs) {
        const auto key = keyForPath(path);
        if (!before.count(key)) continue; // A re-added path receives a fresh default.
        if (const auto it = sourcePriorities.find(key); it != sourcePriorities.end()) {
            if (it->second < 0 || it->second > lecture_priority::maximum) {
                if (outError) *outError = localization::Text(L"lecture_order.invalid_priority");
                return false;
            }
            retained[key] = it->second;
        }
    }
    for (const auto& path : dirs) {
        const auto key = keyForPath(path);
        if (before.count(key) || retained.count(key)) continue;
        const auto next = lecture_priority::Next(g_config.lecturePriorities, retained);
        if (!next) {
            if (outError) *outError = localization::Text(L"lecture_order.no_free_priority");
            return false;
        }
        retained[key] = *next;
    }
    std::ostringstream priorityJson;
    priorityJson << "[";
    bool firstPriority = true;
    std::set<std::wstring> written;
    for (const auto& path : dirs) {
        const auto key = keyForPath(path);
        if (!written.insert(key).second) continue;
        const auto it = retained.find(key);
        if (it == retained.end()) continue;
        if (!firstPriority) priorityJson << ",";
        firstPriority = false;
        priorityJson << "\n    {\"path\":\"" << json_string::Escape(
            WideToUTF8(setup_workspace_path::ForStorage(*exeDir, path).path.wstring()))
            << "\",\"priority\":" << it->second << "}";
    }
    if (!firstPriority) priorityJson << "\n  ";
    priorityJson << "]";
    const bool prioritiesChanged = ReplaceOrInsertJsonArrayFieldAfter(json,
        "tempExternalLecturePriorities", priorityJson.str(), "tempExternalLectureDirs");
    std::string arrayJson = BuildSetupPathArrayJson(*exeDir, dirs);
    bool changed = ReplaceOrInsertJsonArrayFieldAfter(
        json, "tempExternalLectureDirs", arrayJson, "workspaceRoot");
    if (!changed && !prioritiesChanged) return true;
    SaveOperationGuard guard;
    std::wstring werr;
    const bool saved = AtomicWriteSetupJsonIfValid(setup, json, &werr);
    if (!saved && outError) {
        *outError = werr.empty() ? localization::Text(L"setup.json.save_failed") : werr;
    }
    return saved;
}

static bool InsertJsonFieldAfterAnchor(std::string& json,
                                       const std::string& anchorKey,
                                       const std::string& fieldText) {
    size_t anchorStart = 0, anchorEnd = 0;
    if (!FindJsonFieldValueRange(json, anchorKey, &anchorStart, &anchorEnd)) return false;
    size_t pos = anchorEnd;
    while (pos < json.size() && std::isspace(static_cast<unsigned char>(json[pos]))) {
        pos++;
    }
    bool hasComma = (pos < json.size() && json[pos] == ',');
    if (hasComma) {
        size_t insertPos = pos + 1;
        std::string insert = "\n" + fieldText + ",";
        json.insert(insertPos, insert);
        return true;
    }
    std::string insert = ",\n" + fieldText;
    json.insert(anchorEnd, insert);
    return true;
}

static bool ReplaceOrInsertJsonArrayFieldAfter(std::string& json,
                                               const std::string& key,
                                               const std::string& newArrayJson,
                                               const std::string& anchorKey) {
    size_t start = 0, end = 0;
    if (FindJsonFieldValueRange(json, key, &start, &end))
        return ReplaceOrInsertJsonArrayField(json, key, newArrayJson);
    std::string field = "  \"" + key + "\": " + newArrayJson;
    if (InsertJsonFieldAfterAnchor(json, anchorKey, field)) return true;
    return ReplaceOrInsertJsonArrayField(json, key, newArrayJson);
}

static bool ReplaceOrInsertJsonStringFieldAfter(std::string& json,
                                                const std::string& key,
                                                const std::string& value,
                                                const std::string& anchorKey) {
    size_t start = 0, end = 0;
    if (FindJsonFieldValueRange(json, key, &start, &end))
        return ReplaceOrInsertJsonStringField(json, key, value);
    std::string field = "  \"" + key + "\": \"" + json_string::Escape(value) + "\"";
    if (InsertJsonFieldAfterAnchor(json, anchorKey, field)) return true;
    return ReplaceOrInsertJsonStringField(json, key, value);
}

bool browser_handoff::SetEnabled(bool enabled) {
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) return false;
    const auto setup = ResolveSetupJsonPath(*exeDir);
    SaveOperationGuard guard;
    std::string json;
    if (!ReadExistingSetupJsonForAutoUpdate(setup, &json, nullptr)) return false;
    const char* value = enabled ? "true" : "false";
    size_t start = 0, end = 0;
    if (FindJsonFieldValueRange(json, kSetupKey, &start, &end)) {
        json.replace(start, end - start, value);
    } else {
        const std::string field = std::string("  \"") + kSetupKey + "\": " + value;
        if (!InsertJsonFieldAfterAnchor(json, "workspaceRoot", field)) return false;
    }
    return AtomicWriteSetupJsonIfValid(setup, json);
}

bool PersistAnnotToolUiConfigToSetupJson(const AnnotToolUiConfigCandidate& preparedConfig) {
    const auto exeDir = CurrentExecutableDirectoryForSetup();
    if (!exeDir) return false;
    std::filesystem::path setup = ResolveSetupJsonPath(*exeDir);

    std::string json;
    std::error_code existsEc;
    const bool setupExists = std::filesystem::exists(setup, existsEc) && !existsEc;
    if (setupExists) {
        std::wstring blockedReason;
        if (!ReadExistingSetupJsonForAutoUpdate(setup, &json, &blockedReason)) {
            if (!blockedReason.empty()) {
                blockedReason += localization::Text(L"setup.json.keep_tool_ui");
                ShowSoftNotice(g_hMainWnd, blockedReason, SoftNoticeKind::Warning);
            }
            return false;
        }
    } else {
        std::filesystem::path root = g_workspaceRoot.empty()
            ? DefaultWorkspaceRootPath(*exeDir)
            : std::filesystem::path(g_workspaceRoot);
        if (!EnsureDefaultSetupJson(*exeDir, setup, nullptr)) return false;
        json = ReadTextFileUtf8(setup);
        if (json.empty()) return false;
    }

    bool changed = UpdateAnnotToolUiSetupJson(json, preparedConfig.order, preparedConfig.states);
    std::filesystem::path root = g_workspaceRoot.empty()
        ? DefaultWorkspaceRootPath(*exeDir)
        : std::filesystem::path(g_workspaceRoot);
    changed |= ReplaceOrInsertJsonStringFieldAfter(
        json, "workspaceRootMode", setup_workspace_path::ForStorage(*exeDir, root).Mode(), "workspaceRoot");
    if (!changed) return true;

    SaveOperationGuard guard;
    std::wstring werr;
    return AtomicWriteSetupJsonIfValid(setup, json, &werr);
}
