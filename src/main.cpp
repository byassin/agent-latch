#include "app.h"
#include "status_report.h"
#include "claude_lifecycle.h"
#include "diagnostics.h"
#include "hook_bridge.h"
#include "ipc.h"
#include "latch_registry.h"
#include "openai_ui_activity.h"
#include "power_request.h"
#include "settings.h"
#include "startup_context.h"
#include "types.h"
#include "watchdog.h"
#include "wake_sessions.h"
#include "win_util.h"

#include <windows.h>
#include <shellapi.h>

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace agent_latch {
namespace {

struct CommandLine {
    std::vector<std::wstring> arguments;

    static bool TakesValue(const std::wstring& option) {
        return option == L"--watchdog" || option == L"--restart-attempt" || option == L"--hook" ||
            option == L"--event" || option == L"--test-render-dir" || option == L"--export-status" ||
            option == L"--export-ui-screenshots" || option == L"--capture-theme" || option == L"--id" ||
            option == L"--hours" || option == L"--source" || option == L"--label" || option == L"--detail" || option == L"--ttl";
    }
    static bool Primary(const std::wstring& option) {
        return option == L"--watchdog" || option == L"--hook" || option == L"--self-test" || option == L"--startup-check" ||
            option == L"--show" || option == L"--quit" || option == L"--release" ||
            option == L"--keep-awake" || option == L"--stop-keep-awake" || option == L"--acquire" ||
            option == L"--export-status" || option == L"--export-ui-screenshots";
    }
    bool Valid() const {
        unsigned int commands = 0;
        std::vector<std::wstring> seen;
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            const auto& option = arguments[index];
            if (std::find(seen.begin(), seen.end(), option) != seen.end()) { return false; }
            seen.push_back(option);
            commands += Primary(option) ? 1u : 0u;
            if (TakesValue(option)) { if (++index >= arguments.size()) { return false; } }
            else if (!Primary(option) && option != L"--background" && option != L"--indefinite" && option != L"--startup-relay") { return false; }
        }
        if (Has(L"--startup-relay")) {
            if (Has(L"--startup-check")) { return arguments.size() == 2 && commands == 1; }
            // The bounded relay may launch only a monitor/watchdog, never
            // replay a hook payload or turn an inspection command into startup.
            for (std::size_t index = 0; index < arguments.size(); ++index) {
                const auto& option = arguments[index];
                if (option != L"--startup-relay" && option != L"--background" &&
                    option != L"--watchdog" && option != L"--restart-attempt") { return false; }
                if (TakesValue(option)) { ++index; }
            }
            return commands <= 1 && (commands == 1 || arguments.size() == 1 || Has(L"--background"));
        }
        if (commands > 1 || (commands == 0 && !arguments.empty() && !Has(L"--background"))) { return false; }
        // Restrict modifiers to their owning action before any IPC or startup.
        if (Has(L"--background") && commands != 0) { return false; }
        if (Has(L"--restart-attempt") && !Has(L"--background") && !Has(L"--watchdog")) { return false; }
        if ((Has(L"--hours") || Has(L"--indefinite")) && !Has(L"--keep-awake")) { return false; }
        if (Has(L"--event") && !Has(L"--hook")) { return false; }
        if (Has(L"--test-render-dir") && !Has(L"--self-test")) { return false; }
        if (Has(L"--capture-theme") && !Has(L"--export-ui-screenshots")) { return false; }
        if (Has(L"--id") && !Has(L"--release") && !Has(L"--acquire")) { return false; }
        return Has(L"--acquire") || !(Has(L"--source") || Has(L"--label") || Has(L"--detail") || Has(L"--ttl"));
    }

    bool Has(const std::wstring& option) const {
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            if (arguments[index] == option) { return true; }
            if (TakesValue(arguments[index]) && index + 1 < arguments.size()) { ++index; }
        }
        return false;
    }

    std::wstring ValueAfter(const std::wstring& option) const {
        for (std::size_t index = 0; index < arguments.size(); ++index) {
            if (arguments[index] == option) { return index + 1 < arguments.size() ? arguments[index + 1] : L""; }
            if (TakesValue(arguments[index]) && index + 1 < arguments.size()) { ++index; }
        }
        return {};
    }
};

CommandLine ReadCommandLine() {
    CommandLine result;
    int count = 0;
    LPWSTR* values = CommandLineToArgvW(GetCommandLineW(), &count);
    if (values == nullptr) {
        return result;
    }
    for (int index = 1; index < count; ++index) {
        result.arguments.emplace_back(values[index]);
    }
    LocalFree(values);
    return result;
}

bool ParseSeconds(const std::wstring& text, ULONGLONG* milliseconds) {
    if (milliseconds == nullptr || text.empty()) {
        return false;
    }
    wchar_t* end = nullptr;
    const unsigned long long seconds = std::wcstoull(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0' || seconds == 0 || seconds > 86400 ||
        text.find_first_not_of(L"0123456789") != std::wstring::npos) {
        return false;
    }
    *milliseconds = static_cast<ULONGLONG>(seconds) * 1000;
    return true;
}

bool ParseDwordValue(const std::wstring& text, DWORD* value) {
    if (value == nullptr || text.empty()) {
        return false;
    }
    wchar_t* end = nullptr;
    const unsigned long long parsed = std::wcstoull(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != L'\0' || parsed > MAXDWORD ||
        text.find_first_not_of(L"0123456789") != std::wstring::npos) {
        return false;
    }
    *value = static_cast<DWORD>(parsed);
    return true;
}

unsigned int ReadRestartAttempt(const CommandLine& command_line) {
    DWORD attempt = 0;
    return ParseDwordValue(command_line.ValueAfter(L"--restart-attempt"), &attempt) && attempt <= 100
               ? static_cast<unsigned int>(attempt)
               : 0u;
}

