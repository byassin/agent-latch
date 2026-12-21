#include "agent_detector.h"
#include "json_metadata.h"
#include "settings.h"

#include <tlhelp32.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdio>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <stdexcept>
#include <unordered_set>

namespace agent_latch {
namespace {

constexpr ULONGLONG kMinimumCpuDelta = 250000;  // 25 ms in 100-nanosecond units.
constexpr ULONGLONG kMinimumIoDelta = 16 * 1024;
constexpr std::size_t kMaximumRecentCodexSessions = 64;
constexpr ULONGLONG kCodexDiscoveryIntervalMilliseconds = 5000;
constexpr ULONGLONG kFileTimeTicksPerSecond = 10'000'000;
constexpr ULONGLONG kCodexProcessStartTolerance = 5 * kFileTimeTicksPerSecond;
constexpr std::streamoff kCodexReadBlockBytes = 64 * 1024;
constexpr std::streamoff kCodexReadOverlapBytes = 256;

using metadata::DirectJsonString;
using metadata::DirectJsonValue;

CodexSessionLifecycle CodexLifecycleRecord(std::string_view record) {
    if (DirectJsonString(record, "type") != "event_msg") { return CodexSessionLifecycle::Unknown; }
    const auto type = DirectJsonString(DirectJsonValue(record, "payload"), "type");
    // Codex protocol keeps task_* wire names with turn_* aliases. Explicit
    // interruption ends the turn too; it need not carry a turn_id.
    if (type == "task_started" || type == "turn_started") { return CodexSessionLifecycle::Active; }
    if (type == "task_complete" || type == "turn_complete" || type == "turn_aborted") {
        return CodexSessionLifecycle::Inactive;
    }
    return CodexSessionLifecycle::Unknown;
}

struct ProcessEntry {
    DWORD pid{0};
    DWORD parent_pid{0};
    std::wstring executable;
    std::wstring executable_path;
    Provider provider{Provider::External};
    bool is_provider_root{false};
    bool activity_capable{false};
    ULONGLONG creation_time{0};
};

struct CodexSessionCandidate {
    std::filesystem::path path;
    ULONGLONG write_time{0};
};

ULONGLONG FileTimeValue(const FILETIME& value) {
    ULARGE_INTEGER integer{};
    integer.LowPart = value.dwLowDateTime;
    integer.HighPart = value.dwHighDateTime;
    return integer.QuadPart;
}

std::wstring Lowercase(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t character) {
        return static_cast<wchar_t>(std::towlower(character));
    });
    return value;
}

bool ContainsCaseInsensitive(const std::wstring& value, const std::wstring& needle) {
    return Lowercase(value).find(Lowercase(needle)) != std::wstring::npos;
}

bool IsBundledCodexPath(std::wstring path) {
    std::replace(path.begin(), path.end(), L'/', L'\\');
    return ContainsCaseInsensitive(path, L"\\WindowsApps\\OpenAI.Codex_") ||
           ContainsCaseInsensitive(path, L"\\AppData\\Local\\OpenAI\\Codex\\bin\\");
}

bool IsPackagedChatGPTRoot(const ProcessEntry& process) {
    return process.is_provider_root && process.provider == Provider::Codex && !process.activity_capable &&
           _wcsicmp(process.executable.c_str(), L"ChatGPT.exe") == 0 &&
           ContainsCaseInsensitive(process.executable_path, L"\\WindowsApps\\OpenAI.Codex_");
}

void NormalizeProcessTree(std::vector<ProcessEntry>* processes) {
    std::unordered_map<DWORD, std::size_t> index_by_pid;
    for (std::size_t index = 0; index < processes->size(); ++index) {
        index_by_pid.emplace((*processes)[index].pid, index);
    }
    // Resolve ownership through intermediary hosts before collapsing helpers.
    for (std::size_t pass = 0; pass < processes->size(); ++pass) {
        bool changed = false;
        for (ProcessEntry& process : *processes) {
            if (process.provider != Provider::External) {
                continue;
            }
            const auto parent = index_by_pid.find(process.parent_pid);
            if (parent != index_by_pid.end() && (*processes)[parent->second].provider != Provider::External) {
                const ProcessEntry& owner = (*processes)[parent->second];
                process.provider = owner.provider;
                process.activity_capable = owner.activity_capable;
                changed = true;
            }
        }
        if (!changed) {
            break;
        }
    }
    for (ProcessEntry& process : *processes) {
        DWORD ancestor_pid = process.parent_pid;
        for (std::size_t depth = 0; depth < processes->size(); ++depth) {
            const auto ancestor = index_by_pid.find(ancestor_pid);
            if (ancestor == index_by_pid.end() || ancestor_pid == process.pid) {
                break;
            }
            const ProcessEntry& owner = (*processes)[ancestor->second];
            if (owner.provider == process.provider && !owner.activity_capable &&
                (!process.activity_capable || process.provider == Provider::Codex)) {
                process.is_provider_root = false;
                process.activity_capable = false;
                break;
            }
            ancestor_pid = owner.parent_pid;
        }
    }
}

std::wstring ReadProcessPath(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return {};
    }
    std::wstring path(32768, L'\0');
    DWORD length = static_cast<DWORD>(path.size());
    if (!QueryFullProcessImageNameW(process, 0, path.data(), &length)) {
        CloseHandle(process);
        return {};
    }
    CloseHandle(process);
    path.resize(length);
    return path;
}

bool ReadMetric(DWORD pid, Provider provider, AgentDetector::ProcessMetric* metric) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return false;
    }

    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    IO_COUNTERS io{};
    const bool times_ok = GetProcessTimes(process, &creation, &exit, &kernel, &user) != FALSE;
    const bool io_ok = GetProcessIoCounters(process, &io) != FALSE;
    CloseHandle(process);
    if (!times_ok) {
        return false;
    }

    metric->creation_time = FileTimeValue(creation);
    metric->cpu_time = FileTimeValue(kernel) + FileTimeValue(user);
    metric->io_bytes = io_ok ? io.ReadTransferCount + io.WriteTransferCount + io.OtherTransferCount : 0;
    metric->provider = provider;
    return true;
}

