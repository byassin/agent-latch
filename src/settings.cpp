#include "settings.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cwchar>

namespace agent_latch {
namespace {

constexpr wchar_t kSettingsKey[] = L"Software\\AgentLatch";
constexpr wchar_t kManualSessionKey[] = L"ManualSession";
constexpr wchar_t kManualSessionValue[] = L"UntilUtc";
constexpr wchar_t kRunKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kRunValue[] = L"AgentLatch";
constexpr wchar_t kDefaultDelayValue[] = L"ActivityGraceSeconds";

struct Preference {
    Provider provider;
    const wchar_t* mode;
    const wchar_t* legacy;
    const wchar_t* delay;
};
constexpr std::array preferences{
    Preference{Provider::Codex, L"ModeCodex", L"DetectCodex", L"ActivityGraceSecondsCodex"},
    Preference{Provider::ClaudeCode, L"ModeClaude", L"DetectClaude", L"ActivityGraceSecondsClaude"},
    Preference{Provider::Cursor, L"ModeCursor", L"DetectCursor", L"ActivityGraceSecondsCursor"},
    Preference{Provider::OpenCode, L"ModeOpenCode", L"DetectOpenCode", L"ActivityGraceSecondsOpenCode"},
    Preference{Provider::GeminiCli, L"ModeGemini", L"DetectGemini", L"ActivityGraceSecondsGemini"},
    Preference{Provider::ChatGPT, L"ModeChatGPT", L"DetectChatGPT", L"ActivityGraceSecondsChatGPT"}};

bool IsDelay(DWORD value) {
    return value >= Settings::kMinimumDelay && value <= Settings::kMaximumDelay;
}

using RegistryQuery = decltype(&RegQueryValueExW);

bool TryReadDword(HKEY key, const wchar_t* name, DWORD* value,
                  bool* valid = nullptr, RegistryQuery query = RegQueryValueExW) {
    if (value == nullptr) { return false; }
    DWORD type = 0;
    DWORD size = sizeof(*value);
    const LSTATUS result = query(key, name, nullptr, &type, reinterpret_cast<BYTE*>(value), &size);
    // Missing or malformed individual preferences use defaults/legacy values.
    // An access/deleted-key/I/O failure is not a valid complete snapshot.
    if (valid != nullptr && result != ERROR_SUCCESS && result != ERROR_FILE_NOT_FOUND && result != ERROR_MORE_DATA) {
        *valid = false;
    }
    return result == ERROR_SUCCESS && type == REG_DWORD && size == sizeof(*value);
}

DWORD ReadDword(HKEY key, const wchar_t* name, DWORD fallback,
                bool* valid = nullptr, RegistryQuery query = RegQueryValueExW) {
    DWORD value = 0;
    return TryReadDword(key, name, &value, valid, query) ? value : fallback;
}

DetectionMode ReadDetectionMode(
    HKEY key,
    const wchar_t* mode_name,
    const wchar_t* legacy_enabled_name,
    DetectionMode fallback,
    bool* valid = nullptr,
    RegistryQuery query = RegQueryValueExW) {
    DWORD value = 0;
    if (TryReadDword(key, mode_name, &value, valid, query) && value <= static_cast<DWORD>(DetectionMode::Open)) {
        return static_cast<DetectionMode>(value);
    }
    if (TryReadDword(key, legacy_enabled_name, &value, valid, query)) {
        return value == 0 ? DetectionMode::Off : DetectionMode::Tasks;
    }
    return fallback;
}

bool WriteDword(HKEY key, const wchar_t* name, DWORD value) {
    return RegSetValueExW(
               key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value)) == ERROR_SUCCESS;
}

// 0.7.0 had a single Codex / ChatGPT row. Split each saved choice once.
// Read directly from HKCU here: a caller saving just one setting can have
// an older snapshot. Never replace an explicit choice (including zero).
bool SeedChatSettings(HKEY key) {
    bool valid = true;
    DWORD mode = 0, delay = 0;
    const bool has_mode = TryReadDword(key, L"ModeChatGPT", &mode, &valid) &&
        mode <= static_cast<DWORD>(DetectionMode::Open);
    const bool has_delay = TryReadDword(key, L"ActivityGraceSecondsChatGPT", &delay, &valid) &&
        (delay == Settings::kInheritDelay || IsDelay(delay));
    if (!valid || (has_mode && has_delay)) { return valid; }
    const DetectionMode codex = ReadDetectionMode(key, L"ModeCodex", L"DetectCodex", DetectionMode::Tasks, &valid);
    const DetectionMode chat = ReadDetectionMode(key, L"ModeChatGPT", L"DetectChatGPT", codex, &valid);
    const DWORD inherited = ReadDword(key, L"ActivityGraceSecondsCodex", Settings::kInheritDelay, &valid);
    return valid &&
        (has_mode || WriteDword(key, L"ModeChatGPT", static_cast<DWORD>(chat))) &&
        (has_delay || WriteDword(key, L"ActivityGraceSecondsChatGPT", IsDelay(inherited) ? inherited : Settings::kInheritDelay));
}

bool SaveDelay(const wchar_t* name, DWORD value, bool split_codex = false) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) { return false; }
    const bool saved = (!split_codex || SeedChatSettings(key)) && WriteDword(key, name, value);
    RegCloseKey(key);
    return saved;
}

