#include "integration_health.h"

#include "codex_trust.h"
#include "hook_bridge.h"
#include "json_metadata.h"
#include "win_util.h"

#include <algorithm>
#include <charconv>
#include <span>
#include <string_view>

namespace agent_latch {
namespace {

using metadata::Field;
using metadata::SkipJsonSpace;
using metadata::SkipJsonValue;
using Event = std::string_view;
constexpr DWORD kMaxConfigBytes = 2 * 1024 * 1024;

// Match the user-level files and event sets owned by install-integrations.ps1.
// Do not follow arbitrary paths from other config files or execute commands.
constexpr Event kCodex[] = {
    "SessionStart", "UserPromptSubmit", "PreToolUse", "PostToolUse", "SubagentStart",
    "SubagentStop", "Stop", "Interrupt", "SessionEnd"};
constexpr Event kClaude[] = {
    "UserPromptSubmit", "PreToolUse", "PostToolUse", "PostToolUseFailure", "PostToolBatch",
    "SubagentStart", "SubagentStop", "TaskCreated", "TaskCompleted", "TeammateIdle",
    "Notification", "Stop", "StopFailure", "Interrupt", "SessionEnd"};
constexpr Event kCursor[] = {
    "beforeSubmitPrompt", "preToolUse", "postToolUse", "subagentStart", "subagentStop",
    "afterAgentThought", "afterAgentResponse", "stop"};
constexpr Event kAntigravity[] = {"PreInvocation", "PostInvocation", "Stop"};

struct Source {
    Provider provider;
    const wchar_t* directory;
    const wchar_t* file;
    const wchar_t* custom_home;
    std::span<const Event> events;
};

constexpr Source kSources[] = {
    {Provider::Codex, L".codex", L"hooks.json", L"CODEX_HOME", kCodex},
    {Provider::ClaudeCode, L".claude", L"settings.json", L"CLAUDE_CONFIG_DIR", kClaude},
    {Provider::Cursor, L".cursor", L"hooks.json", nullptr, kCursor},
    {Provider::GeminiCli, L".gemini\\config", L"hooks.json", nullptr, kAntigravity},
};

template <typename Visitor>
void VisitArray(std::string_view array, Visitor visit) {
    if (!array.starts_with('[')) { return; }
    std::size_t offset = 1;
    for (;;) {
        SkipJsonSpace(array, &offset);
        if (offset >= array.size() || array[offset] == ']') { return; }
        const auto start = offset;
        if (!SkipJsonValue(array, &offset)) { return; }
        visit(array.substr(start, offset - start));
        SkipJsonSpace(array, &offset);
        if (offset >= array.size() || array[offset++] != ',') { return; }
    }
}

bool MatchesArgs(std::string_view args, bool claude) {
    if (args.empty()) { return !claude; }
    if (!args.starts_with('[')) { return false; }
    constexpr std::string_view expected[] = {R"("--hook")", R"("claude")"};
    std::size_t count = 0;
    bool valid = true;
    VisitArray(args, [&](std::string_view value) {
        if (count >= 2 || value != expected[count]) { valid = false; }
        ++count;
    });
    return valid && count == (claude ? 2u : 0u);
}

std::wstring ManagedCommand(Provider provider, const std::wstring& path, Event event) {
    const std::wstring quoted = L"\"" + path + L"\"";
    if (provider == Provider::ClaudeCode) { return path; }
    if (provider == Provider::Cursor) { return quoted + L" --hook cursor"; }
    if (provider == Provider::GeminiCli) {
        return quoted + L" --hook antigravity --event " + Utf8ToWide(event);
    }
    return path;
}

bool MatchesEvent(std::string_view definitions, Provider provider, const std::wstring& path, Event event,
                  bool* disabled = nullptr) {
    const auto expected = ManagedCommand(provider, path, event);
    const auto path_end = expected.find(path) + path.size();
    unsigned int matches = 0;
    auto handler = [&](std::string_view entry, bool group_disabled) {
        const auto type = Field(entry, "type");
        if (type != R"("command")" && !(provider == Provider::Cursor && type.empty())) { return; }
        if (!Field(entry, "if").empty()) { return; }
        std::wstring command;
        // Windows executable names are case-insensitive. AgentLatch option
        // names are not, so compare everything after the path literally.
        if (!ExtractJsonString(entry, "command", &command) ||
            !MatchesArgs(Field(entry, "args"), provider == Provider::ClaudeCode)) { return; }
        if (provider == Provider::Codex) {
            if (!IsAgentLatchCodexCommand(command, path)) { return; }
            const auto timeout = Field(entry, "timeout");
            if (!timeout.empty()) {
                unsigned int seconds{};
                const auto end = timeout.data() + timeout.size();
                const auto read = std::from_chars(timeout.data(), end, seconds);
                if (read.ec != std::errc{} || read.ptr != end || !seconds ||
                    ((event == "Interrupt" || event == "SessionEnd") && seconds > 3)) { return; }
            }
        } else if (command.size() != expected.size() ||
                   command.compare(path_end, std::wstring::npos, expected, path_end) != 0 ||
                   CompareStringOrdinal(command.data(), static_cast<int>(path_end), expected.data(),
                                        static_cast<int>(path_end), TRUE) != CSTR_EQUAL) {
            return;
        }
        if (group_disabled || Field(entry, "enabled") == "false") {
            if (disabled) { *disabled = true; }
            return;
        }
        ++matches;
    };
    VisitArray(Field(definitions, event), [&](std::string_view group) {
        if (provider == Provider::ClaudeCode || provider == Provider::Codex) {
            const auto matcher = Field(group, "matcher");
            if ((!matcher.empty() && matcher != R"("")" && matcher != R"("*")") ||
                !Field(group, "if").empty()) { return; }
            const bool inactive = Field(group, "enabled") == "false";
            VisitArray(Field(group, "hooks"), [&](auto item) { handler(item, inactive); });
        } else {
            handler(group, false);
        }
    });
    return matches == 1;
}

IntegrationHealth Inspect(const Source& source, std::string_view json, const std::wstring& executable) {
    const auto provider = source.provider;
    if (json.starts_with("\xEF\xBB\xBF")) { json.remove_prefix(3); }
    std::size_t cursor = 0;
    SkipJsonSpace(json, &cursor);
    const bool object = cursor < json.size() && json[cursor] == '{' && SkipJsonValue(json, &cursor);
    SkipJsonSpace(json, &cursor);
    if (!object || cursor != json.size() ||
        !MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, json.data(), static_cast<int>(json.size()), nullptr, 0)) {
        return {provider, L"Check file", L"Cannot read the hook structure. Check the user JSON and UTF-8 encoding."};
    }
    const bool antigravity = provider == Provider::GeminiCli;
    const auto hooks = Field(json, antigravity ? "agent-latch" : "hooks");
    if (provider == Provider::ClaudeCode && Field(json, "disableAllHooks") == "true") {
        return {provider, L"Disabled", L"User settings disable hooks. Review disableAllHooks in Claude Code."};
    }
    if (antigravity && Field(hooks, "enabled") == "false") {
        return {provider, L"Disabled", L"User settings disable the AgentLatch hook. Review Antigravity settings."};
    }
    if (provider == Provider::Cursor && !hooks.empty() && Field(json, "version") != "1") {
        return {provider, L"Check file", L"Expected Cursor hooks file version 1. Review the user configuration."};
    }
    if (hooks.empty()) {
        return {provider, L"Missing", L"No user hook definitions found. Use Repair integrations in the tray."};
    }
    const auto total = source.events.size();
    std::size_t matched = 0;
    bool disabled = false;
    for (const auto event : source.events) {
        if (MatchesEvent(hooks, provider, executable, event, &disabled)) { ++matched; }
    }
    const auto coverage = std::to_wstring(matched) + L"/" + std::to_wstring(total);
    if (matched != total) {
        if (disabled) { return {provider, L"Disabled", L"One or more AgentLatch hooks are disabled in user settings."}; }
        return {provider, L"Incomplete", coverage + L" hooks match this app. Check paths or repair from the tray."};
    }
    return {provider, L"Configured", coverage + (provider == Provider::Codex
        ? L" hooks match. Choose Run check to inspect Codex approval."
        : L" hooks match. Run a task to verify delivery.")};
}

std::wstring EnvironmentPath(const wchar_t* variable) {
    const DWORD size = GetEnvironmentVariableW(variable, nullptr, 0);
    if (!size) { return {}; }
    std::wstring path(size, L'\0');
    const DWORD length = GetEnvironmentVariableW(variable, path.data(), size);
    if (!length || length >= size) { return {}; }
    path.resize(length);
    std::replace(path.begin(), path.end(), L'/', L'\\');
    while (!path.empty() && path.back() == L'\\') { path.pop_back(); }
    return path;
}

IntegrationHealth CheckFile(const Source& source, const std::wstring& profile, const std::wstring& executable) {
    const auto provider = source.provider;
    const auto dir = JoinPath(profile, source.directory);
    if (source.custom_home) {
        const auto home = EnvironmentPath(source.custom_home);
        if (!home.empty() && _wcsicmp(dir.c_str(), home.c_str()) != 0) {
            return {provider, L"Custom home", L"Custom home detected. Review hooks in the agent's active profile."};
        }
    }
    if (provider == Provider::Codex && executable.find_first_of(L"%$\x0060!^&") != std::wstring::npos) {
        return {provider, L"Check path", L"Shell characters in app path. Install in a simple local folder."};
    }
    const IntegrationHealth unreadable{provider, L"Check file",
        L"Check file access. Only local, non-linked files up to 2 MiB are read."};
    if (profile.size() < 3 || profile[1] != L':' || profile[2] != L'\\' ||
        GetDriveTypeW(profile.substr(0, 3).c_str()) != DRIVE_FIXED || executable.empty()) { return unreadable; }
    const auto file = JoinPath(dir, source.file);
    // Never load a network target, linked directory or cloud placeholder for a health test.
    for (std::size_t i = 3; i <= file.size(); ++i) {
        if (i < file.size() && file[i] != L'\\') { continue; }
        const auto attributes = GetFileAttributesW(file.substr(0, i).c_str());
        if (attributes == INVALID_FILE_ATTRIBUTES) {
            const auto error = GetLastError();
            if (error != ERROR_FILE_NOT_FOUND && error != ERROR_PATH_NOT_FOUND) { return unreadable; }
            return {provider, L"Missing", provider == Provider::Codex
                ? L"No user hooks. Desktop signals are separate; repair for CLI hooks."
                : L"No user file. If you use this agent, repair integrations from the tray."};
        }
        if (attributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE)) { return unreadable; }
    }
    std::string bytes;
    HANDLE input = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (input == INVALID_HANDLE_VALUE) { return unreadable; }
    LARGE_INTEGER size{};
    DWORD read = 0;
    bool complete = false;
    if (GetFileType(input) == FILE_TYPE_DISK && GetFileSizeEx(input, &size) &&
        size.QuadPart > 0 && size.QuadPart <= kMaxConfigBytes) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        complete = ReadFile(input, bytes.data(), size.LowPart, &read, nullptr) && read == size.LowPart;
    }
    CloseHandle(input);
    const auto result = complete ? Inspect(source, bytes, executable) : unreadable;
    if (!bytes.empty()) { SecureZeroMemory(bytes.data(), bytes.size()); }
    return result;
}

}  // namespace