ULONGLONG ReadProcessCreationTime(DWORD pid) {
    HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (process == nullptr) {
        return 0;
    }
    FILETIME creation{};
    FILETIME exit{};
    FILETIME kernel{};
    FILETIME user{};
    const bool result = GetProcessTimes(process, &creation, &exit, &kernel, &user) != FALSE;
    CloseHandle(process);
    return result ? FileTimeValue(creation) : 0;
}

std::vector<ProcessEntry> SnapshotProcesses() {
    std::vector<ProcessEntry> processes;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) {
        return processes;
    }

    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    if (Process32FirstW(snapshot, &entry)) {
        do {
            ProcessEntry process;
            process.pid = entry.th32ProcessID;
            process.parent_pid = entry.th32ParentProcessID;
            process.executable = entry.szExeFile;
            // Only these executable names need path-based classification.
            // Opening every process on every heartbeat is expensive.
            if (_wcsicmp(entry.szExeFile, L"ChatGPT.exe") == 0 ||
                _wcsicmp(entry.szExeFile, L"codex.exe") == 0 ||
                _wcsicmp(entry.szExeFile, L"claude.exe") == 0) {
                process.executable_path = ReadProcessPath(process.pid);
            }
            const ProcessClassification classification =
                ClassifyAgentProcess(process.executable, process.executable_path);
            process.provider = classification.provider;
            process.is_provider_root = classification.is_provider_root;
            process.activity_capable = classification.activity_capable;
            if (process.provider != Provider::External) {
                process.creation_time = ReadProcessCreationTime(process.pid);
            }
            processes.push_back(std::move(process));
        } while (Process32NextW(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return processes;
}

int ProviderIndex(Provider provider) {
    return static_cast<int>(provider);
}

std::wstring EnvironmentValue(const wchar_t* name) {
    const DWORD length = GetEnvironmentVariableW(name, nullptr, 0);
    if (length == 0) {
        return {};
    }
    std::wstring value(length, L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), length);
    if (written == 0 || written >= length) {
        return {};
    }
    value.resize(written);
    return value;
}

std::filesystem::path CodexSessionsRoot() {
    std::wstring codex_home = EnvironmentValue(L"CODEX_HOME");
    if (codex_home.empty()) {
        const std::wstring profile = EnvironmentValue(L"USERPROFILE");
        if (profile.empty()) {
            return {};
        }
        codex_home = (std::filesystem::path(profile) / L".codex").wstring();
    }
    return std::filesystem::path(codex_home) / L"sessions";
}

// Desktop rollouts end in the UUID used by hook session_id. Never infer
// identity from a workspace, timestamps, or arbitrary strings in a record.
std::wstring RolloutSessionId(const std::filesystem::path& path) {
    const auto stem = path.stem().wstring();
    if (!stem.starts_with(L"rollout-") || stem.size() < 44 || stem[stem.size() - 37] != L'-') { return {}; }
    auto id = stem.substr(stem.size() - 36);
    for (std::size_t i = 0; i < id.size(); ++i) {
        if (i == 8 || i == 13 || i == 18 || i == 23) {
            if (id[i] != L'-') { return {}; }
        } else if (!iswxdigit(id[i])) {
            return {};
        }
    }
    return id;
}

bool ReadFileLastWriteTime(const std::filesystem::path& path, ULONGLONG* write_time) {
    if (write_time == nullptr) {
        return false;
    }
    WIN32_FILE_ATTRIBUTE_DATA attributes{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &attributes)) {
        return false;
    }
    *write_time = FileTimeValue(attributes.ftLastWriteTime);
    return true;
}

std::vector<CodexSessionCandidate> DiscoverRecentCodexSessions(const std::filesystem::path& root) {
    std::vector<CodexSessionCandidate> candidates;
    std::error_code error;
    std::filesystem::recursive_directory_iterator iterator(
        root,
        std::filesystem::directory_options::skip_permission_denied,
        error);
    const std::filesystem::recursive_directory_iterator end;
    while (!error && iterator != end) {
        const std::filesystem::directory_entry& entry = *iterator;
        if (entry.is_regular_file(error) && !error && entry.path().extension() == L".jsonl") {
            ULONGLONG write_time = 0;
            if (ReadFileLastWriteTime(entry.path(), &write_time)) {
                candidates.push_back(CodexSessionCandidate{entry.path(), write_time});
            }
        }
        error.clear();
        iterator.increment(error);
    }
    std::sort(candidates.begin(), candidates.end(), [](const CodexSessionCandidate& left, const CodexSessionCandidate& right) {
        return left.write_time > right.write_time;
    });
    if (candidates.size() > kMaximumRecentCodexSessions) {
        candidates.resize(kMaximumRecentCodexSessions);
    }
    return candidates;
}

bool IsCodexSessionEligible(ULONGLONG write_time, ULONGLONG desktop_creation_time) {
    if (write_time == 0 || desktop_creation_time == 0) {
        return false;
    }
    return write_time >= desktop_creation_time ||
           desktop_creation_time - write_time <= kCodexProcessStartTolerance;
}

CodexSessionLifecycle ReadLatestCodexSessionLifecycle(const std::filesystem::path& path) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        return CodexSessionLifecycle::Unknown;
    }
    stream.seekg(0, std::ios::end);
    const std::streamoff file_size = stream.tellg();
    if (file_size <= 0) {
        return CodexSessionLifecycle::Unknown;
    }

    std::streamoff block_end = file_size;
    while (block_end > 0) {
        const std::streamoff block_start = std::max<std::streamoff>(0, block_end - kCodexReadBlockBytes);
        const std::streamoff read_end = std::min(file_size, block_end + kCodexReadOverlapBytes);
        const std::streamoff read_length = read_end - block_start;
        std::string block(static_cast<std::size_t>(read_length), '\0');
        stream.clear();
        bool starts_at_record = block_start == 0;
        if (block_start > 0) {
            stream.seekg(block_start - 1, std::ios::beg);
            char preceding = 0;
            if (!stream.get(preceding)) { return CodexSessionLifecycle::Unknown; }
            starts_at_record = preceding == '\n';
        }
        stream.seekg(block_start, std::ios::beg);
        stream.read(block.data(), read_length);
        block.resize(static_cast<std::size_t>(stream.gcount()));
        std::string_view records(block);
        if (!starts_at_record) {
            // The block may begin inside nested JSON or message content. Only
            // the following newline establishes another top-level record.
            const auto newline = records.find('\n');
            records = newline == std::string_view::npos ? std::string_view{} : records.substr(newline + 1);
        }
        const CodexSessionLifecycle lifecycle = LatestCodexSessionLifecycle(records);
        if (lifecycle != CodexSessionLifecycle::Unknown) {
            return lifecycle;
        }
        block_end = block_start;
    }
    return CodexSessionLifecycle::Unknown;
}

}  // namespace