bool BuildStartupArguments(const CommandLine& command_line, std::wstring* arguments) {
    if (arguments == nullptr) { return false; }
    arguments->clear();
    if (command_line.Has(L"--startup-check")) { *arguments = L"--startup-check"; return true; }
    if (command_line.Has(L"--watchdog")) {
        DWORD process_id = 0;
        if (!ParseDwordValue(command_line.ValueAfter(L"--watchdog"), &process_id) || process_id == 0) { return false; }
        *arguments = L"--watchdog " + std::to_wstring(process_id);
    }
    if (command_line.Has(L"--background")) { *arguments += L" --background"; }
    if (command_line.Has(L"--restart-attempt")) {
        *arguments += L" --restart-attempt " + std::to_wstring(ReadRestartAttempt(command_line));
    }
    return true;
}

int NormalizeStartupContext(const CommandLine& command_line) {
    const auto identity = CurrentStartupIdentity();
    if (identity == StartupIdentity::Unpackaged) { return -1; }
    std::wstring arguments;
    if (identity == StartupIdentity::Packaged && BuildStartupArguments(command_line, &arguments) &&
        LaunchCanonicalProcess(arguments)) { return 0; }
    const DWORD error = GetLastError();
    DiagnosticsLog diagnostics;
    diagnostics.Write(L"startup_context_failed", L"error=" + std::to_wstring(error));
    if (!command_line.Has(L"--background") && !command_line.Has(L"--watchdog")) {
        MessageBoxW(nullptr, L"AgentLatch could not start in the normal Windows user context. No tracking settings were loaded or changed. Start AgentLatch from the Start menu and check diagnostics if this continues.",
            L"AgentLatch", MB_OK | MB_ICONERROR);
    }
    return 84;
}

