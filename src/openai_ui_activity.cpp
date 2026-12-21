#include "openai_ui_activity.h"

#include <objbase.h>
#include <uiautomation.h>

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cwchar>
#include <cwctype>
#include <map>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <unordered_set>
#include <utility>

namespace agent_latch {
namespace {

constexpr unsigned int kLocalizedIdleSamplesRequired = 3;

bool EqualsInsensitive(const std::wstring& left, const wchar_t* right) {
    return _wcsicmp(left.c_str(), right) == 0;
}

bool HasClassToken(const std::wstring& class_name, const std::wstring& token) {
    std::size_t position = 0;
    while (position < class_name.size()) {
        while (position < class_name.size() && std::iswspace(class_name[position])) {
            ++position;
        }
        const std::size_t start = position;
        while (position < class_name.size() && !std::iswspace(class_name[position])) {
            ++position;
        }
        if (class_name.compare(start, position - start, token) == 0) {
            return true;
        }
    }
    return false;
}

OpenAISurface SurfaceFromDocumentName(const std::wstring& document_name) {
    if (EqualsInsensitive(document_name, L"ChatGPT")) {
        return OpenAISurface::ChatGPT;
    }
    if (EqualsInsensitive(document_name, L"Codex")) {
        return OpenAISurface::Codex;
    }
    return OpenAISurface::Unknown;
}

OpenAIActivitySnapshot MakeSnapshot(
    OpenAIResponseState state,
    OpenAISurface surface,
    ULONGLONG observed_at) {
    return OpenAIActivitySnapshot{state, surface, observed_at};
}

std::wstring TakeBstr(BSTR value) {
    if (value == nullptr) {
        return {};
    }
    std::wstring result(value, SysStringLen(value));
    SysFreeString(value);
    return result;
}

std::wstring ReadElementName(IUIAutomationElement* element) {
    BSTR value = nullptr;
    if (FAILED(element->get_CurrentName(&value))) {
        SysFreeString(value);
        return {};
    }
    return TakeBstr(value);
}

std::wstring ReadElementClassName(IUIAutomationElement* element) {
    BSTR value = nullptr;
    if (FAILED(element->get_CurrentClassName(&value))) {
        SysFreeString(value);
        return {};
    }
    return TakeBstr(value);
}

OpenAISurface ReadComposerEditor(
    IUIAutomationElement* body,
    IUIAutomationTreeWalker* walker,
    bool* shared_label) {
    // Only the associated editor's accessible label, never its Value, text
    // pattern, or a page-wide search that might pick up a different pane.
    // Chromium exposes the layout container only in the raw tree. FindFirst
    // on this element's control view can return no children even when visible.
    IUIAutomationElement* child = nullptr;
    walker->GetFirstChildElement(body, &child);
    while (child) {
        CONTROLTYPEID type = 0;
        if (SUCCEEDED(child->get_CurrentControlType(&type)) && type == UIA_EditControlTypeId &&
            HasClassToken(ReadElementClassName(child), L"ProseMirror")) {
            const auto label = ReadElementName(child);
            *shared_label = EqualsInsensitive(label, L"Work with ChatGPT");
            const OpenAISurface surface = OpenAIEditorSurface(label);
            child->Release();
            return surface;
        }
        IUIAutomationElement* next = nullptr;
        walker->GetNextSiblingElement(child, &next);
        child->Release();
        child = next;
    }
    return OpenAISurface::Unknown;
}

void ReadComposerContext(
    IUIAutomationElement* element,
    IUIAutomationTreeWalker* walker,
    OpenAIComposerObservation* observation) {
    IUIAutomationElement* current = element;
    current->AddRef();
    for (unsigned int depth = 0; depth < 64; ++depth) {
        IUIAutomationElement* parent = nullptr;
        const HRESULT parent_result = walker->GetParentElement(current, &parent);
        current->Release();
        current = parent;
        if (FAILED(parent_result) || current == nullptr) {
            return;
        }
        CONTROLTYPEID control_type = 0;
        if (SUCCEEDED(current->get_CurrentControlType(&control_type)) &&
            control_type == UIA_DocumentControlTypeId) {
            const std::wstring name = ReadElementName(current);
            // Keep only product markers, not arbitrary document names.
            if (!name.empty()) {
                observation->document_name = SurfaceFromDocumentName(name) == OpenAISurface::Unknown
                                                 ? L"Other" : name;
            }
            current->Release();
            return;
        }
        if (depth == 0 || ReadElementClassName(current).find(L"ComposerLayoutBody-") != std::wstring::npos) {
            observation->editor_surface = ReadComposerEditor(current, walker, &observation->shared_editor_label);
            if (observation->editor_surface != OpenAISurface::Unknown) {
                current->Release();
                return;
            }
        }
    }
    current->Release();
}

bool ReadComposerObservation(
    IUIAutomationElement* element,
    IUIAutomationTreeWalker* walker,
    OpenAIComposerObservation* observation) {
    if (observation == nullptr) {
        return false;
    }
    if (observation->class_name.empty()) { observation->class_name = ReadElementClassName(element); }
    if (!IsOpenAIComposerClass(observation->class_name)) {
        return false;
    }
    observation->name = ReadElementName(element);
    ReadComposerContext(element, walker, observation);
    BOOL enabled = FALSE;
    BOOL offscreen = FALSE;
    if (FAILED(element->get_CurrentIsEnabled(&enabled))) {
        return false;
    }
    element->get_CurrentIsOffscreen(&offscreen);
    observation->is_enabled = enabled != FALSE;
    observation->is_offscreen = offscreen != FALSE;
    return true;
}

// Never identify a conversation by its name or by "Working" alone. These are
// transient UI Automation IDs, scoped to one window and target generation.
using RowId = std::vector<int>;
enum class ThreadGroup { Unknown, Recents, ChatProject, CodeProject };
struct ThreadRow {
    RowId id;
    bool selected;
    bool working;
    ThreadGroup group{ThreadGroup::Unknown};
};

ThreadGroup GroupMarker(const std::wstring& classes, unsigned int depth) {
    if ((depth == 1 && HasClassToken(classes, L"cursor-grab")) ||
        HasClassToken(classes, L"group/cwd")) { return ThreadGroup::CodeProject; }
    if (classes.find(L"data-[chatgpt-project-conversation-drop-target=hovered]:") != std::wstring::npos) {
        return ThreadGroup::ChatProject;
    }
    if (depth == 4 && classes.find(L"nav-section-chevron") != std::wstring::npos) {
        return ThreadGroup::Recents;
    }
    return ThreadGroup::Unknown;
}

ThreadGroup ReadThreadGroup(IUIAutomationElement* button, IUIAutomationTreeWalker* walker) {
    IUIAutomationElement* current = button;
    current->AddRef();
    ThreadGroup group = ThreadGroup::Unknown;
    for (unsigned int depth = 1; depth <= 5 && group == ThreadGroup::Unknown; ++depth) {
        IUIAutomationElement* parent = nullptr;
        const HRESULT result = walker->GetParentElement(current, &parent);
        current->Release();
        if (FAILED(result) || !parent) { return ThreadGroup::Unknown; }
        current = parent;
        group = GroupMarker(ReadElementClassName(current), depth);
    }
    current->Release();
    return group;
}

RowId RuntimeId(IUIAutomationElement* element) {
    SAFEARRAY* array = nullptr;
    RowId id;
    if (SUCCEEDED(element->GetRuntimeId(&array)) && array) {
        LONG first = 0, last = 0;
        if (SafeArrayGetDim(array) == 1 && SafeArrayGetElemsize(array) == sizeof(int) &&
            SUCCEEDED(SafeArrayGetLBound(array, 1, &first)) &&
            SUCCEEDED(SafeArrayGetUBound(array, 1, &last)) &&
            first == 0 && last >= 0 && last < 64) {
            void* data = nullptr;
            if (SUCCEEDED(SafeArrayAccessData(array, &data))) {
                const auto* values = static_cast<const int*>(data);
                id.assign(values, values + last + 1);
                SafeArrayUnaccessData(array);
            }
        }
        SafeArrayDestroy(array);
    }
    return id;
}

void ReadThreadRow(IUIAutomationElement* button, const std::wstring& classes,
                   IUIAutomationCondition* status_condition, IUIAutomationTreeWalker* walker,
                   std::vector<ThreadRow>& rows) {
    if (!HasClassToken(classes, L"sidebar-item") ||
        classes.find(L"data-[app-action-sidebar-thread-selected=true]") == std::wstring::npos) { return; }
    const bool selected = HasClassToken(classes, L"[--color-text:var(--color-text-emphasis)]");
    auto id = RuntimeId(button);
    if (id.empty()) { return; }
    IUIAutomationElement* indicator = nullptr;
    if (FAILED(button->FindFirst(TreeScope_Children, status_condition, &indicator))) { return; }
    const bool working = indicator && EqualsInsensitive(ReadElementName(indicator), L"Working");
    if (indicator) { indicator->Release(); }
    // Only active or selected rows need the extra ancestry queries.
    const auto group = selected || working ? ReadThreadGroup(button, walker) : ThreadGroup::Unknown;
    rows.push_back({std::move(id), selected, working, group});
}

struct ChatRows {
    static constexpr ULONGLONG kMaxHiddenMs = 60 * 60 * 1000;
    static constexpr ULONGLONG kMaxUnclassifiedMs = 10 * 60 * 1000;
    struct Entry {
        ThreadGroup group;
        ULONGLONG confirmed_at{0};
        bool working{false};
        unsigned int idle_scans{0};
    };
    std::map<RowId, Entry> tracked;
    ULONGLONG last_scan{0};
    ULONGLONG fallback_since{0};
    unsigned int quiet_scans{0};

