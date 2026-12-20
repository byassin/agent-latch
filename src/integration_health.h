#pragma once

#include "types.h"

#include <array>
#include <string>

namespace agent_latch {

struct IntegrationHealth {
    Provider provider{Provider::External};
    std::wstring status;
    std::wstring detail;
};

using IntegrationChecks = std::array<IntegrationHealth, 6>;

// On demand only. A configuration match is not proof of trust or hook delivery.
IntegrationChecks CheckIntegrationHealth(bool query_codex_trust = false);
bool RunIntegrationHealthTests();

}  // namespace agent_latch