bool LoadSettings(Settings& target, RegistryQuery query = RegQueryValueExW) {
    // Always start from defaults: a missing value must not retain an old mode.
    // Commit once, only after the entire registry snapshot was read successfully.
    Settings snapshot;
    HKEY key = nullptr;
    const LSTATUS result = RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE, &key);
    if (result == ERROR_FILE_NOT_FOUND || result == ERROR_PATH_NOT_FOUND) {
        target = snapshot;
        return true;
    }
    if (result != ERROR_SUCCESS) {
        return false;
    }

    bool valid = true;
    snapshot.keep_display_on = ReadDword(key, L"KeepDisplayOn", snapshot.keep_display_on ? 1u : 0u, &valid, query) != 0;
    snapshot.notifications = ReadDword(key, L"Notifications", snapshot.notifications ? 1u : 0u, &valid, query) != 0;
    ULONGLONG manual_value = 0;
    DWORD end_type = 0;
    DWORD end_size = sizeof(manual_value);
    // Never restore the legacy permanent value: its boot cannot be established.
    // A volatile child survives app restarts, but not a Windows restart/hive unload.
    HKEY manual_key = nullptr;
    const LSTATUS manual_result = RegOpenKeyExW(key, kManualSessionKey, 0, KEY_QUERY_VALUE, &manual_key);
    if (manual_result == ERROR_SUCCESS) {
        const LSTATUS end_result = query(manual_key, kManualSessionValue, nullptr, &end_type,
            reinterpret_cast<BYTE*>(&manual_value), &end_size);
        if (end_result != ERROR_SUCCESS || end_type != REG_QWORD || end_size != sizeof(manual_value)) {
            manual_value = 0;
        }
        valid = (end_result == ERROR_SUCCESS || end_result == ERROR_FILE_NOT_FOUND || end_result == ERROR_MORE_DATA) && valid;
    } else if (manual_result != ERROR_FILE_NOT_FOUND && manual_result != ERROR_PATH_NOT_FOUND) {
        valid = false;
    }
    if (manual_key != nullptr) { RegCloseKey(manual_key); }
    snapshot.manual_keep_awake = manual_value != 0;
    snapshot.manual_end_utc_milliseconds = manual_value > 1 ? manual_value : 0;
    const DWORD appearance_value = ReadDword(key, L"Appearance", 0, &valid, query);
    snapshot.appearance = appearance_value <= 2 ? static_cast<Appearance>(appearance_value) : Appearance::System;
    snapshot.activity_grace_seconds = std::clamp<DWORD>(
        ReadDword(key, kDefaultDelayValue, snapshot.activity_grace_seconds, &valid, query),
        Settings::kMinimumDelay, Settings::kMaximumDelay);
    for (const auto& item : preferences) {
        const bool chat = item.provider == Provider::ChatGPT;
        snapshot.SetProviderMode(item.provider, ReadDetectionMode(key, item.mode, item.legacy,
            chat ? snapshot.codex_mode : snapshot.ProviderMode(item.provider), &valid, query));
        const auto fallback = chat ? snapshot.ProviderDelayOverride(Provider::Codex) : Settings::kInheritDelay;
        const DWORD value = ReadDword(key, item.delay, fallback, &valid, query);
        snapshot.SetProviderDelay(item.provider, value == Settings::kInheritDelay || IsDelay(value) ? value : fallback);
    }
    snapshot.codex_integration_expected = ReadDword(key, L"IntegrationExpectedCodex", 0, &valid, query) != 0;
    snapshot.codex_hook_seen = ReadDword(key, L"HookSeenCodex", 0, &valid, query) != 0;
    snapshot.claude_integration_expected = ReadDword(key, L"IntegrationExpectedClaude", 0, &valid, query) != 0;
    snapshot.claude_hook_seen = ReadDword(key, L"HookSeenClaude", 0, &valid, query) != 0;
    RegCloseKey(key);
    if (!valid) { return false; }
    target = snapshot;
    return true;
}

