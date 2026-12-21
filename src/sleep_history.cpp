#include "sleep_history.h"

#include <windows.h>
#include <winevt.h>

#include <algorithm>
#include <charconv>
#include <cwchar>
#include <deque>
#include <iterator>
#include <memory>
#include <string_view>
#include <utility>

namespace agent_latch {
namespace {

// FILETIME ticks avoid rounding two events on different sides of the same
// second. Use UTC for the entire join, local time only for the final rows.
constexpr ULONGLONG kDay = 86400ULL * 10000000ULL;
constexpr std::size_t kMaxPerSource = 128;
constexpr DWORD kLogBytes = 512 * 1024;

enum class Kind {
    AppStart, AppStop, Recovery, Failure, On, Off, DisplayFailure, Sources, ManualEnd,
    Sleep, Standby, Resume, StandbyExit, Boot, Shutdown, UncleanBoot
};
enum class Coverage { Complete, Partial, Unavailable };
struct Record {
    ULONGLONG ticks;
    Kind kind;
    std::wstring detail;
};

ULONGLONG FileTicks(const FILETIME& time) {
    return (static_cast<ULONGLONG>(time.dwHighDateTime) << 32) | time.dwLowDateTime;
}

ULONGLONG LogTime(std::string_view text) {
    if (text.size() != 24 || text[4] != '-' || text[7] != '-' || text[10] != 'T' ||
        text[13] != ':' || text[16] != ':' || text[19] != '.' || text[23] != 'Z') { return 0; }
    const auto read = [text](std::size_t index, std::size_t length, WORD& target) {
        const auto* begin = text.data() + index;
        const auto result = std::from_chars(begin, begin + length, target);
        return result.ec == std::errc{} && result.ptr == begin + length;
    };
    SYSTEMTIME utc{};
    FILETIME time{};
    if (!read(0, 4, utc.wYear) || !read(5, 2, utc.wMonth) || !read(8, 2, utc.wDay) ||
        !read(11, 2, utc.wHour) || !read(14, 2, utc.wMinute) || !read(17, 2, utc.wSecond) ||
        !read(20, 3, utc.wMilliseconds) || !SystemTimeToFileTime(&utc, &time)) { return 0; }
    return FileTicks(time);
}

SYSTEMTIME LocalTime(ULONGLONG ticks) {
    const FILETIME time{static_cast<DWORD>(ticks), static_cast<DWORD>(ticks >> 32)};
    SYSTEMTIME utc{}, local{};
    if (!FileTimeToSystemTime(&time, &utc) ||
        !SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local)) { return {}; }
    return local;
}

std::wstring LocalClock(const SYSTEMTIME& local) {
    if (!local.wYear) { return L"--:--:--"; }
    wchar_t value[16]{};
    std::swprintf(value, std::size(value), L"%02u:%02u:%02u",
                  local.wHour, local.wMinute, local.wSecond);
    return value;
}

std::string_view Field(std::string_view fields, std::string_view name) {
    while (!fields.empty()) {
        const auto next = fields.find(' ');
        const auto field = fields.substr(0, next);
        if (field.starts_with(name)) { return field.substr(name.size()); }
        if (next == std::string_view::npos) { break; }
        fields.remove_prefix(next + 1);
    }
    return {};
}

// Never copy arbitrary log text to the dashboard, even if a log was edited.
std::wstring KnownProviders(std::string_view names) {
    std::wstring result;
    while (!names.empty()) {
        const auto next = names.find(',');
        const auto name = names.substr(0, next);
        if (name == "Codex" || name == "ChatGPT" || name == "Claude" || name == "OpenCode" || name == "Cursor" ||
            name == "Antigravity" || name == "Manual" || name == "External" || name == "OpenAI") {
            if (!result.empty()) { result += L", "; }
            for (const char ch : name) { result += static_cast<wchar_t>(ch); }
        }
        if (next == std::string_view::npos) { break; }
        names.remove_prefix(next + 1);
    }
    return result;
}

bool ParseLog(std::string_view text, ULONGLONG now, std::vector<Record>& records) {
    bool complete = true;
    while (!text.empty()) {
        const auto newline = text.find('\n');
        if (newline == std::string_view::npos) { return false; } // Concurrent append.
        auto line = text.substr(0, newline);
        text.remove_prefix(newline + 1);
        if (line.ends_with('\r')) { line.remove_suffix(1); }
        if (line.size() <= 25 || line.size() > 2048 || line[24] != '\t') { complete = false; continue; }
        const ULONGLONG ticks = LogTime(line.substr(0, 24));
        if (ticks == 0) { complete = false; continue; }
        if (ticks > now || now - ticks > kDay) { continue; }
        line.remove_prefix(25);
        const auto tab = line.find('\t');
        const auto name = line.substr(0, tab);
        const auto fields = tab == std::string_view::npos ? std::string_view{} : line.substr(tab + 1);
        if (name == "power_request_state" || name == "display_request_failed") {
            const auto active = Field(fields, "active=");
            const auto system = Field(fields, "system=");
            if (active == "1" && system == "1" && Field(fields, "system_error=") == "0") {
                records.push_back({ticks, name == "power_request_state" ? Kind::On : Kind::DisplayFailure, {}});
            } else if (active == "0" && system == "0") {
                records.push_back({ticks, Kind::Off, {}});
            } else { complete = false; }
        } else if (name == "latch_state") {
            records.push_back({ticks, Kind::Sources, KnownProviders(Field(fields, "providers="))});
        } else if (name == "app_started") {
            records.push_back({ticks, Kind::AppStart, {}});
        } else if (name == "app_stopped") {
            records.push_back({ticks, Kind::AppStop, {}});
        } else if (name == "app_restarted") {
            records.push_back({ticks, Kind::Recovery, {}});
        } else if (name == "manual_session_ended") {
            records.push_back({ticks, Kind::ManualEnd,
                Field(fields, "reason=") == "timer_expired" ? L"Timer expired" : L"Manual override stopped"});
        } else if (name == "power_request_failed") {
            records.push_back({ticks, Kind::Failure, L"Windows request failed"});
        } else if (name == "restart_suppressed" || name == "restart_launch_failed" ||
                   name == "initialization_failed") {
            records.push_back({ticks, Kind::Failure, L"AgentLatch could not start"});
        }
    }
    return complete;
}

bool ReadLog(const std::wstring& path, bool optional, ULONGLONG now, std::vector<Record>& records) {
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
        FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) { return optional && GetLastError() == ERROR_FILE_NOT_FOUND; }
    std::unique_ptr<void, decltype(&CloseHandle)> owner(file, &CloseHandle);
    LARGE_INTEGER size{};
    if (GetFileType(file) != FILE_TYPE_DISK || !GetFileSizeEx(file, &size) ||
        size.QuadPart < 0 || size.QuadPart > kLogBytes) { return false; }
    std::string text(static_cast<std::size_t>(size.QuadPart), '\0');
    DWORD read = 0;
    return ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr) &&
        read == text.size() && ParseLog(text, now, records);
}