void ApplyOpenAIActivityToDetectionResult(
    DetectionResult* result,
    const OpenAIMergedActivity& activity,
    ULONGLONG now) {
    if (result == nullptr || activity.active_instances == 0) {
        return;
    }
    result->active_task_instances = activity.active_instances;
    result->recently_active = true;
    result->last_activity = now;
    result->activity_detail = activity.detail;
}

void ApplyDetectionGrace(DetectionResult* result, ULONGLONG now, DWORD grace_seconds) {
    if (result == nullptr) {
        return;
    }
    if (result->active_task_instances > 0) {
        result->last_activity = now;
    }
    const ULONGLONG grace = static_cast<ULONGLONG>(grace_seconds) * 1000;
    result->recently_active = result->running_instances > 0 && result->last_activity != 0 &&
                              result->last_activity <= now && now - result->last_activity < grace;
    result->in_grace_period = result->recently_active && result->active_task_instances == 0 &&
                             !result->process_activity_observed;
    result->grace_remaining_milliseconds = result->in_grace_period
                                              ? grace - (now - result->last_activity)
                                              : 0;
}

CodexSessionLifecycle LatestCodexSessionLifecycle(std::string_view json_lines) {
    // Rollouts are JSONL. Inspect newest records first and stop at the latest
    // authoritative lifecycle marker, including explicit user interruption.
    std::size_t end = json_lines.size();
    while (end > 0) {
        const std::size_t newline = json_lines.rfind('\n', end - 1);
        const std::size_t start = newline == std::string_view::npos ? 0 : newline + 1;
        const auto lifecycle = CodexLifecycleRecord(json_lines.substr(start, end - start));
        if (lifecycle != CodexSessionLifecycle::Unknown) { return lifecycle; }
        if (newline == std::string_view::npos) { break; }
        end = newline;
    }
    return CodexSessionLifecycle::Unknown;
}

ProcessClassification ClassifyAgentProcess(
    const std::wstring& executable,
    const std::wstring& executable_path) {
    ProcessClassification result;
    if (_wcsicmp(executable.c_str(), L"codex.exe") == 0) {
        result.provider = Provider::Codex;
        result.is_provider_root = true;
        result.activity_capable = !executable_path.empty() && !IsBundledCodexPath(executable_path);
        return result;
    }
    if (_wcsicmp(executable.c_str(), L"chatgpt.exe") == 0 &&
        ContainsCaseInsensitive(executable_path, L"\\WindowsApps\\OpenAI.Codex_")) {
        return ProcessClassification{Provider::Codex, true, false};
    }
    if (_wcsicmp(executable.c_str(), L"claude.exe") == 0) {
        result.provider = Provider::ClaudeCode;
        result.is_provider_root = true;
        result.activity_capable = !executable_path.empty() &&
                                  !ContainsCaseInsensitive(executable_path, L"\\WindowsApps\\Claude_");
        return result;
    }
    if (_wcsicmp(executable.c_str(), L"cursor.exe") == 0) {
        return ProcessClassification{Provider::Cursor, true, false};
    }
    if (_wcsicmp(executable.c_str(), L"cursor-agent.exe") == 0 ||
        _wcsicmp(executable.c_str(), L"cursoragent.exe") == 0) {
        return ProcessClassification{Provider::Cursor, true, true};
    }
    if (_wcsicmp(executable.c_str(), L"opencode.exe") == 0) {
        return ProcessClassification{Provider::OpenCode, true, true};
    }
    if (_wcsicmp(executable.c_str(), L"antigravity.exe") == 0) {
        return ProcessClassification{Provider::GeminiCli, true, false};
    }
    if (_wcsicmp(executable.c_str(), L"gemini.exe") == 0 ||
        _wcsicmp(executable.c_str(), L"gemini-cli.exe") == 0) {
        return ProcessClassification{Provider::GeminiCli, true, true};
    }
    return result;
}

unsigned int AgentDetector::ScanCodexDesktopSessions(ULONGLONG now, ULONGLONG desktop_creation_time) {
    return ScanCodexSessionDirectory(now, desktop_creation_time, CodexSessionsRoot().wstring());
}

