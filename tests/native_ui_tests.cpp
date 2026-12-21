#include "ui.h"
#include "dashboard_capture.h"
#include "latch_registry.h"
#include "win_util.h"
#include "wake_sessions.h"

#include <array>
#include <cstdio>
#include <uxtheme.h>
#include <cmath>
#include <thread>

namespace agent_latch {
namespace {

constexpr int kReasons = 92, kManualStart = 73, kManualStop = 74;
constexpr int kModeFirst = 300, kScreen = 400, kStartup = 401, kNotifications = 402;
constexpr int kReleaseDelay = 460, kReleaseLabel = 461, kReleaseHint = 462, kStatusReport = 422;

LRESULT CALLBACK FixtureProcedure(HWND window, UINT message, WPARAM wparam, LPARAM lparam) {
    auto* controls = reinterpret_cast<DashboardControls*>(GetWindowLongPtrW(window, GWLP_USERDATA));
    if (controls != nullptr && message == WM_NOTIFY) {
        LRESULT result = 0;
        if (controls->HandleNotify(reinterpret_cast<const NMHDR*>(lparam), &result)) { return result; }
    }
    return DefWindowProcW(window, message, wparam, lparam);
}

bool TextFits(HWND window) {
    wchar_t label[512]{}; GetWindowTextW(window, label, static_cast<int>(std::size(label)));
    RECT bounds{}; GetClientRect(window, &bounds);
    HDC dc = GetDC(window);
    HGDIOBJ previous = SelectObject(dc, reinterpret_cast<HFONT>(SendMessageW(window, WM_GETFONT, 0, 0)));
    SIZE extent{}; GetTextExtentPoint32W(dc, label, lstrlenW(label), &extent);
    SelectObject(dc, previous); ReleaseDC(window, dc);
    const bool fits = extent.cx <= bounds.right && extent.cy <= bounds.bottom;
    if (!fits) { std::fprintf(stderr, "Text fit failed: control=%d extent=%ldx%ld bounds=%ldx%ld\n",
        GetDlgCtrlID(window), extent.cx, extent.cy, bounds.right, bounds.bottom); }
    return fits;
}

std::wstring WindowText(HWND window) {
    wchar_t text[512]{}; GetWindowTextW(window, text, 512); return text;
}

std::wstring CellText(HWND list, int row, int column) {
    wchar_t text[256]{};
    ListView_GetItemText(list, row, column, text, static_cast<int>(std::size(text)));
    return text;
}

DashboardState Fixture(Appearance appearance) {
    DashboardState state;
    state.settings.appearance = appearance;
    state.active = state.manual_active = true;
    state.now = 1000; state.manual_deadline = 28801000;
    state.settings.SetProviderDelay(Provider::Codex, 60);
    state.settings.SetProviderDelay(Provider::ChatGPT, 30);
    state.settings.SetProviderDelay(Provider::ClaudeCode, 300);
    state.checked_at = state.history_at = L"08:24:30";
    state.signals[0].last_detection = L"Task 08:24:29";
    state.signals[1].last_hook = L"08:24:17";
    state.signals[1].hook_activity = true;
    state.signals[5].last_detection = L"Reply 08:24:28";
    state.signals[5].detected_work = true;
    state.health = std::make_shared<IntegrationChecks>(IntegrationChecks{{
        {Provider::Codex, L"Awaiting approval", L"Review AgentLatch in Settings > Hooks or use /hooks in the Codex CLI."},
        {Provider::ClaudeCode, L"Configured", L"15/15 hooks match. Run a task to verify delivery."},
        {Provider::Cursor, L"Configured", L"8/8 hooks match. Run a task to verify delivery."},
        {Provider::OpenCode, L"Built-in", L"No hooks needed. Run opencode.exe to check process activity."},
        {Provider::GeminiCli, L"Incomplete", L"2/3 hooks match this app. Check paths or repair from the tray."},
        {Provider::ChatGPT, L"Built-in", L"Responses are detected separately from Codex."}
    }});
    auto history = std::make_shared<SleepHistory>();
    history->summary = L"24h · Local time · 1 sleep event";
    history->rows = {
        {L"07:10:56", L"Protection on", L"Codex, Claude"},
        {L"07:10:53", L"Windows wake", L"Windows resumed from sleep"},
        {L"03:02:42", L"Windows sleep", L"System idle · Last request: off at 02:47:42"},
        {L"02:47:42", L"Protection off", L"AgentLatch has no idle sleep request"},
        {L"02:47:41", L"Override ended", L"Timer expired"},
        {L"18:47:41", L"Protection on", L"Manual · Yesterday"}
    };
    state.history = history;
    for (int index = 0; index < 24; ++index) {
        Latch latch;
        latch.id = L"fixture:" + std::to_wstring(index);
        latch.kind = LatchKind::Hook; latch.provider = Provider::ClaudeCode;
        latch.label = L"Agent task " + std::to_wstring(index);
        state.latches.push_back(latch);
    }
    return state;
}

double Luminance(COLORREF color) {
    const auto linear = [](int channel) { const double v = channel / 255.0; return v <= .04045 ? v / 12.92 : std::pow((v + .055) / 1.055, 2.4); };
    return .2126 * linear(GetRValue(color)) + .7152 * linear(GetGValue(color)) + .0722 * linear(GetBValue(color));
}
bool DarkSurface(HWND window) {
    RECT area{}; GetClientRect(window, &area);
    HDC dc = CreateCompatibleDC(nullptr);
    HBITMAP bitmap = CreateBitmap(area.right, area.bottom, 1, 32, nullptr);
    if (dc == nullptr || bitmap == nullptr) { if (bitmap) { DeleteObject(bitmap); } if (dc) { DeleteDC(dc); } return false; }
    HGDIOBJ old = SelectObject(dc, bitmap);
    HBRUSH seed = CreateSolidBrush(RGB(255, 0, 255)); FillRect(dc, &area, seed); DeleteObject(seed);
    SendMessageW(window, WM_PRINT, reinterpret_cast<WPARAM>(dc), PRF_CLIENT | PRF_ERASEBKGND | PRF_CHILDREN);
    bool valid = true;
    for (POINT point : {POINT{0, 0}, POINT{area.right - 1, 0}, POINT{0, area.bottom - 1}, POINT{area.right - 1, area.bottom - 1}}) {
        const COLORREF pixel = GetPixel(dc, point.x, point.y);
        valid = pixel != CLR_INVALID && GetRValue(pixel) < 140 && GetGValue(pixel) < 140 && GetBValue(pixel) < 140 && valid;
    }
    SelectObject(dc, old); DeleteObject(bitmap); DeleteDC(dc); return valid;
}

bool RepaintClippingContract() {
    const std::wstring name = L"AgentLatchRepaintTest-" + std::to_wstring(GetCurrentProcessId());
    HDESK desktop = CreateDesktopW(name.c_str(), nullptr, nullptr, 0,
        DESKTOP_CREATEWINDOW | DESKTOP_READOBJECTS | DESKTOP_WRITEOBJECTS, nullptr);
    if (desktop == nullptr) { std::fprintf(stderr, "Cannot create isolated repaint desktop: %lu\n", GetLastError()); return false; }
    bool passed = false;
    std::thread worker([&]() {
        if (!SetThreadDesktop(desktop)) { return; }
        HWND parent = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"Repaint fixture",
            WS_POPUP | WS_CLIPCHILDREN, 0, 0, 680, 620, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        if (parent == nullptr) { return; }
        {
            DashboardControls controls;
            passed = controls.Initialize(parent, 96);
            // This desktop is never switched to. Exercise real WM_PAINT/DC
            // clipping without showing anything on the user's input desktop.
            ShowWindow(parent, SW_SHOWNOACTIVATE);
            for (Appearance appearance : {Appearance::Dark, Appearance::Light}) {
                DashboardState state; state.settings.appearance = appearance;
                controls.Update(state);
                for (int repeat = 0; repeat < 3; ++repeat) {
                    SendMessageW(GetDlgItem(parent, 75), CB_SETCURSEL, repeat == 1 ? 7 : 0, 0);
                    unsigned int hours = 0;
                    controls.ReadManualCommand(MAKEWPARAM(75, CBN_SELCHANGE), &hours);
                    controls.SelectPage(DashboardPage::Settings);
                    controls.SelectPage(DashboardPage::Overview);
                    RedrawWindow(parent, nullptr, nullptr, RDW_INVALIDATE | RDW_ALLCHILDREN | RDW_UPDATENOW);
                    HWND group = GetDlgItem(parent, 69);
                    HDC dc = GetDC(group);
                    if (dc == nullptr || !PtVisible(dc, 2, 20)) { passed = false; }
                    for (int id : {71, 72, 73, 74, 75, 76, 77}) {
                        HWND child = GetDlgItem(parent, id);
                        if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) { continue; }
                        RECT rect{}; GetWindowRect(child, &rect);
                        MapWindowPoints(nullptr, group, reinterpret_cast<POINT*>(&rect), 2);
                        const bool protected_from_group = dc != nullptr &&
                            !PtVisible(dc, (rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2);
                        if (!protected_from_group || !IsWindowVisible(child)) {
                            std::fprintf(stderr, "Manual control %d can be overpainted by its group (theme=%d)\n", id, static_cast<int>(appearance));
                            passed = false;
                        }
                    }
                    if (dc != nullptr) { ReleaseDC(group, dc); }
                    // Repainting just the container must not erase siblings.
                    RedrawWindow(group, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
                }
            }
            DestroyWindow(parent);
        }
    });
    worker.join();
    CloseDesktop(desktop);
    return passed;
}

}  // namespace

bool RunDashboardContractTests(const std::wstring& output_directory) {
    if (!RepaintClippingContract()) { return false; }
    WNDCLASSW fixture{}; fixture.lpfnWndProc = FixtureProcedure;
    fixture.hInstance = GetModuleHandleW(nullptr); fixture.lpszClassName = L"AgentLatch.NativeFixture.v1";
    if (!RegisterClassW(&fixture) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) { return false; }
#define CHECK(condition) do { if (!(condition)) { std::fprintf(stderr, "Native UI check failed at line %d, dpi=%u\n", __LINE__, dpi); return false; } } while (false)
    for (Appearance appearance : {Appearance::Light, Appearance::Dark}) {
    for (UINT dpi : {96u, 120u, 144u, 168u, 192u}) {
        const auto scale = [dpi](int value) { return MulDiv(value, static_cast<int>(dpi), 96); };
        DashboardRenderer renderer; renderer.Initialize(dpi);
        SIZE preferred = renderer.PreferredClientSize();
        HWND native_frame = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"AgentLatch native frame",
            kDashboardWindowStyle, 0, 0, preferred.cx, preferred.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(native_frame != nullptr);
        const DWORD style = static_cast<DWORD>(GetWindowLongPtrW(native_frame, GWL_STYLE));
        CHECK((style & (WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME)) ==
            (WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME));
        DestroyWindow(native_frame);
        // Client-only hosts make the test dimensions independent of the actual
        // monitor's non-client DPI. No window is shown or moved between screens.
        HWND parent = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, fixture.lpszClassName, L"AgentLatch native test",
            WS_POPUP, 0, 0, preferred.cx, preferred.cy, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
        CHECK(parent != nullptr);
        {
            DashboardControls controls;
            CHECK(controls.Initialize(parent, dpi));
            SetWindowLongPtrW(parent, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&controls));
            CHECK(GetDlgItem(parent, 13) == nullptr && GetDlgItem(parent, 10) == nullptr && GetDlgItem(parent, 11) == nullptr);
            CHECK(TabCtrl_GetItemCount(controls.TabWindow()) == 5);
            CHECK((GetWindowLongPtrW(controls.TabWindow(), GWL_STYLE) & TCS_OWNERDRAWFIXED) == 0);
            for (int id : {kManualStart, kManualStop, 420, 421, kStatusReport}) {
                CHECK((GetWindowLongPtrW(GetDlgItem(parent, id), GWL_STYLE) & BS_TYPEMASK) == BS_PUSHBUTTON);
            }
            for (int index = 0; index < 6; ++index) {
                HWND combo = GetDlgItem(parent, kModeFirst + index);
                HWND delay = GetDlgItem(parent, 330 + index);
                CHECK(delay && SendMessageW(delay, CB_GETCOUNT, 0, 0) == 7);
                constexpr DWORD options[] = {0, 30, 60, 180, 300, 600, 1800};
                for (int choice = 0; choice < 7; ++choice) {
                    SendMessageW(delay, CB_SETCURSEL, choice, 0);
                    Provider changed_provider{}; DWORD changed_seconds = 999;
                    CHECK(controls.ReadProviderDelayChange(MAKEWPARAM(330 + index, CBN_SELCHANGE),
                        &changed_provider, &changed_seconds));
                    CHECK(static_cast<int>(changed_provider) == index + 1 && changed_seconds == options[choice]);
                }
                CHECK((GetWindowLongPtrW(combo, GWL_STYLE) & (CBS_OWNERDRAWFIXED | CBS_OWNERDRAWVARIABLE)) == 0);
                CHECK(SendMessageW(combo, CB_GETCOUNT, 0, 0) == 3);
                for (int selection = 0; selection < 3; ++selection) {
                    SendMessageW(combo, CB_SETCURSEL, static_cast<WPARAM>(selection), 0);
                    Provider provider{}; DetectionMode mode{};
                    CHECK(controls.ReadProviderChange(MAKEWPARAM(kModeFirst + index, CBN_SELCHANGE), &provider, &mode));
                    CHECK(mode == (selection == 0 ? DetectionMode::Tasks : selection == 1 ? DetectionMode::Open : DetectionMode::Off));
                }
            }
            CHECK(controls.ActionForCommand(MAKEWPARAM(kStatusReport, BN_CLICKED)) == UiAction::SaveStatusReport);
            CHECK(controls.ActionWindow(UiAction::SaveStatusReport) == GetDlgItem(parent, kStatusReport));
            {
                HWND release = GetDlgItem(parent, kReleaseDelay);
                CHECK(release != nullptr && SendMessageW(release, CB_GETCOUNT, 0, 0) == 6);
                constexpr DWORD values[] = {30, 60, 180, 300, 600, 1800};
                DWORD seconds = 999;
                for (int selected = 0; selected < 6; ++selected) {
                    SendMessageW(release, CB_SETCURSEL, selected, 0);
                    CHECK(controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, CBN_SELCHANGE), &seconds));
                    CHECK(seconds == values[selected]);
                }
                CHECK(!controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, BN_CLICKED), &seconds));
                CHECK(!controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, CBN_SELCHANGE), nullptr));
                SendMessageW(release, CB_SETCURSEL, static_cast<WPARAM>(-1), 0);
                CHECK(!controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, CBN_SELCHANGE), &seconds));
                SendMessageW(release, CB_SETCURSEL, 0, 0);
                for (LPARAM invalid : {29, 1801}) {
                    SendMessageW(release, CB_SETITEMDATA, 0, invalid);
                    CHECK(!controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, CBN_SELCHANGE), &seconds));
                }
                SendMessageW(release, CB_SETITEMDATA, 0, 30);
                DashboardState policy_state; policy_state.settings.appearance = appearance;
                for (DWORD custom : {90u, 77u, 1799u}) {
                    policy_state.settings.activity_grace_seconds = custom;
                    controls.Update(policy_state); controls.Update(policy_state);
                    CHECK(SendMessageW(release, CB_GETCOUNT, 0, 0) == 7);
                    CHECK(SendMessageW(release, CB_GETCURSEL, 0, 0) == 6);
                    CHECK(controls.ReadReleaseDelayChange(MAKEWPARAM(kReleaseDelay, CBN_SELCHANGE), &seconds) && seconds == custom);
                }
                policy_state.settings.activity_grace_seconds = 180;
                controls.Update(policy_state);
                CHECK(SendMessageW(release, CB_GETCOUNT, 0, 0) == 6 && SendMessageW(release, CB_GETCURSEL, 0, 0) == 2);
                policy_state.settings.claude_integration_expected = true;
                policy_state.settings.claude_hook_seen = false;
                controls.Update(policy_state);
                CHECK(WindowText(GetDlgItem(parent, 321)).find(L"Awaiting first hook") == 0);
                policy_state.settings.claude_hook_seen = true;
                controls.Update(policy_state);
                CHECK(WindowText(GetDlgItem(parent, 321)) == L"Watching for active tasks");
                policy_state.settings.claude_hook_seen = false;
                Latch work; work.id = L"health:work"; work.provider = Provider::ClaudeCode; work.kind = LatchKind::Hook;
                work.label = L"Claude Code task"; policy_state.latches.push_back(work);
                controls.Update(policy_state);
                CHECK(WindowText(GetDlgItem(parent, 321)) == L"Activity detected");
                policy_state.latches.clear(); policy_state.settings.claude_mode = DetectionMode::Open;
                controls.Update(policy_state);
                CHECK(WindowText(GetDlgItem(parent, 321)) == L"Waiting for app to open");
            }
            HWND reasons = GetDlgItem(parent, kReasons);
            CHECK((GetWindowLongPtrW(reasons, GWL_STYLE) & (LVS_OWNERDRAWFIXED | LVS_NOCOLUMNHEADER)) == 0);
            CHECK(Header_GetItemCount(ListView_GetHeader(reasons)) == 3);
            HWND duration = GetDlgItem(parent, 75), custom_hours = GetDlgItem(parent, 76);
            CHECK(duration != nullptr && custom_hours != nullptr && GetDlgItem(parent, 93) == nullptr);
            CHECK(GetDlgItem(parent, 94) == nullptr);
            CHECK(SendMessageW(duration, CB_GETCOUNT, 0, 0) == 8);
            CHECK((GetWindowLongPtrW(reasons, GWL_STYLE) & (WS_TABSTOP | LVS_SHOWSELALWAYS | WS_BORDER)) == 0);
            // Exercise the single-step UI with the actual in-memory session
            // engine. No production IPC, preferences, input or timers are used.
            {
            ManualKeepAwake manual;
            DashboardState manual_state; manual_state.settings.appearance = appearance; manual_state.now = 100000;
            const auto sync_manual = [&]() {
                manual_state.active = manual_state.manual_active = manual.Active();
                manual_state.manual_deadline = manual.Deadline(); controls.Update(manual_state);
            };
            unsigned int chosen = 999;
            const auto choose = [&](int index) {
                SendMessageW(duration, CB_SETCURSEL, index, 0);
                controls.ReadManualCommand(MAKEWPARAM(75, CBN_SELCHANGE), &chosen);
            };
            const auto type_hours = [&](const wchar_t* value) {
                SetWindowTextW(custom_hours, value);
                controls.ReadManualCommand(MAKEWPARAM(76, EN_CHANGE), &chosen);
            };
            const auto start_or_update = [&]() {
                if (!controls.ReadManualCommand(MAKEWPARAM(kManualStart, BN_CLICKED), &chosen)) { return false; }
                if (!manual.Start(chosen, manual_state.now, 1000000 + manual_state.now)) { return false; }
                sync_manual(); return true;
            };
            sync_manual(); choose(0);
            CHECK(IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            CHECK(start_or_update() && manual.Active() && manual.Deadline() == 0);
            CHECK(WindowText(GetDlgItem(parent, 71)) == L"On · Until Windows restarts");
            CHECK(WindowText(GetDlgItem(parent, 72)).find(L"Started.") == 0);
            CHECK(WindowText(GetDlgItem(parent, kManualStart)) == L"Update duration");
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)) && IsWindowEnabled(GetDlgItem(parent, kManualStop)));
            CHECK(!start_or_update()); // No second step or duplicate unlimited command.
            manual_state.now += 60000; sync_manual();
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            choose(1); CHECK(IsWindowEnabled(GetDlgItem(parent, kManualStart)) && manual.Deadline() == 0);
            choose(0); CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            choose(7); type_hours(L"0");
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)) && !start_or_update());
            CHECK(WindowText(GetDlgItem(parent, 72)).find(L"1 to 168") != std::wstring::npos);
            type_hours(L"12"); CHECK(IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            CHECK(start_or_update() && chosen == 12);
            const ULONGLONG original_deadline = manual.Deadline();
            CHECK(WindowText(GetDlgItem(parent, 71)).find(L"On · ") == 0);
            CHECK(WindowText(GetDlgItem(parent, 72)).find(L"Duration updated.") == 0);
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            manual_state.now += 60000; sync_manual();
            CHECK(!start_or_update() && manual.Deadline() == original_deadline);
            choose(7); type_hours(L"012");
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart))); // Same duration, different presentation.
            choose(2); manual_state.now += 60000; sync_manual();
            CHECK(SendMessageW(duration, CB_GETCURSEL, 0, 0) == 2);
            CHECK(IsWindowEnabled(GetDlgItem(parent, kManualStart)) && manual.Deadline() == original_deadline);
            CHECK(manual.Start(4, manual_state.now, 2000000)); sync_manual(); // External/tray update.
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            CHECK(WindowText(GetDlgItem(parent, 72)).find(L"Duration updated.") != 0);
            manual.Stop(); sync_manual();
            CHECK(WindowText(GetDlgItem(parent, 71)) == L"Off");
            CHECK(WindowText(GetDlgItem(parent, kManualStart)) == L"Start");
            CHECK(IsWindowEnabled(GetDlgItem(parent, kManualStart)) && !IsWindowEnabled(GetDlgItem(parent, kManualStop)));
            choose(1); CHECK(start_or_update());
            manual_state.now = manual.Deadline(); CHECK(manual.Expire(manual_state.now)); sync_manual();
            CHECK(WindowText(GetDlgItem(parent, 71)) == L"Off" && IsWindowEnabled(GetDlgItem(parent, kManualStart)));
            }
            constexpr unsigned int expected_hours[] = {0, 1, 2, 4, 8, 12, 24};
            for (int preset = 0; preset < 7; ++preset) {
                SendMessageW(duration, CB_SETCURSEL, preset, 0);
                unsigned int hours = 999;
                controls.ReadManualCommand(MAKEWPARAM(75, CBN_SELCHANGE), &hours);
                CHECK(!IsWindowEnabled(custom_hours));
                CHECK(controls.ReadManualCommand(MAKEWPARAM(kManualStart, BN_CLICKED), &hours));
                CHECK(hours == expected_hours[preset]);
            }
            SendMessageW(duration, CB_SETCURSEL, 7, 0);
            unsigned int hours = 999;
            controls.ReadManualCommand(MAKEWPARAM(75, CBN_SELCHANGE), &hours);
            CHECK(IsWindowEnabled(custom_hours));
            for (const auto* invalid : {L"", L"0", L"169", L"-1", L"2x"}) {
                SetWindowTextW(custom_hours, invalid);
                CHECK(!controls.ReadManualCommand(MAKEWPARAM(kManualStart, BN_CLICKED), &hours));
                CHECK(hours == 999);
            }
            for (const auto* valid : {L"1", L"8", L"168"}) {
                SetWindowTextW(custom_hours, valid);
                CHECK(controls.ReadManualCommand(MAKEWPARAM(kManualStart, BN_CLICKED), &hours));
            }
            SetWindowTextW(custom_hours, L"8");
            SendMessageW(duration, CB_SETCURSEL, 0, 0);
            controls.ReadManualCommand(MAKEWPARAM(75, CBN_SELCHANGE), &hours);
            auto state = Fixture(appearance);
            controls.Update(state);
            CHECK(controls.ActionForCommand(MAKEWPARAM(502, BN_CLICKED)) == UiAction::CheckHealth);
            CHECK(controls.ActionForCommand(MAKEWPARAM(602, BN_CLICKED)) == UiAction::RefreshHistory);
            CHECK(SendMessageW(GetDlgItem(parent, 330), CB_GETCURSEL, 0, 0) == 2);
            CHECK(SendMessageW(GetDlgItem(parent, 335), CB_GETCURSEL, 0, 0) == 1);
            CHECK(SendMessageW(GetDlgItem(parent, 331), CB_GETCURSEL, 0, 0) == 4);
            HWND history_list = GetDlgItem(parent, 603);
            CHECK(ListView_GetItemCount(history_list) == 6);
            CHECK(CellText(history_list, 2, 1) == L"Windows sleep");
            CHECK(WindowText(GetDlgItem(parent, 531)) == L"Hook 08:24:17");
            CHECK(WindowText(GetDlgItem(parent, 520)) == L"Awaiting approval");
            CHECK(WindowText(GetDlgItem(parent, 521)) == L"Verified working");
            CHECK(WindowText(GetDlgItem(parent, 522)) == L"Configured");
            CHECK(WindowText(GetDlgItem(parent, 525)) == L"Verified working");
            {
                auto health_test = state;
                health_test.signals[0].hook_activity = true;
                health_test.signals[5] = {};
                health_test.signals[5].last_detection = L"Open 08:24:29";
                controls.Update(health_test);
                CHECK(WindowText(GetDlgItem(parent, 520)) == L"Awaiting approval");
                CHECK(WindowText(GetDlgItem(parent, 525)) == L"Built-in");
                auto statuses = std::make_shared<IntegrationChecks>(*state.health);
                (*statuses)[0].status = L"Trusted";
                health_test.health = statuses;
                controls.Update(health_test);
                CHECK(WindowText(GetDlgItem(parent, 520)) == L"Verified working");
                health_test.signals[0].hook_activity = false;
                controls.Update(health_test);
                CHECK(WindowText(GetDlgItem(parent, 520)) == L"Trusted");
            }
            CHECK(WindowText(GetDlgItem(parent, 524)) == L"Incomplete");
            state.reading_history = state.checking_health = true;
            controls.Update(state);
            CHECK(!IsWindowEnabled(GetDlgItem(parent, 502)) && !IsWindowEnabled(GetDlgItem(parent, 602)));
            state.reading_history = state.checking_health = false;
            controls.Update(state);
            CHECK(IsWindowEnabled(GetDlgItem(parent, 502)) && IsWindowEnabled(GetDlgItem(parent, 602)));
            CHECK(SendMessageW(duration, CB_GETCURSEL, 0, 0) == 4); // Actual eight-hour session.
            CHECK(!IsWindowEnabled(GetDlgItem(parent, kManualStart))); // No redundant second step.
            SendMessageW(duration, CB_SETCURSEL, 2, 0); // User's draft choice survives periodic refresh.
            CHECK(controls.IsDark() == (appearance == Appearance::Dark && !WindowsHighContrast()));
            const auto palette = ResolveDashboardPalette(appearance, WindowsHighContrast());
            const auto contrast = [&](COLORREF color) { return (std::max(Luminance(color), Luminance(palette.background)) + .05) /
                (std::min(Luminance(color), Luminance(palette.background)) + .05); };
            CHECK(contrast(palette.text) >= 4.5 && contrast(palette.muted) >= 4.5);
            if (appearance == Appearance::Dark && !WindowsHighContrast()) {
                for (int id : {1000, 12, kManualStart, kManualStop, kScreen, kStartup, kNotifications, 450, kReleaseDelay, kStatusReport}) {
                    CHECK(DarkSurface(GetDlgItem(parent, id)));
                }
                EnableWindow(GetDlgItem(parent, kManualStop), FALSE);
                CHECK(DarkSurface(GetDlgItem(parent, kManualStop)));
                EnableWindow(GetDlgItem(parent, kManualStop), TRUE);
                SendMessageW(GetDlgItem(parent, kManualStart), BM_SETSTATE, TRUE, 0);
                CHECK(DarkSurface(GetDlgItem(parent, kManualStart)));
                SendMessageW(GetDlgItem(parent, kManualStart), BM_SETSTATE, FALSE, 0);
                CHECK(DarkSurface(ListView_GetHeader(reasons)));
            }
            for (int selected = 0; selected < 3; ++selected) {
                SendMessageW(GetDlgItem(parent, 450), CB_SETCURSEL, static_cast<WPARAM>(selected), 0);
                Appearance read{}; CHECK(controls.ReadAppearanceChange(MAKEWPARAM(450, CBN_SELCHANGE), &read));
                CHECK(read == static_cast<Appearance>(selected));
            }
            CHECK(!ResolveDashboardPalette(Appearance::Dark, true).dark);
            CHECK(WindowsHighContrast() || ResolveDashboardPalette(Appearance::System, false).dark == WindowsAppsUseDarkMode());
            CHECK(SendMessageW(GetDlgItem(parent, kModeFirst), CB_GETCURSEL, 0, 0) == 0);
            const auto original_latches = state.latches.size();
            for (Appearance changed : {Appearance::Dark, Appearance::Light, appearance}) {
                state.settings.appearance = changed; controls.Update(state);
                CHECK(controls.IsDark() == (changed == Appearance::Dark && !WindowsHighContrast()));
                CHECK(ListView_GetItemCount(reasons) == static_cast<int>(original_latches) && state.manual_active);
                CHECK(SendMessageW(GetDlgItem(parent, kModeFirst), CB_GETCURSEL, 0, 0) == 0);
            }
            wchar_t selected_mode[64]{};
            GetWindowTextW(GetDlgItem(parent, kModeFirst), selected_mode, static_cast<int>(std::size(selected_mode)));
            CHECK(std::wstring(selected_mode) == L"Tasks only");
            CHECK(ListView_GetItemCount(reasons) == 24);
            for (SIZE size : {renderer.MinimumClientSize(), renderer.PreferredClientSize(), SIZE{scale(960), scale(700)}}) {
                CHECK(SetWindowPos(parent, nullptr, 0, 0, size.cx, size.cy,
                    SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
                controls.Layout();
                for (DashboardPage page : {DashboardPage::Overview, DashboardPage::Agents, DashboardPage::Health,
                                           DashboardPage::History, DashboardPage::Settings}) {
                    controls.SelectPage(page); CHECK(controls.ValidateLayout());
                    if (page == DashboardPage::Agents) {
                        for (int index = 0; index < 6; ++index) {
                            CHECK(TextFits(GetDlgItem(parent, 310 + index)) && TextFits(GetDlgItem(parent, 320 + index)));
                        }
                        CHECK(TextFits(GetDlgItem(parent, 100)) && TextFits(GetDlgItem(parent, 101)));
                        CHECK(TextFits(GetDlgItem(parent, kReleaseLabel)) && TextFits(GetDlgItem(parent, kReleaseHint)));
                        auto pending_hook = state;
                        pending_hook.latches.clear();
                        pending_hook.settings.claude_integration_expected = true;
                        pending_hook.settings.claude_hook_seen = false;
                        controls.Update(pending_hook);
                        CHECK(WindowText(GetDlgItem(parent, 321)).find(L"Awaiting first hook") == 0);
                        CHECK(TextFits(GetDlgItem(parent, 321)));
                        controls.Update(state);
                        RECT first{}, selector{};
                        GetWindowRect(GetDlgItem(parent, 310), &first);
                        GetWindowRect(GetDlgItem(parent, kReleaseDelay), &selector);
                        CHECK(selector.bottom <= first.top);
                    } else if (page == DashboardPage::Health) {
                        for (int base : {510, 520, 530, 540}) {
                            for (int i = 0; i < 6; ++i) { CHECK(TextFits(GetDlgItem(parent, base + i))); }
                        }
                        CHECK(TextFits(GetDlgItem(parent, 501)) && TextFits(GetDlgItem(parent, 502)));
                    } else if (page == DashboardPage::History) {
                        CHECK(TextFits(GetDlgItem(parent, 600)) && TextFits(GetDlgItem(parent, 601)));
                        CHECK((GetWindowLongPtrW(history_list, GWL_STYLE) & WS_HSCROLL) == 0);
                        ListView_SetItemState(history_list, 2, LVIS_SELECTED, LVIS_SELECTED);
                        CHECK(WindowText(GetDlgItem(parent, 604)).find(L"System idle") != std::wstring::npos);
                    } else if (page == DashboardPage::Settings) {
                        for (int id : {420, 421, kStatusReport}) { CHECK(TextFits(GetDlgItem(parent, id))); }
                    }
                }
                controls.SelectPage(DashboardPage::Overview);
                CHECK((GetWindowLongPtrW(reasons, GWL_STYLE) & WS_HSCROLL) == 0);
                CHECK(TextFits(GetDlgItem(parent, 40)) && TextFits(GetDlgItem(parent, 71)) &&
                    TextFits(GetDlgItem(parent, kManualStart)) && TextFits(GetDlgItem(parent, 72)));
                ListView_SetItemState(reasons, 12, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
                ListView_EnsureVisible(reasons, 12, FALSE);
                const int top = ListView_GetTopIndex(reasons);
                controls.Update(state);
                CHECK(ListView_GetNextItem(reasons, -1, LVNI_SELECTED) == -1 && ListView_GetTopIndex(reasons) == top);
                CHECK(ListView_GetNextItem(reasons, -1, LVNI_FOCUSED) == -1);
                // Synthetic input targets only this hidden fixture, not the desktop.
                SendMessageW(reasons, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(scale(20), scale(35)));
                SendMessageW(reasons, WM_LBUTTONUP, 0, MAKELPARAM(scale(20), scale(35)));
                CHECK(ListView_GetNextItem(reasons, -1, LVNI_SELECTED) == -1);
                CHECK(ListView_GetNextItem(reasons, -1, LVNI_FOCUSED) == -1);
                CHECK(SendMessageW(duration, CB_GETCURSEL, 0, 0) == 2);
                // Hidden fixture hit-tests ensure siblings do not intercept controls.
                for (int id : {kManualStart, kManualStop, 75, 76, 92}) {
                    HWND child = GetDlgItem(parent, id); RECT rect{}; GetWindowRect(child, &rect);
                    if (!(GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE)) { continue; }
                    MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&rect), 2);
                    POINT center{(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
                    CHECK(ChildWindowFromPointEx(parent, center, CWP_SKIPINVISIBLE) == child);
                }
            }
            for (int id : {kScreen, kStartup, kNotifications}) {
                HWND checkbox = GetDlgItem(parent, id);
                CHECK((GetWindowLongPtrW(checkbox, GWL_STYLE) & BS_TYPEMASK) == BS_AUTOCHECKBOX);
                for (WPARAM checked : {static_cast<WPARAM>(BST_UNCHECKED), static_cast<WPARAM>(BST_CHECKED)}) {
                    SendMessageW(checkbox, BM_SETCHECK, checked, 0);
                    CHECK(SendMessageW(checkbox, BM_GETCHECK, 0, 0) == static_cast<LRESULT>(checked));
                }
            }
            const SIZE minimum = renderer.MinimumClientSize();
            CHECK(SetWindowPos(parent, nullptr, 0, 0, minimum.cx, minimum.cy,
                SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE));
            controls.Layout();
            {
                const auto title = GetDlgItem(parent, 40), detail = GetDlgItem(parent, 41);
                DashboardState summary; summary.settings.appearance = appearance;
                const auto refresh = [&]() {
                    controls.Update(summary);
                    return TextFits(title) && TextFits(detail) && TextFits(GetDlgItem(parent, 96)) &&
                        TextFits(GetDlgItem(parent, 72)) && TextFits(GetDlgItem(parent, 322));
                };
                for (auto provider : {Provider::Codex, Provider::ClaudeCode, Provider::Cursor, Provider::OpenCode, Provider::GeminiCli, Provider::ChatGPT}) {
                    summary.settings.SetProviderMode(provider, DetectionMode::Off);
                }
                CHECK(refresh() && WindowText(title) == L"Agent tracking is off");
                CHECK((GetWindowLongPtrW(reasons, GWL_STYLE) & WS_VISIBLE) == 0);
                CHECK((GetWindowLongPtrW(GetDlgItem(parent, 91), GWL_STYLE) & WS_VISIBLE) == 0);
                CHECK(WindowText(GetDlgItem(parent, 96)).find(L"Agents") != std::wstring::npos);
                summary.settings.SetProviderMode(Provider::Codex, DetectionMode::Tasks);
                CHECK(refresh() && WindowText(title) == L"Ready when your agents are");
                summary.manual_active = summary.active = true;
                summary.keep_display_on = true; summary.display_request_accepted = false;
                summary.display_request_error = ERROR_ACCESS_DENIED;
                CHECK(refresh() && WindowText(title) == L"Display needs attention");
                CHECK(WindowText(detail).find(L"error 5") != std::wstring::npos);
                summary.keep_display_on = false;
                CHECK(refresh() && WindowText(detail).find(L"release") != std::wstring::npos);
                summary.system_request_accepted = false; summary.system_request_error = ERROR_ACCESS_DENIED;
                CHECK(refresh() && WindowText(title) == L"Sleep protection needs attention");
                CHECK(WindowText(GetDlgItem(parent, 72)).find(L"not confirmed") != std::wstring::npos);
                CHECK(WindowText(GetDlgItem(parent, 96)).find(L"keeping your PC awake") == std::wstring::npos);
                summary.system_request_accepted = summary.display_request_accepted = true;
                summary.manual_active = false;
                summary.now = 1000;
                Latch first; first.id = L"grace:short"; first.provider = Provider::Codex;
                first.kind = LatchKind::Detector; first.in_grace_period = true; first.expires_at = summary.now + 119000;
                Latch last = first; last.id = L"grace:long"; last.provider = Provider::Cursor;
                last.kind = LatchKind::RestartGrace; last.expires_at = summary.now + 599000;
                summary.settings.cursor_mode = DetectionMode::Open;
                summary.latches = {last, first};
                CHECK(refresh() && WindowText(title) == L"Releasing in 9m 59s");
                summary.openai_background_pending = true;
                CHECK(refresh() && WindowText(title) == L"Sleep protection is on");
                summary.openai_background_pending = false;
                CHECK(refresh() && WindowText(title) == L"Releasing in 9m 59s");
                CHECK((GetWindowLongPtrW(reasons, GWL_STYLE) & WS_VISIBLE) != 0);
                CHECK((GetWindowLongPtrW(GetDlgItem(parent, 95), GWL_STYLE) & WS_VISIBLE) == 0);
                CHECK(CellText(reasons, 1, 2) == L"Releasing in 1m 59s");
                CHECK(WindowText(GetDlgItem(parent, 322)).find(L"9m 59s") != std::wstring::npos);
                CHECK(ListView_GetStringWidth(reasons, L"Releasing in 29m 59s") + scale(12) <= ListView_GetColumnWidth(reasons, 2));
                CHECK(ListView_GetStringWidth(reasons, L"External request") + scale(12) <= ListView_GetColumnWidth(reasons, 1));
                summary.now += 118001;
                CHECK(refresh() && CellText(reasons, 1, 2) == L"Releasing in 1s");
                summary.now += 999;
                CHECK(refresh() && CellText(reasons, 1, 2) == L"Releasing now");
                summary.latches.pop_back();
                summary.manual_active = true;
                CHECK(refresh() && WindowText(title) == L"Sleep protection is on");
                CHECK(WindowText(GetDlgItem(parent, 72)).find(L"Other sources stay active") != std::wstring::npos);
                summary.manual_active = false;
                first.in_grace_period = false; first.expires_at = 0;
                summary.latches.push_back(first);
                CHECK(refresh() && WindowText(title) == L"Sleep protection is on");
                summary.latches.back().kind = LatchKind::External;
                CHECK(refresh() && WindowText(title) == L"Sleep protection is on");
                CHECK(CellText(reasons, 1, 1) == L"External request");
                CHECK(WindowText(GetDlgItem(parent, 320)) == L"Watching for active tasks");
                summary.latches.back().provider = Provider::Cursor;
                CHECK(refresh() && WindowText(GetDlgItem(parent, 322)).find(L"Waiting for restart") == 0);
                summary.latches.erase(summary.latches.begin());
                CHECK(refresh() && WindowText(GetDlgItem(parent, 322)) == L"Waiting for app to open");
                CHECK(CellText(reasons, 0, 1) == L"External request");
                controls.Update(state);
            }
            state.manual_active = false; state.active = false; state.latches.clear(); controls.Update(state);
            state.display_request_accepted = false; state.display_request_error = ERROR_ACCESS_DENIED;
            controls.Update(state);
            CHECK(WindowText(GetDlgItem(parent, 40)) == L"Sleep protection needs attention");
            state.display_request_accepted = true; state.display_request_error = ERROR_SUCCESS;
            controls.Update(state);
            CHECK(ListView_GetItemCount(reasons) == 0 && !IsWindowEnabled(GetDlgItem(parent, kManualStop)));
            CHECK((GetWindowLongPtrW(GetDlgItem(parent, 95), GWL_STYLE) & WS_VISIBLE) != 0);
            state.active = state.manual_active = true;
            Latch manual; manual.id = L"manual:keep-awake"; manual.kind = LatchKind::Manual;
            manual.provider = Provider::Manual; manual.label = L"Manual keep-awake";
            state.latches.push_back(manual); controls.Update(state);
            CHECK(ListView_GetItemCount(reasons) == 0 && IsWindowEnabled(GetDlgItem(parent, kManualStop)));
            manual.id = L"custom"; manual.kind = LatchKind::External; manual.label = L"Custom manual request";
            state.latches.push_back(manual); controls.Update(state);
            CHECK(ListView_GetItemCount(reasons) == 1);
            controls.RefreshTheme(); CHECK(controls.ValidateLayout());
            if (!output_directory.empty()) {
                state = Fixture(appearance); state.latches.clear();
                const auto root = JoinPath(JoinPath(output_directory, appearance == Appearance::Dark ? L"dark" : L"light"), std::to_wstring(dpi));
                CHECK(ExportDashboardScreenshots(state, root, dpi));
                state.manual_deadline = 0;
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"indefinite"), dpi));
                state.system_request_accepted = false; state.system_request_error = ERROR_ACCESS_DENIED;
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"error"), dpi));
                state.system_request_accepted = true; state.active = state.manual_active = false;
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"idle"), dpi));
                state = Fixture(appearance);
                for (auto& latch : state.latches) { latch.label = L"A long agent label that must not overlap another column or control"; }
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"overflow"), dpi));
                state.latches.resize(4);
                auto trusted = std::make_shared<IntegrationChecks>(*state.health);
                (*trusted)[0].status = L"Trusted";
                state.health = trusted;
                state.signals[0].last_hook = L"08:24:28";
                state.signals[0].hook_activity = true;
                state.signals[5].last_detection = L"Background 08:24:29";
                state.settings.SetProviderDelay(Provider::ChatGPT, 0);
                state.latches[0].label = L"Codex task"; state.latches[0].provider = Provider::Codex;
                state.latches[0].kind = LatchKind::Hook; state.latches[0].instance_count = 1;
                state.latches[1].label = L"Claude Code · general-purpose";
                state.latches[2].label = L"ChatGPT response"; state.latches[2].provider = Provider::ChatGPT;
                state.latches[2].kind = LatchKind::Detector;
                state.latches[2].chat_signal = ChatSignal::Background;
                state.latches[3].label = L"Cursor · release grace"; state.latches[3].provider = Provider::Cursor;
                state.latches[3].in_grace_period = true; state.latches[3].expires_at = state.now + 120000;
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"busy"), dpi));
                LatchRegistry fallback;
                fallback.ReconcileOpenAIBackground(true, state.now + 4000, state.now);
                state.manual_active = false;
                state.manual_deadline = 0;
                state.signals = {};
                state.latches = fallback.ActivitySnapshot();
                controls.Update(state);
                CHECK(ListView_GetItemCount(reasons) == 1);
                CHECK(CellText(reasons, 0, 0) == L"OpenAI · background activity");
                CHECK(CellText(reasons, 0, 1) == L"Unclassified");
                CHECK(CellText(reasons, 0, 2) == L"Working");
                CHECK(ExportDashboardScreenshots(state, JoinPath(root, L"unclassified"), dpi));
            }
            DestroyWindow(parent);
        }
    }
    }
#undef CHECK
    return true;
}

}  // namespace agent_latch
