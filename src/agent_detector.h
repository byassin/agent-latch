#pragma once

#include "openai_ui_activity.h"
#include "types.h"

#include <windows.h>

#include <cstdint>
#include <string_view>
#include <string>
#include <unordered_map>
#include <vector>

namespace agent_latch {

struct Settings;

struct DetectionResult {
    Provider provider{Provider::External};
    unsigned int running_instances{0};
    unsigned int activity_capable_instances{0};
    unsigned int active_task_instances{0};
    bool process_activity_observed{false};
    bool recently_active{false};
    bool in_grace_period{false};
    bool chat_background{false};
    bool chat_hidden{false};
    ULONGLONG grace_remaining_milliseconds{0};
    ULONGLONG last_activity{0};
    std::wstring open_detail;
    std::wstring activity_detail;
    std::vector<std::wstring> codex_session_ids;
};

void ApplyOpenAIActivityToDetectionResult(
    DetectionResult* result,
    const OpenAIMergedActivity& activity,
    ULONGLONG now);
void ApplyDetectionGrace(DetectionResult* result, ULONGLONG now, DWORD grace_seconds);

struct ProcessClassification {
    Provider provider{Provider::External};
    bool is_provider_root{false};
    bool activity_capable{false};
};

enum class CodexSessionLifecycle {
    Unknown,
    Active,
    Inactive,
};

class AgentDetector {
public:
    struct ProcessMetric {
        ULONGLONG creation_time{0};
        ULONGLONG cpu_time{0};
        ULONGLONG io_bytes{0};
        Provider provider{Provider::External};
    };

    std::vector<DetectionResult> Scan(ULONGLONG now, const Settings& settings);
    OpenAIActivitySnapshot ComposerSnapshot() const { return openai_probe_.Snapshot().codex; }
    OpenAIActivitySnapshot ChatGPTSnapshot() const { return openai_probe_.Snapshot().chatgpt; }
    ULONGLONG UnclassifiedOpenAIUntil() const { return unclassified_openai_until_; }

private:
    friend bool RunAgentDetectorSelfTests();
    struct CodexSessionMetric {
        std::uintmax_t size{0};
        ULONGLONG write_time{0};
        bool active{false};
    };

    unsigned int ScanCodexDesktopSessions(ULONGLONG now, ULONGLONG desktop_creation_time);
    unsigned int ScanCodexSessionDirectory(ULONGLONG now, ULONGLONG desktop_creation_time,
                                          const std::wstring& directory);
    void ApplyProviderDelay(DetectionResult& result, ULONGLONG now, const Settings& settings);
    void ApplyComposerActivity(DetectionResult& result, const OpenAIComposerSet& sample,
                               unsigned int active_codex_tasks, ULONGLONG now, const Settings& settings);

    bool initialized_{false};
    bool tracked_codex_tasks_{false};
    std::unordered_map<DWORD, ProcessMetric> previous_metrics_;
    std::unordered_map<int, ULONGLONG> last_activity_;
    std::unordered_map<std::wstring, CodexSessionMetric> codex_sessions_;
    std::vector<std::wstring> codex_candidate_paths_;
    std::vector<std::wstring> active_codex_ids_;
    ULONGLONG last_chat_response_{0};
    bool last_chat_background_{false};
    ULONGLONG chat_disabled_at_{0};
    ULONGLONG unclassified_openai_until_{0};
    ULONGLONG next_codex_discovery_at_{0};
    OpenAIUnifiedActivityProbe openai_probe_;
};

ProcessClassification ClassifyAgentProcess(
    const std::wstring& executable,
    const std::wstring& executable_path);
CodexSessionLifecycle LatestCodexSessionLifecycle(std::string_view json_lines);
bool RunAgentDetectorSelfTests();

}  // namespace agent_latch