bool RunOpenAIUiActivityContractTests() {
    // Windows OpenAI.Codex 26.1215: current composer style and a non-product
    // Document name. Require complete tokens, known commands and freshness.
    const std::wstring unified_style =
        L"size-token-button-composer flex bg-composer-primary text-composer-primary rounded-full";
    OpenAIComposerClassifier unified;
    const auto response = unified.Observe({L"Stop", unified_style, L"Example", true, false}, 1000);
    if (response.state != OpenAIResponseState::Responding || response.surface != OpenAISurface::Unified ||
        CodexActivity(0, response, 1100, 4000).detail != L"OpenAI is responding" ||
        CodexActivity(2, response, 1100, 4000).active_instances != 2 ||
        CodexActivity(0, response, 5001, 4000).active_instances != 0 ||
        ChatGPTActivity(response, 1100, 4000).active_instances != 0 ||
        unified.Observe({L"Send", unified_style, L"Example", false, false}, 1100).state != OpenAIResponseState::Inactive ||
        unified.Observe({L"Stop", unified_style, L"", true, false}, 1200).state != OpenAIResponseState::Unknown ||
        unified.Observe({L"Other", unified_style, L"Example", true, false}, 1300).state != OpenAIResponseState::Unknown ||
        IsOpenAIComposerClass(L"size-token-button-composer bg-composer-primary") ||
        IsOpenAIComposerClass(L"size-token-button-composer bg-composer-primary-more text-composer-primary")) {
        return false;
    }
    const std::wstring composer_class =
        L"inline-flex size-token-button-composer rounded-full bg-primary-solid";
    const std::wstring neutral_style =
        L"size-token-button-composer rounded-full bg-neutral-solid text-neutral-solid";
    const auto chat_editor = OpenAIEditorSurface(L"Ask ChatGPT");
    const auto code_editor = OpenAIEditorSurface(L"Work with Codex");
    const auto titled_chat = unified.Observe({L"Stop", neutral_style, L"Other", true, false, chat_editor}, 9000);
    const auto titled_code = unified.Observe({L"Stop", neutral_style, L"ChatGPT", true, false, code_editor}, 9000);
    if (titled_chat.surface != OpenAISurface::ChatGPT || titled_code.surface != OpenAISurface::Codex ||
        titled_chat.state != OpenAIResponseState::Responding || titled_code.state != OpenAIResponseState::Responding ||
        OpenAIEditorSurface(L"Work with ChatGPT") != OpenAISurface::ChatGPT ||
        OpenAIEditorSurface(L"Ask Codex to do anything") != OpenAISurface::Codex ||
        OpenAIEditorSurface(L"Do anything") != OpenAISurface::Unknown ||
        OpenAIEditorSurface(L"Not ChatGPT") != OpenAISurface::Unknown ||
        IsOpenAIComposerClass(L"size-token-button-composer bg-neutral-solid") ||
        IsOpenAIComposerClass(L"size-token-button-composer bg-neutral-solid text-neutral-solid-extra")) {
        return false;
    }
    if (!IsOpenAIComposerClass(composer_class) ||
        IsOpenAIComposerClass(L"size-token-button-composer-ish bg-primary-solid") ||
        IsOpenAIComposerClass(L"size-token-button-composer bg-primary-solid-ish")) {
        return false;
    }

    OpenAIComposerClassifier english;
    const OpenAIActivitySnapshot chat_stop = english.Observe(
        OpenAIComposerObservation{L"Stop", composer_class, L"ChatGPT", true, false},
        1000);
    const OpenAIActivitySnapshot chat_send = english.Observe(
        OpenAIComposerObservation{L"Send", composer_class, L"ChatGPT", true, false},
        1001);
    const OpenAIActivitySnapshot minimized_stop = english.Observe(
        OpenAIComposerObservation{L"Stop", composer_class, L"ChatGPT", true, true},
        1002);
    const OpenAIActivitySnapshot disabled_stop = english.Observe(
        OpenAIComposerObservation{L"Stop", composer_class, L"ChatGPT", false, false},
        1003);
    if (chat_stop.state != OpenAIResponseState::Responding ||
        chat_stop.surface != OpenAISurface::ChatGPT || chat_stop.observed_at != 1000 ||
        chat_send.state != OpenAIResponseState::Inactive ||
        minimized_stop.state != OpenAIResponseState::Responding ||
        disabled_stop.state != OpenAIResponseState::Inactive) {
        return false;
    }

    OpenAIComposerClassifier codex;
    const OpenAIActivitySnapshot codex_stop = codex.Observe(
        OpenAIComposerObservation{L"Stop", composer_class, L"Codex", true, false},
        2000);
    const OpenAIActivitySnapshot unknown_document = codex.Observe(
        OpenAIComposerObservation{L"Stop", composer_class, L"Projects", true, false},
        2001);
    const OpenAIActivitySnapshot empty_name = codex.Observe(
        OpenAIComposerObservation{L"", composer_class, L"Codex", true, false},
        2002);
    const OpenAIActivitySnapshot unrelated = codex.Observe(
        OpenAIComposerObservation{L"Stop", L"ordinary-button", L"Codex", true, false},
        2003);
    if (codex_stop.state != OpenAIResponseState::Responding ||
        codex_stop.surface != OpenAISurface::Codex ||
        unknown_document.state != OpenAIResponseState::Unknown ||
        empty_name.state != OpenAIResponseState::Unknown ||
        unrelated.state != OpenAIResponseState::Unknown) {
        return false;
    }

    OpenAIComposerClassifier localized;
    const OpenAIComposerObservation localized_idle{
        L"Envoyer", composer_class, L"ChatGPT", false, false};
    if (localized.Observe(
            OpenAIComposerObservation{L"Envoyer", composer_class, L"ChatGPT", true, false},
            3000).state != OpenAIResponseState::Unknown ||
        localized.Observe(localized_idle, 3001).state != OpenAIResponseState::Inactive ||
        localized.Observe(localized_idle, 3002).state != OpenAIResponseState::Inactive ||
        localized.Observe(localized_idle, 3003).state != OpenAIResponseState::Inactive ||
        localized.Observe(
            OpenAIComposerObservation{L"Envoyer", composer_class, L"ChatGPT", true, false},
            3004).state != OpenAIResponseState::Inactive ||
        localized.Observe(
            OpenAIComposerObservation{L"Arreter", composer_class, L"ChatGPT", true, false},
            3005).state != OpenAIResponseState::Responding) {
        return false;
    }

    OpenAIComposerClassifier transient;
    transient.Observe(
        OpenAIComposerObservation{L"Arreter", composer_class, L"ChatGPT", false, false},
        4000);
    if (transient.Observe(
            OpenAIComposerObservation{L"Arreter", composer_class, L"ChatGPT", true, false},
            4001).state != OpenAIResponseState::Unknown) {
        return false;
    }

    const OpenAIActivitySnapshot chat_response{
        OpenAIResponseState::Responding, OpenAISurface::ChatGPT, 9000};
    // A scan collects every pane, even if the first is already responding.
    OpenAIComposerSet sample;
    for (auto candidate : {response, titled_code, titled_chat, chat_send, chat_response, response}) {
        sample.Add(candidate);
    }
    if (ChatGPTActivity(chat_response, 10000, 4000).detail != L"ChatGPT is responding" ||
        ChatGPTActivity(sample.chatgpt, 10000, 4000).active_instances != 2 ||
        CodexActivity(0, sample.codex, 10000, 4000).detail != L"Codex is responding" ||
        CodexActivity(2, sample.codex, 10000, 4000).active_instances != 2 ||
        CodexActivity(1, sample.codex, 10000, 4000).detail != L"1 Codex task is running" ||
        CodexActivity(0, sample.chatgpt, 10000, 4000).active_instances != 0 ||
        ChatGPTActivity(sample.codex, 10000, 4000).active_instances != 0) {
        return false;
    }

    const OpenAIMergedActivity inactive = ChatGPTActivity(
        OpenAIActivitySnapshot{OpenAIResponseState::Inactive, OpenAISurface::ChatGPT, 9000},
        10000,
        4000);
    const OpenAIMergedActivity stale =
        ChatGPTActivity(chat_response, 13001, 4000);
    const OpenAIMergedActivity future =
        ChatGPTActivity(chat_response, 8999, 4000);
    const OpenAIMergedActivity unknown_surface = ChatGPTActivity(
        OpenAIActivitySnapshot{OpenAIResponseState::Responding, OpenAISurface::Unknown, 9000},
        10000,
        4000);
    if (inactive.active_instances != 0 || !inactive.detail.empty() ||
        stale.active_instances != 0 || !stale.detail.empty() ||
        future.active_instances != 0 || !future.detail.empty() ||
        unknown_surface.active_instances != 0 || !unknown_surface.detail.empty()) {
        return false;
    }

    const std::vector<DWORD> normalized_targets =
        NormalizeOpenAITargets(std::vector<DWORD>{42, 0, 7, 42, 7});
    if (normalized_targets != std::vector<DWORD>{7, 42}) {
        return false;
    }
    OpenAIUnifiedActivityProbe probe;
    const auto initial_snapshot = probe.Snapshot();
    if (initial_snapshot.codex.state != OpenAIResponseState::Unknown ||
        initial_snapshot.chatgpt.state != OpenAIResponseState::Unknown ||
        initial_snapshot.codex.observed_at != 0 || initial_snapshot.chatgpt.observed_at != 0) {
        return false;
    }

    DetectionResult chat_result;
    chat_result.provider = Provider::ChatGPT;
    ApplyOpenAIActivityToDetectionResult(
        &chat_result,
        OpenAIMergedActivity{1, L"ChatGPT is responding"},
        12000);
    if (chat_result.active_task_instances != 1 || !chat_result.recently_active ||
        chat_result.last_activity != 12000 ||
        chat_result.activity_detail != L"ChatGPT is responding") {
        return false;
    }
    if (DetectorLatchLabel(chat_result, DetectionMode::Tasks) != L"ChatGPT response") {
        return false;
    }
    chat_result.active_task_instances = 2;
    if (DetectorLatchLabel(chat_result, DetectionMode::Tasks) != L"ChatGPT responses" ||
        DetectorLatchLabel(chat_result, DetectionMode::Open) != L"ChatGPT open") {
        return false;
    }
    DetectionResult codex_response;
    codex_response.provider = Provider::Codex;
    codex_response.activity_detail = L"Codex is responding";
    if (DetectorLatchLabel(codex_response, DetectionMode::Tasks) != L"Codex response" ||
        DetectorLatchLabel(codex_response, DetectionMode::Open) != L"Codex open") {
        return false;
    }
    DetectionResult idle_result;
    idle_result.activity_detail = L"waiting";
    ApplyOpenAIActivityToDetectionResult(&idle_result, OpenAIMergedActivity{}, 12000);
    if (idle_result.active_task_instances != 0 || idle_result.recently_active ||
        idle_result.last_activity != 0 || idle_result.activity_detail != L"waiting") {
        return false;
    }
    return true;
}

