#include "wake_sessions.h"
#include "latch_registry.h"
#include "power_request.h"

namespace agent_latch {

unsigned int ManualHoursFromDialogResult(INT_PTR result) {
    return result > kManualHoursDialogAcceptedBase &&
           result <= kManualHoursDialogAcceptedBase + ManualKeepAwake::kMaximumHours
        ? static_cast<unsigned int>(result - kManualHoursDialogAcceptedBase) : 0;
}

bool HoldFinalHookRelease(LatchRegistry& registry, Provider provider, ULONGLONG now,
                          const Settings& settings) {
    for (const Latch& latch : registry.Snapshot()) {
        if (latch.provider == provider && latch.kind == LatchKind::Hook) { return false; }
    }
    const std::wstring id = L"hook-settle:" + std::wstring(ProviderKey(provider));
    // Duplicate completions must not slide the last worker's deadline.
    if (registry.Find(id)) { return false; }
    registry.Upsert(id, provider,
        LatchKind::Detector, std::wstring(ProviderShortName(provider)) + L" · release grace",
        L"Settling the final lifecycle event", now, settings.HookDelay(provider) * 1000ULL, 1, true);
    return true;
}

void AdjustHookReleaseDelay(LatchRegistry& registry, Provider provider, ULONGLONG now,
                            const Settings& settings) {
    const std::wstring id = L"hook-settle:" + std::wstring(ProviderKey(provider));
    const Latch* settling = registry.Find(id);
    if (!settling || settling->kind != LatchKind::Detector || !settling->in_grace_period) { return; }
    // Anchor to completion, never to when the user opened the dropdown.
    const ULONGLONG deadline = settling->created_at + settings.HookDelay(provider) * 1000ULL;
    if (now >= deadline || now >= settling->expires_at) {
        registry.Remove(id);
        return;
    }
    registry.Upsert(id, provider, settling->kind, settling->label, settling->detail,
                    now, deadline - now, 1, true);
}

ULONGLONG AgentRestartGrace::Update(Provider provider, DetectionMode mode, bool present,
                                  bool protected_work, ULONGLONG now) {
    State& state = states_[static_cast<int>(provider)];
    if (mode != state.mode || mode == DetectionMode::Off) {
        state = State{};
        state.mode = mode;
    }
    if (mode == DetectionMode::Off) {
        return 0;
    }
    if (present) {
        state.deadline = 0;
        if (protected_work) { state.last_protected_at = now; }
    } else if (state.present && state.protected_work) {
        state.deadline = now + kDuration;
    }
    state.present = present;
    // SessionEnd may arrive just before the updater removes the process. Keep
    // one short observation tolerance, not a sliding grace for an idle app.
    const bool just_protected = state.last_protected_at != 0 &&
        now >= state.last_protected_at && now - state.last_protected_at <= 5000;
    state.protected_work = present && (mode == DetectionMode::Open || protected_work || just_protected);
    if (state.deadline != 0 && now >= state.deadline) {
        state.deadline = 0;
    }
    return state.deadline;
}

bool ManualKeepAwake::Start(unsigned int hours, ULONGLONG now, ULONGLONG utc_now) {
    if (hours > kMaximumHours) {
        return false;
    }
    const ULONGLONG duration = static_cast<ULONGLONG>(hours) * 60 * 60 * 1000;
    active_ = true;
    deadline_ = hours == 0 ? 0 : now + duration;
    utc_end_ = hours == 0 ? 0 : utc_now + duration;
    return true;
}

void ManualKeepAwake::Restore(bool enabled, ULONGLONG utc_end, ULONGLONG now, ULONGLONG utc_now) {
    Stop();
    constexpr ULONGLONG maximum = static_cast<ULONGLONG>(kMaximumHours) * 60 * 60 * 1000;
    if (!enabled || (utc_end != 0 && (utc_end <= utc_now || utc_end - utc_now > maximum))) {
        return;
    }
    active_ = true;
    utc_end_ = utc_end;
    deadline_ = utc_end == 0 ? 0 : now + (utc_end - utc_now);
}

void ManualKeepAwake::Stop() {
    active_ = false;
    deadline_ = 0;
    utc_end_ = 0;
}

bool ManualKeepAwake::Expire(ULONGLONG now) {
    if (active_ && deadline_ != 0 && now >= deadline_) {
        Stop();
        return true;
    }
    return false;
}

ULONGLONG UtcMilliseconds() {
    FILETIME time{};
    GetSystemTimeAsFileTime(&time);
    ULARGE_INTEGER value{};
    value.LowPart = time.dwLowDateTime;
    value.HighPart = time.dwHighDateTime;
    return value.QuadPart / 10000;
}

namespace {
bool TestCodexActivitySnapshot() {
    constexpr auto codex = Provider::Codex;
    LatchRegistry work;
    const auto detect = [&](unsigned int count, const std::vector<std::wstring>& ids) {
        return work.Upsert(L"detector:codex", codex, LatchKind::Detector, L"Codex task", L"",
                           1000, 0, count, false, {}, ids);
    };
    const auto hook = [&](const std::wstring& id) {
        work.Upsert(L"codex:" + id, codex, LatchKind::Hook, L"Codex", L"", 1000, 60000);
    };
    // A file arriving before the hook must lose just the overlapping
    // instance. A replacement at the same count can change that overlap.
    detect(1, {L"one"});
    hook(L"one");
    auto rows = work.ActivitySnapshot();
    if (rows.size() != 1 || rows.front().kind != LatchKind::Hook ||
        work.ActiveInstanceCount() != 1 || work.Snapshot().size() != 2 ||
        !detect(1, {L"one-more"}) || work.ActiveInstanceCount() != 2) { return false; }
    hook(L"one:worker");
    detect(4, {L"one", L"worker", L"two", L""});
    rows = work.ActivitySnapshot();
    if (rows.size() != 3 || rows.back().instance_count != 2 ||
        !rows.back().codex_session_ids.empty() || work.ActiveInstanceCount() != 4 ||
        work.Find(L"detector:codex")->instance_count != 4) { return false; }
    // Some worker events use the worker's own session as the primary ID.
    hook(L"worker");
    if (work.ActiveInstanceCount() != 4 || work.Size() != 4) { return false; }
    hook(L"another:worker");
    if (work.ActiveInstanceCount() != 5 || !work.EndCodexSession(L"codex:another") ||
        work.ActiveInstanceCount() != 4 || !work.Remove(L"codex:worker")) { return false; }
    // The worker must not suppress a distinct foreground turn. Anonymous
    // fallback adds only replies not accounted for by foreground hooks.
    work.Remove(L"codex:one");
    detect(1, {L"one"});
    if (work.ActiveInstanceCount() != 2) { return false; }
    detect(1, {});
    if (work.ActiveInstanceCount() != 2) { return false; }
    hook(L"one");
    if (work.ActiveInstanceCount() != 2) { return false; }
    detect(2, {});
    if (work.ActiveInstanceCount() != 3) { return false; }
    detect(1, {L"one"});
    work.Upsert(L"detector:chatgpt", Provider::ChatGPT, LatchKind::Detector, L"Reply", L"", 1000, 0);
    if (!work.EndCodexSession(L"codex:one") || work.ActiveInstanceCount() != 2 ||
        !work.HasAutomaticWork(codex)) { return false; }

    // Real expirations still drive protection. Never show a second Codex
    // countdown underneath work, or shorten the longer one after Stop.
    Settings settings;
    if (!HoldFinalHookRelease(work, codex, 2000, settings) || work.ActivitySnapshot().size() != 2 ||
        work.Size() != 3) { return false; }
    work.Upsert(L"detector:codex", codex, LatchKind::Detector, L"Delay", L"", 2000, 30000, 1, true);
    rows = work.ActivitySnapshot();
    if (rows.size() != 2 || rows.back().expires_at != 32000 ||
        !work.Expire(7000) || work.ActiveInstanceCount() != 2) { return false; }
    hook(L"next");
    rows = work.ActivitySnapshot();
    if (rows.size() != 2 || rows.front().kind != LatchKind::Hook ||
        rows.back().provider != Provider::ChatGPT) { return false; }
    work.Remove(L"codex:next");
    settings.SetProviderDelay(codex, 60);
    if (!HoldFinalHookRelease(work, codex, 8000, settings)) { return false; }
    rows = work.ActivitySnapshot();
    if (rows.size() != 2 || rows.back().expires_at != 68000 || !work.Expire(32000) ||
        work.ActiveInstanceCount() != 2 || !work.Expire(68000) || work.HasAutomaticWork(codex) ||
        !work.HasAutomaticWork(Provider::ChatGPT)) { return false; }
    work.Remove(L"detector:chatgpt");
    return !work.IsActive();
}
}  // namespace

bool RunWakeSessionSelfTests() {
    if (!TestCodexActivitySnapshot()) { return false; }
    if (ManualHoursFromDialogResult(0) != 0 || ManualHoursFromDialogResult(IDCANCEL) != 0 ||
        ManualHoursFromDialogResult(IDOK) != 0 || ManualHoursFromDialogResult(-1) != 0 ||
        ManualHoursFromDialogResult(1000) != 0 || ManualHoursFromDialogResult(1001) != 1 ||
        ManualHoursFromDialogResult(1168) != 168 || ManualHoursFromDialogResult(1169) != 0) {
        return false;
    }
    AgentRestartGrace grace;
    constexpr Provider provider = Provider::ClaudeCode;
    LatchRegistry mixed;
    mixed.Upsert(L"external:build", provider, LatchKind::External, L"Build", L"", 1000, 30000);
    mixed.Upsert(L"restart:claude", provider, LatchKind::RestartGrace, L"Grace", L"", 1000, 600000);
    if (mixed.HasAutomaticWork(provider)) { return false; }
    mixed.Upsert(L"detector:claude", provider, LatchKind::Detector, L"Claude", L"", 1000, 0);
    mixed.Upsert(L"claude:worker", provider, LatchKind::Hook, L"Worker", L"", 1000, 0);
    mixed.Upsert(L"codex:other", Provider::Codex, LatchKind::Hook, L"Codex", L"", 1000, 0);
    if (!mixed.HasAutomaticWork(provider) || !mixed.RemoveAutomaticByProvider(provider) ||
        mixed.HasAutomaticWork(provider) || mixed.Size() != 2 || !mixed.HasAutomaticWork(Provider::Codex) ||
        !mixed.Find(L"external:build") || mixed.Expire(30999) || !mixed.Expire(31000)) { return false; }
    constexpr DetectionMode open = DetectionMode::Open;
    if (grace.Update(provider, open, false, false, 1000) != 0 ||
        grace.Update(provider, open, true, true, 2000) != 0 ||
        grace.Update(provider, open, false, false, 3000) != 603000 ||
        grace.Update(provider, open, false, false, 5000) != 603000 ||
        grace.Update(provider, open, false, false, 602999) != 603000 ||
        grace.Update(provider, open, false, false, 603000) != 0 ||
        grace.Update(provider, open, false, false, 700000) != 0) {
        return false;
    }
    // Return clears grace; a later disappearance gets a fresh, bounded interval.
    grace.Update(provider, open, true, true, 800000);
    if (grace.Update(provider, open, false, false, 801000) != 1401000 ||
        grace.Update(provider, open, true, true, 802000) != 0 ||
        grace.Update(provider, open, false, false, 803000) != 1403000 ||
        grace.Update(provider, DetectionMode::Off, false, false, 804000) != 0 ||
        grace.Update(provider, open, false, false, 805000) != 0) {
        return false;
    }
    // Idle Tasks mode never arms, and a completed task disarms while app is open.
    constexpr DetectionMode tasks = DetectionMode::Tasks;
    grace.Update(provider, tasks, true, false, 900000);
    if (grace.Update(provider, tasks, false, false, 901000) != 0) { return false; }
    grace.Update(provider, tasks, true, true, 902000);
    if (grace.Update(provider, tasks, false, false, 903000) != 1503000) { return false; }
    grace.Update(provider, tasks, true, true, 904000);
    grace.Update(provider, tasks, true, false, 910000);
    if (grace.Update(provider, tasks, false, false, 911000) != 0 ||
        grace.Update(Provider::Codex, open, false, false, 911000) != 0) { return false; }
    grace.Update(provider, tasks, true, true, 920000);
    grace.Update(provider, tasks, true, false, 921000);
    if (grace.Update(provider, tasks, false, false, 922000) != 1522000) { return false; }
    grace.Update(Provider::Codex, open, true, true, 1000);
    if (grace.Update(Provider::Codex, open, false, false, 2000) != 602000 ||
        grace.Update(provider, tasks, false, false, 923000) != 1522000) { return false; }

    // The combined Windows app can have both activities at once. A stop,
    // release timer or mode switch for one must not release the other.
    constexpr Provider chat = Provider::ChatGPT;
    if (ProviderFromString(ProviderKey(chat)) != chat || ProviderFromString(L"ChatGPT") != chat ||
        ProviderFromString(L"openai") != Provider::Codex) { return false; }
    AgentRestartGrace shared_app;
    shared_app.Update(chat, tasks, true, true, 1000);
    shared_app.Update(Provider::Codex, tasks, true, true, 1000);
    if (shared_app.Update(chat, tasks, false, false, 2000) != 602000 ||
        shared_app.Update(Provider::Codex, DetectionMode::Off, true, false, 3000) != 0 ||
        shared_app.Update(chat, tasks, false, false, 4000) != 602000) { return false; }
    LatchRegistry concurrent;
    concurrent.Upsert(L"detector:chatgpt", chat, LatchKind::Detector, L"ChatGPT", L"", 1000, 30000);
    concurrent.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector, L"Codex", L"", 1000, 0);
    if (concurrent.Expire(30999) || !concurrent.Expire(31000) || concurrent.HasAutomaticWork(chat) ||
        !concurrent.HasAutomaticWork(Provider::Codex)) { return false; }
    concurrent.Upsert(L"detector:chatgpt", chat, LatchKind::Detector, L"ChatGPT", L"", 32000, 0);
    if (!concurrent.RemoveAutomaticByProvider(Provider::Codex) || concurrent.Size() != 1 ||
        !concurrent.HasAutomaticWork(chat)) { return false; }

