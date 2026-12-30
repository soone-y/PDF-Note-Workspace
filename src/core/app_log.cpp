#include "core/app_log.h"

#include "core/app_core.h"
#include "core/fault_injection.h"
#include "diagnostics/bounded_log.h"
#include "diagnostics/normal_operations.h"

#include <dbghelp.h>
#include <cwchar>
#include <iterator>
#include <mutex>
#include <sstream>

namespace {
static std::mutex g_appLogMutex;
static std::wstring g_appLogWorkspaceRoot;
static AppDebugLogConfig g_runtimeAppLogConfig{};

const wchar_t* AppLogFileName(AppLogKind kind) {
    switch (kind) {
    case AppLogKind::PreviewTrace: return L"preview_trace.log";
    case AppLogKind::SwitchTiming: return L"switch_timing.log";
    case AppLogKind::Crash: return L"crash.log";
    case AppLogKind::StartupWatchdog: return L"startup_watchdog.log";
    case AppLogKind::OfficeConversion: return L"office_conversion.log";
    case AppLogKind::Sound: return L"sound_events.log";
    default: return L"app.log";
    }
}

bool RuntimeAppLogEnabledLocked(AppLogKind kind) {
    switch (kind) {
    case AppLogKind::PreviewTrace: return g_runtimeAppLogConfig.previewTrace;
    case AppLogKind::SwitchTiming: return g_runtimeAppLogConfig.switchTiming;
    case AppLogKind::Crash: return g_runtimeAppLogConfig.crash;
    case AppLogKind::StartupWatchdog: return g_runtimeAppLogConfig.startupWatchdog;
    case AppLogKind::OfficeConversion: return g_runtimeAppLogConfig.officeConversion;
    case AppLogKind::Sound: return g_runtimeAppLogConfig.sound;
    default: return false;
    }
}

std::wstring AppLogTimestamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t buf[64]{};
    swprintf(buf, std::size(buf), L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
             st.wYear, st.wMonth, st.wDay,
             st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::filesystem::path AppLogPathLocked(AppLogKind kind) {
    // Unconfigured logging must never write into an inherited current directory.
    const std::filesystem::path root(g_appLogWorkspaceRoot);
    if (root.empty() || !root.is_absolute()) return {};
    return root / L"__pdf_note_workspace__" / L"__log__" / AppLogFileName(kind);
}

void AppendAppLogLineUtf8Locked(AppLogKind kind, const std::string& line) {
    if (!RuntimeAppLogEnabledLocked(kind) || line.empty()) return;
    try {
        fault_injection::MaybeThrow(L"app_log_before_write");
        const std::filesystem::path path = AppLogPathLocked(kind);
        if (path.empty()) return;
        write_checks::NormalOperation observation(g_appLogWorkspaceRoot, path);
        std::string payload = WideToUTF8(AppLogTimestamp()) + " " + line;
        if (payload.back() != '\n') payload += "\n";
        const auto result = diagnostic_log::Append(g_appLogWorkspaceRoot, AppLogFileName(kind), payload);
        if (result == diagnostic_log::Result::Written) observation.Success();
        else if (result == diagnostic_log::Result::LimitReached) observation.Cancel();
    } catch (...) {
        // Optional diagnostics, including quota inspection, never interrupt edits.
    }
}
} // namespace

void SetAppLogWorkspaceRoot(const std::wstring& root) {
    std::lock_guard<std::mutex> lock(g_appLogMutex);
    g_appLogWorkspaceRoot = root;
}

void ApplyRuntimeLogConfigFromWorkspace(const std::wstring& root, const WorkspaceConfig& cfg) {
    std::lock_guard<std::mutex> lock(g_appLogMutex);
    g_appLogWorkspaceRoot = root;
    g_runtimeAppLogConfig = cfg.debugLogs;
}

bool IsAppLogEnabled(AppLogKind kind) {
    std::lock_guard<std::mutex> lock(g_appLogMutex);
    return RuntimeAppLogEnabledLocked(kind);
}

std::filesystem::path AppLogPath(AppLogKind kind) {
    std::lock_guard<std::mutex> lock(g_appLogMutex);
    return AppLogPathLocked(kind);
}

void AppendAppLogLine(AppLogKind kind, const std::wstring& line) {
    try {
        std::lock_guard<std::mutex> lock(g_appLogMutex);
        AppendAppLogLineUtf8Locked(kind, WideToUTF8(line));
    } catch (...) { /* Diagnostic conversion/locking must not interrupt edits. */ }
}

void AppendAppLogLineUtf8(AppLogKind kind, const std::string& line) {
    try {
        std::lock_guard<std::mutex> lock(g_appLogMutex);
        AppendAppLogLineUtf8Locked(kind, line);
    } catch (...) { /* Optional diagnostics have no failure propagation. */ }
}

void AppendCrashLogLine(const char* area, const char* detail) {
    std::string line = "crash";
    if (area && *area) {
        line += " [";
        line += area;
        line += "]";
    }
    if (detail && *detail) {
        line += ": ";
        line += detail;
    }
    AppendAppLogLineUtf8(AppLogKind::Crash, line);
}

void AppendCrashLogWide(const std::wstring& title, const std::wstring& detail) {
    std::wstring line = title.empty() ? L"crash" : title;
    if (!detail.empty()) line += L": " + detail;
    AppendAppLogLine(AppLogKind::Crash, line);
}

static void AppendSymbol(std::ostream& os, HANDLE process, DWORD64 address) {
    os << "       0x" << std::hex << address << ": ";
    BYTE buffer[sizeof(SYMBOL_INFO) + 256 * sizeof(WCHAR)] = {};
    PSYMBOL_INFO symbol = reinterpret_cast<PSYMBOL_INFO>(buffer);
    symbol->SizeOfStruct = sizeof(SYMBOL_INFO);
    symbol->MaxNameLen = 255;
    DWORD64 displacement = 0;
    if (SymFromAddr(process, address, &displacement, symbol)) {
        os << symbol->Name << " + 0x" << displacement;
        IMAGEHLP_LINE64 lineInfo{};
        lineInfo.SizeOfStruct = sizeof(lineInfo);
        DWORD lineDisplacement = 0;
        if (SymGetLineFromAddr64(process, address, &lineDisplacement, &lineInfo)) {
            os << " (" << lineInfo.FileName << ":" << lineInfo.LineNumber << ")";
        }
    } else {
        os << "(unknown)";
    }
    os << std::dec << "\n";
}

LONG WINAPI CrashLogFilter(EXCEPTION_POINTERS* ep) {
    if (!ep || !ep->ExceptionRecord) return EXCEPTION_CONTINUE_SEARCH;
    if (!IsAppLogEnabled(AppLogKind::Crash)) return EXCEPTION_CONTINUE_SEARCH;
    std::ostringstream oss;
    if (!oss) return EXCEPTION_CONTINUE_SEARCH;
    oss << "Exception 0x" << std::hex << ep->ExceptionRecord->ExceptionCode
        << " at " << ep->ExceptionRecord->ExceptionAddress << "\n";
    void* stack[64];
    constexpr ULONG kStackDepth = static_cast<ULONG>(sizeof(stack) / sizeof(stack[0]));
    ULONG frames = CaptureStackBackTrace(0, kStackDepth, stack, nullptr);
    HANDLE process = GetCurrentProcess();
    // Look for symbols only beside the executable. Without a path, DbgHelp
    // follows _NT_SYMBOL_PATH and paths recorded in loaded modules, which may
    // name a symbol server or a network share.
    SymSetOptions(SYMOPT_LOAD_LINES | SYMOPT_IGNORE_NT_SYMPATH | SYMOPT_IGNORE_CVREC |
                  SYMOPT_DISABLE_SYMSRV_AUTODETECT | SYMOPT_FAIL_CRITICAL_ERRORS | SYMOPT_NO_PROMPTS);
    static wchar_t symbolFolder[32768]; // static: the stack may be exhausted here
    const DWORD symbolCapacity = static_cast<DWORD>(std::size(symbolFolder));
    const DWORD symbolLength = GetModuleFileNameW(nullptr, symbolFolder, symbolCapacity);
    wchar_t* const symbolName =
        symbolLength > 0 && symbolLength < symbolCapacity ? wcsrchr(symbolFolder, L'\\') : nullptr;
    if (symbolName) *symbolName = L'\0';
    if (symbolName && SymInitializeW(process, symbolFolder, TRUE)) {
        for (ULONG i = 0; i < frames; ++i) {
            AppendSymbol(oss, process, reinterpret_cast<DWORD64>(stack[i]));
        }
        SymCleanup(process);
    } else {
        for (ULONG i = 0; i < frames; ++i) {
            oss << "  0x" << stack[i] << "\n";
        }
    }
    oss << std::dec << "\n";
    AppendAppLogLineUtf8(AppLogKind::Crash, oss.str());
    return EXCEPTION_CONTINUE_SEARCH;
}