bool RunDetectorGraceContractTests() {
    Latch hook;
    hook.kind = LatchKind::Hook;
    hook.expires_at = 1800000;
    if (LatchSecondaryText(hook, 0) != L"Active" ||
        LatchSecondaryText(hook, 1799000) != L"Active") {
        return false;
    }
    hook.expires_at = 3600000;
    hook.instance_count = 3;
    if (LatchSecondaryText(hook, 1800000) != L"3 active") {
        return false;
    }
    DetectionResult result;
    result.provider = Provider::Codex;
    result.running_instances = 7;
    ApplyOpenAIActivityToDetectionResult(&result, OpenAIMergedActivity{3, L"3 Codex tasks are running"}, 1000);
    ApplyDetectionGrace(&result, 1000, 180);
    if (!result.recently_active || result.in_grace_period || result.grace_remaining_milliseconds != 0 ||
        DetectorLatchInstanceCount(result, DetectionMode::Tasks) != 3) {
        return false;
    }
    result.active_task_instances = 0;
    ApplyDetectionGrace(&result, 26000, 180);
    if (!result.recently_active || !result.in_grace_period || result.grace_remaining_milliseconds != 155000 ||
        DetectorLatchInstanceCount(result, DetectionMode::Tasks) != 1 ||
        DetectorLatchInstanceCount(result, DetectionMode::Open) != 7 ||
        DetectorLatchLabel(result, DetectionMode::Tasks) != L"Codex · release grace") {
        return false;
    }
    LatchRegistry registry;
    registry.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector,
                    DetectorLatchLabel(result, DetectionMode::Tasks), L"", 26000,
                    result.grace_remaining_milliseconds, DetectorLatchInstanceCount(result, DetectionMode::Tasks), true);
    const Latch* grace = registry.Find(L"detector:codex");
    if (grace == nullptr || !grace->in_grace_period || grace->expires_at != 181000 ||
        registry.ActiveInstanceCount() != 1 ||
        LatchSecondaryText(*grace, 26000).find(L"Releasing in ") != 0 ||
        std::wstring(ProviderTrackingStatus(Provider::Codex, DetectionMode::Tasks, registry.Snapshot())) != L"GRACE") {
        return false;
    }
    ApplyDetectionGrace(&result, 56000, 180);
    registry.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector,
                    DetectorLatchLabel(result, DetectionMode::Tasks), L"", 56000,
                    result.grace_remaining_milliseconds, 1, true);
    if (registry.Find(L"detector:codex")->expires_at != 181000 ||
        registry.Expire(180999) || !registry.Expire(181000) || registry.IsActive()) {
        return false;
    }
    ApplyDetectionGrace(&result, 181000, 180);
    if (result.recently_active || result.in_grace_period || result.grace_remaining_milliseconds != 0) {
        return false;
    }
    ApplyOpenAIActivityToDetectionResult(&result, OpenAIMergedActivity{2, L"2 Codex tasks are running"}, 182000);
    ApplyDetectionGrace(&result, 182000, 180);
    registry.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector,
                    DetectorLatchLabel(result, DetectionMode::Tasks), L"", 182000, 0, 2, result.in_grace_period);
    if (!result.recently_active || result.in_grace_period || registry.ActiveInstanceCount() != 2 ||
        LatchSecondaryText(*registry.Find(L"detector:codex"), 182000) != L"2 tasks running" ||
        std::wstring(ProviderTrackingStatus(Provider::Codex, DetectionMode::Tasks, registry.Snapshot())) != L"RUNNING" ||
        std::wstring(ProviderTrackingStatus(Provider::Codex, DetectionMode::Open, registry.Snapshot())) != L"OPEN") {
        return false;
    }
    result.active_task_instances = 0;
    ApplyDetectionGrace(&result, 183000, 180);
    registry.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector,
                    DetectorLatchLabel(result, DetectionMode::Tasks), L"", 183000,
                    result.grace_remaining_milliseconds, 1, true);
    ApplyOpenAIActivityToDetectionResult(&result, OpenAIMergedActivity{1, L"1 Codex task is running"}, 184000);
    ApplyDetectionGrace(&result, 184000, 180);
    registry.Upsert(L"detector:codex", Provider::Codex, LatchKind::Detector,
                    DetectorLatchLabel(result, DetectionMode::Tasks), L"", 184000, 0, 1, result.in_grace_period);
    if (registry.Find(L"detector:codex")->in_grace_period || registry.Expire(362001)) {
        return false;
    }
    result.active_task_instances = 0;
    result.running_instances = 0;
    ApplyDetectionGrace(&result, 184001, 180);
    if (result.recently_active || result.in_grace_period) {
        return false;
    }
    registry.Remove(L"detector:codex");
    return std::wstring(ProviderTrackingStatus(Provider::Codex, DetectionMode::Tasks, registry.Snapshot())).empty();
}

