#pragma once

#include <string>
#include <vector>

namespace agent_latch {

struct SleepHistoryRow {
    std::wstring time;
    std::wstring event;
    std::wstring detail;
};

struct SleepHistory {
    std::vector<SleepHistoryRow> rows;
    std::wstring summary;
};

// A read-only snapshot. Invoke on a worker; the Windows System log may be slow
// or unavailable. No event handles or raw log records outlive this call.
SleepHistory ReadSleepHistory(const std::wstring& diagnostics_path);
bool RunSleepHistoryTests();

}  // namespace agent_latch