IntegrationChecks CheckIntegrationHealth(bool query_codex_trust) {
    const auto profile = EnvironmentPath(L"USERPROFILE");
    const auto executable = GetExecutablePath();
    auto codex = CheckFile(kSources[0], profile, executable);
    if (query_codex_trust && codex.status == L"Configured") {
        const auto file = JoinPath(JoinPath(profile, kSources[0].directory), kSources[0].file);
        switch (QueryCodexTrust(file, executable, kCodex)) {
            case CodexTrust::NeedsApproval:
                codex.status = L"Awaiting approval";
                codex.detail = L"Review AgentLatch in Settings > Hooks or use /hooks in the Codex CLI.";
                break;
            case CodexTrust::Disabled:
                codex.status = L"Disabled";
                codex.detail = L"Codex reports disabled hooks. Review Settings > Hooks.";
                break;
            case CodexTrust::Trusted:
                codex.status = L"Trusted";
                codex.detail = L"Codex trusts all 9 hooks. Run a task to verify delivery.";
                break;
            case CodexTrust::Unknown:
                codex.detail = L"Trust unavailable. Open the desktop app and run the check again.";
                break;
        }
    }
    return {codex, CheckFile(kSources[1], profile, executable),
            CheckFile(kSources[2], profile, executable),
            IntegrationHealth{Provider::OpenCode, L"Built-in",
                              L"No hooks needed. Run opencode.exe to check process activity."},
            CheckFile(kSources[3], profile, executable),
            IntegrationHealth{Provider::ChatGPT, L"Built-in",
                              L"No hooks needed. Check for a signal during a regular desktop chat."}};
}

