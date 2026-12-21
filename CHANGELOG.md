# Changelog

All notable changes to AgentLatch will be documented here.

## [0.7.3] - 2026-12-20

- Recognize a reply that starts after leaving an idle ChatGPT conversation, while its sidebar row remains accessible.
- Protect unclassified background work for up to ten minutes when both OpenAI providers use Tasks only. Ignore local Codex project rows and do not double-count work already covered by either provider.
- Show the fallback separately in Overview, History and status reports. A different idle composer no longer cancels the safety hold on a previously matched background reply. Suppress the global release countdown while background work can take over.

## [0.7.2] - 2026-12-20

- Follow a recognized ChatGPT reply in the Windows app sidebar when switching conversations. Show **Background** for confirmed work and a time-limited **Safety hold** if the previous reply disappears without an end signal.
- Count a Codex hook and its matching task file once. A worker reported by both its parent and its own tool hook also counts once. Separate sessions retain independent protection.
- Use the same reconciled counts on Overview, the tray, in History diagnostics and in status reports. Add `background_state` and `hidden_hold_seconds` to the ChatGPT report.
- Refresh light and dark screenshots, troubleshooting guidance and automated coverage for overlapping signals and release deadlines.

## [0.7.1] - 2026-12-20

- Track ChatGPT responses separately from Codex work, including independent activity rows, modes, restart protection and release delays. Existing profiles inherit the previous OpenAI settings.
- Recognize the updated unified Windows app composer and distinguish known chat controls from Codex controls. Hidden and ambiguous chats remain best effort.
- In Health, distinguish configured hooks, pending approval, disabled hooks, trusted hooks and observed work. **Run check** can query the packaged Codex runtime without granting trust.
- Keep equivalent Codex hook definitions in place across upgrades. Repair missing or outdated entries without replacing unrelated commands.
- Report separate composer states and current-run work hook evidence in status JSON. Refresh both screenshot sets and add regression coverage for worker release, configuration upgrades and overlapping activity.

## [0.7.0] - 2026-12-20

- **History:** correlate the last 24 hours of local protection transitions with Windows sleep, standby, resume and restart events. Select a row for details and see when evidence is incomplete.
- **Health:** check the installed configuration and compare it with signals received since startup, without starting tasks or executing hook commands.
- **Agents:** choose release delays per provider or keep the current defaults. Status reports include effective detector and hook delays without signal times or history.

- Recognize the current packaged ChatGPT primary composer, including documents without a product label. Export only its coarse state. Skip composer/history inspection outside Tasks mode.
- Handle Claude Code interruptions and quota continuations. Scope late completion to the matching prompt, preserve independent workers and avoid extending unverified work on unrelated events. Avoid repeated history scans during Claude tool bursts.
- Handle Codex Interrupt and SessionEnd, protect newer turns, clear orphaned hooks on session end and use Windows shell-compatible commands. Read direct JSON metadata, not nested tool fields.
- Recreate native power requests after resume. Restore manual protection before scanning, retry undelivered tray alerts, save tracking modes individually, and preserve explicit leases on mode changes.
- Show seconds and conditional release timing, distinguish display errors and disabled tracking, and simplify empty activity and manual guidance.
- Reject mixed CLI modifiers and zero TTLs. Preserve unrelated files and startup entries during portable operations; skip automatic integration removal if its marker is missing or invalid.

## [0.6.1] - 2026-11-06

- Normalize hook/direct/watchdog startup into a verified unpackaged Windows process before loading settings or claiming the singleton. Packaged callers use a bounded breakaway relay; the actual child is identity-checked while suspended and is never resumed in an unknown/private package context.
- Load preferences as a complete fresh snapshot, preserving all five explicit tracking modes, using documented defaults/legacy values for missing or malformed fields, and leaving the previous snapshot intact on read failure. Add startup-context failure injection, native no-UI child probes and mixed-mode registry regressions.
- Record content-free startup context and loaded mode values for troubleshooting. No settings migration, periodic mode override or changes to manual reboot-reset behavior.

## [0.6.0] - 2026-11-06

