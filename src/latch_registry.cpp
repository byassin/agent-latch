#include "latch_registry.h"

#include <algorithm>
#include <string_view>
#include <unordered_set>

namespace agent_latch {

bool LatchRegistry::Upsert(
    const std::wstring& id,
    Provider provider,
    LatchKind kind,
    const std::wstring& label,
    const std::wstring& detail,
    ULONGLONG now,
    ULONGLONG ttl_milliseconds,
    unsigned int instance_count,
    bool in_grace_period,
    const std::wstring& turn_id,
    const std::vector<std::wstring>& codex_session_ids, ChatSignal chat_signal) {
    if (id.empty()) {
        return false;
    }

    const auto existing = latches_.find(id);
    if (existing == latches_.end()) {
        Latch latch;
        latch.id = id;
        latch.provider = provider;
        latch.kind = kind;
        latch.label = label;
        latch.detail = detail;
        latch.created_at = now;
        latch.renewed_at = now;
        latch.expires_at = ttl_milliseconds == 0 ? 0 : now + ttl_milliseconds;
        latch.instance_count = std::max(1u, instance_count);
        latch.in_grace_period = in_grace_period;
        latch.turn_id = turn_id;
        latch.codex_session_ids = codex_session_ids;
        latch.chat_signal = chat_signal;
        latches_.emplace(id, std::move(latch));
        return true;
    }

    Latch& latch = existing->second;
    const ULONGLONG expires_at = ttl_milliseconds == 0 ? 0 : now + ttl_milliseconds;
    const bool changed = latch.provider != provider || latch.kind != kind || latch.label != label ||
                         latch.detail != detail || latch.expires_at != expires_at ||
                         latch.instance_count != std::max(1u, instance_count) ||
                         latch.in_grace_period != in_grace_period || latch.turn_id != turn_id ||
                         latch.codex_session_ids != codex_session_ids || latch.chat_signal != chat_signal;
    latch.provider = provider;
    latch.kind = kind;
    latch.label = label;
    latch.detail = detail;
    latch.renewed_at = now;
    latch.expires_at = expires_at;
    latch.instance_count = std::max(1u, instance_count);
    latch.in_grace_period = in_grace_period;
    latch.turn_id = turn_id;
    latch.codex_session_ids = codex_session_ids;
    latch.chat_signal = chat_signal;
    return changed;
}

bool LatchRegistry::Remove(const std::wstring& id) {
    return latches_.erase(id) != 0;
}

bool LatchRegistry::RemoveHookTurn(const std::wstring& id, const std::wstring& turn_id) {
    const auto* latch = Find(id);
    return latch != nullptr && latch->kind == LatchKind::Hook &&
        (turn_id.empty() || latch->turn_id.empty() || latch->turn_id == turn_id) && Remove(id);
}

bool LatchRegistry::EndCodexSession(const std::wstring& base_id) {
    if (!base_id.starts_with(L"codex:") || base_id.size() <= 6 || base_id.find(L':', 6) != std::wstring::npos) {
        return false;
    }
    const auto prefix = base_id + L":";
    return std::erase_if(latches_, [&](const auto& entry) {
        const Latch& latch = entry.second;
        return latch.provider == Provider::Codex && latch.kind == LatchKind::Hook &&
            (latch.id == base_id || latch.id.starts_with(prefix));
    }) != 0;
}

bool LatchRegistry::RemoveByKind(LatchKind kind) {
    bool changed = false;
    for (auto iterator = latches_.begin(); iterator != latches_.end();) {
        if (iterator->second.kind == kind) {
            iterator = latches_.erase(iterator);
            changed = true;
        } else {
            ++iterator;
        }
    }
    return changed;
}

namespace {
bool IsAutomaticWork(const Latch& latch) {
    return latch.kind == LatchKind::Hook || latch.kind == LatchKind::Detector;
}
}  // namespace

bool LatchRegistry::RemoveAutomaticByProvider(Provider provider) {
    return std::erase_if(latches_, [provider](const auto& entry) {
        const auto& latch = entry.second;
        return latch.provider == provider && (IsAutomaticWork(latch) || latch.kind == LatchKind::RestartGrace);
    }) != 0;
}

bool LatchRegistry::HasAutomaticWork(Provider provider) const {
    return std::any_of(latches_.begin(), latches_.end(), [provider](const auto& entry) {
        return entry.second.provider == provider && IsAutomaticWork(entry.second);
    });
}

void LatchRegistry::ReconcileOpenAIBackground(bool both_tasks, ULONGLONG until, ULONGLONG now) {
    constexpr auto id = L"detector:openai";
    // A shared, unidentified "Working" indicator could already be represented
    // by either provider. Cover it once, only when no attributed reason remains.
    // The original sample owns the deadline; unrelated ticks cannot extend it.
    if (!both_tasks || until <= now || std::any_of(latches_.begin(), latches_.end(), [](const auto& entry) {
            const auto& latch = entry.second;
            return (latch.provider == Provider::Codex || latch.provider == Provider::ChatGPT) &&
                (IsAutomaticWork(latch) || latch.kind == LatchKind::RestartGrace);
        })) {
        Remove(id);
        return;
    }
    Upsert(id, Provider::External, LatchKind::OpenAIBackground, L"OpenAI · background activity",
           L"Unclassified", now, until - now);
}

bool LatchRegistry::Expire(ULONGLONG now) {
    bool changed = false;
    for (auto iterator = latches_.begin(); iterator != latches_.end();) {
        const ULONGLONG expires_at = iterator->second.expires_at;
        if (expires_at != 0 && expires_at <= now) {
            iterator = latches_.erase(iterator);
            changed = true;
        } else {
            ++iterator;
        }
    }
    return changed;
}

void LatchRegistry::Clear() {
    latches_.clear();
}

bool LatchRegistry::IsActive() const {
    return !latches_.empty();
}

std::size_t LatchRegistry::Size() const {
    return latches_.size();
}

std::size_t LatchRegistry::ActiveInstanceCount() const {
    std::size_t count = 0;
    for (const Latch& latch : ActivitySnapshot()) {
        count += latch.instance_count;
    }
    return count;
}

bool LatchRegistry::HasKind(LatchKind kind) const {
    return std::any_of(latches_.begin(), latches_.end(), [kind](const auto& entry) {
        return entry.second.kind == kind;
    });
}

const Latch* LatchRegistry::Find(const std::wstring& id) const {
    const auto iterator = latches_.find(id);
    return iterator == latches_.end() ? nullptr : &iterator->second;
}

std::vector<Latch> LatchRegistry::Snapshot() const {
    std::vector<Latch> result;
    result.reserve(latches_.size());
    for (const auto& entry : latches_) {
        result.push_back(entry.second);
    }

    std::sort(result.begin(), result.end(), [](const Latch& left, const Latch& right) {
        if (left.kind != right.kind) {
            return static_cast<int>(left.kind) < static_cast<int>(right.kind);
        }
        if (left.created_at != right.created_at) {
            return left.created_at < right.created_at;
        }
        return left.id < right.id;
    });
    return result;
}

std::vector<Latch> LatchRegistry::ActivitySnapshot() const {
    auto result = Snapshot();
    // Both signals can lead or outlive one another. Keep their independent
    // leases, but count identified work only once, preferring the hook row.
    std::unordered_set<std::wstring_view> hooked;
    std::unordered_set<std::wstring_view> workers;
    unsigned int foreground_hooks = 0;
    Latch* detector = nullptr;
    const Latch* settling = nullptr;
    for (auto& latch : result) {
        if (latch.provider != Provider::Codex) { continue; }
        if (latch.kind == LatchKind::Detector) {
            if (latch.id == L"detector:codex") { detector = &latch; }
            if (latch.id == L"hook-settle:codex") { settling = &latch; }
            continue;
        }
        if (latch.kind != LatchKind::Hook || !latch.id.starts_with(L"codex:")) { continue; }
        const std::wstring_view id = std::wstring_view(latch.id).substr(6);
        const auto separator = id.find(L':');
        // A worker matches its own rollout only, never its parent's.
        if (separator == std::wstring_view::npos) {
            ++foreground_hooks;
            hooked.insert(id);
        } else {
            const auto worker = id.substr(separator + 1);
            if (!worker.empty() && worker.find(L':') == std::wstring_view::npos) {
                workers.insert(worker);
                hooked.insert(worker);
            }
        }
    }

    // A tool hook may carry the child's own session ID while the parent
    // reports the same child under its SubagentStart namespace. Keep the
    // named worker, without collapsing sibling entries from other parents.
    if (!workers.empty()) {
        for (auto& latch : result) {
            if (latch.provider == Provider::Codex && latch.kind == LatchKind::Hook &&
                latch.id.starts_with(L"codex:") && workers.contains(std::wstring_view(latch.id).substr(6))) {
                --latch.instance_count;
            }
        }
    }
    const bool active = !hooked.empty() || (detector && !detector->in_grace_period);
    if (detector && !detector->in_grace_period) {
        if (detector->codex_session_ids.empty()) {
            // No session identity: the composer/CLI is fallback evidence,
            // not another task for each already observed foreground turn.
            detector->instance_count -= std::min(detector->instance_count, foreground_hooks);
        } else {
            for (const auto& session : detector->codex_session_ids) {
                if (!session.empty() && detector->instance_count && hooked.erase(session)) {
                    --detector->instance_count;
                }
            }
        }
    }
    if (detector) { detector->codex_session_ids.clear(); }

    // Don't show a simultaneous release prediction for the same provider.
    // Once work stops the later of both real deadlines determines release.
    const bool keep_settling = !active && settling &&
        (!detector || settling->expires_at > detector->expires_at);
    std::erase_if(result, [active, keep_settling](const Latch& latch) {
        if (latch.provider != Provider::Codex) { return false; }
        if (!latch.instance_count) { return true; }
        if (latch.kind != LatchKind::Detector) { return false; }
        if (latch.id == L"hook-settle:codex") { return !keep_settling; }
        return latch.id == L"detector:codex" && latch.in_grace_period && (active || keep_settling);
    });
    return result;
}

}  // namespace agent_latch