bool RunIntegrationHealthTests() {
    if (!RunCodexTrustTests()) { return false; }
    const std::wstring path = LR"(C:\My Apps\AgentLatch.exe)";
    const auto& codex = kSources[0];
    const auto& claude = kSources[1];
    const auto& cursor = kSources[2];
    const auto& antigravity = kSources[3];
    if (Inspect(codex, "{}", path).status != L"Missing" ||
        Inspect(codex, R"({"hooks":{"Stop":[{"enabled":false,"hooks":[{"type":"command","command":"C:\\App\\AgentLatch.exe --hook codex"}]}]}})",
                LR"(C:\App\AgentLatch.exe)").status != L"Disabled" ||
        Inspect(claude, R"({"disableAllHooks":true})", path).status != L"Disabled" ||
        Inspect(cursor, R"({"hooks":{}})", path).status != L"Check file" ||
        Inspect(antigravity, R"({"agent-latch":{"enabled":false}})", path).status != L"Disabled" ||
        Inspect(claude, R"({"hooks":{},"token":"secret"} extra)", path).status != L"Check file") { return false; }

    // Independent examples of the four distinct command layouts, including
    // extra unrelated handlers and a path with spaces.
    for (const auto& source : kSources) {
        const auto provider = source.provider;
        std::string json = provider == Provider::GeminiCli ? R"({"agent-latch":{"enabled":true)" :
            R"({"version":1,"hooks":{"unrelated":[{"command":"ignored"}])";
        for (const auto event : source.events) {
            json += ",\"";
            json += event;
            json += "\":[";
            if (provider == Provider::ClaudeCode || provider == Provider::Codex) {
                json += R"({"hooks":[{"type":"command","command":)";
                json += provider == Provider::ClaudeCode
                    ? R"("C:\\My Apps\\AgentLatch.exe","args":["--hook", "claude"])"
                    : R"("cmd.exe /d /c call \"C:\\My Apps\\AgentLatch.exe\" --hook codex")";
                json += "}]}";
            } else if (provider == Provider::Cursor) {
                json += R"({"command":"\"C:\\My Apps\\AgentLatch.exe\" --hook cursor"})";
            } else {
                json += R"({"type":"command","command":"\"C:\\My Apps\\AgentLatch.exe\" --hook antigravity --event )";
                json += event;
                json += "\"}";
            }
            json += "]";
        }
        json += "}}";
        if (Inspect(source, json, path).status != L"Configured" ||
            Inspect(source, json, L"C:\\Other\\AgentLatch.exe").status != L"Incomplete") { return false; }
        json.replace(json.find("My Apps"), 7, "Old App");
        const auto partial = Inspect(source, json, path);
        if (partial.status != L"Incomplete" || !partial.detail.starts_with(std::to_wstring(source.events.size() - 1) + L"/") ||
            partial.detail.find(L"Old App") != std::wstring::npos) { return false; }
    }
    return !MatchesArgs(R"(["--hook","claude","more"])", true) &&
           !MatchesEvent(R"({"Interrupt":[{"hooks":[{"type":"command","command":"C:\\App\\AgentLatch.exe --hook codex","timeout":4}]}]})",
                         Provider::Codex, L"C:\\App\\AgentLatch.exe", "Interrupt") &&
           !MatchesArgs(R"(["--hook","codex"])", true) &&
           !MatchesEvent(R"({"stop":[{"command":"\"C:\\My Apps\\AgentLatch.exe\" --HOOK cursor"}]})",
                         Provider::Cursor, path, "stop") &&
           !MatchesEvent(R"({"stop":[{"other":{"command":"\"C:\\My Apps\\AgentLatch.exe\" --hook cursor"}}]})",
                         Provider::Cursor, path, "stop") &&
           MatchesEvent(R"({"Stop":[{"hooks":[{"type":"command","command":"C:\\App\\AgentLatch.exe --hook codex"}]}]})",
                        Provider::Codex, L"C:\\App\\AgentLatch.exe", "Stop");
}

}  // namespace agent_latch
