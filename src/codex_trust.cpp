#include "codex_trust.h"

#include "hook_bridge.h"
#include "json_metadata.h"

#include <appmodel.h>
#include <tlhelp32.h>

#include <algorithm>
#include <cctype>
#include <vector>

namespace agent_latch {
namespace {

using metadata::Field;
using metadata::DirectJsonString;
using Events = std::span<const std::string_view>;

struct Handle {
    HANDLE value{};
    explicit Handle(HANDLE handle = nullptr) : value(handle) {}
    Handle(const Handle&) = delete;
    Handle& operator=(const Handle&) = delete;
    ~Handle() { Reset(); }
    void Reset() {
        if (value && value != INVALID_HANDLE_VALUE) { CloseHandle(value); }
        value = nullptr;
    }
};

// Never run a CLI from PATH, a project, a hook definition, or an inferred
// sibling of a process named codex.exe. Require a running package identity,
// the registered immutable package directory and the exact bundled image.
std::wstring InstalledServer() {
    const Handle processes(CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0));
    PROCESSENTRY32W item{};
    item.dwSize = sizeof(item);
    if (processes.value == INVALID_HANDLE_VALUE || !Process32FirstW(processes.value, &item)) { return {}; }
    DWORD session{};
    if (!ProcessIdToSessionId(GetCurrentProcessId(), &session)) { return {}; }
    do {
        DWORD other{};
        if (_wcsicmp(item.szExeFile, L"ChatGPT.exe") || !ProcessIdToSessionId(item.th32ProcessID, &other) ||
            session != other) { continue; }
        const Handle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, item.th32ProcessID));
        if (!process.value) { continue; }
        wchar_t family[128]{}, full[256]{}, directory[1024]{}, image[1024]{};
        UINT32 length = static_cast<UINT32>(std::size(family));
        if (GetPackageFamilyName(process.value, &length, family) != ERROR_SUCCESS ||
            std::wstring_view(family) != L"OpenAI.Codex_2p2nqsd0c76g0") { continue; }
        length = static_cast<UINT32>(std::size(full));
        if (GetPackageFullName(process.value, &length, full) != ERROR_SUCCESS) { continue; }
        length = static_cast<UINT32>(std::size(directory));
        if (GetPackagePathByFullName(full, &length, directory) != ERROR_SUCCESS) { continue; }
        const std::wstring root(directory);
        if (root.size() < 4 || root[1] != L':' || root[2] != L'\\' ||
            !root.ends_with(std::wstring(L"\\WindowsApps\\") + full) ||
            GetDriveTypeW(root.substr(0, 3).c_str()) != DRIVE_FIXED) { continue; }
        DWORD size = static_cast<DWORD>(std::size(image));
        if (!QueryFullProcessImageNameW(process.value, 0, image, &size) ||
            _wcsicmp(image, (root + L"\\app\\ChatGPT.exe").c_str())) { continue; }
        std::wstring path = root;
        for (const auto* part : {L"", L"\\app", L"\\resources", L"\\codex.exe"}) {
            path += part;
            const auto attrs = GetFileAttributesW(path.c_str());
            if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_OFFLINE))) {
                return {};
            }
        }
        return path;
    } while (Process32NextW(processes.value, &item));
    return {};
}

// The server reports lowerCamelCase; the hook file uses PascalCase.
bool SameEvent(std::string_view server, std::string_view configured) {
    return !server.empty() && server.size() == configured.size() &&
        std::toupper(static_cast<unsigned char>(server.front())) == configured.front() &&
        server.substr(1) == configured.substr(1);
}

std::string_view NextItem(std::string_view& array) {
    if (!array.starts_with('[') && !array.starts_with(',')) { return {}; }
    std::size_t offset = 1;
    metadata::SkipJsonSpace(array, &offset);
    const auto start = offset;
    if (!metadata::SkipJsonValue(array, &offset)) { return {}; }
    const auto value = array.substr(start, offset - start);
    metadata::SkipJsonSpace(array, &offset);
    array.remove_prefix(offset);
    return value;
}