- Add a release-delay selector on Agents (30 seconds to 30 minutes; default unchanged at 3 minutes), preserve existing custom saved values, and explain that lifecycle hooks/manual timers have separate timing.
- Add privacy-minimized JSON status reports through Settings and `--export-status`: version, time, aggregate counts/modes, preferences and actual power-request state, without user labels, IDs, paths, chats or logs. CLI inspection does not start the app or overwrite existing reports; file replacement is atomic.
- End cancelled Codex turns on `turn_aborted`, accept protocol start/complete aliases, and restrict matching to direct metadata rather than nested/escaped response content.
- Retry initial Windows power-handle creation failures at a bounded two-second cadence, recover actual desired requests and normalize missing native error codes. Surface failed release state consistently instead of claiming the PC can sleep.
- Resume an already-running production installation quietly after a successful silent upgrade, without auto-launching cold/stopped installs or test/no-stop installations. Add a guarded hosted-runner regression.
- Retry missing/lost tray registration, fail initialization rather than running without a monitoring timer/settings, acknowledge preference-save failures, and report IPC delivery failures accurately. Release of an already-stopped app remains idempotent without launching a daemon.
- Add first-hook guidance for Claude, deterministic power failure injection, cancellation/JSON-boundary cases, private-report JSON/write tests and expanded native DPI/layout checks. See `docs/REVIEW.md` for scope, evidence and remaining limitations.

## [0.5.2] - 2026-11-05

- Make manual override a one-step Start action with explicit **On · Until Windows restarts** or **On · time remaining** status and persistent inline start/update confirmation.
- Replace the always-enabled Apply action with **Update duration**, enabled only for a valid duration different from the currently applied choice. Guard the command itself against stale/programmatic duplicate requests so unchanged timers cannot be silently restarted.
- Update custom-hour validation immediately while typing, preserve drafts across monitoring refreshes, and keep Stop available independently of draft validity. Confirmation appears only after the session model acknowledges the change; no extra Windows notification is generated.
- Add isolated real-session-engine flow tests for Start, same-duration rejection, edits/reverts, equivalent preset/custom values, invalid input, update confirmation, unchanged deadlines, external changes, Stop and expiry. Update both themes' screenshots and the manual-flow instructions.

## [0.5.1] - 2026-11-05

- Fixed a native repaint bug that could leave Manual override completely blank: its sibling group frame now clips its paint DC against the labels, selector and buttons above it. A regression on an isolated, never-activated desktop fails without the fix and passes after it, including light/dark appearance, tab changes and container-only redraws.
- Put manual override duration directly on Overview: until Windows restarts, hour presets, or 1–168 custom hours, with Start/Apply and Stop. Invalid input shows an inline explanation without changing protection. A draft duration survives monitoring refreshes.
- Make Activity a read-only live status list, without selectable rows, selection highlights, a details pane or a selection-box border. Native scrolling still exposes every source. Clicking or requesting selection cannot change row state.
- Keep the compact 680 × 520 logical-pixel client (600 × 460 minimum). Add hidden control hit-target, draft/validation and read-only-list regression checks across light/dark themes and five scaling levels.
- Extend the isolated Codex scanner test with concurrent parent/background sessions, parent completion, discovery-cap overflow, final-worker release, resumption and process-generation reset. Production scanning rules are unchanged.

## [0.5.0] - 2026-11-05

- Rebuilt the dashboard with Windows-themed tabs, standard buttons/checkboxes/dropdowns, and a native three-column activity table. Removed the duplicate More menu and in-content branding header; the tray right-click menu remains the command hub.
- Restored a fully Windows-owned, resizable window frame with native minimize/maximize/close controls, correct DPI-aware minimum sizing, and the official app icon. Closing still hides to the tray.
- Replaced custom five-row pagination with normal native list scrolling and preserved selection/scroll position on unchanged refreshes. Added a standard status bar and stable manual-override controls.
- Added System, Light and Dark appearance choices, applied immediately and saved independently of tracking settings. Dark mode covers controls, dropdown items, table headers, scrollbars, disabled/focused/pressed states and the custom-hours dialog. Windows continues drawing the real title bar and caption buttons; dark control surfaces use public Win32 painting with native input/accessibility rather than private dark-mode ordinals.
- Added the common-controls v6 manifest dependency and resource rebuild dependencies. Hidden tests cover native control styles/state, three sizes at five layout scales, light/dark contrast and corner coverage, theme persistence, dialog validation and 180 render fixtures. Off-screen exports can select a theme for the hidden clone without changing live preferences.