bool SameSettings(const Settings& left, const Settings& right) {
    for (const auto& item : preferences) {
        if (left.ProviderDelayOverride(item.provider) != right.ProviderDelayOverride(item.provider)) { return false; }
    }
    return left.appearance == right.appearance && left.keep_display_on == right.keep_display_on &&
        left.notifications == right.notifications && left.manual_keep_awake == right.manual_keep_awake &&
        left.manual_end_utc_milliseconds == right.manual_end_utc_milliseconds &&
        left.codex_mode == right.codex_mode && left.chatgpt_mode == right.chatgpt_mode &&
        left.claude_mode == right.claude_mode &&
        left.cursor_mode == right.cursor_mode && left.opencode_mode == right.opencode_mode &&
        left.gemini_mode == right.gemini_mode && left.activity_grace_seconds == right.activity_grace_seconds &&
        left.codex_integration_expected == right.codex_integration_expected && left.codex_hook_seen == right.codex_hook_seen &&
        left.claude_integration_expected == right.claude_integration_expected && left.claude_hook_seen == right.claude_hook_seen;
}

LSTATUS WINAPI QueryWithInjectedFailure(HKEY key, LPCWSTR name, LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size) {
    // Used only by the isolated settings regression below, never by Load().
    if (name != nullptr && std::wcscmp(name, L"ModeGemini") == 0) { return ERROR_ACCESS_DENIED; }
    return RegQueryValueExW(key, name, reserved, type, data, size);
}

