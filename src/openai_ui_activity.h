#pragma once

#include <windows.h>

#include <memory>
#include <string>
#include <vector>

namespace agent_latch {

inline constexpr ULONGLONG kOpenAIActivityMaximumAgeMilliseconds = 4000;

enum class OpenAISurface {
    Unknown,
    ChatGPT,
    Codex,
    Unified,
};

enum class OpenAIResponseState {
    Unknown,
    Inactive,
    Responding,
};

struct OpenAIComposerObservation {
    std::wstring name;
    std::wstring class_name;
    std::wstring document_name;
    bool is_enabled{false};
    bool is_offscreen{false};
    OpenAISurface editor_surface{OpenAISurface::Unknown};
    bool shared_editor_label{false};
    bool selected_project_working{false};
};

struct OpenAIActivitySnapshot {
    OpenAIResponseState state{OpenAIResponseState::Unknown};
    OpenAISurface surface{OpenAISurface::Unknown};
    ULONGLONG observed_at{0};
    unsigned int responses{0};
};

// One sample covers all exposed composers in all targeted app windows.
struct OpenAIComposerSet {
    OpenAIActivitySnapshot codex;
    OpenAIActivitySnapshot chatgpt;
    // A brief positive observation may fall between two monitor ticks.
    // Keep its original time separate from the current live control state.
    ULONGLONG recent_chatgpt_response_at{0};
    unsigned int background_chatgpt_responses{0};
    bool background_chatgpt_completed{false};
    // Only an expiry, never attributed to either provider. Repeated polls
    // of an old sample must not extend the fallback.
    ULONGLONG unclassified_openai_until{0};

    void Add(const OpenAIActivitySnapshot& candidate);
    bool HasRecentChatGPTResponse(ULONGLONG now) const;
};

bool RunOpenAIBurstTests();

struct OpenAIMergedActivity {
    unsigned int active_instances{0};
    std::wstring detail;
};

OpenAIMergedActivity CodexActivity(
    unsigned int active_codex_tasks,
    const OpenAIActivitySnapshot& snapshot,
    ULONGLONG now,
    ULONGLONG maximum_age);
OpenAIMergedActivity ChatGPTActivity(
    const OpenAIActivitySnapshot& snapshot,
    ULONGLONG now,
    ULONGLONG maximum_age);

OpenAISurface OpenAIEditorSurface(const std::wstring& editor_label);
bool IsOpenAIComposerClass(const std::wstring& class_name);
std::vector<DWORD> NormalizeOpenAITargets(std::vector<DWORD> process_ids);

class OpenAIComposerClassifier {
public:
    OpenAIActivitySnapshot Observe(
        const OpenAIComposerObservation& observation,
        ULONGLONG observed_at);

private:
    std::wstring localized_idle_label_;
    std::wstring disabled_candidate_label_;
    unsigned int disabled_candidate_samples_{0};
};

class OpenAIUnifiedActivityProbe {
public:
    OpenAIUnifiedActivityProbe();
    ~OpenAIUnifiedActivityProbe();

    OpenAIUnifiedActivityProbe(const OpenAIUnifiedActivityProbe&) = delete;
    OpenAIUnifiedActivityProbe& operator=(const OpenAIUnifiedActivityProbe&) = delete;

    void SetTargets(std::vector<DWORD> process_ids, bool track_chat = true, bool track_codex = true);
    OpenAIComposerSet Snapshot() const;

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace agent_latch