    void Update(const std::vector<ThreadRow>& rows, bool visible_chat, bool idle_chat, ULONGLONG now,
                OpenAIComposerSet& sample) {
        if (now < last_scan || now - last_scan > kOpenAIActivityMaximumAgeMilliseconds) {
            tracked.clear();
        }
        last_scan = now;
        const auto selected = std::count_if(rows.begin(), rows.end(), [](const auto& row){ return row.selected; });
        std::map<RowId, Entry> next;
        bool ambiguous = false;
        bool repeated = false;
        for (const auto& row : rows) {
            if (row.group == ThreadGroup::CodeProject) { continue; }
            const auto old = tracked.find(row.id);
            // Idle, unselected rows skip ancestry checks for performance.
            const bool match = old != tracked.end() &&
                ((!row.working && !row.selected) || row.group == old->second.group ||
                 (old->second.group == ThreadGroup::Unknown && !old->second.confirmed_at));
            Entry entry = match ? old->second : Entry{row.group};
            if (row.selected || row.working) { entry.group = row.group; }
            if (row.selected) {
                // A single identified composer can bind even an idle row.
                // Selection alone, or a different pane, cannot do so.
                if (selected != 1 || (!visible_chat && !idle_chat)) { continue; }
                if (visible_chat || (!row.working && row.group != ThreadGroup::Unknown)) {
                    entry.confirmed_at = now;
                }
            }
            if (!row.working) {
                if (entry.working && ++entry.idle_scans >= 2) {
                    if (entry.confirmed_at) { sample.background_chatgpt_completed = true; }
                    entry.working = false;
                }
                next.emplace(row.id, entry);
                continue;
            }
            // Once a chat identity ages out, a *new* transition can still
            // qualify for the neutral fallback. Never extend a stuck dot.
            if (!entry.working && entry.confirmed_at && now - entry.confirmed_at >= kMaxHiddenMs) {
                entry.confirmed_at = 0;
            }
            if (entry.confirmed_at) {
                if (!row.selected && now - entry.confirmed_at < kMaxHiddenMs) {
                    ++sample.background_chatgpt_responses;
                    sample.recent_chatgpt_response_at = now;
                }
            } else {
                // Chat-project containers can be rediscovered on a cold
                // start. Generic Recents require a witnessed idle -> busy
                // transition. Neither is proof of the provider by itself.
                if (row.selected || (row.group != ThreadGroup::ChatProject &&
                    !(row.group == ThreadGroup::Recents && match))) { continue; }
                ambiguous = true;
                repeated = repeated || (entry.working && !entry.idle_scans);
            }
            entry.working = true;
            entry.idle_scans = 0;
            next.emplace(row.id, entry);
        }
        tracked = std::move(next);
        // This limit belongs to the window, not a transient ID. Rebuilding
        // the sidebar or replacing a row cannot buy another ten minutes.
        if (ambiguous) {
            quiet_scans = 0;
            if (!fallback_since) { fallback_since = now; }
            if (repeated && now >= fallback_since && now - fallback_since < kMaxUnclassifiedMs) {
                sample.unclassified_openai_until = std::max(sample.unclassified_openai_until,
                    std::min(now + kOpenAIActivityMaximumAgeMilliseconds, fallback_since + kMaxUnclassifiedMs));
            }
        } else if (fallback_since && !rows.empty() && ++quiet_scans >= 2) {
            fallback_since = 0;
        }
    }
};

struct WindowEnumeration {
    const std::unordered_set<DWORD>* process_ids{nullptr};
    std::vector<HWND>* windows{nullptr};
};

BOOL CALLBACK CollectTargetWindow(HWND window, LPARAM parameter) {
    auto* enumeration = reinterpret_cast<WindowEnumeration*>(parameter);
    DWORD process_id = 0;
    GetWindowThreadProcessId(window, &process_id);
    if (process_id != 0 && enumeration->process_ids->contains(process_id)) {
        enumeration->windows->push_back(window);
    }
    return TRUE;
}

std::vector<HWND> FindTargetWindows(const std::vector<DWORD>& process_ids) {
    const std::unordered_set<DWORD> targets(process_ids.begin(), process_ids.end());
    std::vector<HWND> windows;
    WindowEnumeration enumeration{&targets, &windows};
    EnumWindows(CollectTargetWindow, reinterpret_cast<LPARAM>(&enumeration));
    return windows;
}

}  // namespace

bool IsOpenAIComposerClass(const std::wstring& class_name) {
    return HasClassToken(class_name, L"size-token-button-composer") &&
           (HasClassToken(class_name, L"bg-primary-solid") ||
            (HasClassToken(class_name, L"bg-neutral-solid") &&
             HasClassToken(class_name, L"text-neutral-solid")) ||
            (HasClassToken(class_name, L"bg-composer-primary") &&
             HasClassToken(class_name, L"text-composer-primary")));
}

OpenAISurface OpenAIEditorSurface(const std::wstring& editor_label) {
    if (EqualsInsensitive(editor_label, L"Work with Codex") ||
        EqualsInsensitive(editor_label, L"Ask Codex to do anything")) {
        return OpenAISurface::Codex;
    }
    if (EqualsInsensitive(editor_label, L"Ask ChatGPT") ||
        EqualsInsensitive(editor_label, L"Work with ChatGPT")) {
        return OpenAISurface::ChatGPT;
    }
    return OpenAISurface::Unknown;
}

std::vector<DWORD> NormalizeOpenAITargets(std::vector<DWORD> process_ids) {
    std::erase(process_ids, DWORD{0});
    std::sort(process_ids.begin(), process_ids.end());
    process_ids.erase(std::unique(process_ids.begin(), process_ids.end()), process_ids.end());
    return process_ids;
}

void OpenAIComposerSet::Add(const OpenAIActivitySnapshot& candidate) {
    if (candidate.state == OpenAIResponseState::Unknown || candidate.surface == OpenAISurface::Unknown) {
        return;
    }
    auto& slot = candidate.surface == OpenAISurface::ChatGPT ? chatgpt : codex;
    if (candidate.state == OpenAIResponseState::Responding) {
        if (candidate.surface == OpenAISurface::ChatGPT) { recent_chatgpt_response_at = candidate.observed_at; }
        // An unclassified response is only a fallback, not another task.
        if (slot.state == OpenAIResponseState::Responding) {
            if (candidate.surface == OpenAISurface::Unified) { return; }
            if (slot.surface == candidate.surface) {
                ++slot.responses;
                return;
            }
        }
        slot = candidate;
        slot.responses = 1;
    } else if (slot.state != OpenAIResponseState::Responding &&
               (slot.state == OpenAIResponseState::Unknown || candidate.surface != OpenAISurface::Unified)) {
        slot = candidate;
    }
}

bool OpenAIComposerSet::HasRecentChatGPTResponse(ULONGLONG now) const {
    return recent_chatgpt_response_at && now >= recent_chatgpt_response_at &&
           now - recent_chatgpt_response_at <= kOpenAIActivityMaximumAgeMilliseconds;
}

static bool RunHiddenStartTests() {
    using enum ThreadGroup;
    if (GroupMarker(L"cursor-grab active:cursor-grabbing", 1) != CodeProject ||
        GroupMarker(L"group/cwd", 5) != CodeProject ||
        GroupMarker(L"data-[chatgpt-project-conversation-drop-target=hovered]:rounded-md", 4) != ChatProject ||
        GroupMarker(L"group/nav-section-chevron", 4) != Recents ||
        GroupMarker(L"touch-pan-y", 1) != Unknown) { return false; }

    const ThreadRow ready{{1}, true, false, Recents};
    const ThreadRow idle{{1}, false, false};
    const ThreadRow busy{{1}, false, true, Recents};
    const ThreadRow code{{2}, true, true, CodeProject};
    const ThreadRow second{{3}, false, true, Recents};
    ChatRows state;
    auto scan = [&](ULONGLONG now, const std::vector<ThreadRow>& rows, bool idle_chat = false) {
        OpenAIComposerSet sample;
        state.Update(rows, false, idle_chat, now, sample);
        return sample;
    };
    // Start completely off-view after a known idle chat. Neither the Codex
    // selection nor a stale Working dot that was already there can arm it.
    scan(1000, {ready, second}, true);
    for (ULONGLONG t = 3000; t <= 31000; t += 2000) {
        auto s = scan(t, {code, idle, second});
        if (s.background_chatgpt_responses || s.unclassified_openai_until) { return false; }
    }
    auto active = scan(33000, {busy, code, second});
    if (active.background_chatgpt_responses != 1 || active.unclassified_openai_until ||
        active.recent_chatgpt_response_at != 33000) { return false; }
    if (scan(35000, {code, idle}).background_chatgpt_completed ||
        !scan(37000, {idle, code}).background_chatgpt_completed ||
        scan(39000, {code, busy}).background_chatgpt_responses != 1) { return false; }
    scan(41000, {code}); // row lost: reusing an ID cannot revive protection
    if (scan(43000, {busy, code}).background_chatgpt_responses ||
        scan(45000, {busy, code}).unclassified_openai_until) { return false; }

    // Age out a real binding without losing the row. A continuously
    // busy dot stops counting, but a later reply still gets protection.
    state = {};
    scan(1000, {ready}, true);
    for (ULONGLONG t = 3000; t < 3601000; t += 2000) {
        if (!scan(t, {busy}).background_chatgpt_responses) { return false; }
    }
    const auto aged = scan(3601000, {busy});
    if (aged.background_chatgpt_responses || aged.unclassified_openai_until ||
        scan(3603000, {busy}).unclassified_openai_until) { return false; }
    scan(3605000, {idle});
    scan(3607000, {idle});
    scan(3609000, {busy});
    const auto renewed = scan(3611000, {busy});
    if (renewed.background_chatgpt_responses || !renewed.unclassified_openai_until) { return false; }

    // No prior composer: only a transition on an exposed, unselected row,
    // repeated on a second fresh scan, can activate the neutral fallback.
    state = {};
    const ThreadRow other_idle{{3}, false, false};
    scan(1000, {idle, code, other_idle});
    if (scan(3000, {code, second, busy}).unclassified_openai_until) { return false; }
    const auto both = scan(5000, {busy, code, second});
    if (both.background_chatgpt_responses || both.background_chatgpt_completed ||
        both.unclassified_openai_until != 9000) { return false; }
    for (ULONGLONG t = 7000; t < 603000; t += 2000) {
        const auto until = scan(t, {busy, code}).unclassified_openai_until;
        if (until <= t || until > 603000) { return false; }
    }
    if (scan(603000, {busy, code}).unclassified_openai_until ||
        scan(605000, {busy, code}).unclassified_openai_until) { return false; }
    scan(607000, {idle, code});
    scan(609000, {idle, code});
    scan(611000, {busy, code});
    if (!scan(613000, {busy, code}).unclassified_openai_until ||
        scan(615000, {idle, code}).unclassified_openai_until) { return false; }

    // A chat-project can start out of view, without prior idle. Multiple
    // unrelated replacements cannot turn a transient signal into a lease.
    state = {};
    const ThreadRow project{{4}, false, true, ChatProject};
    const ThreadRow remount{{5}, false, true, ChatProject};
    if (scan(1000, {project, code}).unclassified_openai_until ||
        scan(3000, {code, project}).unclassified_openai_until != 7000 ||
        scan(5000, {remount, code}).unclassified_openai_until ||
        scan(7000, {remount, code}).unclassified_openai_until != 11000 ||
        scan(599000, {project}).unclassified_openai_until ||
        scan(601000, {project}).unclassified_openai_until) { return false; }
    for (const auto& invalid : {ThreadRow{{1}, false, true, Unknown},
                                ThreadRow{{1}, false, true, CodeProject},
                                ThreadRow{{1}, true, true, ChatProject}}) {
        state = {};
        scan(1000, {ready}, true);
        scan(3000, {invalid});
        auto s = scan(5000, {invalid});
        if (s.background_chatgpt_responses || s.unclassified_openai_until) { return false; }
    }
    return true;
}

bool RunOpenAIBurstTests() {
    if (!RunHiddenStartTests()) { return false; }
    OpenAIComposerClassifier classifier;
    OpenAIComposerObservation stop{L"Stop", L"size-token-button-composer bg-neutral-solid text-neutral-solid",
        L"Other", true, false, OpenAISurface::ChatGPT, true, true};
    if (classifier.Observe(stop, 100).surface != OpenAISurface::Unified) { return false; }
    stop.selected_project_working = false;
    OpenAIComposerSet sample;
    sample.Add(classifier.Observe(stop, 100));
    if (sample.chatgpt.state != OpenAIResponseState::Responding ||
        !sample.HasRecentChatGPTResponse(4100) || sample.HasRecentChatGPTResponse(4101) ||
        sample.HasRecentChatGPTResponse(99)) { return false; }
    ChatRows state;
    const ThreadRow active{{1, 2}, true, true, ThreadGroup::Recents};
    const ThreadRow other{{1, 3}, false, true};
    const ThreadRow hidden{{1, 2}, false, true, ThreadGroup::Recents};
    const ThreadRow finished{{1, 2}, false, false};
    const ThreadRow ready{{1, 2}, true, false, ThreadGroup::Recents};
    sample = {};
    state.Update({other, active}, false, false, 100, sample);
    if (!state.tracked.empty()) { return false; }
    state.Update({active, other}, true, false, 1000, sample);
    if (sample.background_chatgpt_responses || state.tracked.size() != 1) { return false; }
    state.Update({other, hidden}, false, false, 3000, sample);
    if (sample.background_chatgpt_responses != 1) { return false; }
    sample = {};
    state.Update({finished, other}, false, false, 5000, sample);
    if (sample.background_chatgpt_completed || sample.background_chatgpt_responses) { return false; }
    state.Update({other, finished}, false, false, 7000, sample);
    if (!sample.background_chatgpt_completed || sample.background_chatgpt_responses) { return false; }
    sample = {};
    state.Update({ready}, false, true, 9000, sample);
    state.Update({hidden}, false, false, 11000, sample);
    if (sample.background_chatgpt_responses != 1) { return false; }
    sample = {};
    state.Update({other}, false, false, 13000, sample);
    state.Update({hidden}, false, false, 15000, sample);
    if (sample.background_chatgpt_responses || sample.background_chatgpt_completed) { return false; }
    state.Update({ready}, false, true, 17000, sample);
    state.Update({hidden}, false, false, 23000, sample);
    if (sample.background_chatgpt_responses) { return false; }
    state.Update({active}, true, false, 25000, sample);
    state.Update({hidden}, false, false, 3625000, sample);
    return !sample.background_chatgpt_responses && !sample.unclassified_openai_until;
}

static bool FreshResponse(
    const OpenAIActivitySnapshot& snapshot,
    ULONGLONG now,
    ULONGLONG maximum_age) {
    return snapshot.state == OpenAIResponseState::Responding && snapshot.observed_at != 0 &&
           snapshot.observed_at <= now && now - snapshot.observed_at <= maximum_age;
}

OpenAIMergedActivity ChatGPTActivity(
    const OpenAIActivitySnapshot& snapshot,
    ULONGLONG now,
    ULONGLONG maximum_age) {
    if (snapshot.surface != OpenAISurface::ChatGPT || !FreshResponse(snapshot, now, maximum_age)) {
        return {};
    }
    if (snapshot.responses > 1) {
        return {snapshot.responses, std::to_wstring(snapshot.responses) + L" ChatGPT responses"};
    }
    return {1, L"ChatGPT is responding"};
}

OpenAIMergedActivity CodexActivity(
    unsigned int active_codex_tasks,
    const OpenAIActivitySnapshot& snapshot,
    ULONGLONG now,
    ULONGLONG maximum_age) {
    if (active_codex_tasks == 1) {
        return OpenAIMergedActivity{1, L"1 Codex task is running"};
    }
    if (active_codex_tasks > 1) {
        return OpenAIMergedActivity{
            active_codex_tasks,
            std::to_wstring(active_codex_tasks) + L" Codex tasks are running"};
    }
    if (!FreshResponse(snapshot, now, maximum_age)) {
        return {};
    }
    if (snapshot.surface == OpenAISurface::Unified) {
        return OpenAIMergedActivity{1, L"OpenAI is responding"};
    }
    if (snapshot.surface != OpenAISurface::Codex) { return {}; }
    if (snapshot.responses > 1) {
        return {snapshot.responses, std::to_wstring(snapshot.responses) + L" Codex responses"};
    }
    return OpenAIMergedActivity{1, L"Codex is responding"};
}

OpenAIActivitySnapshot OpenAIComposerClassifier::Observe(
    const OpenAIComposerObservation& observation,
    ULONGLONG observed_at) {
    if (!IsOpenAIComposerClass(observation.class_name) || observation.name.empty()) {
        return MakeSnapshot(OpenAIResponseState::Unknown, OpenAISurface::Unknown, observed_at);
    }

    OpenAISurface surface = observation.editor_surface;
    // Some unified builds keep the chat editor label after switching back
    // to an active project task. Never decide from button colour alone.
    if (observation.shared_editor_label && observation.selected_project_working &&
        EqualsInsensitive(observation.name, L"Stop") &&
        HasClassToken(observation.class_name, L"bg-neutral-solid")) {
        surface = OpenAISurface::Unified;
    }
    if (surface == OpenAISurface::Unknown) {
        surface = SurfaceFromDocumentName(observation.document_name);
    }
    // Newer unified builds use the thread title as the Document name. Never
    // guess ChatGPT vs Codex or count an anonymous response twice. Require
    // the whole new primary signature and a recognized action in this case.
    if (surface == OpenAISurface::Unknown && !observation.document_name.empty() &&
        (HasClassToken(observation.class_name, L"bg-composer-primary") ||
         HasClassToken(observation.class_name, L"bg-neutral-solid")) &&
        (EqualsInsensitive(observation.name, L"Stop") || EqualsInsensitive(observation.name, L"Send"))) {
        surface = OpenAISurface::Unified;
    }
    if (surface == OpenAISurface::Unknown) {
        return MakeSnapshot(OpenAIResponseState::Unknown, surface, observed_at);
    }

    if (!observation.is_enabled) {
        if (!EqualsInsensitive(observation.name, L"Stop")) {
            if (observation.name == disabled_candidate_label_) {
                ++disabled_candidate_samples_;
            } else {
                disabled_candidate_label_ = observation.name;
                disabled_candidate_samples_ = 1;
            }
            if (disabled_candidate_samples_ >= kLocalizedIdleSamplesRequired) {
                localized_idle_label_ = disabled_candidate_label_;
            }
        }
        return MakeSnapshot(OpenAIResponseState::Inactive, surface, observed_at);
    }

    disabled_candidate_label_.clear();
    disabled_candidate_samples_ = 0;
    if (EqualsInsensitive(observation.name, L"Send") ||
        (!localized_idle_label_.empty() && observation.name == localized_idle_label_)) {
        return MakeSnapshot(OpenAIResponseState::Inactive, surface, observed_at);
    }
    if (EqualsInsensitive(observation.name, L"Stop") ||
        (!localized_idle_label_.empty() && !EqualsInsensitive(localized_idle_label_, L"Send"))) {
        return MakeSnapshot(OpenAIResponseState::Responding, surface, observed_at);
    }
    return MakeSnapshot(OpenAIResponseState::Unknown, surface, observed_at);
}

class OpenAIUnifiedActivityProbe::Impl {
public:
    Impl() : worker_([this](std::stop_token stop_token) { Run(stop_token); }) {}