bool RunOpenAIBackgroundContractTests() {
    LatchRegistry registry;
    const auto fallback = LatchKind::OpenAIBackground;
    registry.ReconcileOpenAIBackground(false, 5000, 1000);
    if (registry.IsActive()) { return false; }
    registry.ReconcileOpenAIBackground(true, 5000, 1000);
    registry.ReconcileOpenAIBackground(true, 5000, 2000);
    auto rows = registry.ActivitySnapshot();
    if (rows.size() != 1 || rows.front().kind != fallback || rows.front().expires_at != 5000 ||
        rows.front().in_grace_period || registry.HasKind(LatchKind::External) ||
        LatchSecondaryText(rows.front(), 2000) != L"Working") { return false; }
    for (const auto provider : {Provider::ChatGPT, Provider::Codex}) {
        if (registry.HasAutomaticWork(provider) ||
            !std::wstring_view(ProviderTrackingStatus(provider, DetectionMode::Tasks, rows)).empty()) { return false; }
    }

    // One count at each handoff, even on the hook path between detector
    // samples. Existing provider grace also covers the unknown activity.
    registry.Upsert(L"codex:s", Provider::Codex, LatchKind::Hook, L"Codex", L"", 2100, 900);
    registry.ReconcileOpenAIBackground(true, 5000, 2100);
    if (registry.ActiveInstanceCount() != 1 || registry.HasKind(fallback)) { return false; }
    registry.Expire(3000);
    registry.ReconcileOpenAIBackground(true, 5000, 3000);
    if (registry.ActiveInstanceCount() != 1 || !registry.HasKind(fallback)) { return false; }
    registry.Upsert(L"detector:chatgpt", Provider::ChatGPT, LatchKind::Detector, L"ChatGPT", L"", 3100, 900, 1, true);
    registry.ReconcileOpenAIBackground(true, 5000, 3100);
    if (registry.ActiveInstanceCount() != 1 || registry.HasKind(fallback)) { return false; }
    registry.Expire(4000);
    registry.ReconcileOpenAIBackground(true, 5000, 4000);
    if (!registry.HasKind(fallback) || registry.Expire(4999) || !registry.Expire(5000)) { return false; }
    registry.ReconcileOpenAIBackground(true, 5000, 5000);
    if (registry.IsActive()) { return false; }

    // An external request is neither a trusted agent signal nor a reason
    // to suppress the fallback. Changing modes clears only our own latch.
    registry.Upsert(L"external:openai", Provider::Codex, LatchKind::External, L"Build", L"", 6000, 30000);
    registry.ReconcileOpenAIBackground(true, 10000, 6000);
    if (registry.ActiveInstanceCount() != 2) { return false; }
    registry.ReconcileOpenAIBackground(false, 10000, 7000);
    if (registry.ActiveInstanceCount() != 1 || registry.HasKind(fallback)) { return false; }
    registry.ReconcileOpenAIBackground(true, 12000, 8000);
    registry.ReconcileOpenAIBackground(true, 0, 8100);
    return registry.Size() == 1 && registry.Find(L"external:openai") != nullptr;
}