using EventHandle = std::unique_ptr<void, decltype(&EvtClose)>;

// Render only known typed fields. In particular, never request event XML,
// formatted messages, machine/user names, paths or shutdown comments.
Coverage ReadSystemLog(ULONGLONG now, std::vector<Record>& records) {
    constexpr auto query =
        L"*[System[TimeCreated[timediff(@SystemTime) <= 86400000] and ("
        L"(Provider[@Name='Microsoft-Windows-Kernel-Power'] and "
        L"(EventID=41 or EventID=42 or EventID=107 or EventID=506 or EventID=507)) or "
        L"(Provider[@Name='Microsoft-Windows-Kernel-General'] and (EventID=12 or EventID=13)))]]";
    const EventHandle events(EvtQuery(nullptr, L"System", query,
        EvtQueryChannelPath | EvtQueryReverseDirection), &EvtClose);
    LPCWSTR paths[]{L"Event/System/EventID", L"Event/System/TimeCreated/@SystemTime",
                    L"Event/EventData/Data[@Name='EffectiveState']", L"Event/EventData/Data[@Name='Reason']"};
    const EventHandle context(EvtCreateRenderContext(static_cast<DWORD>(std::size(paths)),
        paths, EvtRenderContextValues), &EvtClose);
    if (!events || !context) { return Coverage::Unavailable; }
    Coverage status = Coverage::Complete;
    const auto started = GetTickCount64();
    for (std::size_t count = 0; count <= kMaxPerSource; ++count) {
        EVT_HANDLE handle{};
        DWORD returned = 0;
        if (!EvtNext(events.get(), 1, &handle, 500, 0, &returned)) {
            if (GetLastError() == ERROR_NO_MORE_ITEMS) { return status; }
            return count == 0 ? Coverage::Unavailable : Coverage::Partial;
        }
        const EventHandle item(handle, &EvtClose);
        if (!item || count == kMaxPerSource || GetTickCount64() - started > 2000) { return Coverage::Partial; }
        EVT_VARIANT values[8]{};
        DWORD used = 0, properties = 0;
        if (!EvtRender(context.get(), item.get(), EvtRenderEventValues, static_cast<DWORD>(sizeof(values)),
                values, &used, &properties) ||
            properties != std::size(paths) || values[0].Type != EvtVarTypeUInt16 ||
            values[1].Type != EvtVarTypeFileTime) {
            status = Coverage::Partial;
            continue;
        }
        const ULONGLONG ticks = values[1].FileTimeVal;
        if (ticks > now || now - ticks > kDay) { continue; }
        switch (values[0].UInt16Val) {
            case 12: records.push_back({ticks, Kind::Boot, L"Windows started"}); break;
            case 13: records.push_back({ticks, Kind::Shutdown, L"Windows began shutting down"}); break;
            case 41: records.push_back({ticks, Kind::UncleanBoot, L"Previous shutdown was not clean"}); break;
            case 42: {
                std::wstring reason = L"Reason unavailable";
                if (values[3].Type == EvtVarTypeUInt32) {
                    const DWORD code = values[3].UInt32Val;
                    reason = code == 7 ? L"System idle" : L"Windows reason " + std::to_wstring(code);
                }
                const bool hibernate = values[2].Type == EvtVarTypeUInt32 &&
                    values[2].UInt32Val == PowerSystemHibernate;
                records.push_back({ticks, Kind::Sleep, hibernate ? L"Hibernate: " + reason : reason});
                break;
            }
            case 107: records.push_back({ticks, Kind::Resume, L"Windows resumed from sleep"}); break;
            case 506: records.push_back({ticks, Kind::Standby, L"Modern Standby"}); break;
            case 507: records.push_back({ticks, Kind::StandbyExit, L"Exited Modern Standby"}); break;
        }
    }
    return status;
}

