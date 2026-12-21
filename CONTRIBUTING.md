# Contributing to AgentLatch

Thanks for helping make unattended agent work safer and more dependable on Windows.

## Development setup

The 0.6.1 startup-context fix adds `RunStartupContextSelfTests`: fake package-inheritance/launch failures plus a native suspended-child identity check using the no-UI `--startup-check` probe. The probe never starts monitoring or reads preferences. Settings tests cover all six providers across mixed Off/Tasks/Open configurations, legacy precedence, missing/malformed defaults and atomic failure handling under a unique redirected registry root. Do not model an MSIX private view by changing production preferences, launch visible apps, bypass hosted-only process-test guards, or claim the injected tests prove a real packaged-parent integration.

See [review notes](docs/REVIEW.md) for improvements and validation boundaries. Deterministic self-tests inject power API failures and validate status-report metadata/redaction/atomic replacement; `tests/status-report.tests.ps1` parses the emitted `status-report.json` fixture when self-test runs with `--test-render-dir`. Hosted-only manual-process tests verify report IPC/no-overwrite/no-auto-start, and `tests/installer-upgrade.tests.ps1` validates silent production upgrades on a clean disposable runner. Do not bypass their guards or run production-mode upgrade tests beside an installed user instance.

Install Visual Studio 2022 Build Tools with Desktop development with C++, plus CMake 3.24 or newer. Install Inno Setup 7 when changing or verifying the Windows installer. Then run:

```powershell
.\scripts\build.ps1
```

The project treats compiler warnings as errors. The x64 build must pass `AgentLatch.exe --self-test`; ARM64 must compile successfully.

The default x64 output is `build-x64\Release\AgentLatch.exe`. Before submitting a behavior change, run the focused checks that cover it. For a local check:

```powershell
.\scripts\build.ps1
.\tests\version.tests.ps1 -AgentLatchPath .\build-x64\Release\AgentLatch.exe -ExpectedVersion 0.7.3
.\tests\manual-cli.tests.ps1 -AgentLatchPath .\build-x64\Release\AgentLatch.exe
.\tests\integration-installer.tests.ps1 -AgentLatchPath .\build-x64\Release\AgentLatch.exe
.\tests\install.tests.ps1 -AgentLatchPath .\build-x64\Release\AgentLatch.exe
```

To generate the native fixtures and validate the JSON report, use a new directory under the build output:

```powershell
$renderDir = Join-Path (Resolve-Path .\build-x64).Path ('checks-' + [guid]::NewGuid().ToString('N'))
$checks = Start-Process .\build-x64\Release\AgentLatch.exe -ArgumentList ('--self-test --test-render-dir "' + $renderDir + '"') -WindowStyle Hidden -Wait -PassThru
if ($checks.ExitCode -ne 0) { throw "Self-test failed: $($checks.ExitCode)" }
.\tests\status-report.tests.ps1 -ReportPath (Join-Path $renderDir 'status-report.json')
```

Installer changes should also be compiled with `build-installer.ps1 -TestBuild` and exercised with `tests\installer.tests.ps1`. That test refuses to run against the production AppId.

In 0.7.3, use synthetic `hooks/list` replies to distinguish configured, trusted, disabled and pending approval. Never grant trust, execute a command from the file or create a prompt. Hosted process tests send synthetic Codex and Claude events to a disposable monitor only. Check that overlapping ChatGPT and Codex responses have distinct modes, counts and deadlines, and that older profiles inherit their previous choices.

Test sidebar identity with synthetic runtime IDs, foreground/background overlap, stale and missing samples, normal completion, and release at a fixed deadline. Assert the raw registry retains both Codex leases while activity snapshots count exact session matches once. Never use real prompts, session identifiers or conversation titles in fixtures. Cover new work on an idle hidden row, already-busy chat projects, unknown and local project exclusions, remounts, neutral fallback deadlines, mode changes and provider handoffs.

The 0.7.0 checks cover the local integration command formats, missing or disabled configurations and mismatched paths. Keep Health checks read-only and use synthetic JSON. For History, test event ordering, bounded coverage and missing records with fixtures; never force sleep, reboot Windows or write to the System event log. Dashboard fixtures may contain sample signals and event rows, but status-report JSON must exclude those values.

Per-agent delays use the redirected registry tests for persistence, inheritance and invalid values. Detector and hook tests exercise independent deadlines, changing pending delays and completed work that must not reappear. Preserve the difference between **Default** (global detector interval, five-second hook settling) and an explicit value covering both. Restart protection and manual sessions are independent.

The native self-test includes Codex desktop-helper ownership (including intermediary hosts and paths outside the package), standalone CLI preservation, exact lifecycle counts, grace countdown/expiry, resumed work, and dashboard status labels. The isolated directory scanner also exercises parent/background independence, final completion, more than 64 discovered files, resumed workers and generation reset without touching real session files. Keep these regressions covered when changing process detection or release timing.

`tests/claude_lifecycle_tests.cpp` adds isolated sequence tests for foreground/worker separation, final-background cleanup, SessionEnd descendants, independent sessions, planning versus execution, terminal/duplicate worker entries, nested-field spoofing, malformed payloads, IPC round trips, idle handling, interruptions, quota resumes, late completions, fixed unknown-owner expiry, long-lived verified owners, PID reuse, and twenty simulated minutes of ongoing process activity followed by exact grace expiry. No real agent tasks or live settings are modified.

