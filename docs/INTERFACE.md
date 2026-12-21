# Interface guide

This guide describes **AgentLatch 0.7.3**. See the [manual/activity walkthrough](UI-UPDATE.md) and [review notes](REVIEW.md).

AgentLatch uses Windows common controls: standard tabs, buttons, dropdowns, checkboxes, an activity table and a status bar. It remains a small Win32 tray utility, without a web runtime or an added UI framework. The images below render 0.7.3 controls off-screen with illustrative test activity.

Windows owns the title bar, app icon, minimize/maximize/close buttons, system menu, resize border and window snapping. There is no custom caption button row and no duplicate in-content app-name header or More button. The version remains in the native caption and status bar. The tray right-click menu is the single command hub; closing hides the window without stopping monitoring. Light mode uses Windows visual styles. Dark mode retains native HWND input/accessibility and paints dark surfaces using public Win32 APIs; no private dark-mode ordinals are loaded. Windows high contrast takes priority over app appearance.

## Overview

The protection summary stays visible on every tab, without a redundant status badge. **Ready when your agents are** means normal Windows idle-sleep policy applies; **Sleep protection is on** means Windows accepted AgentLatch's system power request; **Sleep protection needs attention** means a failed request is being retried. READY/PROTECTED/ERROR remain the tray/diagnostic terms. Accepted protection is not a guarantee against explicit Sleep, a forced restart, critical system policy, or power loss.

When every remaining reason is a countdown, the heading shows **Releasing in…** with minutes and seconds until the last deadline. Each agent shows its own delay. New activity cancels the prediction. Display errors are reported separately from PC protection. When all providers are Off, the idle heading says **Agent tracking is off**. The empty Activity area shows a short hint instead of an empty table.

In the bottom **Manual override** group, choose **Until Windows restarts**, an hour preset, or **Custom hours** with a whole number from 1–168. Click **Start** once: status becomes **On · Until Windows restarts** or **On · time remaining**, with inline confirmation and no second step. **Update duration** stays disabled until you choose a different valid duration; reverting the choice disables it again. Clicking Update duration replaces the session starting now, confirms the change inline, and disables the action again. Merely editing a duration never changes the deadline; monitoring refreshes preserve your draft. Invalid custom input immediately shows the allowed range and disables Start/Update duration, not Stop. **Stop** returns to Off/Start and leaves agent tracking and other reasons alone. Both timed and unlimited manual overrides reset after restarting Windows; enable them again when needed. App-only restarts/updates preserve the same-session choice and original timer end. Signing out can also clear it when Windows unloads the user registry hive; ordinary sleep/hibernate does not. Legacy permanent manual settings are not restored on upgrade.

Cancel, Escape, or the custom-hours dialog's close button leaves the existing session unchanged.

The read-only activity list has named **Agent or source**, **Signal** and **Status** columns. It displays every current source using native vertical scrolling, without selectable rows, a selection-box border or a details pane. Clicking does not select/highlight a row, and Tab skips the list. Use its mouse wheel or scrollbar to see additional rows. There are no custom page arrows or five-row limit. Column widths track the window size without horizontal scrolling, and unchanged refreshes preserve scroll position. Long names use native ellipsis/label tips rather than overlapping adjacent columns.

The source count is the number of agent/custom activity rows, not a total task count. One Codex source can contain multiple tasks. The built-in manual session appears only in its separate native group, so it is not duplicated or counted as an agent. Custom external requests remain visible even when their source key is `manual`. An empty-state message explains when manual override alone is keeping the PC awake. The Stop button remains in place but is disabled when manual override is off. Activity/restart grace is labeled as grace, not running tasks or predicted completion times.

A Codex work hook takes precedence over the same session in the desktop scanner. Independent workers and tasks are still counted. For ChatGPT, **Background** indicates a previously recognized chat is still working in the sidebar. **Safety hold** shows a fixed countdown when visibility is lost, not a live task or an estimate of how long generation will take.

**OpenAI · background activity** with the signal **Unclassified** means the sidebar reports work but the app has not identified the provider. It appears only when both providers use Tasks only and neither already provides protection. It does not count as a verified task. The fallback stops on signal loss or after ten minutes of continuous evidence. If background work can take over when an existing countdown ends, Overview keeps the protection heading instead of predicting a release.

| Dark | Light |
| --- | --- |
| ![Unclassified background work in dark mode](../assets/unclassified.png) | ![Unclassified background work in light mode](../assets/light/unclassified.png) |

CPU/I/O fallback evidence shows **Process activity**, not a verified task count. While such activity continues it is not labeled as release grace. **Releasing in…** is the remaining quiet-period or restart grace, never an estimate of how long a model will work. Fresh activity exits grace and restores the activity label. Claude workers have separate rows and are reconciled against its current in-flight background summary; merely creating a to-do does not produce a running row.

![Overview](../assets/dashboard.png)

## Agents

Codex and regular ChatGPT now have separate rows. ChatGPT initially follows the former Codex settings when upgrading. Use **Tasks only** for independent work detection: **While open** can see the same desktop app twice.

Each provider has an explicit dropdown:

| Selection | Behavior |
|---|---|
| Tasks only | Track actual task signals; process activity is a qualified fallback. |
| While open | Protect while the app/CLI is detected, even without a task. |
| Off | Remove this provider's automatic protection; manual protection is independent. |

These map to `Tasks`, `Open`, and `Off` internally. A protected provider disappearing may retain its fixed ten-minute restart grace. A returning app follows the chosen mode again. Selecting a page is navigation only—it never changes tracking policy. Provider names are exposed as accessible names for their native dropdowns.

