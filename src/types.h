#pragma once

#include <windows.h>

#include <string>
#include <vector>

namespace agent_latch {

enum class Provider {
    Manual,
    Codex,
    ClaudeCode,
    Cursor,
    OpenCode,
    GeminiCli,
    ChatGPT,
    External,
};

enum class LatchKind {
    Manual,
    Timer,
    Hook,
    Detector,
    External,
    RestartGrace,
    // Internal only. Not a provider, a CLI lease or an accepted IPC kind.
    OpenAIBackground,
};

enum class ChatSignal { None, Background, Hidden };

struct Latch {
    std::wstring id;
    Provider provider{Provider::External};
    LatchKind kind{LatchKind::External};
    std::wstring label;
    std::wstring detail;
    ULONGLONG created_at{0};
    ULONGLONG renewed_at{0};
    ULONGLONG expires_at{0};
    unsigned int instance_count{1};
    bool in_grace_period{false};
    // In-memory hook correlation only. Never rendered or included in reports.
    std::wstring turn_id;
    // In-memory detector correlation only. A blank entry is a lifecycle
    // record without a usable ID. No entries means anonymous UI/CLI evidence.
    std::vector<std::wstring> codex_session_ids;
    ChatSignal chat_signal{ChatSignal::None};
};

const wchar_t* ProviderName(Provider provider);
const wchar_t* ProviderShortName(Provider provider);
const wchar_t* ProviderKey(Provider provider);
Provider ProviderFromString(const std::wstring& value);

}  // namespace agent_latch