bool RunTrackingModeSettingsTests(HKEY test_root) {
    // Only the production Load/Save calls exercise redirected HKCU.
    if (test_root == nullptr || test_root == HKEY_CURRENT_USER) { return false; }
    bool success = true;
    for (const auto old : {DetectionMode::Off, DetectionMode::Open, DetectionMode::Tasks}) {
        HKEY seed = nullptr;
        if (RegCreateKeyExW(test_root, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_ALL_ACCESS, nullptr, &seed, nullptr) != ERROR_SUCCESS) { return false; }
        success = WriteDword(seed, L"ModeCodex", static_cast<DWORD>(old)) &&
            WriteDword(seed, L"ActivityGraceSecondsCodex", 75) && success;
        RegCloseKey(seed);
        Settings split;
        success = split.Load() && split.chatgpt_mode == old && split.codex_mode == old &&
            split.EffectiveDelay(Provider::ChatGPT) == 75 && split.UseProcessActivityFallback(Provider::ChatGPT) &&
            split.SaveProviderMode(Provider::Codex, NextDetectionMode(old)) &&
            split.SaveProviderDelay(Provider::Codex, 600) && split.Load() &&
            split.chatgpt_mode == old && split.EffectiveDelay(Provider::ChatGPT) == 75 &&
            split.SaveProviderMode(Provider::ChatGPT, DetectionMode::Off) &&
            split.SaveProviderDelay(Provider::ChatGPT, Settings::kInheritDelay) &&
            split.Load() && split.codex_mode == NextDetectionMode(old) &&
            split.chatgpt_mode == DetectionMode::Off && split.ProviderDelayOverride(Provider::ChatGPT) == 0 &&
            split.EffectiveDelay(Provider::Codex) == 600 && success;
        success = RegDeleteTreeW(test_root, kSettingsKey) == ERROR_SUCCESS && success;
    }
    // A first save before any Load must also freeze the old combined policy.
    for (const bool mode_first : {false, true}) {
        HKEY seed = nullptr;
        if (RegCreateKeyExW(test_root, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_ALL_ACCESS, nullptr, &seed, nullptr) != ERROR_SUCCESS) { return false; }
        success = WriteDword(seed, L"DetectCodex", 0) && WriteDword(seed, L"ActivityGraceSecondsCodex", 900) && success;
        RegCloseKey(seed);
        Settings separate;
        success = (mode_first ? separate.SaveProviderMode(Provider::Codex, DetectionMode::Open)
                              : separate.SaveProviderDelay(Provider::Codex, 60)) &&
            separate.Load() && separate.chatgpt_mode == DetectionMode::Off &&
            separate.ProviderDelayOverride(Provider::ChatGPT) == 900 && success;
        success = RegDeleteTreeW(test_root, kSettingsKey) == ERROR_SUCCESS && success;
    }
    // Rotate mixed values so every provider round-trips Off, Tasks and Open.
    for (std::size_t rotation = 0; rotation < 3; ++rotation) {
        Settings saved;
        saved.keep_display_on = true; saved.notifications = false;
        saved.manual_keep_awake = true; saved.appearance = Appearance::Dark;
        saved.activity_grace_seconds = 75;
        for (std::size_t index = 0; index < preferences.size(); ++index) {
            saved.SetProviderMode(preferences[index].provider, static_cast<DetectionMode>((index + rotation) % 3));
            saved.SetProviderDelay(preferences[index].provider, static_cast<DWORD>(30 + index + rotation));
        }
        Settings loaded;
        success = saved.Save() && loaded.Load() && SameSettings(saved, loaded) && success;

        HKEY key = nullptr;
        if (RegOpenKeyExW(test_root, kSettingsKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) { return false; }
        for (const auto& preference : preferences) {
            const DWORD contrary = saved.ProviderMode(preference.provider) == DetectionMode::Off ? 1u : 0u;
            success = WriteDword(key, preference.legacy, contrary) && success;
        }
        RegCloseKey(key);
        // Explicit modes, including Off and Open, take precedence over legacy flags.
        success = loaded.Load() && SameSettings(saved, loaded) && success;
        // A single change must not rewrite other agents or manual/appearance settings
        // from a stale caller snapshot.
        Settings separate;
        for (const auto& preference : preferences) {
            const auto next = NextDetectionMode(saved.ProviderMode(preference.provider));
            saved.SetProviderMode(preference.provider, next);
            success = separate.SaveProviderMode(preference.provider, next) &&
                separate.ProviderMode(preference.provider) == next &&
                loaded.Load() && SameSettings(saved, loaded) && success;
        }
        success = !separate.SaveProviderMode(Provider::External, DetectionMode::Off) &&
            !separate.SaveProviderMode(Provider::ClaudeCode, static_cast<DetectionMode>(99)) &&
            loaded.Load() && SameSettings(saved, loaded) && success;
        // Save via a stale caller: one delay must not overwrite other agents,
        // display settings, manual state, tracking modes, or the global default.
        for (const auto& item : preferences) {
            saved.SetProviderDelay(item.provider, 1800);
            success = separate.SaveProviderDelay(item.provider, 1800) &&
                loaded.Load() && SameSettings(saved, loaded) &&
                loaded.HookDelay(item.provider) == 1800 && loaded.EffectiveDelay(item.provider) == 1800 && success;
        }
        saved.SetProviderDelay(Provider::Codex, Settings::kInheritDelay);
        saved.activity_grace_seconds = 120;
        success = separate.SaveProviderDelay(Provider::Codex, Settings::kInheritDelay) &&
            separate.SaveDefaultDelay(120) && !separate.SaveDefaultDelay(0) &&
            !separate.SaveProviderDelay(Provider::ClaudeCode, 29) &&
            !separate.SaveProviderDelay(Provider::ClaudeCode, 1801) &&
            !separate.SaveProviderDelay(Provider::External, 30) &&
            !separate.SaveProviderDelay(Provider::Manual, 30) &&
            separate.HookDelay(Provider::ClaudeCode) == 1800 && loaded.Load() &&
            SameSettings(saved, loaded) && loaded.EffectiveDelay(Provider::Codex) == 120 &&
            loaded.HookDelay(Provider::Codex) == 5 && loaded.EffectiveDelay(Provider::ClaudeCode) == 1800 && success;
    }

    HKEY key = nullptr;
    if (RegOpenKeyExW(test_root, kSettingsKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) { return false; }
    for (std::size_t index = 0; index < preferences.size(); ++index) {
        const auto& preference = preferences[index];
        const DWORD legacy = static_cast<DWORD>(index % 2);
        const wchar_t malformed[] = L"0";
        success = WriteDword(key, preference.legacy, legacy) && success;
        success = (index % 2 == 0 ?
            RegSetValueExW(key, preference.mode, 0, REG_SZ, reinterpret_cast<const BYTE*>(malformed), sizeof(malformed)) == ERROR_SUCCESS :
            WriteDword(key, preference.mode, 99)) && success;
        success = (index % 2 == 0 ?
            RegSetValueExW(key, preference.delay, 0, REG_SZ, reinterpret_cast<const BYTE*>(malformed), sizeof(malformed)) == ERROR_SUCCESS :
            WriteDword(key, preference.delay, 1801)) && success;
    }
    RegCloseKey(key);
    Settings legacy_fallback;
    success = legacy_fallback.Load() && success;
    for (std::size_t index = 0; index < preferences.size(); ++index) {
        success = legacy_fallback.ProviderDelayOverride(preferences[index].provider) == Settings::kInheritDelay &&
            legacy_fallback.EffectiveDelay(preferences[index].provider) == 120 &&
            legacy_fallback.HookDelay(preferences[index].provider) == 5 && success;
        success = legacy_fallback.ProviderMode(preferences[index].provider) ==
            (index % 2 == 0 ? DetectionMode::Off : DetectionMode::Tasks) && success;
    }

    Settings existing;
    existing.keep_display_on = false; existing.notifications = true;
    existing.manual_keep_awake = true; existing.manual_end_utc_milliseconds = 123456789;
    existing.appearance = Appearance::Light; existing.activity_grace_seconds = 600;
    existing.SetProviderDelay(Provider::Cursor, 60);
    existing.codex_integration_expected = existing.codex_hook_seen = true;
    existing.claude_integration_expected = existing.claude_hook_seen = true;
    for (const auto& preference : preferences) { existing.SetProviderMode(preference.provider, DetectionMode::Open); }
    const Settings before_failure = existing;
    // Fail near the end of the read, after different values have been observed.
    // A real read failure must not partially replace the caller's settings.
    success = !LoadSettings(existing, QueryWithInjectedFailure) && SameSettings(existing, before_failure) && success;

    // These keys belong to the process-local redirected test hive only.
    success = RegDeleteTreeW(test_root, kSettingsKey) == ERROR_SUCCESS && success;
    success = existing.Load() && SameSettings(existing, Settings{}) && success;
    if (RegCreateKeyExW(test_root, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
        KEY_ALL_ACCESS, nullptr, &key, nullptr) != ERROR_SUCCESS) { return false; }
    const wchar_t malformed[] = L"not-a-dword";
    success = RegSetValueExW(key, L"Notifications", 0, REG_SZ,
        reinterpret_cast<const BYTE*>(malformed), sizeof(malformed)) == ERROR_SUCCESS && success;
    RegCloseKey(key);
    existing = before_failure;
    success = existing.Load() && SameSettings(existing, Settings{}) && success;
    success = RegDeleteTreeW(test_root, kSettingsKey) == ERROR_SUCCESS && success;
    return success;
}

}  // namespace

bool Settings::Load() {
    if (!LoadSettings(*this)) { return false; }
    // Preserve read-only startup on a locked profile. Individual Codex
    // writes retry the split before changing either old shared setting.
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE | KEY_SET_VALUE, &key) == ERROR_SUCCESS) {
        SeedChatSettings(key);
        RegCloseKey(key);
    }
    return true;
}