    // Independent detector/hook delays do not change restart or manual policy.
    Settings delays;
    delays.SetProviderDelay(provider, 900);
    delays.SetProviderDelay(Provider::Codex, 30);
    LatchRegistry pending;
    pending.Upsert(L"claude:worker", provider, LatchKind::Hook, L"Worker", L"", 1000, 0);
    if (HoldFinalHookRelease(pending, provider, 2000, delays) ||
        !HoldFinalHookRelease(pending, Provider::Codex, 2000, delays)) { return false; }
    pending.Remove(L"claude:worker");
    if (!HoldFinalHookRelease(pending, provider, 3000, delays) ||
        HoldFinalHookRelease(pending, provider, 5000, delays) ||
        pending.Expire(31999) || !pending.Expire(32000) || pending.Size() != 1 ||
        !pending.Find(L"hook-settle:claude") || pending.Find(L"hook-settle:claude")->expires_at != 903000) {
        return false;
    }
    delays.SetProviderDelay(provider, 60);
    AdjustHookReleaseDelay(pending, provider, 33000, delays);
    if (pending.Expire(62999) || !pending.Expire(63000) || pending.IsActive()) { return false; }
    delays.SetProviderDelay(provider, 300);
    AdjustHookReleaseDelay(pending, provider, 64000, delays);
    if (pending.IsActive() || !HoldFinalHookRelease(pending, provider, 65000, delays)) { return false; }
    delays.SetProviderDelay(provider, Settings::kInheritDelay);
    AdjustHookReleaseDelay(pending, provider, 71000, delays);
    if (pending.IsActive()) { return false; }