## [0.4.3] - 2026-11-05

- Replaced Claude's stateless aggregate leases with per-session foreground/worker tracking. Final background completion and SessionEnd now clear the correct state; worker tool activity no longer renews the parent, and late completion events cannot resurrect ended work.
- Reconcile parent background snapshots using worker identities/types/status, without retaining private task content. Planned TaskCreated items no longer count as running work.
- Added native Claude owner PID/creation-time checks: long work stays protected while its owner is alive, exited owners are removed, and unverifiable owners retain a fixed 30-minute fallback. Added idle-prompt, teammate-idle and tool-failure hooks.
- Ongoing process fallback activity now says **Process activity** instead of continuously resetting a visible release countdown. Quiet samples retain the existing fixed activity grace.
- Added isolated lifecycle/owner/20-minute timing regressions and full hook-to-background-app CI tests; updated user, architecture, integration, privacy and contributor documentation. Tests use no desktop control or reboot.
- Add full-background-app manual persistence checks on disposable Windows CI runners, covering timed/unlimited choices, app-only restart, and Stop.
- Bound the screenshot helper to the command process rather than waiting indefinitely for an auto-started background daemon.

## [0.4.2] - 2026-10-31

- Manual override now resets after Windows restarts, for both timed and unlimited sessions. App-only restarts/updates retain the original session within the same Windows registry-hive lifetime.
- Manual state uses a volatile registry subkey, not permanent settings; legacy persistent overrides are deliberately not restored on upgrade and must be enabled once again. Other preferences and automatic agent tracking are unchanged.
- Renamed the unlimited menu/status choice to **Until Windows restarts** and corrected the sign-in preference hint.
- Added isolated registry tests for volatility, reloads, timed/unlimited reset, malformed values, legacy-state rejection and preference preservation; no actual reboot is performed by the tests.
- Updated user/developer/privacy documentation and all three live-state tab images for 0.4.2.

## [0.4.1] - 2026-10-19

First public release of the activity-first 0.4 redesign below. The 0.4.0 candidate was stopped before public binary publication after final source-visibility review.

- Only the built-in `manual:keep-awake` session is represented by the manual-override strip. External leases using the supported `manual` source key remain visible in the activity list.
- Added a hidden-control regression for a built-in manual session alongside a custom manual-source request. Power reconciliation is unchanged.
- Refreshed live-state images and version metadata for the final 0.4.1 build.

## [0.4.0] - 2026-10-19

Pre-publication candidate; shipped as 0.4.1 after final review.

### Redesigned

- Activity-first Overview with five complete two-line rows, colored source/status markers, and a compact independent manual-override strip.
- Compact left-aligned navigation and one protection summary instead of oversized branding and duplicate status badges.
- Native, keyboard-accessible Previous/Next activity pages replace the bright classic scrollbar. Current page survives monitoring refreshes; disappearing sources clamp safely.
- Source counts now describe automatic rows only; concurrent task counts remain on their row, and manual protection is not duplicated in the list.
- Settings use explicit On/Off switches backed by native checkbox state and accessibility. Buttons have hover, pressed, disabled and keyboard-focus feedback.
- Centered empty states, stronger secondary-text contrast, consistent spacing, and an improved 620 × 560 logical-pixel layout.

### Validation and documentation

- Five-row capacity, both scrollbar styles, pagination, refresh preservation, provider modes, switch states and dirty-background painting tested at 100%, 125%, 150%, 175%, and 200% scaling.
- Off-screen fixtures cover mixed four-source work, long lists, manual timers, indefinite override, idle and error states; representative screens visually reviewed separately from structural checks.
- Refreshed three live-state screenshots and all affected user/developer documentation. No desktop control or agent-detection/power-policy changes.
- Includes the 0.3.1 painting fixes, which were installed locally but not separately released publicly.

## [0.3.1] - 2026-10-19

Local-only installer; first publicly released as part of 0.4.0.

### Fixed