DWORD Settings::ProviderDelayOverride(Provider provider) const {
    const auto index = static_cast<std::size_t>(provider);
    return index < provider_delays_.size() ? provider_delays_[index] : kInheritDelay;
}

DWORD Settings::EffectiveDelay(Provider provider) const {
    const DWORD seconds = ProviderDelayOverride(provider);
    return seconds == kInheritDelay ? activity_grace_seconds : seconds;
}

DWORD Settings::HiddenChatDelay() const {
    const auto explicit_delay = ProviderDelayOverride(Provider::ChatGPT);
    return explicit_delay != kInheritDelay ? explicit_delay :
        (activity_grace_seconds < 600 ? 600 : activity_grace_seconds);
}

DWORD Settings::HookDelay(Provider provider) const {
    const DWORD seconds = ProviderDelayOverride(provider);
    return seconds == kInheritDelay ? kDefaultHookDelay : seconds;
}

void Settings::SetProviderDelay(Provider provider, DWORD seconds) {
    const auto index = static_cast<std::size_t>(provider);
    if (provider != Provider::Manual && index < provider_delays_.size()) {
        provider_delays_[index] = IsDelay(seconds) ? seconds : kInheritDelay;
    }
}

bool Settings::SaveDefaultDelay(DWORD seconds) {
    if (!IsDelay(seconds) || !SaveDelay(kDefaultDelayValue, seconds)) { return false; }
    activity_grace_seconds = seconds;
    return true;
}

bool Settings::SaveProviderDelay(Provider provider, DWORD seconds) {
    const auto item = std::find_if(preferences.begin(), preferences.end(),
        [provider](const Preference& entry) { return entry.provider == provider; });
    if (item == preferences.end() || (seconds != kInheritDelay && !IsDelay(seconds)) ||
        !SaveDelay(item->delay, seconds, provider == Provider::Codex)) { return false; }
    SetProviderDelay(provider, seconds);
    return true;
}

bool Settings::SaveProviderMode(Provider provider, DetectionMode mode) {
    const auto item = std::find_if(preferences.begin(), preferences.end(),
        [provider](const Preference& entry) { return entry.provider == provider; });
    if (item == preferences.end() || mode > DetectionMode::Open) { return false; }
    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
                        KEY_SET_VALUE | KEY_QUERY_VALUE, nullptr, &key, nullptr) != ERROR_SUCCESS) { return false; }
    const bool saved = (provider != Provider::Codex || SeedChatSettings(key)) &&
        WriteDword(key, item->mode, static_cast<DWORD>(mode));
    if (saved) {
        // The Mode value is authoritative; the v0.1 compatibility flag is best-effort.
        WriteDword(key, item->legacy, mode == DetectionMode::Off ? 0u : 1u);
        SetProviderMode(provider, mode);
    }
    RegCloseKey(key);
    return saved;
}