    ManualKeepAwake manual;
    ManualKeepAwake maximum;
    if (!maximum.Start(168, 1000, 100000) || maximum.Start(169, 1000, 100000)) { return false; }
    if (!manual.Start(8, 1000, 100000) || manual.Deadline() != 28801000 ||
        manual.UtcEnd() != 28900000 || manual.Expire(28800999)) { return false; }
    ManualKeepAwake restored;
    restored.Restore(manual.Active(), manual.UtcEnd(), 5000, 3700000);
    if (!restored.Active() || restored.Deadline() != 25205000 ||
        !restored.Expire(25205000) || restored.Active()) { return false; }
    restored.Restore(true, 100000, 5000, 100000);
    if (restored.Active() || !manual.Expire(28801000) || manual.Active()) { return false; }
    if (!manual.Start(0, 1000, 100000) || manual.Expire(999999999) ||
        manual.Deadline() != 0) { return false; }
    restored.Restore(true, 0, 5000, 999999999);
    if (!restored.Active() || restored.Deadline() != 0 || manual.Start(169, 1, 1)) { return false; }
    manual.Stop();
    if (manual.Active()) { return false; }
    restored.Restore(true, 10000000000ULL, 1, 1);
    if (restored.Active()) { return false; }

    // Exercise the actual registry/power boundary with concurrent reasons:
    // stopping manual must not clear agent protection, nor may one expired
    // restart guard clear another provider or a manual session.
    LatchRegistry registry;
    PowerRequest power;
    manual.Start(0, 1000, 100000);
    registry.Upsert(L"manual:keep-awake", Provider::Manual, LatchKind::Manual,
                    L"Manual keep-awake", L"", 1000, 0);
    registry.Upsert(L"agent", Provider::Codex, LatchKind::Hook, L"Codex", L"", 1000, 0);
    if (!power.Apply(registry.IsActive(), false) || !power.IsSystemRequired()) { return false; }
    manual.Stop();
    registry.Remove(L"manual:keep-awake");
    if (registry.ActiveInstanceCount() != 1 ||
        !power.Apply(registry.IsActive(), false) || !power.IsSystemRequired()) { return false; }
    registry.Upsert(L"restart:claude", provider, LatchKind::RestartGrace,
                    L"Claude restart grace", L"", 1000, 600000, 1, true);
    registry.Expire(601000);
    if (registry.ActiveInstanceCount() != 1 ||
        !power.Apply(registry.IsActive(), false) || !power.IsSystemRequired()) { return false; }
    registry.Remove(L"agent");
    if (!power.Apply(registry.IsActive(), false) || power.IsSystemRequired()) { return false; }

    registry.Upsert(L"hook", provider, LatchKind::Hook, L"Claude", L"", 1000, 0);
    Settings defaults;
    if (HoldFinalHookRelease(registry, provider, 2000, defaults)) { return false; }
    AgentRestartGrace ordering;
    ordering.Update(provider, tasks, true, true, 1000);
    registry.Remove(L"hook");
    if (!HoldFinalHookRelease(registry, provider, 2000, defaults) ||
        !power.Apply(registry.IsActive(), false) || !power.IsSystemRequired()) { return false; }
    ordering.Update(provider, tasks, true, true, 2000);
    const ULONGLONG restart_deadline = ordering.Update(provider, tasks, false, false, 4000);
    if (restart_deadline != 604000) { return false; }
    registry.Upsert(L"restart:claude", provider, LatchKind::RestartGrace, L"Restart grace", L"",
                    4000, restart_deadline - 4000, 1, true);
    registry.Expire(7000);
    if (registry.ActiveInstanceCount() != 1 ||
        !power.Apply(registry.IsActive(), false) || !power.IsSystemRequired()) { return false; }
    registry.Expire(604000);
    return power.Apply(registry.IsActive(), false) && !power.IsSystemRequired();
}

}  // namespace agent_latch