int RunSelfTests(const std::wstring& snapshot_directory) {
    const CommandLine quoted_label{{L"--acquire", L"--id", L"safe", L"--label", L"--quit"}};
    const CommandLine mixed{{L"--keep-awake", L"--indefinite", L"--quit"}};
    const CommandLine duplicate{{L"--release", L"--id", L"one", L"--id", L"two"}};
    if (CommandLine{{L"--quit", L"--hours", L"1"}}.Valid() ||
        CommandLine{{L"--stop-keep-awake", L"--indefinite"}}.Valid() ||
        CommandLine{{L"--keep-awake", L"--hours", L"1", L"--id", L"unwanted"}}.Valid() ||
        CommandLine{{L"--show", L"--test-render-dir", L"unused"}}.Valid() ||
        CommandLine{{L"--background", L"--event", L"idle"}}.Valid() ||
        CommandLine{{L"--startup-check", L"--capture-theme", L"dark"}}.Valid() ||
        CommandLine{{L"--export-status", L"unused.json", L"--restart-attempt", L"1"}}.Valid() ||
        CommandLine{{L"--release", L"--id", L"test", L"--ttl", L"10"}}.Valid() ||
        CommandLine{{L"--hook", L"codex", L"--source", L"codex"}}.Valid()) { return 83; }
    ULONGLONG lease_ms = 0;
    DWORD parsed_hours = 0;
    if (ParseDwordValue(L"+2", &parsed_hours) || ParseDwordValue(L" 2", &parsed_hours) ||
        !ParseSeconds(L"1", &lease_ms) || lease_ms != 1000 ||
        !ParseSeconds(L"86400", &lease_ms) || lease_ms != 86400000) { return 83; }
    for (const auto* invalid : {L"0", L"-1", L"86401", L"+3", L"3.5", L"invalid"}) {
        if (ParseSeconds(invalid, &lease_ms)) { return 83; }
    }
    if (!quoted_label.Valid() || quoted_label.Has(L"--quit") || quoted_label.ValueAfter(L"--label") != L"--quit" ||
        mixed.Valid() || duplicate.Valid() || CommandLine{{L"--unknown"}}.Valid()) { return 83; }
    if (!CommandLine{{L"--startup-relay"}}.Valid() ||
        !CommandLine{{L"--startup-relay", L"--startup-check"}}.Valid() ||
        !CommandLine{{L"--startup-relay", L"--background", L"--restart-attempt", L"2"}}.Valid() ||
        !CommandLine{{L"--startup-relay", L"--watchdog", L"123"}}.Valid() ||
        CommandLine{{L"--startup-relay", L"--hook", L"claude"}}.Valid() ||
        CommandLine{{L"--startup-relay", L"--quit"}}.Valid() ||
        CommandLine{{L"--startup-relay", L"--self-test"}}.Valid() ||
        CommandLine{{L"--startup-relay", L"--export-status", L"C:\\unused.json"}}.Valid()) { return 83; }
    std::wstring startup_arguments;
    if (!BuildStartupArguments(CommandLine{{L"--startup-relay", L"--background", L"--restart-attempt", L"2"}}, &startup_arguments) ||
        startup_arguments != L" --background --restart-attempt 2" ||
        BuildStartupArguments(CommandLine{{L"--startup-relay", L"--watchdog", L"--quit"}}, &startup_arguments)) { return 83; }
    if (!BuildStartupArguments(CommandLine{{L"--startup-relay", L"--startup-check"}}, &startup_arguments) ||
        startup_arguments != L"--startup-check" ||
        CommandLine{{L"--startup-relay", L"--startup-check", L"--background"}}.Valid()) { return 83; }
    if (!RunStartupContextSelfTests()) { return 84; }
    if (!RunPowerRequestSelfTests()) { return 81; }
    if (!RunManualHoursDialogTests()) { return 68; }
    if (!RunClaudeLifecycleSelfTests()) { return 67; }
    if (!RunSettingsSelfTests()) { return 66; }
    if (!RunSleepHistoryTests()) { return 85; }
    if (!RunIntegrationHealthTests()) { return 86; }
    if (!RunWakeSessionSelfTests()) {
        return 64;
    }
    if (!RunDashboardContractTests(snapshot_directory)) {
        return 65;
    }
    if (!RunStatusReportSelfTests(snapshot_directory)) { return 82; }
    const ULONGLONG now = GetTickCount64();
    LatchRegistry registry;
    if (!registry.Upsert(L"test", Provider::Codex, LatchKind::Hook, L"Codex task", L"test", now, 1000) ||
        !registry.IsActive() || registry.Size() != 1 || registry.ActiveInstanceCount() != 1 ||
        registry.Find(L"test") == nullptr) {
        return 41;
    }
    if (!registry.Upsert(L"test", Provider::Codex, LatchKind::Hook, L"Codex task", L"test", now, 1000, 3) ||
        registry.ActiveInstanceCount() != 3) {
        return 41;
    }
    if (registry.Expire(now + 999) || !registry.Expire(now + 1000) || registry.IsActive() ||
        registry.ActiveInstanceCount() != 0) {
        return 42;
    }

    const std::string_view codex_start =
        R"({"session_id":"session-1","cwd":"C:\\work\\demo","hook_event_name":"UserPromptSubmit"})";
    const HookTranslation start = TranslateHookEvent(Provider::Codex, codex_start);
    if (start.action != HookAction::Upsert || start.id != L"codex:session-1" || start.detail != L"demo") {
        return 43;
    }
    const std::string_view codex_stop = R"({"session_id":"session-1","hook_event_name":"Stop"})";
    const HookTranslation stop = TranslateHookEvent(Provider::Codex, codex_stop);
    if (stop.action != HookAction::Remove || stop.id != L"codex:session-1") {
        return 44;
    }
    const auto prompt = TranslateHookEvent(Provider::Codex,
        R"({"tool_input":{"session_id":"other","turn_id":"old","hook_event_name":"Stop"},"session_id":"s","turn_id":"new","hook_event_name":"UserPromptSubmit"})");
    const auto interrupt = TranslateHookEvent(Provider::Codex,
        R"({"session_id":"s","turn_id":"old","hook_event_name":"Interrupt"})");
    const auto end = TranslateHookEvent(Provider::Codex, R"({"session_id":"s","hook_event_name":"SessionEnd"})");
    const auto child = TranslateHookEvent(Provider::Codex,
        R"({"session_id":"s","turn_id":"new","hook_event_name":"SubagentStart","agent_id":"child"})");
    const auto child_tool = TranslateHookEvent(Provider::Codex,
        R"({"session_id":"s","turn_id":"new","hook_event_name":"PreToolUse","agent_id":"child"})");
    if (prompt.action != HookAction::Upsert || prompt.id != L"codex:s" || prompt.turn_id != L"new" ||
        interrupt.action != HookAction::Remove || interrupt.id != prompt.id || interrupt.turn_id != L"old" ||
        end.action != HookAction::Remove || end.id != prompt.id || !end.turn_id.empty() ||
        child.id != L"codex:s:child" || child.id != child_tool.id || !child.turn_id.empty() ||
        TranslateHookEvent(Provider::Codex, R"({"session_id":"s","hook_event_name":"SubagentStop"})").action != HookAction::None ||
        TranslateHookEvent(Provider::Codex, R"({"session_id":"s","nested":{"hook_event_name":"Stop"}})").action != HookAction::None) {
        return 85;
    }
    LatchRegistry turns;
    turns.Upsert(prompt.id, Provider::Codex, LatchKind::Hook, L"Codex", L"", now, 6000, 1, false, prompt.turn_id);
    turns.Upsert(child.id, Provider::Codex, LatchKind::Hook, L"Worker", L"", now, 6000);
    if (turns.RemoveHookTurn(interrupt.id, interrupt.turn_id) || turns.Size() != 2 ||
        !turns.RemoveHookTurn(prompt.id, prompt.turn_id) || turns.Size() != 1 || !turns.Find(child.id)) { return 85; }
    turns.Upsert(L"codex:s2:child", Provider::Codex, LatchKind::Hook, L"Neighbor", L"", now, 6000);
    turns.Upsert(L"external:s", Provider::Codex, LatchKind::External, L"Script", L"", now, 6000);
    if (!turns.EndCodexSession(end.id) || turns.Size() != 2 || turns.Find(child.id) ||
        !turns.Find(L"codex:s2:child") || !turns.Find(L"external:s") || turns.EndCodexSession(end.id)) { return 85; }
    const std::string_view unicode_json = R"({"value":"Agent \u2713"})";
    std::wstring unicode_value;
    if (!ExtractJsonString(unicode_json, "value", &unicode_value) || unicode_value != L"Agent ✓") {
        return 46;
    }

    const ProcessClassification cursor_app = ClassifyAgentProcess(
        L"Cursor.exe", L"C:\\Users\\test\\AppData\\Local\\Programs\\cursor\\Cursor.exe");
    const ProcessClassification antigravity_app = ClassifyAgentProcess(
        L"Antigravity.exe", L"C:\\Users\\test\\AppData\\Local\\Programs\\Antigravity\\Antigravity.exe");
    const ProcessClassification claude_desktop = ClassifyAgentProcess(
        L"Claude.exe", L"C:\\Program Files\\WindowsApps\\Claude_1.0.0.0_x64__test\\app\\Claude.exe");
    const ProcessClassification claude_cli = ClassifyAgentProcess(L"claude.exe", L"C:\\tools\\claude.exe");
    const ProcessClassification claude_unknown = ClassifyAgentProcess(L"claude.exe", L"");
    const ProcessClassification codex_desktop = ClassifyAgentProcess(
        L"codex.exe", L"C:\\Program Files\\WindowsApps\\OpenAI.Codex_1.0.0.0_x64__test\\app\\codex.exe");
    const ProcessClassification chatgpt_codex = ClassifyAgentProcess(
        L"ChatGPT.exe", L"C:\\Program Files\\WindowsApps\\OpenAI.Codex_1.0.0.0_x64__test\\app\\ChatGPT.exe");
    const ProcessClassification unrelated_chatgpt = ClassifyAgentProcess(
        L"ChatGPT.exe", L"C:\\Program Files\\WindowsApps\\OpenAI.ChatGPT_1.0.0.0_x64__test\\app\\ChatGPT.exe");
    if (cursor_app.provider != Provider::Cursor || cursor_app.activity_capable ||
        antigravity_app.provider != Provider::GeminiCli || antigravity_app.activity_capable ||
        claude_desktop.provider != Provider::ClaudeCode || claude_desktop.activity_capable ||
        claude_cli.provider != Provider::ClaudeCode || !claude_cli.activity_capable ||
        claude_unknown.provider != Provider::ClaudeCode || claude_unknown.activity_capable ||
        codex_desktop.provider != Provider::Codex || codex_desktop.activity_capable ||
        chatgpt_codex.provider != Provider::Codex || !chatgpt_codex.is_provider_root ||
        chatgpt_codex.activity_capable || unrelated_chatgpt.provider != Provider::External) {
        return 47;
    }

    const std::string_view antigravity_start =
        R"({"conversationId":"gravity-1","fullyIdle":false,"workspacePaths":["C:\\work\\demo"]})";
    const HookTranslation gravity_start =
        TranslateHookEvent(Provider::GeminiCli, antigravity_start, L"PreInvocation");
    const HookTranslation gravity_background =
        TranslateHookEvent(Provider::GeminiCli, antigravity_start, L"Stop");
    const std::string_view antigravity_stop = R"({"conversationId":"gravity-1","fullyIdle":true})";
    const HookTranslation gravity_stop =
        TranslateHookEvent(Provider::GeminiCli, antigravity_stop, L"Stop");
    if (gravity_start.action != HookAction::Upsert || gravity_start.id != L"gemini:gravity-1" ||
        gravity_background.action != HookAction::Upsert || gravity_stop.action != HookAction::Remove) {
        return 48;
    }

    const std::string_view cursor_complete =
        R"({"conversation_id":"cursor-1","generation_id":"generation-1","hook_event_name":"afterAgentResponse"})";
    const HookTranslation cursor_stop = TranslateHookEvent(Provider::Cursor, cursor_complete);
    if (cursor_stop.action != HookAction::Remove || cursor_stop.id != L"cursor:cursor-1") {
        return 49;
    }
    if (NextDetectionMode(DetectionMode::Tasks) != DetectionMode::Open ||
        NextDetectionMode(DetectionMode::Open) != DetectionMode::Off ||
        NextDetectionMode(DetectionMode::Off) != DetectionMode::Tasks) {
        return 50;
    }

    const std::string_view codex_desktop_active =
        R"({"type":"event_msg","payload":{"type":"task_complete"}}
{"type":"response_item","payload":{"type":"message","text":"escaped \"type\":\"task_started\""}}
{"type":"event_msg","payload":{"type":"task_started"}})";
    const std::string_view codex_desktop_complete =
        R"({"type":"event_msg","payload":{"type":"task_started"}}
{"type":"event_msg","payload":{"type":"task_complete"}})";
    if (LatestCodexSessionLifecycle(codex_desktop_active) != CodexSessionLifecycle::Active ||
        LatestCodexSessionLifecycle(codex_desktop_complete) != CodexSessionLifecycle::Inactive ||
        LatestCodexSessionLifecycle(R"({"type":"event_msg","payload":{"type":"user_message"}})") !=
            CodexSessionLifecycle::Unknown) {
        return 52;
    }
    if (!RunAgentDetectorSelfTests()) {
        return 53;
    }

    Settings managed_claude;
    managed_claude.claude_mode = DetectionMode::Tasks;
    managed_claude.claude_integration_expected = true;
    if (managed_claude.UseProcessActivityFallback(Provider::ClaudeCode) ||
        !managed_claude.UseProcessActivityFallback(Provider::Codex)) {
        return 54;
    }
    managed_claude.claude_integration_expected = false;
    if (!managed_claude.UseProcessActivityFallback(Provider::ClaudeCode)) {
        return 55;
    }
    managed_claude.claude_integration_expected = true;
    managed_claude.claude_mode = DetectionMode::Open;
    if (!managed_claude.UseProcessActivityFallback(Provider::ClaudeCode)) {
        return 56;
    }

    if (!RunOpenAIUiActivityContractTests() || !RunOpenAIBurstTests()) {
        return 57;
    }
    if (!RunDetectorGraceContractTests() || !RunOpenAIBackgroundContractTests()) {
        return 60;
    }

    PowerRequest request;
    if (!request.IsAvailable() || !request.Apply(true, false) || !request.IsSystemRequired() ||
        request.LastSystemError() != ERROR_SUCCESS || !request.Apply(false, false) ||
        request.IsSystemRequired() || request.LastSystemError() != ERROR_SUCCESS) {
        return 51;
    }
    if (EvaluateRestart(ERROR_SUCCESS, 1000, 0).restart ||
        !EvaluateRestart(ERROR_ACCESS_DENIED, 61000, 3).restart ||
        EvaluateRestart(ERROR_ACCESS_DENIED, 1000, 3).restart ||
        EvaluateRestart(ERROR_ACCESS_DENIED, 1000, 2).next_attempt != 3) {
        return 58;
    }
    const std::wstring diagnostic = FormatDiagnosticRecord(
        L"2026-08-22T00:00:00.000Z",
        L"power_request\ninvalid",
        L"active=1\tinstances=2\r\n");
    if (diagnostic !=
        L"2026-08-22T00:00:00.000Z\tpower_request invalid\tactive=1 instances=2\r\n") {
        return 59;
    }
    return 0;
}

