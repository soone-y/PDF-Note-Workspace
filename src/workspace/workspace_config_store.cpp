#include "workspace/workspace_config_store.h"

#include "core/app_core.h"
#include "core/cache_dir_policy.h"
#include "core/json_fields.h"
#include "core/json_salvage.h"
#include "core/localization.h"
#include "core/path_safety.h"
#include "core/ui_notify.h"
#include "core/utf8_file_read.h"
#include "core/workspace_layout.h"
#include "core/workspace_write_boundary.h"
#include "diagnostics/normal_operations.h"
#include "workspace/config_salvage_prompt.h"
#include "workspace/managed_config_write.h"
#include "workspace/workspace_config_json.h"
#include "workspace/workspace_write_lock.h"

#include <algorithm>
#include <cwctype>

static constexpr std::uint64_t kMaxPresetJsonBytes = 512ull * 1024ull;    // DoS guard
static bool g_workspaceConfigAutoPersistBlocked = false;
static std::wstring g_workspaceConfigAutoPersistBlockedRootKey;
// All shared UI text comes from the build-selected ID catalog.
// The catalog is immutable after generation; mode-specific overrides are copied below.

static std::filesystem::path MakeDamagedSettingsPath(const std::filesystem::path& dir,
                                                     const std::filesystem::path& original) {
    std::filesystem::path base = original.filename();
    std::wstring baseName = L"escape_" + base.wstring();
    std::filesystem::path candidate = dir / baseName;
    std::error_code ec;
    if (!std::filesystem::exists(candidate, ec)) return candidate;
    for (int i = 1; i <= 999; ++i) {
        std::wstring alt = L"escape_" + std::to_wstring(i) + L"_" + base.wstring();
        candidate = dir / alt;
        if (!std::filesystem::exists(candidate, ec)) return candidate;
    }
    std::wstring fallback = L"escape_" + std::to_wstring(static_cast<unsigned long long>(GetTickCount64())) +
                            L"_" + base.wstring();
    return dir / fallback;
}

// Keeps a copy of workspace.json in __failed__ before the user's rebuild
// replaces it.  The original stays in place until the rebuilt file has been
// written atomically, so a failure at any point leaves a readable file.
static std::filesystem::path BackupWorkspaceJson(const std::filesystem::path& root,
                                                 const std::filesystem::path& path) {
    const auto localRoot = identity_path_scope::LocalPath(root.wstring());
    const auto localPath = identity_path_scope::LocalPath(path.wstring());
    if (!localRoot || !localPath || localPath->parent_path() != *localRoot) return {};

    WorkspaceOperationLock lock(root, nullptr);
    if (!lock.acquired()) return {};
    const auto dir = workspace_layout::Failed(root);
    if (!workspace_write_boundary::Allows(root, path, {}, dir, nullptr)) return {};

    std::error_code ec;
    if (!std::filesystem::is_regular_file(path, ec) || ec) return {};
    std::filesystem::create_directories(dir, ec);
    if (ec) return {};
    const auto dest = MakeDamagedSettingsPath(dir, path);
    if (!workspace_write_boundary::Allows(root, path, {}, dest, nullptr)) return {};

    // bFailIfExists: never replace an earlier recovery copy.
    const std::wstring destWin32 = ToExtendedWin32PathIfAbsoluteLocal(dest);
    if (!CopyFileW(ToExtendedWin32PathIfAbsoluteLocal(path).c_str(), destWin32.c_str(), TRUE)) return {};
    HANDLE copy = CreateFileW(destWin32.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (copy == INVALID_HANDLE_VALUE) return {};
    const bool flushed = FlushFileBuffers(copy) != FALSE;
    CloseHandle(copy);
    if (!flushed) return {};
    const auto sourceSize = std::filesystem::file_size(path, ec);
    if (ec) return {};
    const auto copySize = std::filesystem::file_size(dest, ec);
    if (ec || copySize != sourceSize) return {};
    return dest;
}

static std::wstring WorkspaceConfigRootKeyForCompare(const std::filesystem::path& root) {
    if (root.empty()) return L"";
    std::error_code ec;
    std::filesystem::path normalized = std::filesystem::weakly_canonical(root, ec);
    if (ec || normalized.empty()) {
        ec.clear();
        normalized = std::filesystem::absolute(root, ec);
        if (ec || normalized.empty()) normalized = root;
    }
    std::wstring key = normalized.lexically_normal().wstring();
    std::replace(key.begin(), key.end(), L'/', L'\\');
    std::transform(key.begin(), key.end(), key.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(std::towlower(ch));
    });
    return key;
}