bool Settings::Save() const {
    HKEY key = nullptr;
    DWORD disposition = 0;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kSettingsKey,
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE | KEY_CREATE_SUB_KEY,
            nullptr,
            &key,
            &disposition) != ERROR_SUCCESS) {
        return false;
    }

    bool result = true;
    result = WriteDword(key, L"KeepDisplayOn", keep_display_on ? 1u : 0u) && result;
    result = WriteDword(key, L"Notifications", notifications ? 1u : 0u) && result;
    // Keep the old permanent slot disabled, including for older app versions.
    const ULONGLONG disabled = 0;
    result = RegSetValueExW(key, L"ManualKeepAwakeUntilUtc", 0, REG_QWORD,
        reinterpret_cast<const BYTE*>(&disabled), sizeof(disabled)) == ERROR_SUCCESS && result;
    // One value avoids separate enabled/deadline writes. The volatile key, not a
    // wall-clock/uptime heuristic or a shutdown callback, supplies restart reset.
    const ULONGLONG manual_value = !manual_keep_awake ? 0 :
        manual_end_utc_milliseconds == 0 ? 1 : manual_end_utc_milliseconds;
    HKEY manual_key = nullptr;
    if (RegCreateKeyExW(key, kManualSessionKey, 0, nullptr, REG_OPTION_VOLATILE,
                        KEY_SET_VALUE, nullptr, &manual_key, nullptr) == ERROR_SUCCESS) {
        result = RegSetValueExW(manual_key, kManualSessionValue, 0, REG_QWORD,
            reinterpret_cast<const BYTE*>(&manual_value), sizeof(manual_value)) == ERROR_SUCCESS && result;
        RegCloseKey(manual_key);
    } else { result = false; }
    result = WriteDword(key, L"Appearance", static_cast<DWORD>(appearance)) && result;
    for (const auto& item : preferences) {
        const DetectionMode mode = ProviderMode(item.provider);
        result = WriteDword(key, item.mode, static_cast<DWORD>(mode)) && result;
        // Keep old booleans in sync so rollback doesn't re-enable an agent.
        result = WriteDword(key, item.legacy, mode == DetectionMode::Off ? 0u : 1u) && result;
        result = WriteDword(key, item.delay, ProviderDelayOverride(item.provider)) && result;
    }
    result = WriteDword(key, kDefaultDelayValue, activity_grace_seconds) && result;
    RegCloseKey(key);
    return result;
}

bool Settings::RefreshIntegrationStatus() {
    HKEY key = nullptr;
    const LSTATUS result = RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_QUERY_VALUE, &key);
    if (result == ERROR_FILE_NOT_FOUND) {
        codex_integration_expected = false;
        codex_hook_seen = false;
        claude_integration_expected = false;
        claude_hook_seen = false;
        return true;
    }
    if (result != ERROR_SUCCESS) {
        return false;
    }
    codex_integration_expected = ReadDword(key, L"IntegrationExpectedCodex", 0) != 0;
    codex_hook_seen = ReadDword(key, L"HookSeenCodex", 0) != 0;
    claude_integration_expected = ReadDword(key, L"IntegrationExpectedClaude", 0) != 0;
    claude_hook_seen = ReadDword(key, L"HookSeenClaude", 0) != 0;
    RegCloseKey(key);
    return true;
}