int HandleUtilityCommand(const CommandLine& command_line) {
    if (command_line.Has(L"--watchdog")) {
        DWORD process_id = 0;
        if (!ParseDwordValue(command_line.ValueAfter(L"--watchdog"), &process_id) || process_id == 0) {
            return 70;
        }
        return RunWatchdog(process_id, ReadRestartAttempt(command_line));
    }
    if (command_line.Has(L"--show")) {
        if (!EnsureBackgroundInstance()) { return 4; }
        return SendIpcMessage(L"SHOW") ? 0 : 5;
    }
    if (command_line.Has(L"--quit")) {
        if (FindWindowW(kWindowClassName, nullptr) == nullptr) { return 0; }
        return SendIpcMessage(L"EXIT") ? 0 : 5;
    }
    if (command_line.Has(L"--export-status")) {
        const auto path = command_line.ValueAfter(L"--export-status");
        if (!IsStatusReportPath(path)) { return 2; }
        // Health inspection must never auto-start monitoring or acquire a latch.
        if (FindWindowW(kWindowClassName, nullptr) == nullptr) { return 4; }
        return SendIpcMessage(L"EXPORT_STATUS\t" + path, 5000) ? 0 : 5;
    }
    if (command_line.Has(L"--export-ui-screenshots")) {
        const std::wstring directory = command_line.ValueAfter(L"--export-ui-screenshots");
        if (directory.empty() || directory != SanitizeMessageField(directory, 2000)) { return 2; }
        const auto theme = command_line.ValueAfter(L"--capture-theme");
        if (command_line.Has(L"--capture-theme") && theme != L"system" && theme != L"light" && theme != L"dark") { return 2; }
        if (!EnsureBackgroundInstance()) { return 4; }
        return SendIpcMessage(L"CAPTURE_UI\t" + directory + (theme.empty() ? L"" : L"\t" + theme), 20000) ? 0 : 5;
    }
    if (command_line.Has(L"--release")) {
        const std::wstring id = command_line.ValueAfter(L"--id");
        if (id.empty() || id.size() > 191 || id.starts_with(L"--") || id != SanitizeMessageField(id, 191)) { return 2; }
        if (FindWindowW(kWindowClassName, nullptr) == nullptr) { return 0; } // Already released; do not start a daemon.
        return SendIpcMessage(BuildRemoveMessage(L"external:" + id)) ? 0 : 5;
    }
    if (command_line.Has(L"--keep-awake") || command_line.Has(L"--stop-keep-awake")) {
        const bool stop = command_line.Has(L"--stop-keep-awake");
        if (stop && command_line.Has(L"--keep-awake")) { return 2; }
        DWORD hours = 0;
        if (!stop) {
            const bool indefinite = command_line.Has(L"--indefinite");
            const std::wstring hour_text = command_line.ValueAfter(L"--hours");
            if ((indefinite && command_line.Has(L"--hours")) ||
                (!indefinite && (!ParseDwordValue(hour_text, &hours) || hours == 0 ||
                                 hours > ManualKeepAwake::kMaximumHours))) { return 2; }
        }
        if (!EnsureBackgroundInstance()) { return 4; }
        return SendIpcMessage(stop ? L"MANUAL_STOP" : L"MANUAL_START\t" + std::to_wstring(hours)) ? 0 : 5;
    }
    if (command_line.Has(L"--acquire")) {
        const std::wstring id = command_line.ValueAfter(L"--id");
        const Provider provider = ProviderFromString(command_line.ValueAfter(L"--source"));
        std::wstring label = command_line.ValueAfter(L"--label");
        if (label.empty()) {
            label = std::wstring(ProviderName(provider)) + L" lease";
        }
        ULONGLONG ttl = 30ULL * 60ULL * 1000ULL;
        const std::wstring ttl_text = command_line.ValueAfter(L"--ttl");
        if (command_line.Has(L"--ttl") && !ParseSeconds(ttl_text, &ttl)) {
            return 3;
        }
        if (id.empty() || id.size() > 191 || id.starts_with(L"--") || id != SanitizeMessageField(id, 191)) { return 2; }
        if (!EnsureBackgroundInstance()) { return 4; }
        const std::wstring message = BuildUpsertMessage(
            L"external:" + id,
            provider,
            LatchKind::External,
            label,
            command_line.ValueAfter(L"--detail"),
            ttl);
        return SendIpcMessage(message) ? 0 : 5;
    }
    return -1;
}

}  // namespace
}  // namespace agent_latch

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE previous_instance, PWSTR command_line_text, int show_command) {
    (void)previous_instance;
    (void)command_line_text;
    (void)show_command;

    using namespace agent_latch;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const CommandLine command_line = ReadCommandLine();
    if (!command_line.Valid()) { return 2; }

    // Probe and relay exit before settings, singleton ownership, hooks or UI.
    // A relay launches exactly one identity-checked child, never another relay.
    if (command_line.Has(L"--startup-relay")) {
        std::wstring arguments;
        if (!BuildStartupArguments(command_line, &arguments)) { return 2; }
        return RunCanonicalStartupRelay(arguments);
    }
    if (command_line.Has(L"--startup-check")) {
        // A probe must be the relay's actual child, not the relay itself.
        // This also makes the native smoke fail if dispatch is ever reordered.
        if (command_line.Has(L"--startup-relay")) { return 84; }
        return CurrentStartupIdentity() == StartupIdentity::Unpackaged ? 0 : 84;
    }

    if (command_line.Has(L"--self-test")) {
        return RunSelfTests(command_line.ValueAfter(L"--test-render-dir"));
    }
    if (command_line.Has(L"--hook")) {
        return HandleHookInvocation(
            ProviderFromString(command_line.ValueAfter(L"--hook")),
            command_line.ValueAfter(L"--event"));
    }
    if (command_line.Has(L"--watchdog")) {
        const int normalized = NormalizeStartupContext(command_line);
        if (normalized >= 0) { return normalized; }
    }
    const int utility_result = HandleUtilityCommand(command_line);
    if (utility_result >= 0) {
        return utility_result;
    }

    // The same saved HKCU preferences must be used whichever agent launches us.
    // Do not let a packaged parent's private registry view win the singleton.
    const int normalized = NormalizeStartupContext(command_line);
    if (normalized >= 0) { return normalized; }

    HANDLE mutex = CreateMutexW(nullptr, TRUE, kInstanceMutexName);
    if (mutex == nullptr) {
        return 11;
    }
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!command_line.Has(L"--background")) {
            SendIpcMessage(L"SHOW");
        }
        CloseHandle(mutex);
        return 0;
    }

    const unsigned int restart_attempt = ReadRestartAttempt(command_line);
    DiagnosticsLog startup_diagnostics;
    if (!LaunchWatchdogForCurrentProcess(restart_attempt)) {
        startup_diagnostics.Write(
            L"watchdog_launch_failed",
            L"pid=" + std::to_wstring(GetCurrentProcessId()) +
                L" error=" + std::to_wstring(GetLastError()));
    }

    AgentLatchApp app(instance);
    const int result = app.Run(!command_line.Has(L"--background"));
    ReleaseMutex(mutex);
    CloseHandle(mutex);
    return result;
}