- Rounded tabs now paint their entire dark background, eliminating white corner artifacts on a real Windows window.
- Applied the same full-surface painting fix to provider dropdowns and rounded buttons, including pressed/focused button states.
- Protection-list columns now fit the actual client width after a vertical scrollbar appears, avoiding an unnecessary horizontal scrollbar.

### Validation and documentation

- Added independent child-control paint regressions seeded with white and magenta backgrounds. The regression fails on the previous drawing code, even when whole-dashboard exports look correct.
- Expanded hidden native layout/painting tests to 100%, 125%, 150%, 175%, and 200% scaling, with timed, indefinite, idle, error, and long-list render fixtures.
- Refreshed all three documentation images from live application state, without desktop capture or input/focus changes. No agent-detection or keep-awake policy changes.

## [0.3.0] - 2026-10-19

### Added

- Compact native Overview, Agents, and Settings tabs with protection status always visible.
- Explicit Tasks only / While open / Off dropdowns for each provider, replacing click-to-cycle rows.
- Real Windows buttons, checkboxes, tab navigation, accessible provider labels, keyboard focus, and a complete protection-reasons list.
- Non-interactive PNG export of all tabs from current app state, without capturing the desktop or changing focus.
- Native control, page-visibility, mode-mapping, overflow, and capture regressions at 100%, 150%, and 200% scaling.

### Changed

- Replaced the tall scrolling page with a 600 × 480 logical-pixel desktop window; only long reason lists scroll internally.
- Shorter protection headlines prevent truncation. Screen, sign-in, and notification settings have dedicated labeled controls.
- Closing or canceling the custom-hours dialog cannot accidentally start a timer; accepted hour results are encoded separately from Windows dialog status codes.
- Updated interface, architecture, privacy, contributor documentation and all three tab captures.
- This public release also includes the manual timers, saved-session restoration, restart-gap protection, and diagnostics first tested in the local-only 0.2.9 build below.

## [0.2.9] - 2026-10-19

Local-only build; first published as part of 0.3.0.

### Added

- Independent manual keep-awake controls in the dashboard and tray: Until stopped, quick hour presets, or 1–168 custom hours, with a real countdown and explicit Stop.
- Saved manual-session restoration across AgentLatch restarts and sign-in; timed sessions retain their original end rather than receiving a fresh duration.
- Fixed ten-minute protection across an observed protected provider disappearing for an update/restart or intentional close. It applies to Open mode and recently protected Tasks mode, clears when the provider returns or is disabled, and cannot extend forever through missing scans.
- Diagnostic records for detector release causes, restart grace, manual-session lifecycle, and persistence failures.
- Scrollable dashboard for shorter work areas/high DPI, plus native custom-hour validation and layout/hit-target tests at 100%, 150%, and 200% scaling.

### Changed

- Screen-on settings now explicitly apply to all protection, including manual sessions.
- Documentation distinguishes activity grace, restart grace, manual timers, and renewable hook timeouts, and explains overnight protection limits.

## [0.2.8] - 2026-10-18

### Fixed

- Lifecycle-hook rows now show **Active** or an active count instead of a misleading "minutes remaining" safety-lease countdown. AgentLatch does not predict task completion time.
- The extra-reasons count now lives in the protection-section header instead of overlapping the second row's status. Long task labels truncate within their own column.

## [0.2.7] - 2026-10-18

### Fixed

- Codex desktop app servers, execution servers, and sandbox helpers no longer masquerade as standalone CLI tasks or renew the detector grace through background CPU/I/O activity, including helpers installed outside the Windows package.
- Process ownership now follows intermediary hosts before collapsing desktop helpers, while preserving activity detection for independent CLI trees.
- Detector grace counts as one protection reason instead of displaying the number of open processes as running tasks.

### Changed

- The dashboard now labels detector grace explicitly, shows a release countdown and **GRACE** status, and identifies presence protection as **OPEN**. The protection list is titled **Keeping you awake** to cover tasks, app presence, and grace accurately.
- Diagnostic latch-state records identify providers in release grace. Native regression tests cover helper ownership, standalone CLI preservation, exact counts, grace expiry, and resumed work.

## [0.2.6] - 2026-08-22

### Fixed