unsigned int AgentDetector::ScanCodexSessionDirectory(
    ULONGLONG now, ULONGLONG desktop_creation_time, const std::wstring& directory) {
    active_codex_ids_.clear();
    if (desktop_creation_time == 0) {
        codex_sessions_.clear();
        codex_candidate_paths_.clear();
        next_codex_discovery_at_ = 0;
        return 0;
    }
    const std::filesystem::path root(directory);
    if (root.empty()) {
        return 0;
    }

    if (codex_candidate_paths_.empty() || now >= next_codex_discovery_at_) {
        codex_candidate_paths_.clear();
        for (const CodexSessionCandidate& candidate : DiscoverRecentCodexSessions(root)) {
            codex_candidate_paths_.push_back(candidate.path.wstring());
        }
        next_codex_discovery_at_ = now + kCodexDiscoveryIntervalMilliseconds;
    }

    std::unordered_set<std::wstring> scanned;
    unsigned int active_count = 0;
    const auto scan_path = [&](const std::filesystem::path& path) {
        const std::wstring key = path.wstring();
        if (!scanned.emplace(key).second) {
            return;
        }
        std::error_code error;
        const std::uintmax_t size = std::filesystem::file_size(path, error);
        if (error) {
            codex_sessions_.erase(key);
            return;
        }
        ULONGLONG write_time = 0;
        if (!ReadFileLastWriteTime(path, &write_time) ||
            !IsCodexSessionEligible(write_time, desktop_creation_time)) {
            codex_sessions_.erase(key);
            return;
        }
        auto metric = codex_sessions_.find(key);
        if (metric == codex_sessions_.end() || metric->second.size != size ||
            metric->second.write_time != write_time) {
            const CodexSessionLifecycle lifecycle = ReadLatestCodexSessionLifecycle(path);
            CodexSessionMetric updated;
            updated.size = size;
            updated.write_time = write_time;
            updated.active = lifecycle == CodexSessionLifecycle::Active;
            metric = codex_sessions_.insert_or_assign(key, updated).first;
        }
        if (metric->second.active) {
            auto id = RolloutSessionId(path);
            if (!id.empty() && std::find(active_codex_ids_.begin(), active_codex_ids_.end(), id) != active_codex_ids_.end()) {
                return;
            }
            active_codex_ids_.push_back(std::move(id));
            ++active_count;
        }
    };

    for (const std::wstring& path : codex_candidate_paths_) {
        scan_path(path);
    }

    std::vector<std::filesystem::path> previously_active;
    for (const auto& [path, metric] : codex_sessions_) {
        if (metric.active && scanned.find(path) == scanned.end()) {
            previously_active.emplace_back(path);
        }
    }
    for (const std::filesystem::path& path : previously_active) {
        scan_path(path);
    }

    for (auto iterator = codex_sessions_.begin(); iterator != codex_sessions_.end();) {
        if (scanned.find(iterator->first) == scanned.end()) {
            iterator = codex_sessions_.erase(iterator);
        } else {
            ++iterator;
        }
    }
    return active_count;
}

void AgentDetector::ApplyProviderDelay(DetectionResult& result, ULONGLONG now, const Settings& settings) {
    const Provider provider = result.provider;
    const int index = ProviderIndex(provider);
    const auto activity = last_activity_.find(index);
    result.last_activity = activity == last_activity_.end() ? 0 : activity->second;
    if (settings.ProviderMode(provider) != DetectionMode::Tasks || !settings.UseProcessActivityFallback(provider)) {
        result.last_activity = 0;
    }
    // If both controls disappear without an end signal, the last confirmed
    // response can cover a tab switch, never a fresh period on every poll.
    const DWORD delay = result.chat_hidden ? settings.HiddenChatDelay() : settings.EffectiveDelay(provider);
    ApplyDetectionGrace(&result, now, delay);
    // A longer setting can adjust a running countdown, but must never bring
    // back a finished task or replay activity collected in Off/Open mode.
    if (!result.recently_active) {
        last_activity_.erase(index);
        if (provider == Provider::ChatGPT) {
            last_chat_response_ = 0;
            last_chat_background_ = false;
            result.chat_hidden = false;
        }
    }
}

void AgentDetector::ApplyComposerActivity(DetectionResult& result, const OpenAIComposerSet& sample,
                                          unsigned int active_codex_tasks, ULONGLONG now, const Settings& settings) {
    const bool chat = result.provider == Provider::ChatGPT;
    if (settings.ProviderMode(result.provider) != DetectionMode::Tasks || (chat && !result.running_instances)) {
        if (chat) {
            last_chat_response_ = 0;
            last_chat_background_ = false;
            chat_disabled_at_ = now;
            last_activity_.erase(ProviderIndex(Provider::ChatGPT));
        }
        return;
    }
    auto activity = chat
                              ? ChatGPTActivity(sample.chatgpt, now, kOpenAIActivityMaximumAgeMilliseconds)
                              : CodexActivity(active_codex_tasks, sample.codex, now,
                                              kOpenAIActivityMaximumAgeMilliseconds);
    if (chat) {
        const auto observed = sample.chatgpt.observed_at;
        const bool fresh = observed > chat_disabled_at_ && observed <= now &&
            now - observed <= kOpenAIActivityMaximumAgeMilliseconds;
        if (!fresh) { activity = {}; }
        if (fresh && sample.background_chatgpt_responses) {
            result.chat_background = true;
            activity.active_instances += sample.background_chatgpt_responses;
            activity.detail = L"ChatGPT background reply";
        }
        if (activity.active_instances) {
            last_chat_response_ = observed;
            last_chat_background_ = result.chat_background;
        } else if (fresh && (sample.background_chatgpt_completed ||
                   (!last_chat_background_ && sample.chatgpt.surface == OpenAISurface::ChatGPT &&
                    sample.chatgpt.state == OpenAIResponseState::Inactive))) {
            // Switch from a hidden hold to ordinary release delay on explicit
            // completion. Repeated idle observations never renew the deadline.
            if (last_chat_response_ && last_chat_response_ <= observed) {
                last_chat_response_ = 0;
                last_chat_background_ = false;
            }
        } else {
            // A reply may have started and left the visible pane entirely
            // between two monitor ticks. Recover only positive evidence.
            if (sample.HasRecentChatGPTResponse(now) && sample.recent_chatgpt_response_at > chat_disabled_at_ &&
                sample.recent_chatgpt_response_at > last_chat_response_) {
                last_chat_response_ = sample.recent_chatgpt_response_at;
                last_activity_[ProviderIndex(Provider::ChatGPT)] = last_chat_response_;
            }
            result.chat_hidden = last_chat_response_ != 0;
        }
    }
    if (activity.active_instances > 0) {
        const auto at = chat ? last_chat_response_ : now;
        last_activity_[ProviderIndex(result.provider)] = at;
        ApplyOpenAIActivityToDetectionResult(&result, activity, at);
    }
}