bool RunSettingsSelfTests() {
    // Redirect HKCU only in this self-test process. Never touch live app settings.
    const std::wstring test_path = L"Software\\AgentLatch.SettingsTest." +
        std::to_wstring(GetCurrentProcessId()) + L"." + std::to_wstring(GetTickCount64());
    HKEY test_root = nullptr;
    DWORD disposition = 0;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, test_path.c_str(), 0, nullptr,
        REG_OPTION_NON_VOLATILE, KEY_ALL_ACCESS, nullptr, &test_root, &disposition) != ERROR_SUCCESS) { return false; }
    if (disposition != REG_CREATED_NEW_KEY) { RegCloseKey(test_root); return false; }
    if (RegOverridePredefKey(HKEY_CURRENT_USER, test_root) != ERROR_SUCCESS) {
        RegCloseKey(test_root); RegDeleteTreeW(HKEY_CURRENT_USER, test_path.c_str()); return false;
    }
    const bool valid = [test_root]() {
        if (!RunTrackingModeSettingsTests(test_root)) { return false; }
        HKEY key = nullptr;
        if (RegCreateKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, nullptr, REG_OPTION_NON_VOLATILE,
            KEY_ALL_ACCESS, nullptr, &key, nullptr) != ERROR_SUCCESS) { return false; }
        const ULONGLONG legacy = 1;
        bool success = RegSetValueExW(key, L"ManualKeepAwakeUntilUtc", 0, REG_QWORD,
            reinterpret_cast<const BYTE*>(&legacy), sizeof(legacy)) == ERROR_SUCCESS;
        RegCloseKey(key);
        Settings original;
        success = original.Load() && !original.manual_keep_awake && success;
        original.manual_keep_awake = true;
        original.claude_mode = DetectionMode::Off;
        original.notifications = false;
        original.appearance = Appearance::Dark;
        success = original.Save() && success;
        Settings app_restart;
        success = app_restart.Load() && app_restart.manual_keep_awake &&
            app_restart.manual_end_utc_milliseconds == 0 &&
            app_restart.claude_mode == DetectionMode::Off && !app_restart.notifications && success;
        success = app_restart.appearance == Appearance::Dark && success;

        HKEY manual_key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\AgentLatch\\ManualSession", 0,
            KEY_ALL_ACCESS, &manual_key) != ERROR_SUCCESS) { return false; }
        HKEY probe = nullptr;
        // Windows rejects a nonvolatile child under a genuinely volatile key.
        const LSTATUS probe_result = RegCreateKeyExW(manual_key, L"NonVolatileProbe", 0, nullptr,
            REG_OPTION_NON_VOLATILE, KEY_SET_VALUE, nullptr, &probe, nullptr);
        if (probe != nullptr) { RegCloseKey(probe); }
        success = probe_result == ERROR_CHILD_MUST_BE_VOLATILE && success;
        const DWORD malformed = 1;
        success = RegSetValueExW(manual_key, kManualSessionValue, 0, REG_DWORD,
            reinterpret_cast<const BYTE*>(&malformed), sizeof(malformed)) == ERROR_SUCCESS && success;
        RegCloseKey(manual_key);
        success = app_restart.Load() && !app_restart.manual_keep_awake && success;

        original.manual_end_utc_milliseconds = 123456789;
        success = original.Save() && app_restart.Load() && app_restart.manual_keep_awake &&
            app_restart.manual_end_utc_milliseconds == original.manual_end_utc_milliseconds && success;
        // Model Windows discarding only volatile session data, not preferences.
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_ALL_ACCESS, &key) != ERROR_SUCCESS) { return false; }
        success = RegDeleteTreeW(key, kManualSessionKey) == ERROR_SUCCESS && success;
        RegCloseKey(key);
        success = app_restart.Load() && !app_restart.manual_keep_awake &&
            app_restart.manual_end_utc_milliseconds == 0 &&
            app_restart.claude_mode == DetectionMode::Off && !app_restart.notifications && success;
        original.manual_end_utc_milliseconds = 0;
        success = original.Save() && app_restart.Load() && app_restart.manual_keep_awake && success;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_ALL_ACCESS, &key) != ERROR_SUCCESS) { return false; }
        ULONGLONG legacy_disabled = 99;
        DWORD legacy_size = sizeof(legacy_disabled);
        success = RegGetValueW(key, nullptr, L"ManualKeepAwakeUntilUtc", RRF_RT_REG_QWORD, nullptr,
            &legacy_disabled, &legacy_size) == ERROR_SUCCESS && legacy_disabled == 0 && success;
        success = RegDeleteTreeW(key, kManualSessionKey) == ERROR_SUCCESS && success;
        success = RegSetValueExW(key, L"ManualKeepAwakeUntilUtc", 0, REG_QWORD,
            reinterpret_cast<const BYTE*>(&legacy), sizeof(legacy)) == ERROR_SUCCESS && success;
        RegCloseKey(key);
        success = app_restart.Load() && !app_restart.manual_keep_awake && success;
        original.manual_keep_awake = false;
        success = original.Save() && app_restart.Load() && !app_restart.manual_keep_awake && success;
        for (Appearance appearance : {Appearance::System, Appearance::Light, Appearance::Dark}) {
            original.appearance = appearance;
            success = original.Save() && app_restart.Load() && app_restart.appearance == appearance && success;
        }
        if (RegOpenKeyExW(HKEY_CURRENT_USER, kSettingsKey, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) { return false; }
        const DWORD invalid_appearance = 99;
        success = RegSetValueExW(key, L"Appearance", 0, REG_DWORD, reinterpret_cast<const BYTE*>(&invalid_appearance),
            sizeof(invalid_appearance)) == ERROR_SUCCESS && success;
        RegCloseKey(key);
        success = app_restart.Load() && app_restart.appearance == Appearance::System && success;
        return success;
    }();
    const bool restored = RegOverridePredefKey(HKEY_CURRENT_USER, nullptr) == ERROR_SUCCESS;
    RegCloseKey(test_root);
    const bool cleaned = restored && RegDeleteTreeW(HKEY_CURRENT_USER, test_path.c_str()) == ERROR_SUCCESS;
    return valid && restored && cleaned;
}