CodexTrust Evaluate(std::string_view result, const std::wstring& file, const std::wstring& executable,
                    Events events) {
    auto data = Field(result, "data");
    const auto entry = NextItem(data);
    if (data != "]" || Field(entry, "errors") != "[]" || events.empty()) { return CodexTrust::Unknown; }
    auto hooks = Field(entry, "hooks");
    std::vector<bool> seen(events.size());
    bool disabled = false, review = false;
    while (!hooks.empty() && hooks != "]") {
        const auto hook = NextItem(hooks);
        if (hook.empty()) { return CodexTrust::Unknown; }
        if (DirectJsonString(hook, "source") != "user" ||
            DirectJsonString(hook, "handlerType") != "command") { continue; }
        std::wstring path, command;
        if (!ExtractJsonString(hook, "sourcePath", &path) || path.size() != file.size() ||
            _wcsicmp(path.c_str(), file.c_str()) ||
            !ExtractJsonString(hook, "command", &command) || !IsAgentLatchCodexCommand(command, executable)) {
            continue;
        }
        const auto name = DirectJsonString(hook, "eventName");
        const auto found = std::find_if(events.begin(), events.end(),
            [name](auto event) { return SameEvent(name, event); });
        if (found == events.end()) { continue; }
        const auto index = static_cast<std::size_t>(found - events.begin());
        if (seen[index]) { return CodexTrust::Unknown; }
        seen[index] = true;
        const auto enabled = Field(hook, "enabled");
        const auto status = DirectJsonString(hook, "trustStatus");
        if (enabled == "false") { disabled = true; }
        else if (enabled != "true") { return CodexTrust::Unknown; }
        else if (status == "modified" || status == "untrusted") { review = true; }
        else if (status != "trusted") { return CodexTrust::Unknown; }
    }
    if (hooks != "]" || std::find(seen.begin(), seen.end(), false) != seen.end()) { return CodexTrust::Unknown; }
    return disabled ? CodexTrust::Disabled : review ? CodexTrust::NeedsApproval : CodexTrust::Trusted;
}

// Standard handles are the only inherited handles. Send a fixed request,
// smaller than the input pipe capacity, and bound both the wait and output.
bool Send(HANDLE input, std::string_view request) {
    DWORD written{};
    return WriteFile(input, request.data(), static_cast<DWORD>(request.size()), &written, nullptr) &&
        written == request.size();
}

CodexTrust ReadReplies(HANDLE input, HANDLE output, HANDLE child, const std::wstring& file,
                       const std::wstring& executable, Events events) {
    constexpr std::string_view initialize =
        R"({"id":1,"method":"initialize","params":{"clientInfo":{"name":"agentlatch_health_check","version":"1"},"capabilities":{"experimentalApi":true}}})" "\n";
    constexpr std::string_view list =
        R"({"method":"initialized","params":{}})" "\n"
        R"({"id":2,"method":"hooks/list","params":{}})" "\n";
    const ULONGLONG deadline = GetTickCount64() + 6000;
    if (!Send(input, initialize)) { return CodexTrust::Unknown; }
    // The reply can contain unrelated commands. Never log, render or save it.
    std::string buffer;
    std::size_t total = 0, start = 0;
    bool ready = false;
    while (GetTickCount64() < deadline) {
        DWORD pending{};
        if (!PeekNamedPipe(output, nullptr, 0, nullptr, &pending, nullptr)) { break; }
        if (!pending) {
            if (WaitForSingleObject(child, 20) != WAIT_TIMEOUT) { break; }
            continue;
        }
        char chunk[16384]{};
        DWORD count{};
        if (!ReadFile(output, chunk, std::min(pending, static_cast<DWORD>(sizeof(chunk))), &count, nullptr) || !count) {
            break;
        }
        total += count;
        if (total > 2 * 1024 * 1024) { break; }
        const auto previous = buffer.size();
        buffer.append(chunk, count);
        for (auto pos = buffer.find('\n', previous); pos != std::string::npos; pos = buffer.find('\n', start)) {
            const auto line = std::string_view(buffer).substr(start, pos - start);
            start = pos + 1;
            if (!Field(line, "method").empty()) { continue; }
            const auto id = Field(line, "id");
            if (id != (ready ? "2" : "1")) { continue; }
            std::size_t end = 0;
            if (!metadata::SkipJsonValue(line, &end)) { return CodexTrust::Unknown; }
            metadata::SkipJsonSpace(line, &end);
            if (end != line.size()) { return CodexTrust::Unknown; }
            const auto result = Field(line, "result");
            if (result.empty() || !Field(line, "error").empty()) { return CodexTrust::Unknown; }
            if (ready) { return Evaluate(result, file, executable, events); }
            if (!Send(input, list)) { return CodexTrust::Unknown; }
            ready = true;
        }
    }
    return CodexTrust::Unknown;
}

}  // namespace