SleepHistory Timeline(std::vector<Record>& records, ULONGLONG now, bool log_read, Coverage windows) {
    // Preserve diagnostic file order within the same millisecond. Do not let a
    // busy agent displace overnight Windows events from the visible history.
    std::stable_sort(records.begin(), records.end(), [](const Record& left, const Record& right) {
        return left.ticks < right.ticks;
    });
    const SYSTEMTIME today = LocalTime(now);
    struct Entry { bool system, sources; SleepHistoryRow row; };
    std::deque<Entry> rows;
    std::size_t local_count = 0, sleep_count = 0;
    bool truncated = false;
    std::wstring last_request;
    std::wstring providers;
    bool observed_request = false;
    Kind last = Kind::AppStart;
    for (std::size_t index = 0; index < records.size(); ++index) {
        const auto& record = records[index];
        const auto kind = record.kind;
        const bool requested = last == Kind::On || last == Kind::DisplayFailure;
        if (kind == Kind::Sources) {
            if (record.detail == providers) { continue; }
            providers = record.detail;
            if (providers.empty()) { continue; }
            // A newly acquired request is normally logged directly after its
            // latch snapshot. Prefer that evidence over a redundant source row.
            if (!requested && index + 1 < records.size() &&
                records[index + 1].ticks - record.ticks <= 10000000ULL &&
                (records[index + 1].kind == Kind::On || records[index + 1].kind == Kind::DisplayFailure)) {
                continue;
            }
        }
        const SYSTEMTIME local = LocalTime(record.ticks);
        SleepHistoryRow row{LocalClock(local), {}, record.detail};
        bool from_windows = false;
        switch (kind) {
            case Kind::AppStart:
                row.event = L"Monitor started";
                row.detail = L"AgentLatch started monitoring";
                providers.clear();
                last = kind;
                last_request.clear();
                break;
            case Kind::AppStop:
                row.event = L"Monitor stopped";
                row.detail = L"AgentLatch exited";
                last = kind;
                last_request = L"Monitor stopped at " + row.time;
                break;
            case Kind::Recovery:
                row.event = L"Recovery";
                row.detail = L"Watchdog relaunched AgentLatch";
                break;
            case Kind::Failure:
                row.event = L"Monitor error";
                last_request = L"Error at " + row.time;
                if (last == kind) { continue; }
                last = kind;
                break;
            case Kind::On:
            case Kind::DisplayFailure:
                row.event = kind == Kind::On ? L"Protection on" : L"Display error";
                row.detail = kind == Kind::DisplayFailure ? L"System on; screen request failed" :
                    providers.empty() ? L"Windows accepted the idle sleep request" : providers;
                observed_request = true;
                last_request = L"Last request: on at " + row.time;
                // Heartbeats refresh the evidence time without flooding the
                // timeline with unchanged requests.
                if (last == kind) { continue; }
                last = kind;
                break;
            case Kind::Off:
                row.event = L"Protection off";
                row.detail = L"AgentLatch has no idle sleep request";
                observed_request = true;
                last_request = L"Last request: off at " + row.time;
                if (last == kind) { continue; }
                last = kind;
                break;
            case Kind::Sources:
                row.event = L"Active sources";
                if (!requested) { row.detail += L" · Request unverified"; }
                break;
            case Kind::ManualEnd:
                row.event = L"Override ended";
                break;
            case Kind::Sleep:
            case Kind::Standby:
            case Kind::Shutdown:
            case Kind::Boot:
            case Kind::UncleanBoot:
            case Kind::Resume:
            case Kind::StandbyExit:
                from_windows = true;
                if (kind == Kind::Sleep || kind == Kind::Standby || kind == Kind::Shutdown) {
                    row.event = kind == Kind::Sleep ? L"Windows sleep" :
                        kind == Kind::Shutdown ? L"Shutdown" : L"Standby";
                    if (kind != Kind::Shutdown) { ++sleep_count; }
                    row.detail += L" · ";
                    row.detail += last_request.empty() ? L"No prior request record" : last_request;
                    if (requested && !providers.empty()) { row.detail += L" (" + providers + L")"; }
                } else if (kind == Kind::Boot || kind == Kind::UncleanBoot) {
                    row.event = kind == Kind::Boot ? L"Windows start" : L"Unclean reboot";
                } else {
                    row.event = L"Windows wake";
                }
                // A request from a previous power cycle is not evidence for
                // the next one, even if a fresh resume/start log is missing.
                last_request.clear();
                providers.clear();
                last = kind;
                break;
        }
        if (!from_windows && ++local_count > kMaxPerSource) {
            truncated = true;
            auto oldest = std::find_if(rows.begin(), rows.end(), [](const Entry& entry) { return entry.sources; });
            if (oldest == rows.end()) {
                if (kind == Kind::Sources) { continue; }
                oldest = std::find_if(rows.begin(), rows.end(), [](const Entry& entry) { return !entry.system; });
            }
            rows.erase(oldest);
        }
        if (local.wYear && (local.wDay != today.wDay || local.wMonth != today.wMonth)) {
            row.detail += L" · Yesterday";
        }
        rows.push_back({from_windows, kind == Kind::Sources, std::move(row)});
    }
    SleepHistory result;
    result.rows.reserve(rows.size());
    for (auto it = rows.rbegin(); it != rows.rend(); ++it) { result.rows.push_back(std::move(it->row)); }
    auto& summary = result.summary;
    summary = L"24h · Local time · ";
    if (windows == Coverage::Unavailable && !log_read && rows.empty()) { summary += L"Logs unavailable"; }
    else if (windows == Coverage::Unavailable && !log_read) { summary += L"Windows unavailable · App gaps"; }
    else if (windows == Coverage::Unavailable) { summary += L"Windows log unavailable"; }
    else if (windows == Coverage::Partial && !log_read) { summary += L"Partial Windows and app logs"; }
    else if (windows == Coverage::Partial) { summary += L"Partial Windows log"; }
    else if (!log_read) { summary += L"Partial app log"; }
    else if (!observed_request) { summary += L"No request records"; }
    else if (sleep_count == 0) { summary += L"No sleep recorded"; }
    else { summary += std::to_wstring(sleep_count) + (sleep_count == 1 ? L" sleep event" : L" sleep events"); }
    if (truncated) { summary += L" · Recent only"; }
    return result;
}

}  // namespace