**Release delay** applies after activity stops. Default uses the global detector delay (initially 3 minutes) and 5 seconds for a final hook. A per-agent selection of 30 seconds or 1, 3, 5, 10 or 30 minutes overrides both. Saved non-preset values appear as seconds. Changing a delay does not restart the countdown. Manual timers, explicit leases and the 10-minute restart guard remain separate.

![Agents](../assets/agents.png)

## Health

Opening Health checks local configuration in the background. **Run check** refreshes it and, when possible, asks the bundled Codex runtime about approval. **Configured** means matching commands; **Trusted** means Codex approves them. For **Awaiting approval**, review **Settings → Hooks** in Codex. **Verified working** requires a work hook this run, or observed work for built-in tracking. It does not guarantee delivery of every event. **Open** shows presence only. [Diagnose an integration](INTEGRATIONS.md#check-an-integration).

![Health](../assets/health.png)

## History

Opening History or pressing **Refresh** loads a local snapshot of the last 24 hours. Select an event with the mouse or arrow keys to see its full detail below the table. The newest entries come first. The prior recorded request is context, not a diagnosis of the cause. Windows may omit a reason, and unavailable, limited or rotated records leave gaps. The table is separate from the read-only activity list.

![History](../assets/history.png)

## Settings

- **Appearance:** Use Windows setting (default), Light or Dark. Changes apply immediately and persist without changing agent modes, timers or the Windows theme. If the Windows app-color preference cannot be read, System falls back to Light. High contrast overrides all three choices.
- **Keep the screen on while protected:** affects the display request, not whether the PC itself stays awake.
- **Start AgentLatch when I sign in:** starts agent monitoring automatically. Manual override remains Off after a Windows restart until you enable it again.
- **Show status notifications:** controls routine wake-state alerts. Protection failures still alert.

Each preference uses a standard Windows checkbox with a clear label and explanation. Checked means enabled. Windows owns checked/focus/disabled states, keyboard activation and accessibility. **Diagnostic history** opens the local bounded log. **Repair integrations…** is intentional maintenance, not required first-run setup. Neither runs just by visiting Settings.

![Settings](../assets/settings.png)

## Reports and troubleshooting

If work ended but protection continues, check Overview for a manual override, another source, a release countdown or the separate restart window.

Idle Claude Tasks mode displays first-hook guidance if the integration is expected but no hook has ever been received. A historical received-hook marker does not prove that every current session/background worker is being observed.

On **Settings**, **Save status report…** exports a local JSON snapshot with aggregate state and native power errors. A native Save dialog lets you choose a destination and confirm replacement. It does not export chats, paths, task labels, IDs or raw logs, and nothing is uploaded. See [status report details](STATUS-REPORT.md). The dialog follows Windows' own appearance.

## Keyboard and tray behavior

Use Tab/Shift+Tab between interactive controls, Ctrl+Tab/Ctrl+Shift+Tab between pages, arrow keys on tabs/dropdowns, Space for checkboxes, and Enter/Space for focused buttons. The read-only activity list is skipped by Tab; use its mouse wheel or scrollbar. Closing the main window keeps monitoring in the tray; right-click the tray icon and choose **Exit** to end the process/power request, while preserving a manual choice only for later launch within the same Windows session.

The preferred client is 680 × 556 logical pixels, with a 600 × 500 minimum. Resize or maximize it using the native Windows frame. The activity list gains a normal vertical scrollbar when needed; the whole window does not become a scrolling page. Keyboard focus and hover/press/disabled states remain visible on interactive controls in both themes.

## Capture provenance and validation

The documentation images are off-screen native-control renders with illustrative test activity. They use the same renderer and child windows as the visible UI; their sources are examples, not evidence of completed provider tasks. The `--export-ui-screenshots` command can separately export current live state without changing the visible page or settings.

Export creates only a hidden `WS_EX_NOACTIVATE` capture window and never changes the visible page, input focus, mouse, keyboard, or system power plan. Output stays local until a user explicitly publishes it. Review any custom external-lease labels, signal times and cached history before sharing.

Automated tests cover page visibility, mode mapping, native control/window styles, every activity row, rejected row selection, scroll preservation, checkbox state, no More/duplicate header, three client sizes and no horizontal scrolling. Both themes exercise layout/font scales at 96/120/144/168/192 DPI, creating 350 timed, indefinite, idle, error, long-list, mixed-source and unclassified background fixtures. Tests do not move visible windows between monitors or qualify real DWM rendering on every monitor. System-owned menus and message boxes retain Windows' own appearance.

Light controls use Windows drawing; dark controls keep native behavior while painting a consistent dark palette, including table headers and scrollbar surfaces. Labels match the pane background and dropdowns retain explicit accessible names. Hidden tests cover selected themes/modes, persistence, text contrast, full corner painting, native frame styles and dark custom-hours validation. The exporter paints panes back-to-front and can restore omitted hidden dropdown text from its actual value.

`scripts/capture-dashboard.ps1 -Theme Light` or `-Theme Dark` exports a theme-specific hidden clone from the same live state without changing the visible theme or saved preference. Exports show only the app's client area, not Windows' DWM title bar. Theme-forced screenshots show the clone's appearance selection, not necessarily the user's saved choice.

These checks establish UI structure/rendering, not overnight or provider-specific lifecycle qualification. They do not activate a visible window or send mouse/keyboard input.

A separate repaint regression uses a never-activated test desktop to exercise real paint DC clipping, tab changes and container-only redraws. It reproduced the blank Manual override frame before the sibling-clipping fix; image exports alone did not reproduce that live repaint ordering. No test switches the user's input desktop or sends input.