bool IsAgentLatchCodexCommand(const std::wstring& command, const std::wstring& executable) {
    constexpr auto plain = L"\\abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_.-";
    constexpr std::wstring_view prefix = L"cmd.exe /d /c call \"";
    const std::wstring_view value(command);
    const bool wrapped = command.size() >= prefix.size() &&
        CompareStringOrdinal(command.data(), static_cast<int>(prefix.size()), prefix.data(),
                             static_cast<int>(prefix.size()), TRUE) == CSTR_EQUAL;
    if (executable.size() < 3 || executable[1] != L':' ||
        (!wrapped && executable.find_first_not_of(plain, 2) != std::wstring::npos)) { return false; }
    const auto start = wrapped ? prefix.size() : 0;
    const auto end = start + executable.size();
    return value.size() > end && value.substr(end) == (wrapped ? L"\" --hook codex" : L" --hook codex") &&
        CompareStringOrdinal(command.data() + start, static_cast<int>(executable.size()), executable.data(),
            static_cast<int>(executable.size()), TRUE) == CSTR_EQUAL;
}

CodexTrust QueryCodexTrust(const std::wstring& file, const std::wstring& executable, Events events) {
    const auto server = InstalledServer();
    if (server.empty()) { return CodexTrust::Unknown; }
    const auto directory = server.substr(0, server.find_last_of(L'\\'));
    auto command = L"\"" + server + L"\" app-server --listen stdio://";
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    Handle server_input, input, output, server_output;
    Handle discard(CreateFileW(L"NUL", GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                               &security, OPEN_EXISTING, 0, nullptr));
    if (discard.value == INVALID_HANDLE_VALUE ||
        !CreatePipe(&server_input.value, &input.value, &security, 4096) ||
        !CreatePipe(&output.value, &server_output.value, &security, 16384) ||
        !SetHandleInformation(input.value, HANDLE_FLAG_INHERIT, 0) ||
        !SetHandleInformation(output.value, HANDLE_FLAG_INHERIT, 0)) { return CodexTrust::Unknown; }

    // Contain only our short-lived server and its children. Closing this job
    // on timeout or error cannot affect the user's independent app process.
    const Handle job(CreateJobObjectW(nullptr, nullptr));
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limit{};
    limit.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (!job.value || !SetInformationJobObject(job.value, JobObjectExtendedLimitInformation, &limit,
                                              static_cast<DWORD>(sizeof(limit)))) {
        return CodexTrust::Unknown;
    }
    HANDLE handles[]{server_input.value, server_output.value, discard.value};
    STARTUPINFOEXW startup{};
    startup.StartupInfo.cb = sizeof(startup);
    startup.StartupInfo.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    startup.StartupInfo.wShowWindow = SW_HIDE;
    startup.StartupInfo.hStdInput = server_input.value;
    startup.StartupInfo.hStdOutput = server_output.value;
    startup.StartupInfo.hStdError = discard.value;
    SIZE_T bytes{};
    InitializeProcThreadAttributeList(nullptr, 1, 0, &bytes);
    std::vector<BYTE> storage(bytes);
    startup.lpAttributeList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(storage.data());
    if (!bytes || !InitializeProcThreadAttributeList(startup.lpAttributeList, 1, 0, &bytes)) {
        return CodexTrust::Unknown;
    }
    PROCESS_INFORMATION info{};
    const bool created = UpdateProcThreadAttribute(startup.lpAttributeList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
        handles, sizeof(handles), nullptr, nullptr) &&
        CreateProcessW(server.c_str(), command.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED | EXTENDED_STARTUPINFO_PRESENT, nullptr, directory.c_str(),
            &startup.StartupInfo, &info);
    DeleteProcThreadAttributeList(startup.lpAttributeList);
    if (!created) { return CodexTrust::Unknown; }
    const Handle child(info.hProcess), thread(info.hThread);
    server_input.Reset();
    server_output.Reset();
    discard.Reset();
    if (!AssignProcessToJobObject(job.value, child.value)) {
        TerminateProcess(child.value, ERROR_CANCELLED);
        return CodexTrust::Unknown;
    }
    if (ResumeThread(thread.value) == static_cast<DWORD>(-1)) { return CodexTrust::Unknown; }
    const auto result = ReadReplies(input.value, output.value, child.value, file, executable, events);
    input.Reset();
    WaitForSingleObject(child.value, 500);
    return result;
}