- Claude Code hooks now use its shell-free executable-and-arguments form, eliminating PowerShell and Git Bash quoting failures while passing AgentLatch's process exit code directly to Claude.
- Integration repair recognizes and replaces legacy quoted commands, manually repaired bare-path commands, and stale exec-form entries across all 11 Claude lifecycle events.
- Installer tests now verify Claude hook execution from a path containing spaces returns exit code zero, writes `{}` to standard output, and writes nothing to standard error.

## [0.2.5] - 2026-08-22

### Added

- A zero-CPU companion watchdog now restarts AgentLatch after an abnormal exit, with a bounded three-attempt rapid-failure guard. Normal tray Exit and installer shutdown remain final.
- A local, rotating diagnostic history records application lifetime, latch counts and provider names, Windows power-request results, and watchdog recovery events without recording prompts, responses, workspaces, or conversation content.
- Protection failures now raise a dedicated warning even when routine wake-status notifications are disabled.

### Changed

- The dashboard now reports **READY**, **PROTECTED**, or **ERROR** so an active latch is clearly distinguished from a Windows-accepted system power request.
- Sign-in startup and notification descriptions now explain automatic restart behavior and critical protection alerts.
- The tray menu can open the local diagnostic history directly.

### Fixed

- Claude Code no longer releases its session latch when a foreground turn stops with background agents, shell jobs, monitors, workflows, teammates, cloud sessions, or MCP work still in flight. Claude task-registry entries now receive independent latches through `TaskCreated` and `TaskCompleted`.
- System and display power-request errors are tracked independently, retried, and surfaced with their Windows error codes.
- Portable install tests and non-production uninstallers no longer stop the running production instance or delete a startup entry that points to another AgentLatch installation.

## [0.2.4] - 2026-08-17

### Added

- Tasks mode now detects active ChatGPT responses in the unified OpenAI Windows app, including when its window is minimized, without latching merely because the app is open.

### Changed

- OpenAI desktop response detection runs in a read-only background UI Automation worker and observes only the primary composer command metadata. Prompt and conversation content are never read.
- Codex JSONL lifecycle tasks remain authoritative and are deduplicated against the unified app response signal.
- The dashboard identifies a UI-derived latch as either a ChatGPT response or a Codex response instead of presenting both as a generic Codex task.

### Fixed

- A regular ChatGPT response now adds its own active instance while Codex lifecycle tasks run; only a Codex composer response is deduplicated against those tasks.
- Dashboard, tray-menu, and tooltip counts now include concurrent instances represented by an aggregated provider latch.
- Numeric Windows file and product version resources now stay synchronized with the user-visible semantic version.
- Source-build and integration documentation now describes the actual output paths, detection timing, release grace, and OpenAI privacy boundary.
- The installed documentation bundle now includes every local file and image linked from its README.

## [0.2.3] - 2026-08-01

### Fixed

- Claude Code helper daemons and background PTY processes that survive after the visible CLI closes no longer renew a false task latch.

### Changed

- Managed Claude lifecycle hooks are now authoritative in **Tasks** mode. **Open** mode remains presence-based, and portable installs without managed hooks retain conservative CLI activity detection.
- Claude integration health is persisted alongside Codex integration health so AgentLatch can distinguish a managed installation from a process-only portable copy.

## [0.2.2] - 2026-07-31

### Fixed

- Codex tasks resumed from older session folders are now discovered across the full local session tree instead of only today's and yesterday's folders.
- Stale unfinished lifecycle records from a previous Codex desktop run no longer keep the PC awake after Codex restarts.
- The current packaged Codex desktop shell (`ChatGPT.exe` inside the `OpenAI.Codex` package) is recognized without treating unrelated ChatGPT applications as Codex.
- Installer upgrades now preserve a launch-at-sign-in preference enabled from inside AgentLatch.

### Changed

- Native Codex session discovery is refreshed on a bounded five-second cache and remains capped to the 64 most recently modified session files.

## [0.2.1] - 2026-07-18

### Added

- A dashboard and tray setting can now enable or disable Windows wake-status notifications.

### Changed

- Replaced the ambiguous dashboard footer with a clearly labeled Settings card, explanatory text, explicit On/Off states, and familiar switches for screen behavior, Windows sign-in startup, and notifications.