    ~Impl() {
        worker_.request_stop();
        condition_.notify_all();
        if (worker_.joinable()) {
            worker_.join();
        }
    }

    void SetTargets(std::vector<DWORD> process_ids, bool track_chat, bool track_codex) {
        process_ids = NormalizeOpenAITargets(std::move(process_ids));
        {
            std::lock_guard lock(mutex_);
            if (process_ids == process_ids_ && track_chat == track_chat_ && track_codex == track_codex_) {
                return;
            }
            process_ids_ = std::move(process_ids);
            track_chat_ = track_chat;
            track_codex_ = track_codex;
            snapshot_ = {};
            ++target_generation_;
        }
        condition_.notify_all();
    }

    OpenAIComposerSet Snapshot() const {
        std::lock_guard lock(mutex_);
        return snapshot_;
    }

private:
    struct ButtonRelease {
        void operator()(IUIAutomationElement* button) const { button->Release(); }
    };
    using Button = std::unique_ptr<IUIAutomationElement, ButtonRelease>;

    OpenAIComposerSet Query(
        IUIAutomation* automation,
        IUIAutomationCondition* button_condition,
        IUIAutomationCondition* status_condition,
        IUIAutomationTreeWalker* walker,
        const std::vector<DWORD>& process_ids,
        bool track_chat,
        Button& idle_button) {
        const ULONGLONG observed_at = GetTickCount64();
        OpenAIComposerSet sample;
        sample.codex.observed_at = sample.chatgpt.observed_at = observed_at;
        const auto windows = FindTargetWindows(process_ids);
        std::erase_if(classifiers_, [&windows](const auto& item) {
            return std::find(windows.begin(), windows.end(), item.first) == windows.end();
        });
        std::erase_if(threads_, [&windows](const auto& item) {
            return std::find(windows.begin(), windows.end(), item.first) == windows.end();
        });
        for (HWND window : windows) {
            IUIAutomationElement* root = nullptr;
            if (FAILED(automation->ElementFromHandle(window, &root)) || root == nullptr) {
                continue;
            }
            IUIAutomationElementArray* buttons = nullptr;
            const HRESULT find_result =
                root->FindAll(TreeScope_Descendants, button_condition, &buttons);
            root->Release();
            if (FAILED(find_result) || buttons == nullptr) {
                continue;
            }
            int button_count = 0;
            if (FAILED(buttons->get_Length(&button_count))) {
                buttons->Release();
                continue;
            }
            std::vector<ThreadRow> rows;
            std::vector<OpenAIComposerObservation> composers;
            Button send;
            for (int index = 0; index < button_count; ++index) {
                IUIAutomationElement* button = nullptr;
                if (FAILED(buttons->GetElement(index, &button)) || button == nullptr) {
                    continue;
                }
                OpenAIComposerObservation observation;
                observation.class_name = ReadElementClassName(button);
                if (track_chat && status_condition) {
                    ReadThreadRow(button, observation.class_name, status_condition, walker, rows);
                }
                if (ReadComposerObservation(button, walker, &observation)) {
                    if (observation.editor_surface == OpenAISurface::ChatGPT &&
                        EqualsInsensitive(observation.name, L"Send")) {
                        button->AddRef();
                        send.reset(button);
                    }
                    composers.push_back(std::move(observation));
                }
                button->Release();
            }
            buttons->Release();
            const bool project_working = std::any_of(rows.begin(), rows.end(), [](const auto& row) {
                return row.selected && row.group == ThreadGroup::CodeProject && row.working;
            });
            bool visible_chat = false;
            bool idle_chat = false;
            for (auto& observation : composers) {
                observation.selected_project_working = project_working;
                // Neither active nor idle composers may mask another pane.
                const auto surface = observation.editor_surface == OpenAISurface::Unknown
                                         ? SurfaceFromDocumentName(observation.document_name)
                                         : observation.editor_surface;
                const auto result = classifiers_[window][surface].Observe(observation, observed_at);
                sample.Add(result);
                if (composers.size() == 1 && result.surface == OpenAISurface::ChatGPT &&
                    observation.editor_surface == OpenAISurface::ChatGPT) {
                    visible_chat = result.state == OpenAIResponseState::Responding;
                    idle_chat = !project_working && result.state == OpenAIResponseState::Inactive && send;
                }
            }
            if (track_chat) {
                if (idle_chat && !idle_button) { idle_button = std::move(send); }
                threads_[window].Update(rows, visible_chat, idle_chat, observed_at, sample);
            }
        }
        return sample;
    }