SleepHistory ReadSleepHistory(const std::wstring& diagnostics_path) {
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    const auto now = FileTicks(time);
    std::vector<Record> records;
    bool log_read = false;
    const auto separator = diagnostics_path.find_last_of(L"\\/");
    if (separator != std::wstring::npos) {
        const auto previous = diagnostics_path.substr(0, separator + 1) + L"diagnostics.previous.log";
        const bool previous_read = ReadLog(previous, true, now, records);
        log_read = ReadLog(diagnostics_path, false, now, records) && previous_read;
    }
    const auto windows = ReadSystemLog(now, records);
    return Timeline(records, now, log_read, windows);
}

bool RunSleepHistoryTests() {
    const ULONGLONG now = LogTime("2026-10-30T03:15:20.000Z");
    if (!now || LogTime("2026-10-32T03:15:20.000Z") ||
        LogTime("2026-10-30T03:xx:20.000Z")) { return false; }
    std::vector<Record> records;
    if (!ParseLog(
        "2026-10-29T03:15:19.999Z\tapp_started\tpid=old\r\n"
        "2026-10-29T03:15:20.000Z\tapp_started\tpid=hidden\r\n"
        "2026-10-30T03:15:16.000Z\tlatch_state\tactive=1 providers=Codex,hidden,Claude,ChatGPT,OpenAI\r\n"
        "2026-10-30T03:15:16.000Z\tpower_request_state\tactive=1 system=1 system_error=0\r\n"
        "2026-10-30T03:15:17.000Z\tmanual_session_ended\treason=timer_expired\r\n"
        "2026-10-30T03:15:18.000Z\tpower_request_state\tactive=0 system=0 system_error=0\r\n"
        "2026-10-30T03:15:20.100Z\tapp_stopped\r\n", now, records) || records.size() != 5) { return false; }
    records.push_back({now, Kind::Sleep, L"System idle"});
    records.push_back({now - 10000000, Kind::Sleep, L"System idle"});
    records.push_back({now - 35000000, Kind::Standby, L"Modern Standby"});
    const auto report = Timeline(records, now, true, Coverage::Complete);
    if (report.rows.size() != 7 || report.summary.find(L"3 sleep events") == std::wstring::npos ||
        report.rows[0].detail.find(L"No prior") == std::wstring::npos ||
        report.rows[1].detail.find(L"off at") == std::wstring::npos ||
        report.rows[4].detail.find(L"on at") == std::wstring::npos ||
        report.rows[4].detail.find(L"Codex, Claude, ChatGPT, OpenAI") == std::wstring::npos) { return false; }
    for (const auto& row : report.rows) {
        if (row.time.size() != 8 || row.detail.find(L"hidden") != std::wstring::npos) { return false; }
    }
    if (ParseLog("broken\npartial", now, records)) { return false; }
    for (std::size_t i = 0; i < kMaxPerSource; ++i) {
        records.push_back({now, i % 2 == 0 ? Kind::Off : Kind::On, {}});
    }
    const auto capped = Timeline(records, now, true, Coverage::Complete);
    if (capped.rows.size() != kMaxPerSource + 3 ||
        capped.summary.find(L"Recent only") == std::wstring::npos) { return false; }
    records = {{now - 30000000, Kind::On, {}}, {now - 20000000, Kind::On, {}},
               {now - 10000000, Kind::Sleep, L"System idle"}, {now, Kind::Sources, L"Codex"}};
    const auto heartbeat = Timeline(records, now, true, Coverage::Complete);
    if (heartbeat.rows.size() != 3 ||
        heartbeat.rows[0].detail.find(L"Request unverified") == std::wstring::npos ||
        heartbeat.rows[1].detail.find(LocalClock(LocalTime(now - 20000000))) == std::wstring::npos) {
        return false;
    }
    records.clear();
    const auto missing = Timeline(records, now, false, Coverage::Unavailable);
    return missing.rows.empty() && missing.summary.find(L"unavailable") != std::wstring::npos;
}

}  // namespace agent_latch