bool Settings::MarkHookSeen(Provider provider) {
    const wchar_t* value_name = nullptr;
    if (provider == Provider::Codex) {
        if (codex_hook_seen) { return true; }
        value_name = L"HookSeenCodex";
    } else if (provider == Provider::ClaudeCode) {
        if (claude_hook_seen) { return true; }
        value_name = L"HookSeenClaude";
    } else {
        return true;
    }
    HKEY key = nullptr;
    DWORD disposition = 0;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kSettingsKey,
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE,
            nullptr,
            &key,
            &disposition) != ERROR_SUCCESS) {
        return false;
    }
    const bool result = WriteDword(key, value_name, 1);
    RegCloseKey(key);
    if (result) {
        if (provider == Provider::Codex) { codex_hook_seen = true; }
        else { claude_hook_seen = true; }
    }
    return result;
}

bool Settings::CodexIntegrationPending() const {
    return codex_mode == DetectionMode::Tasks && codex_integration_expected && !codex_hook_seen;
}

bool Settings::UseProcessActivityFallback(Provider provider) const {
    return provider != Provider::ClaudeCode || claude_mode != DetectionMode::Tasks ||
           !claude_integration_expected;
}

bool Settings::IsProviderEnabled(Provider provider) const {
    return ProviderMode(provider) != DetectionMode::Off;
}

DetectionMode Settings::ProviderMode(Provider provider) const {
    switch (provider) {
        case Provider::Codex:
            return codex_mode;
        case Provider::ClaudeCode:
            return claude_mode;
        case Provider::Cursor:
            return cursor_mode;
        case Provider::OpenCode:
            return opencode_mode;
        case Provider::GeminiCli:
            return gemini_mode;
        case Provider::ChatGPT:
            return chatgpt_mode;
        case Provider::Manual:
        case Provider::External:
            return DetectionMode::Open;
    }
    return DetectionMode::Open;
}

void Settings::SetProviderMode(Provider provider, DetectionMode mode) {
    switch (provider) {
        case Provider::Codex:
            codex_mode = mode;
            break;
        case Provider::ClaudeCode:
            claude_mode = mode;
            break;
        case Provider::Cursor:
            cursor_mode = mode;
            break;
        case Provider::OpenCode:
            opencode_mode = mode;
            break;
        case Provider::GeminiCli:
            gemini_mode = mode;
            break;
        case Provider::ChatGPT:
            chatgpt_mode = mode;
            break;
        case Provider::Manual:
        case Provider::External:
            break;
    }
}

void Settings::CycleProviderMode(Provider provider) {
    SetProviderMode(provider, NextDetectionMode(ProviderMode(provider)));
}

DetectionMode NextDetectionMode(DetectionMode mode) {
    switch (mode) {
        case DetectionMode::Tasks:
            return DetectionMode::Open;
        case DetectionMode::Open:
            return DetectionMode::Off;
        case DetectionMode::Off:
            return DetectionMode::Tasks;
    }
    return DetectionMode::Tasks;
}

const wchar_t* DetectionModeLabel(DetectionMode mode) {
    switch (mode) {
        case DetectionMode::Tasks:
            return L"TASKS";
        case DetectionMode::Open:
            return L"OPEN";
        case DetectionMode::Off:
            return L"OFF";
    }
    return L"TASKS";
}

bool IsStartWithWindowsEnabled() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRunKey, 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    const LSTATUS result = RegQueryValueExW(key, kRunValue, nullptr, nullptr, nullptr, nullptr);
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

bool SetStartWithWindows(bool enabled, const std::wstring& executable_path) {
    HKEY key = nullptr;
    DWORD disposition = 0;
    if (RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kRunKey,
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_QUERY_VALUE | KEY_SET_VALUE,
            nullptr,
            &key,
            &disposition) != ERROR_SUCCESS) {
        return false;
    }

    LSTATUS result = ERROR_SUCCESS;
    if (enabled) {
        const std::wstring command = L"\"" + executable_path + L"\" --background";
        result = RegSetValueExW(
            key,
            kRunValue,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(command.c_str()),
            static_cast<DWORD>((command.size() + 1) * sizeof(wchar_t)));
    } else {
        result = RegDeleteValueW(key, kRunValue);
        if (result == ERROR_FILE_NOT_FOUND) {
            result = ERROR_SUCCESS;
        }
    }
    RegCloseKey(key);
    return result == ERROR_SUCCESS;
}

}  // namespace agent_latch
