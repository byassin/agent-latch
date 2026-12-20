#pragma once

#include <span>
#include <string>
#include <string_view>

namespace agent_latch {

enum class CodexTrust { Unknown, Trusted, NeedsApproval, Disabled };

bool IsAgentLatchCodexCommand(const std::wstring& command, const std::wstring& executable);
// Explicit, read-only check of user hooks. No thread, turn, config write or trust grant.
CodexTrust QueryCodexTrust(const std::wstring& file, const std::wstring& executable,
                           std::span<const std::string_view> events);
bool RunCodexTrustTests();

}  // namespace agent_latch