bool RunCodexTrustTests() {
    const std::wstring path = LR"(C:\App\AgentLatch.exe)";
    if (!IsAgentLatchCodexCommand(path + L" --hook codex", path) ||
        !IsAgentLatchCodexCommand(L"cmd.exe /d /c call \"" + path + L"\" --hook codex", path) ||
        !IsAgentLatchCodexCommand(L"CMD.EXE /D /C CALL \"" + path + L"\" --hook codex", path) ||
        IsAgentLatchCodexCommand(path + L" --HOOK codex", path) ||
        IsAgentLatchCodexCommand(path + L" --hook codex -x", path)) { return false; }
    const std::wstring file = LR"(C:\User\hooks.json)";
    constexpr std::string_view events[]{"Stop", "SessionStart"};
    const auto check = [&](std::string_view status, bool enabled = true, int stops = 1, bool wrong_path = false) {
        std::string reply = R"({"data":[{"errors":[],"hooks":[)";
        for (int i = 0; i <= stops; ++i) {
            if (i) { reply += ","; }
            reply += R"({"source":"user","handlerType":"command","sourcePath":"C:\\)";
            reply += wrong_path ? "Else" : "User";
            reply += R"(\\hooks.json","eventName":")";
            reply += i ? "stop" : "sessionStart";
            reply += R"(","command":"C:\\App\\AgentLatch.exe --hook codex","trustStatus":")";
            reply += i ? status : "trusted";
            reply += R"(","enabled":)";
            reply += enabled ? "true}" : "false}";
        }
        reply += "]}]}";
        return Evaluate(reply, file, path, events);
    };
    return check("trusted") == CodexTrust::Trusted &&
           check("modified") == CodexTrust::NeedsApproval &&
           check("untrusted") == CodexTrust::NeedsApproval &&
           check("trusted", false) == CodexTrust::Disabled &&
           check("unknown") == CodexTrust::Unknown &&
           check("trusted", true, 0) == CodexTrust::Unknown &&
           check("trusted", true, 1, true) == CodexTrust::Unknown &&
           check("trusted", true, 2) == CodexTrust::Unknown &&
           Evaluate("{}", file, path, events) == CodexTrust::Unknown;
}

}  // namespace agent_latch
