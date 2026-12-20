#include "latch_registry.h"

#include <algorithm>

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
    const std::wstring& turn_id) {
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
        latches_.emplace(id, std::move(latch));
        return true;
    }

    Latch& latch = existing->second;
    const ULONGLONG expires_at = ttl_milliseconds == 0 ? 0 : now + ttl_milliseconds;
    const bool changed = latch.provider != provider || latch.kind != kind || latch.label != label ||
                         latch.detail != detail || latch.expires_at != expires_at ||
                         latch.instance_count != std::max(1u, instance_count) ||
                         latch.in_grace_period != in_grace_period || latch.turn_id != turn_id;
    latch.provider = provider;
    latch.kind = kind;
    latch.label = label;
    latch.detail = detail;
    latch.renewed_at = now;
    latch.expires_at = expires_at;
    latch.instance_count = std::max(1u, instance_count);
    latch.in_grace_period = in_grace_period;
    latch.turn_id = turn_id;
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
    for (const auto& entry : latches_) {
        count += entry.second.instance_count;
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

}  // namespace agent_latch
