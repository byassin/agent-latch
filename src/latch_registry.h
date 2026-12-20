#pragma once

#include "types.h"

#include <string>
#include <unordered_map>
#include <vector>

namespace agent_latch {

class LatchRegistry {
public:
    bool Upsert(
        const std::wstring& id,
        Provider provider,
        LatchKind kind,
        const std::wstring& label,
        const std::wstring& detail,
        ULONGLONG now,
        ULONGLONG ttl_milliseconds,
        unsigned int instance_count = 1,
        bool in_grace_period = false,
        const std::wstring& turn_id = {});

    bool Remove(const std::wstring& id);
    bool RemoveHookTurn(const std::wstring& id, const std::wstring& turn_id);
    bool EndCodexSession(const std::wstring& base_id);
    bool RemoveByKind(LatchKind kind);
    bool RemoveAutomaticByProvider(Provider provider);
    bool HasAutomaticWork(Provider provider) const;
    bool Expire(ULONGLONG now);
    void Clear();

    bool IsActive() const;
    std::size_t Size() const;
    std::size_t ActiveInstanceCount() const;
    bool HasKind(LatchKind kind) const;
    const Latch* Find(const std::wstring& id) const;
    std::vector<Latch> Snapshot() const;

private:
    std::unordered_map<std::wstring, Latch> latches_;
};

}  // namespace agent_latch