static void BlockWorkspaceConfigAutoPersistForRoot(const std::filesystem::path& root) {
    g_workspaceConfigAutoPersistBlocked = true;
    g_workspaceConfigAutoPersistBlockedRootKey = WorkspaceConfigRootKeyForCompare(root);
}

static void UnblockWorkspaceConfigAutoPersistForRoot(const std::filesystem::path& root) {
    if (g_workspaceConfigAutoPersistBlocked &&
        WorkspaceConfigRootKeyForCompare(root) == g_workspaceConfigAutoPersistBlockedRootKey) {
        g_workspaceConfigAutoPersistBlocked = false;
        g_workspaceConfigAutoPersistBlockedRootKey.clear();
    }
}

static bool IsWorkspaceConfigAutoPersistBlockedForRoot(const std::filesystem::path& root) {
    if (!g_workspaceConfigAutoPersistBlocked) return false;
    return WorkspaceConfigRootKeyForCompare(root) == g_workspaceConfigAutoPersistBlockedRootKey;
}

static void NormalizeCacheDir(const std::filesystem::path& root, WorkspaceConfig& cfg,
                              const std::wstring& activeRoot) {
    if (root.empty()) return;

    const std::wstring originalCacheDir = cfg.cacheDir;
    const cache_dir_policy::CacheDirDecision decision =
        cache_dir_policy::ResolveCacheDirDecision(cfg.cacheDir);

    if (decision == cache_dir_policy::CacheDirDecision::UnsafeCustom) {
        // P0 data-loss guard: never treat arbitrary folders such as "bin" as app-managed cache.
        // Keep their contents untouched and fall back to the reserved resource tmp directory.
        cfg.cacheDir = kDefaultCacheDir;
        std::error_code ec;
        std::filesystem::path cfgFile = root / L"workspace.json";
        if (!IsWorkspaceConfigAutoPersistBlockedForRoot(root) &&
            originalCacheDir != cfg.cacheDir &&
            std::filesystem::exists(cfgFile, ec) && !ec) {
            (void)workspace_config_store::SaveToFile(cfgFile, cfg, activeRoot);
        }
        return;
    }

    cfg.cacheDir = kDefaultCacheDir; // canonical form (forward slashes)

    std::error_code ec;
    std::filesystem::path cfgFile = root / L"workspace.json";
    if (!IsWorkspaceConfigAutoPersistBlockedForRoot(root) &&
        originalCacheDir != cfg.cacheDir &&
        std::filesystem::exists(cfgFile, ec) && !ec) {
        (void)workspace_config_store::SaveToFile(cfgFile, cfg, activeRoot);
    }
}

WorkspaceConfig workspace_config_store::Load(const std::wstring& root, const std::wstring& activeRoot) {
    WorkspaceConfig cfg = DefaultWorkspaceConfig();
    std::filesystem::path p = std::filesystem::path(root) / L"workspace.json";
        std::error_code ec;
    if (!std::filesystem::exists(p, ec) || ec) {
        ec.clear();
        auto classesPath = WorkspaceClassesPath(root, cfg);
        if (!std::filesystem::exists(classesPath, ec) || ec) {
            ec.clear();
            for (const auto& e : std::filesystem::directory_iterator(root, ec)) {
                bool isReparse = false;
                if (TryIsReparsePointNoFollow(e.path(), isReparse) && isReparse) continue;
                std::error_code stEc;
                if (e.is_directory(stEc) && !stEc) {
                    cfg.classesDir = L".";
                    break;
                }
            }
        }
        NormalizeCacheDir(std::filesystem::path(root), cfg, activeRoot);
        return cfg;
    }

    const std::filesystem::path rootPath(root);
    std::wstring readErr;
    std::string json;
    const bool readOk = utf8_file::ReadLimited(p, workspace_config_json::kMaxWorkspaceJsonBytes, &json, &readErr);

    // Read what can be read.  A file that is not fully readable is never
    // moved or rewritten here without the user's decision.
    config_salvage::Report report;
    report.fileName = L"workspace.json";
    report.path = p;
    std::string usable;
    bool needsDecision = false;
    if (!readOk) {
        report.readFailed = true;
        report.readError = readErr;
        needsDecision = true;
    } else {
        // Read field by field to know where each field and problem is.
        const auto salvaged = json_salvage::SalvageTopLevelObject(json);
        if (workspace_config_json::LooksLikeWorkspaceJson(json)) {
            usable = json;
        } else {
            usable = json_salvage::BuildObject(salvaged.fields);
            needsDecision = true;
        }
        std::vector<std::string> unknownFields;
        if (workspace_config_json::WorkspaceJsonHasUnknownTopLevelFields(usable, &unknownFields)) {
            needsDecision = true;
        }
        const std::size_t fieldCount = json_fields::CollectTopLevelJsonObjectKeys(usable).size();
        report.readableCount = fieldCount - std::min(fieldCount, unknownFields.size());
        config_salvage::AddIssues(report, salvaged, unknownFields);
        workspace_config_json::Apply(usable, cfg);
    }

    if (needsDecision) {
        // Until the user decides, nothing may overwrite the file with defaults.
        BlockWorkspaceConfigAutoPersistForRoot(rootPath);
        report.backupPath = MakeDamagedSettingsPath(workspace_layout::Failed(rootPath), p);
        if (config_salvage::Ask(report) == config_salvage::Choice::Rebuild) {
            NormalizeCacheDir(rootPath, cfg, activeRoot);
            const auto backup = BackupWorkspaceJson(rootPath, p);
            if (backup.empty()) {
                config_salvage::ShowRebuildFailure(report, {}, L"");
            } else if (!workspace_config_store::SaveToFile(p, cfg, activeRoot)) {
                config_salvage::ShowRebuildFailure(report, backup, L"");
            } else {
                UnblockWorkspaceConfigAutoPersistForRoot(rootPath);
            }
            return cfg;
        }
    }
    NormalizeCacheDir(rootPath, cfg, activeRoot);
    return cfg;
}