std::vector<DetectionResult> AgentDetector::Scan(ULONGLONG now, const Settings& settings) {
    const bool track_codex_tasks = settings.codex_mode == DetectionMode::Tasks;
    const bool track_chat_tasks = settings.chatgpt_mode == DetectionMode::Tasks;
    std::vector<ProcessEntry> processes = SnapshotProcesses();
    NormalizeProcessTree(&processes);

    std::vector<DWORD> packaged_openai_process_ids;
    unsigned int packaged_openai_instances = 0;
    for (const ProcessEntry& process : processes) {
        if (IsPackagedChatGPTRoot(process)) {
            ++packaged_openai_instances;
            if (track_codex_tasks || track_chat_tasks) {
                packaged_openai_process_ids.push_back(process.pid);
            }
        }
    }
    openai_probe_.SetTargets(std::move(packaged_openai_process_ids), track_chat_tasks, track_codex_tasks);

    ULONGLONG codex_desktop_creation_time = 0;
    for (const ProcessEntry& process : processes) {
        if (!track_codex_tasks || process.provider != Provider::Codex || !process.is_provider_root ||
            process.activity_capable || process.creation_time == 0 ||
            !ContainsCaseInsensitive(process.executable_path, L"\\WindowsApps\\OpenAI.Codex_")) {
            continue;
        }
        codex_desktop_creation_time = codex_desktop_creation_time == 0
                                          ? process.creation_time
                                          : std::min(codex_desktop_creation_time, process.creation_time);
    }
    const unsigned int active_codex_tasks =
        ScanCodexDesktopSessions(now, codex_desktop_creation_time);
    const auto composer_sample = openai_probe_.Snapshot();
    unclassified_openai_until_ = track_chat_tasks && track_codex_tasks && packaged_openai_instances &&
        composer_sample.chatgpt.observed_at <= GetTickCount64() ? composer_sample.unclassified_openai_until : 0;

    std::unordered_map<int, unsigned int> root_counts;
    // Only the packaged app counts as ChatGPT presence. Native Codex CLI
    // roots, subprocesses and session files must never keep a chat alive.
    root_counts[ProviderIndex(Provider::ChatGPT)] = packaged_openai_instances;
    std::unordered_map<int, unsigned int> activity_root_counts;
    std::unordered_set<int> active_process_providers;
    std::unordered_map<DWORD, ProcessMetric> current_metrics;
    current_metrics.reserve(processes.size());

    for (const ProcessEntry& process : processes) {
        if (process.provider == Provider::External) {
            continue;
        }
        if (process.is_provider_root) {
            ++root_counts[ProviderIndex(process.provider)];
            if (process.activity_capable) {
                ++activity_root_counts[ProviderIndex(process.provider)];
            }
        }
        if (!process.activity_capable || (!track_codex_tasks && process.provider == Provider::Codex)) {
            continue;
        }

        ProcessMetric metric;
        if (!ReadMetric(process.pid, process.provider, &metric)) {
            continue;
        }
        current_metrics.emplace(process.pid, metric);

        bool active = false;
        const auto previous = previous_metrics_.find(process.pid);
        if (previous != previous_metrics_.end() &&
            previous->second.creation_time == metric.creation_time &&
            previous->second.provider == metric.provider) {
            const ULONGLONG cpu_delta = metric.cpu_time >= previous->second.cpu_time
                                            ? metric.cpu_time - previous->second.cpu_time
                                            : 0;
            const ULONGLONG io_delta = metric.io_bytes >= previous->second.io_bytes
                                           ? metric.io_bytes - previous->second.io_bytes
                                           : 0;
            active = cpu_delta >= kMinimumCpuDelta || io_delta >= kMinimumIoDelta;
        } else if (initialized_ && (process.provider != Provider::Codex || tracked_codex_tasks_)) {
            active = true;
        }

        if (active) {
            last_activity_[ProviderIndex(metric.provider)] = now;
            active_process_providers.insert(ProviderIndex(metric.provider));
        }
    }

    previous_metrics_ = std::move(current_metrics);
    tracked_codex_tasks_ = track_codex_tasks;
    initialized_ = true;

    static constexpr std::array<Provider, 6> providers = {
        Provider::Codex,
        Provider::ClaudeCode,
        Provider::Cursor,
        Provider::OpenCode,
        Provider::GeminiCli,
        Provider::ChatGPT,
    };

    std::vector<DetectionResult> results;
    results.reserve(providers.size());
    for (Provider provider : providers) {
        DetectionResult result;
        result.provider = provider;
        result.running_instances = root_counts[ProviderIndex(provider)];
        result.activity_capable_instances = activity_root_counts[ProviderIndex(provider)];
        result.active_task_instances = 0;
        result.process_activity_observed = active_process_providers.contains(ProviderIndex(provider));

        std::wostringstream open_detail;
        if (result.running_instances == 1) {
            open_detail << L"1 app or CLI instance open";
        } else {
            open_detail << result.running_instances << L" app or CLI instances open";
        }
        result.open_detail = open_detail.str();

        if (provider == Provider::Codex || provider == Provider::ChatGPT) {
            ApplyComposerActivity(result, composer_sample, active_codex_tasks, now, settings);
            if (provider == Provider::Codex && track_codex_tasks) {
                result.codex_session_ids = active_codex_ids_;
            }
        }
        ApplyProviderDelay(result, now, settings);
        if (result.activity_detail.empty()) {
            std::wostringstream activity_detail;
            if (result.activity_capable_instances > 0) {
                activity_detail << (result.process_activity_observed ? L"Process activity detected" :
                                                                     L"Agent process tree recently active");
            } else if (result.running_instances > 0) {
                activity_detail << L"App open; waiting for active work";
            } else {
                activity_detail << L"No running agent process";
            }
            result.activity_detail = activity_detail.str();
        }
        results.push_back(std::move(result));
    }
    return results;
}