The native suite also covers fixed restart deadlines, repeated missing scans, provider return, independent providers, Off/mode changes, idle Tasks-mode disarming, SessionEnd/process-removal ordering, manual duration limits, indefinite sessions, original-end-time restoration, and expiry. `tests/native_ui_tests.cpp` creates hidden standard Windows controls at five layout/font scales and three client sizes, checking native window/control styles, no More/duplicate title, page visibility, explicit mode mapping, selected dropdown text, checkbox state, control bounds, all source rows, rejected activity-list selection, preserved scroll position and no horizontal scrolling. Vertical scrolling is intentionally native. These tests do not move a visible window between monitors or qualify DWM rendering at every physical monitor DPI.

`AgentLatch.exe --self-test --test-render-dir <absolute-directory>` adds 350 PNG fixtures: five pages in light/dark timed, indefinite, idle, error, long-list, mixed-source and unclassified background states across five layout/font scales. Hidden tests include theme persistence, invalid preference fallback, contrast/corner coverage, disabled/pressed controls, theme changes without task-state changes, high-contrast precedence and both resource-dialog themes. Manual controls also cover presets/custom limits, draft preservation and hit targets; the read-only activity list rejects row selection/focus requests and has no details pane. The manual-flow regression connects these hidden controls to the real in-memory session engine and checks one-step Start, explicit On status, post-acknowledgement confirmation, unchanged-command rejection, edits/reverts, equivalent custom/preset values, immediate invalid-input handling, unchanged deadlines, external updates, Stop and expiry. It never changes the production override. Do not change Windows' theme or activate real windows to run these tests. Inspect representative renders separately; passing bounds do not establish usability or physical monitor-transition qualification. Fixtures are synthetic, not live-provider evidence. The 0.7.3 documentation images use these native-control fixtures and are explicitly labeled illustrative. Live-state exports remain available through `scripts/capture-dashboard.ps1 -Theme Light|Dark`; that option affects only the hidden clone.

The self-test also creates an isolated test desktop for native repaint checks. It never switches to that desktop, shows anything on the user's working desktop, or sends input. This test exercises real paint DC clipping after repeated tab changes and frame-only repaints in both themes, including custom-hour fields. It must fail if `WS_CLIPSIBLINGS` is removed from the manual frame; a screenshot exported back-to-front is not a substitute for that regression.

Settings regressions use a temporary registry subtree and process-local HKCU redirection, not the installed app's configuration. They verify actual volatile-key creation, same-session app reload, modeled Windows session-storage removal for both timed/unlimited overrides, original-deadline preservation, legacy/malformed value rejection, explicit Stop, and retention of ordinary preferences. These tests never reboot Windows; they test the storage boundary and the documented volatile-key contract.

`tests/manual-process.tests.ps1` additionally tests the full background app on a disposable GitHub-hosted runner. It refuses an existing app process or settings key, creates its own temporary preferences, and checks timed/unlimited CLI choices, process restart restoration and Stop before cleanup. It never activates a window. Control utilities may auto-start a background daemon, so wait on the command's own process with a timeout; PowerShell `Start-Process -Wait` can otherwise wait for the daemon's whole descendant tree. The plain native `--self-test` process does not launch such a daemon.

`tests/claude-process.tests.ps1` has the same hosted-runner-only guard. It sends synthetic Claude JSON through the real hidden hook executable, checks `{}`/exit code zero, atomically applies events over IPC, and waits for final latch/power release after worker completion, SessionEnd, planning tasks, late events, interruptions and idle notifications. It does not launch Claude, use desktop input, reboot Windows, or claim live-provider/overnight qualification.

For an optional live-state capture, run `scripts/capture-dashboard.ps1 -AgentLatchPath <installed-exe> -OutputDirectory <directory>`. It asks the running app to export its current state as five full-resolution PNGs without any desktop control, focus change, visible tab switch, or desktop screenshot. Review labels, settings, hook times and cached History rows before sharing. For public documentation, prefer synthetic test fixtures. Do not publish private activity or event times. See [Interface guide](docs/INTERFACE.md).

## Pull requests

- Keep AgentLatch native, local-only, and usable without administrator rights.
- Preserve existing provider configuration when changing integration scripts.
- Bound unverified acquisitions; lifecycle-backed sessions that outlive a lease must have explicit completion handling and process-generation liveness checks.
- Avoid new runtime dependencies unless they materially improve reliability and remain appropriate for a tray utility.
- Keep UI Automation work off the message-loop thread, restricted to explicitly targeted processes and controls, and fail closed when metadata cannot be classified.
- Run Health and History reads on demand off the UI thread. Do not execute commands from provider files or save raw events.
- Do not inspect or retain prompts, responses, conversation messages, terminal output, clipboard data, or source content.
- Update documentation when behavior or command-line options change.
- Explain how the change was tested.

Provider integrations should use documented lifecycle surfaces where available and retain process detection as a fallback.

## Style

C++ is formatted for readability with four-space indentation. Prefer small ownership boundaries, RAII, explicit limits at IPC/parsing boundaries, and ordinary Win32 APIs over hidden background infrastructure.

## Reporting security problems

Do not open a public issue for a suspected vulnerability. Follow [SECURITY.md](SECURITY.md).