std::optional<WorkspaceConfig> LoadWorkspaceConfigFromFile(const std::filesystem::path& path, std::wstring* outErr) {
    if (outErr) outErr->clear();
    if (path.empty()) {
        if (outErr) *outErr = localization::Text(L"workspace.config.invalid_path");
        return std::nullopt;
    }
    std::error_code ec;
    if (!std::filesystem::exists(path, ec) || ec) {
        if (outErr) *outErr = localization::Text(L"workspace.config.not_found");
        return std::nullopt;
    }
    std::wstring readErr;
    std::string json;
    if (!utf8_file::ReadLimited(path, kMaxPresetJsonBytes, &json, &readErr)) {
        if (outErr) *outErr = localization::Format(L"workspace.config.read_failed", {{L"reason", readErr}});
        return std::nullopt;
    }
    if (!workspace_config_json::LooksLikeWorkspaceJson(json)) {
        if (outErr) *outErr = localization::Text(L"workspace.config.not_workspace_json");
        return std::nullopt;
    }
    WorkspaceConfig cfg = DefaultWorkspaceConfig();
    workspace_config_json::Apply(json, cfg);
    return cfg;
}

bool workspace_config_store::SaveToFile(const std::filesystem::path& path, const WorkspaceConfig& cfg,
                                       const std::wstring& activeRoot) {
    write_checks::NormalOperation observation(activeRoot, path);
    std::wstring workspaceLockError;
    WorkspaceOperationLock workspaceLock(path.parent_path(), &workspaceLockError);
    if (!workspaceLock.acquired()) return false;

    const auto data = workspace_config_json::Serialize(
        cfg, cfg.noteFontName.empty() ? GetDefaultFontFaceName() : std::wstring{});
    if (!data) return false;
    std::wstring err;
    write_checks::IgnoreNormalOperations ignore;
    const bool saved = workspace_config::AtomicWriteUtf8WithWorkspaceDirs(path, *data, std::filesystem::path(activeRoot), &err);
    if (saved) observation.Success();
    return saved;
}

bool workspace_config_store::IsSavingHeld(const std::filesystem::path& root) {
    return IsWorkspaceConfigAutoPersistBlockedForRoot(root);
}

bool workspace_config_store::Save(const std::filesystem::path& root, const WorkspaceConfig& cfg,
                                 const std::wstring& activeRoot) {
    if (IsWorkspaceConfigAutoPersistBlockedForRoot(root)) return false;
    return SaveToFile(root / L"workspace.json", cfg, activeRoot);
}

std::filesystem::path WorkspaceClassesPath(const std::wstring& root, const WorkspaceConfig& cfg) {
    std::filesystem::path base(root);
    if (cfg.classesDir.empty() || cfg.classesDir == L"." ||
        base.filename().wstring() == cfg.classesDir) {
        return base;
    }
    return base / cfg.classesDir;
}

std::filesystem::path WorkspaceCachePath(const std::wstring& root, const WorkspaceConfig& cfg) {
    return std::filesystem::path(root) / cache_dir_policy::EffectiveCacheDir(cfg.cacheDir);
}