bool RunAgentDetectorSelfTests() {
    {
        AgentDetector detector;
        Settings settings;
        settings.activity_grace_seconds = 90;
        settings.SetProviderDelay(Provider::Codex, 30);
        settings.SetProviderDelay(Provider::Cursor, 600);
        DetectionResult codex, cursor, inherited;
        codex.provider = Provider::Codex;
        cursor.provider = Provider::Cursor;
        inherited.provider = Provider::OpenCode;
        for (auto* sample : {&codex, &cursor, &inherited}) {
            sample->running_instances = 1;
            detector.last_activity_[ProviderIndex(sample->provider)] = 1000;
            detector.ApplyProviderDelay(*sample, 31000, settings);
        }
        if (codex.recently_active || !cursor.in_grace_period || cursor.grace_remaining_milliseconds != 570000 ||
            !inherited.in_grace_period || inherited.grace_remaining_milliseconds != 60000) { return false; }
        settings.SetProviderDelay(Provider::Codex, 1800);
        settings.SetProviderDelay(Provider::Cursor, 60);
        detector.ApplyProviderDelay(codex, 32000, settings);
        detector.ApplyProviderDelay(cursor, 32000, settings);
        if (codex.recently_active || cursor.grace_remaining_milliseconds != 29000) { return false; }
        settings.cursor_mode = DetectionMode::Off;
        detector.ApplyProviderDelay(cursor, 33000, settings);
        settings.cursor_mode = DetectionMode::Tasks;
        detector.ApplyProviderDelay(cursor, 34000, settings);
        if (cursor.recently_active) { return false; }
    }
    {
        // Feed a single clock and process to both providers. Either may
        // finish and expire while the other keeps working uninterrupted.
        AgentDetector detector;
        Settings settings;
        settings.SetProviderDelay(Provider::Codex, 60);
        settings.SetProviderDelay(Provider::ChatGPT, 30);
        const auto scan = [&](Provider provider, ULONGLONG now, unsigned int tasks, bool chat) {
            OpenAIComposerSet sample;
            sample.Add({chat ? OpenAIResponseState::Responding : OpenAIResponseState::Inactive,
                        OpenAISurface::ChatGPT, now});
            DetectionResult result;
            result.provider = provider;
            result.running_instances = 1;
            detector.ApplyComposerActivity(result, sample, tasks, now, settings);
            detector.ApplyProviderDelay(result, now, settings);
            return result;
        };
        constexpr auto code = Provider::Codex;
        constexpr auto chat = Provider::ChatGPT;
        if (scan(code, 1000, 2, true).active_task_instances != 2 ||
            scan(chat, 1000, 2, true).active_task_instances != 1 ||
            scan(chat, 2000, 2, false).grace_remaining_milliseconds != 29000 ||
            scan(code, 31000, 2, false).active_task_instances != 2 ||
            scan(chat, 31000, 2, false).recently_active ||
            scan(code, 32000, 0, true).grace_remaining_milliseconds != 59000 ||
            scan(chat, 32000, 0, true).active_task_instances != 1 ||
            scan(code, 91000, 0, true).recently_active ||
            scan(chat, 91000, 0, true).active_task_instances != 1) { return false; }
        settings.codex_mode = DetectionMode::Off;
        if (scan(code, 92000, 2, true).recently_active ||
            !scan(chat, 92000, 2, true).recently_active) { return false; }
        settings.codex_mode = DetectionMode::Tasks;
        settings.chatgpt_mode = DetectionMode::Open;
        if (scan(chat, 93000, 2, true).recently_active ||
            !scan(code, 93000, 2, true).recently_active) { return false; }
        settings.chatgpt_mode = DetectionMode::Tasks;
        if (scan(chat, 94000, 2, false).recently_active) { return false; }
    }
    {
        // A matched sidebar row is positive evidence even when only Codex
        // is visible. Missing controls are not a fresh reply or a completion.
        AgentDetector detector;
        Settings settings;
        OpenAIComposerSet signals;
        const auto scan = [&](ULONGLONG now, unsigned int processes = 1) {
            DetectionResult result;
            result.provider = Provider::ChatGPT;
            result.running_instances = processes;
            detector.ApplyComposerActivity(result, signals, 3, now, settings);
            detector.ApplyProviderDelay(result, now, settings);
            return result;
        };
        signals.codex = {OpenAIResponseState::Responding, OpenAISurface::Codex, 1000};
        if (scan(1000).recently_active) { return false; }
        signals.chatgpt = {OpenAIResponseState::Responding, OpenAISurface::ChatGPT, 2000};
        if (!scan(2000).recently_active) { return false; }
        signals.chatgpt = {OpenAIResponseState::Unknown, OpenAISurface::Unknown, 4000};
        signals.background_chatgpt_responses = 1;
        if (!scan(4000).chat_background) { return false; }
        signals.chatgpt.observed_at = 700000;
        if (scan(700000).in_grace_period || scan(700000).active_task_instances != 1) { return false; }
        // A stale worker snapshot must not renew a hidden hold.
        auto lost = scan(710000);
        if (!lost.chat_hidden || !lost.in_grace_period || lost.grace_remaining_milliseconds != 590000) { return false; }
        signals.background_chatgpt_responses = 0;
        // A different idle chat is not the end of an identified hidden one.
        signals.chatgpt = {OpenAIResponseState::Inactive, OpenAISurface::ChatGPT, 715000};
        if (!scan(715000).chat_hidden) { return false; }
        signals.chatgpt.observed_at = 720000;
        signals.background_chatgpt_completed = true;
        auto ended = scan(720000);
        if (ended.chat_hidden || !ended.in_grace_period || ended.grace_remaining_milliseconds != 160000) { return false; }
        signals = {};
        if (scan(880000).recently_active) { return false; }
        signals.recent_chatgpt_response_at = 889000;
        if (!scan(890000).chat_hidden || scan(1489000).recently_active || scan(1490000).recently_active) { return false; }
        settings.SetProviderDelay(Provider::ChatGPT, 30);
        signals.recent_chatgpt_response_at = 1500000;
        if (scan(1501000).grace_remaining_milliseconds != 29000 || scan(1530000).recently_active) { return false; }
        signals.recent_chatgpt_response_at = 1540000;
        if (!scan(1541000).recently_active || scan(1542000, 0).recently_active || scan(1543000).recently_active) { return false; }
        signals.recent_chatgpt_response_at = 1550000;
        settings.chatgpt_mode = DetectionMode::Off;
        if (scan(1551000).recently_active) { return false; }
        settings.chatgpt_mode = DetectionMode::Tasks;
        if (scan(1552000).recently_active) { return false; }
    }
    struct LifecycleCase { std::string_view json; CodexSessionLifecycle expected; };
    constexpr LifecycleCase lifecycle_cases[] = {
        {R"({"type":"event_msg","payload":{"type":"task_started"}}
{"type":"event_msg","payload":{"type":"turn_aborted","reason":"interrupted"}})", CodexSessionLifecycle::Inactive},
        {R"({"type":"event_msg","payload":{"type":"turn_started"}}
{"type":"event_msg","payload":{"type":"turn_complete","error":{"message":"failed"}}})", CodexSessionLifecycle::Inactive},
        {R"({"type":"event_msg","payload":{"type":"turn_aborted"}}
{"type":"event_msg","payload":{"type":"task_started"}})", CodexSessionLifecycle::Active},
        {R"({"type":"event_msg","payload":{"type":"task_started"}}
{"type":"event_msg","payload":{"type":"turn_aborted"}}
{"type":"event_msg","payload":{"type":"turn_started"}})", CodexSessionLifecycle::Active},
        {R"( { "payload" : { "reason" : "interrupted", "type" : "turn_aborted" }, "type" : "event_msg" } )", CodexSessionLifecycle::Inactive},
        {R"({"type":"event_msg","payload":{"type":"task_started"}}
{"type":"response_item","payload":{"type":"message","text":"escaped \"type\":\"event_msg\",\"payload\":{\"type\":\"turn_aborted\"}"}})", CodexSessionLifecycle::Active},
        {R"({"type":"response_item","payload":{"type":"tool_call","input":{"type":"event_msg","payload":{"type":"task_started"}}}})", CodexSessionLifecycle::Unknown},
        {R"({"type":"event_msg","payload":{"type":"task_started"}}
{"type":"event_msg","payload":{"type":"user_message","text":"turn_aborted"}})", CodexSessionLifecycle::Active},
    };
    for (const auto& test : lifecycle_cases) {
        if (LatestCodexSessionLifecycle(test.json) != test.expected) {
            std::fprintf(stderr, "Codex lifecycle record regression failed\n"); return false;
        }
    }
    const auto make_process = [](DWORD pid, DWORD parent, const wchar_t* name, const wchar_t* path) {
        ProcessEntry process;
        process.pid = pid;
        process.parent_pid = parent;
        process.executable = name;
        process.executable_path = path;
        const ProcessClassification classification = ClassifyAgentProcess(name, path);
        process.provider = classification.provider;
        process.is_provider_root = classification.is_provider_root;
        process.activity_capable = classification.activity_capable;
        return process;
    };
    std::vector<ProcessEntry> process_tree{
        make_process(40, 30, L"codex.exe", L"C:\\Users\\test\\AppData\\Local\\OpenAI\\Codex\\bin\\hash\\codex.exe"),
        make_process(50, 30, L"codex.exe", L"C:\\FutureRuntime\\codex.exe"),
        make_process(30, 20, L"node.exe", L"C:\\Runtime\\node.exe"),
        make_process(20, 10, L"codex.exe", L"C:\\Users\\test\\AppData\\Local\\OpenAI\\Codex\\bin\\hash\\codex.exe"),
        make_process(10, 0, L"ChatGPT.exe", L"C:\\Program Files\\WindowsApps\\OpenAI.Codex_test\\app\\ChatGPT.exe"),
        make_process(90, 0, L"codex.exe", L"C:\\Tools\\codex.exe"),
        make_process(91, 90, L"node.exe", L"C:\\Tools\\node.exe"),
    };
    NormalizeProcessTree(&process_tree);
    unsigned int roots = 0;
    for (const ProcessEntry& process : process_tree) {
        const bool standalone = process.pid == 90 || process.pid == 91;
        const bool root = process.pid == 10 || process.pid == 90;
        if (IsPackagedChatGPTRoot(process) != (process.pid == 10) ||
            process.provider != Provider::Codex || process.activity_capable != standalone ||
            process.is_provider_root != root) {
            return false;
        }
        roots += process.is_provider_root ? 1u : 0u;
    }
    if (roots != 2 || ClassifyAgentProcess(
            L"CODEX.EXE", L"c:/users/test/appdata/local/openai/codex/bin/hash/codex.exe").activity_capable ||
        !ClassifyAgentProcess(L"codex.exe", L"C:\\Tools\\Codex\\bin\\codex.exe").activity_capable) {
        return false;
    }
    wchar_t temporary_directory[MAX_PATH]{};
    if (GetTempPathW(static_cast<DWORD>(std::size(temporary_directory)), temporary_directory) == 0) {
        return false;
    }
    const std::filesystem::path root =
        std::filesystem::path(temporary_directory) /
        (L"AgentLatchDetectorSelfTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" +
         std::to_wstring(GetTickCount64()));
    std::error_code error;
    const std::filesystem::path old_session = root / L"2020" / L"01" / L"01" / L"resumed.jsonl";
    try {
        std::filesystem::create_directories(old_session.parent_path());
        {
            std::ofstream stream(old_session, std::ios::binary);
            stream << R"({"type":"event_msg","payload":{"type":"task_started"}})" << '\n';
        }
        const std::vector<CodexSessionCandidate> candidates = DiscoverRecentCodexSessions(root);
        if (candidates.size() != 1 || candidates.front().path != old_session ||
            ReadLatestCodexSessionLifecycle(old_session) != CodexSessionLifecycle::Active) {
            std::filesystem::remove_all(root, error);
            return false;
        }
        const ULONGLONG write_time = candidates.front().write_time;
        if (!IsCodexSessionEligible(write_time, write_time) ||
            !IsCodexSessionEligible(write_time, write_time + kCodexProcessStartTolerance) ||
            IsCodexSessionEligible(write_time, write_time + kCodexProcessStartTolerance + 1) ||
            IsCodexSessionEligible(write_time, 0)) {
            std::filesystem::remove_all(root, error);
            return false;
        }
        // Drive the real cached scanner in an isolated directory. Independent
        // background work must outlive its parent, then release on completion.
        const auto worker = old_session.parent_path() /
            L"rollout-2026-12-20T18-22-00-12345678-1234-1234-1234-1234567890ab.jsonl";
        const auto append = [](const std::filesystem::path& path, bool active) {
            std::ofstream stream(path, std::ios::binary | std::ios::app);
            stream << (active ? R"({"type":"event_msg","payload":{"type":"task_started"}})" :
                                R"({"type":"event_msg","payload":{"type":"task_complete"}})") << '\n';
        };
        append(worker, true);
        AgentDetector detector;
        const auto scan = [&](ULONGLONG tick) {
            return detector.ScanCodexSessionDirectory(tick, write_time, root.wstring());
        };
        if (scan(1000) != 2) { throw std::runtime_error("Codex parent/worker start"); }
        append(old_session, false);
        if (scan(1001) != 1 || detector.active_codex_ids_.size() != 1 ||
            detector.active_codex_ids_[0] != L"12345678-1234-1234-1234-1234567890ab" ||
            !RolloutSessionId(old_session).empty() ||
            !RolloutSessionId(L"rollout-12345678-1234-1234-1234-1234567890XX.jsonl").empty()) {
            throw std::runtime_error("Codex background identity and retention");
        }
        // Active files remain watched even outside the 64-file discovery cap.
        for (int index = 0; index < 70; ++index) {
            append(old_session.parent_path() / (L"finished-" + std::to_wstring(index) + L".jsonl"), false);
        }
        if (scan(7000) != 1) { throw std::runtime_error("Codex cached background retention"); }
        append(worker, false);
        if (scan(7001) != 0 || scan(7002) != 0) { throw std::runtime_error("Codex final completion"); }
        append(worker, true);
        if (scan(13000) != 1) { throw std::runtime_error("Codex resumed worker"); }
        {
            std::ofstream stream(worker, std::ios::binary | std::ios::app);
            stream << R"({ "type" : "event_msg", "payload" : { "type" : "turn_aborted", "reason" : "interrupted" } })" << '\n';
        }
        if (scan(13001) != 0 || scan(13002) != 0) { throw std::runtime_error("Codex cancelled worker release"); }
        {
            std::ofstream stream(worker, std::ios::binary | std::ios::app);
            stream << R"({"type":"event_msg","payload":{"type":"turn_started"}})" << '\n';
        }
        if (scan(19000) != 1) { throw std::runtime_error("Codex lifecycle alias resume"); }
        if (detector.ScanCodexSessionDirectory(19001, 0, root.wstring()) != 0) {
            throw std::runtime_error("Codex process generation reset");
        }
        // Completion metadata precedes a final message larger than one reverse
        // read block. Do not require the entire body to classify its header.
        const auto large_terminal = root / L"large-terminal.jsonl";
        {
            std::ofstream stream(large_terminal, std::ios::binary);
            stream << R"({"type":"event_msg","payload":{"type":"task_started"}})" << '\n'
                   << R"({"type":"event_msg","payload":{"type":"task_complete","last_agent_message":")"
                   << std::string(100000, 'x') << R"("}})" << '\n';
        }
        if (ReadLatestCodexSessionLifecycle(large_terminal) != CodexSessionLifecycle::Inactive) {
            throw std::runtime_error("Codex large terminal record");
        }
        // A reverse-read boundary must not turn a nested tool-input object into
        // a top-level event. Place the fake start exactly at the last block cut.
        const auto nested_boundary = root / L"nested-boundary.jsonl";
        std::string boundary_data =
            R"({"type":"event_msg","payload":{"type":"task_started"}})" "\n"
            R"({"type":"event_msg","payload":{"type":"task_complete"}})" "\n"
            R"({"type":"response_item","payload":{"type":"tool_call","input":)";
        const std::size_t nested_offset = boundary_data.size();
        const std::string fake_prefix = R"({"type":"event_msg","payload":{"type":"task_started"},"padding":")";
        const std::string fake_suffix = "\"}}}\n";
        boundary_data += fake_prefix;
        boundary_data.append(static_cast<std::size_t>(kCodexReadBlockBytes) - fake_prefix.size() - fake_suffix.size(), 'x');
        boundary_data += fake_suffix;
        if (boundary_data.size() - static_cast<std::size_t>(kCodexReadBlockBytes) != nested_offset) {
            throw std::runtime_error("Codex nested boundary fixture alignment");
        }
        {
            std::ofstream stream(nested_boundary, std::ios::binary);
            stream << boundary_data;
        }
        if (ReadLatestCodexSessionLifecycle(nested_boundary) != CodexSessionLifecycle::Inactive) {
            throw std::runtime_error("Codex nested read boundary");
        }
        // Conversely, retain a genuine record whose first byte lands on the
        // cut. Its metadata is deliberately beyond the preceding block overlap.
        const auto exact_record = root / L"exact-record-boundary.jsonl";
        std::string terminal_prefix = R"({"type":"event_msg","padding":")";
        terminal_prefix.append(300, 'x');
        terminal_prefix += R"(","payload":{"type":"task_complete","last_agent_message":")";
        const std::string terminal_suffix = "\"}}\n";
        std::string terminal_record = terminal_prefix;
        terminal_record.append(static_cast<std::size_t>(kCodexReadBlockBytes) - terminal_prefix.size() - terminal_suffix.size(), 'x');
        terminal_record += terminal_suffix;
        {
            std::ofstream stream(exact_record, std::ios::binary);
            stream << R"({"type":"event_msg","payload":{"type":"task_started"}})" << '\n' << terminal_record;
        }
        if (ReadLatestCodexSessionLifecycle(exact_record) != CodexSessionLifecycle::Inactive) {
            throw std::runtime_error("Codex real record at read boundary");
        }
    } catch (...) {
        std::filesystem::remove_all(root, error);
        return false;
    }
    std::filesystem::remove_all(root, error);
    return !error;
}

}  // namespace agent_latch