    void Run(std::stop_token stop_token) {
        const HRESULT initialize_result = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        const bool com_initialized = SUCCEEDED(initialize_result);
        IUIAutomation* automation = nullptr;
        IUIAutomationCondition* button_condition = nullptr;
        IUIAutomationCondition* status_condition = nullptr;
        IUIAutomationTreeWalker* walker = nullptr;
        if (com_initialized &&
            SUCCEEDED(CoCreateInstance(
                CLSID_CUIAutomation,
                nullptr,
                CLSCTX_INPROC_SERVER,
                IID_IUIAutomation,
                reinterpret_cast<void**>(&automation))) &&
            automation != nullptr) {
            VARIANT button_type;
            VariantInit(&button_type);
            button_type.vt = VT_I4;
            button_type.lVal = UIA_ButtonControlTypeId;
            automation->CreatePropertyCondition(
                UIA_ControlTypePropertyId,
                button_type,
                &button_condition);
            button_type.lVal = UIA_StatusBarControlTypeId;
            automation->CreatePropertyCondition(UIA_ControlTypePropertyId, button_type, &status_condition);
            automation->get_RawViewWalker(&walker);
            VariantClear(&button_type);
        }

        ULONGLONG observed_generation = 0;
        ULONGLONG completed_at = 0;
        while (!stop_token.stop_requested()) {
            std::vector<DWORD> process_ids;
            bool track_chat = false;
            {
                std::lock_guard lock(mutex_);
                process_ids = process_ids_;
                track_chat = track_chat_;
                if (observed_generation != target_generation_) {
                    classifiers_.clear();
                    threads_.clear();
                    completed_at = 0;
                }
                observed_generation = target_generation_;
            }

            OpenAIComposerSet next;
            Button idle_button;
            if (!process_ids.empty() && automation != nullptr && button_condition != nullptr &&
                walker != nullptr) {
                next = Query(automation, button_condition, status_condition, walker, process_ids, track_chat, idle_button);
            }
            {
                std::lock_guard lock(mutex_);
                if (observed_generation == target_generation_) {
                    const auto now = GetTickCount64();
                    if (next.background_chatgpt_completed) { completed_at = now; }
                    if (next.recent_chatgpt_response_at) { completed_at = 0; }
                    next.background_chatgpt_completed = completed_at && now - completed_at <= kOpenAIActivityMaximumAgeMilliseconds;
                    if (next.chatgpt.state == OpenAIResponseState::Unknown && !next.background_chatgpt_completed &&
                        snapshot_.HasRecentChatGPTResponse(now)) {
                        next.recent_chatgpt_response_at = snapshot_.recent_chatgpt_response_at;
                    }
                    snapshot_ = next;
                }
            }

            // The full UIA walk is comparatively expensive. Between scans
            // check just the known ChatGPT Send button. A changed, replaced
            // or disconnected button prompts an immediate full recheck.
            const int checks = idle_button ? 8 : 1;
            for (int i = 0; i < checks; ++i) {
                std::unique_lock lock(mutex_);
                if (condition_.wait_for(lock, stop_token, std::chrono::milliseconds(2000 / checks),
                        [this, observed_generation] { return target_generation_ != observed_generation; }) ||
                    stop_token.stop_requested()) { break; }
                lock.unlock();
                if (idle_button && !EqualsInsensitive(ReadElementName(idle_button.get()), L"Send")) { break; }
            }
        }

        if (walker != nullptr) {
            walker->Release();
        }
        if (button_condition != nullptr) {
            button_condition->Release();
        }
        if (status_condition) { status_condition->Release(); }
        if (automation != nullptr) {
            automation->Release();
        }
        if (com_initialized) {
            CoUninitialize();
        }
    }

    mutable std::mutex mutex_;
    std::condition_variable_any condition_;
    std::vector<DWORD> process_ids_;
    bool track_chat_{false};
    bool track_codex_{false};
    OpenAIComposerSet snapshot_;
    ULONGLONG target_generation_{0};
    std::unordered_map<HWND, std::unordered_map<OpenAISurface, OpenAIComposerClassifier>> classifiers_;
    std::unordered_map<HWND, ChatRows> threads_;
    std::jthread worker_;
};

OpenAIUnifiedActivityProbe::OpenAIUnifiedActivityProbe() : impl_(std::make_unique<Impl>()) {}

OpenAIUnifiedActivityProbe::~OpenAIUnifiedActivityProbe() = default;

void OpenAIUnifiedActivityProbe::SetTargets(std::vector<DWORD> process_ids, bool track_chat, bool track_codex) {
    impl_->SetTargets(std::move(process_ids), track_chat, track_codex);
}

OpenAIComposerSet OpenAIUnifiedActivityProbe::Snapshot() const {
    return impl_->Snapshot();
}

}  // namespace agent_latch