### Fixed

- Reused local CMake build directories no longer retain a stale user-visible version label after a project version bump.

## [0.2.0] - 2026-07-18

### Added

- Per-provider **Tasks**, **Open**, and **Off** modes, with task-only detection as the default.
- Global Google Antigravity lifecycle integration using `PreInvocation`, `PostInvocation`, and `Stop` hooks.
- Recognition of the installed `Cursor.exe` and `Antigravity.exe` desktop applications in **Open** mode.
- The recommended installer now configures every supported lifecycle integration by default, with `-SkipHooks` as an explicit opt-out.
- The uninstaller now removes AgentLatch's integration entries by default, with `-KeepHooks` as an explicit opt-out.
- Codex desktop tasks are detected natively from the local `task_started` / `task_complete` lifecycle stream without requiring hook trust or a chat command.
- Upgrades now stop the previous AgentLatch instance before replacing and relaunching the installed executable.
- A visible version badge now appears in the dashboard header, window title, About dialog, and executable metadata.
- Releases now ship as proper Windows setup executables with upgrade, Start menu, startup, integration, and uninstall support instead of ZIP archives.
- The dashboard is now a compact, agent-focused status utility with running work and a concise agent-tracking list.
- The shipped AgentLatch artwork is now used in the native dashboard as well as the executable, installer, and repository.

### Fixed

- Native Claude desktop and Codex desktop background activity no longer masquerades as an active coding task.
- Cursor completion and Antigravity `fullyIdle` events now release task latches precisely.
- Legacy on/off provider preferences migrate safely to the new three-state modes.
- Integration repair removes stale AgentLatch commands from older preview paths while preserving unrelated hooks.
- Setup integration tests use isolated AppIds so they cannot overwrite a real AgentLatch installation's uninstall registration.
- High-DPI layouts no longer clip the product name, version, idle status, or header controls.

### Changed

- Removed generic interval and indefinite wake controls from the dashboard and tray so AgentLatch stays focused on active agent work.
- Moved integration repair out of the main dashboard and into the tray's advanced recovery menu.
- Replaced the compressed repository screenshot with a lossless high-resolution capture.

## [0.1.0] - 2026-07-17

### Added

- Native Windows tray application and DPI-aware dashboard.
- Reference-counted latches for concurrent agent sessions and subagents.
- Windows system and optional display power requests.
- Activity-aware detection for Codex, Claude Code, Cursor, OpenCode, and Gemini CLI process trees.
- Lifecycle hook bridge for Codex, Claude Code, and Cursor.
- Safe, idempotent hook integration installer with backups and uninstall support.
- Manual 30-minute, one-hour, two-hour, and indefinite wake controls.
- Local renewable lease command-line API.
- Per-provider controls, startup toggle, tray notifications, and crash-safe lease expiry.
- x64 self-tests plus x64 and ARM64 continuous-integration builds.

[Unreleased]: https://github.com/byassin/agent-latch/compare/v0.7.3...HEAD
[0.7.3]: https://github.com/byassin/agent-latch/compare/v0.7.2...v0.7.3
[0.7.2]: https://github.com/byassin/agent-latch/compare/v0.7.1...v0.7.2
[0.7.1]: https://github.com/byassin/agent-latch/compare/v0.7.0...v0.7.1
[0.7.0]: https://github.com/byassin/agent-latch/compare/v0.6.1...v0.7.0
[0.6.1]: https://github.com/byassin/agent-latch/compare/v0.6.0...v0.6.1
[0.6.0]: https://github.com/byassin/agent-latch/compare/v0.5.2...v0.6.0
[0.2.4]: https://github.com/byassin/agent-latch/compare/v0.2.3...v0.2.4
[0.2.3]: https://github.com/byassin/agent-latch/compare/v0.2.2...v0.2.3
[0.2.2]: https://github.com/byassin/agent-latch/compare/v0.2.1...v0.2.2
[0.2.1]: https://github.com/byassin/agent-latch/compare/v0.2.0...v0.2.1
[0.2.0]: https://github.com/byassin/agent-latch/compare/v0.1.0...v0.2.0
[0.1.0]: https://github.com/byassin/agent-latch/releases/tag/v0.1.0
