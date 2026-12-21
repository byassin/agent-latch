<p align="center">
  <img src="assets/agent-latch.svg" width="112" alt="AgentLatch icon">
</p>

<h1 align="center">AgentLatch</h1>

<p align="center"><strong>Your agents run. Your PC stays awake.</strong></p>

AgentLatch is a lightweight, open-source Windows tray app that prevents idle sleep while AI agents work—or whenever you explicitly need your PC to stay awake. It understands concurrent agents, exposes every active reason, and lets normal Windows sleep behavior return after the final source, manual session, and safety grace finish.

**New in 0.7.3:** AgentLatch can now protect background replies you switch away from before they start, when the sidebar reports work. [Download the Windows installer](https://github.com/byassin/agent-latch/releases/latest) · [What changed](CHANGELOG.md)

**Background** means a known ChatGPT conversation is still reporting work. **Safety hold** means the app stopped exposing that reply, so AgentLatch is protecting it temporarily. **Unclassified** means the OpenAI app reports work but does not say which provider is responsible. [What the checks cover](docs/REVIEW.md).

Existing tracking modes and the global delay carry over. New per-agent delays start on **Default**.

<p align="center">
  <img src="assets/dashboard.png" width="620" alt="AgentLatch Overview with activity-first layout and compact manual override">
</p>
<p align="center"><sub>AgentLatch 0.7.3 · Native controls rendered off-screen with illustrative data.</sub></p>

## A compact Windows utility

AgentLatch has five tabs, with protection status always visible:

- **Overview:** a read-only live activity list shows each source, signal and status. Rows are not selectable and there is no details pane. Manual protection has explicit On/Off status, a visible duration selector, and Start/Update duration/Stop controls in its own separate group.
- **Agents:** choose Tasks only, While open or Off, then set how long to wait after work stops. Overrides apply to detected work and lifecycle hooks.
- **Health:** check hook configuration, Codex approval and live signals separately. **Verified working** requires observed work in this monitor run.
- **History:** compare the last 24 hours of Windows sleep and resume events with local protection changes. Select a row to read its full explanation.
- **Settings:** choose screen behavior, launch at sign-in, and notifications; save a privacy-minimized status report, open diagnostics or repair integrations when needed.

AgentLatch uses native Windows controls. Its preferred client is 680 × 556 logical pixels. **Settings → Appearance** offers System, Light and Dark without changing Windows' theme; high contrast takes priority. Use **Tab / Shift+Tab** between controls and **Ctrl+Tab / Ctrl+Shift+Tab** between pages. Closing leaves monitoring in the tray; right-click the tray icon and choose **Exit** to quit. See the [interface guide](docs/INTERFACE.md) and [manual/activity walkthrough](docs/UI-UPDATE.md).

<details>
<summary>Agents, Health, History and Settings</summary>

![Agents tab with explicit per-provider dropdowns](assets/agents.png)
![Integration health and latest local signals](assets/health.png)
![Sleep history and protection changes](assets/history.png)
![Settings with appearance selection and clearly labeled native checkboxes](assets/settings.png)

</details>

<details>
<summary>Light appearance</summary>

![Overview in Light appearance](assets/light/dashboard.png)
![Agents in Light appearance](assets/light/agents.png)
![Health in Light appearance](assets/light/health.png)
![History in Light appearance](assets/light/history.png)
![Settings in Light appearance](assets/light/settings.png)

</details>

## Why AgentLatch

- **Agent-aware:** watches ChatGPT, Codex, Claude Code, Cursor, OpenCode, and Google Antigravity/Gemini CLI.
- **Concurrent work:** sessions and background workers keep separate reasons. When the desktop app identifies the ChatGPT surface, it can count alongside Codex. An unidentified unified response protects the PC but is not counted twice against an active Codex task.
- **Your choice of precision:** set every provider independently to **Tasks**, **Open**, or **Off**.
- **Task-first by default:** the unified OpenAI app's response state, Codex lifecycle records, and provider hooks track actual work; conservative CLI activity detection is the fallback.
- **Open when you want it:** presence mode deliberately latches while the selected app or CLI is merely running.
- **Restart-safe:** a protected agent disappearing gets a fixed ten-minute restart grace, covering brief app update/restart gaps without latching forever.
- **Manual when you need it:** keep awake until Windows restarts, choose a quick duration, or enter 1–168 hours. Manual protection survives app-only restarts but resets after a Windows restart.
- **Transparent:** the dashboard shows exactly what is keeping the machine awake and why.
- **Self-healing:** a zero-CPU watchdog restarts AgentLatch after an abnormal exit, with a bounded restart-loop guard.
- **Verifiable:** the dashboard distinguishes a detected latch from a Windows-accepted sleep-protection request, and History shows available power transitions alongside Windows events.
- **Native and private:** one Win32 executable, no account, no service, no telemetry, and no administrator rights.

AgentLatch uses a Windows power request. **Sleep protection is on** means Windows accepted `PowerRequestSystemRequired`; **Sleep protection needs attention** means the request failed and AgentLatch is retrying. The tray/diagnostic states remain PROTECTED and ERROR. It does not jiggle the mouse, synthesize keystrokes, change the system power plan, or prevent a user-initiated shutdown or sleep.

## Provider support

| Provider | Tasks mode | Open mode | Lifecycle hooks |
|---|---|---|---|
| Codex | Task lifecycle, response indicator, hooks or CLI activity | Unified desktop app or CLI | Local tasks and subagents |
| ChatGPT | Recognized replies and matched background work | Unified desktop app | No hook required |
| Claude Code | Managed session/worker hooks; CLI activity for portable installs | Desktop app or CLI | Foreground work, subagents, and in-flight background tasks |
| Cursor | Hooks + agent CLI activity | Cursor IDE or agent CLI | Agent and subagent events |
| OpenCode | CLI activity | CLI process | External lease API |
| Google Antigravity / Gemini CLI | Antigravity hooks + CLI activity | Antigravity app or Gemini CLI | Antigravity conversations |

In **Tasks** mode, opening an Electron app alone never latches the computer. ChatGPT and Codex have separate activity rows and release timers. On upgrade, ChatGPT inherits the previous Codex mode and delay. In **While open**, both can see the same Windows app, even if only one kind of conversation is open.

Claude foreground work and workers are tracked separately: `Stop`/`SubagentStop` background snapshots replace the outstanding worker set, the last worker finishing clears its protection, and `SessionEnd` clears that session's descendants. Creating a to-do task alone does not latch. Verified native Claude process ownership keeps long-running work protected and removes it when that process exits; when ownership cannot be verified, a fixed 30-minute event lease is the fallback. Idle notifications clear foreground protection without dropping known background work.

Detector activity is sampled every two seconds and retains a three-minute safety grace by default while the provider remains open. Ongoing CPU/I/O fallback activity is labeled **Process activity**, not a task-completion estimate or a release countdown. **Releasing in…** appears only after that activity stops; fresh activity changes it back to activity. If a protected provider disappears, a separate fixed ten-minute restart grace covers its return. Turning a provider **Off** cancels its automatic protection immediately. Choose each provider's mode from its dropdown on the **Agents** tab; changing tabs never changes a tracking mode. No detector can guarantee correct state if a provider stops emitting lifecycle events; see [Claude integration limitations](docs/INTEGRATIONS.md#claude-code).

## Choose a delay and check overnight protection

1. In **Agents**, leave a provider on **Default** for the global detector delay (initially 3 minutes) and 5 seconds after the last hook. Choose 30 seconds or 1, 3, 5, 10 or 30 minutes to override both. For example, use 30 seconds for ChatGPT, 1 minute for Codex and 5 minutes for Claude Code. Restart recovery and manual timers are independent.
2. In **Health**, click **Run check**. **Configured** means the local commands match; **Trusted** means Codex approves them. For **Awaiting approval**, review the AgentLatch commands in **Codex → Settings → Hooks** (or `/hooks` in the Codex CLI). Only approve commands you trust. Run a fresh task to confirm delivery. Use **Settings → Repair integrations…** for missing or broken entries, not to grant approval.
3. In **History**, click **Refresh** and look for Sleep or Standby. Compare the last recorded request with Windows' reported reason. Entries are newest first, in local time. Missing logs, rotation or an unavailable System channel can leave gaps. A prior successful request is not proof of uninterrupted protection.

## Manual keep-awake and overnight use

On **Overview**, under **Manual override**, choose **Until Windows restarts**, a quick duration (1, 2, 4, 8, 12, or 24 hours), or **Custom hours** and enter 1–168 whole hours. Click **Start** once: the status immediately becomes **On**, with inline confirmation. No second action is required. While On, **Update duration** stays disabled until you choose a different valid duration; reverting the choice disables it again. The tray also has a quick-duration menu. The countdown is the actual manual session time remaining—not an estimate of agent completion.

Manual protection stays active even if every agent closes or updates. **Update duration** replaces the existing manual session starting now and confirms the change inline; merely editing a duration does not change its deadline. Invalid input disables Start/Update duration, not Stop. **Stop** cancels only manual protection, leaving agent monitoring and any other protection reasons running. Keeping the screen on remains an independent switch on **Settings**; it is not needed to keep the PC awake.

**Restarting Windows clears manual override**, including any remaining timed session. You must enable it again after restarting. Automatic agent monitoring still starts normally if launch at sign-in is enabled.

Restarting/updating only AgentLatch restores the manual session within the same Windows registry-hive lifetime; a timed session retains its original end instead of starting a fresh full-length timer. Choosing **Exit** releases protection while AgentLatch is not running, but does not erase that same-session choice. **Stop** cancels it. Sleep/hibernate alone does not unload this session state; signing out can also clear it when Windows unloads the user registry hive. Upgrading from the old permanent format intentionally starts manual override Off once, because the old value cannot establish which boot enabled it.

For overnight work, choose a manual duration covering the night or **Until Windows restarts**. Automatic restart grace covers only ten minutes, and an agent update can interrupt the agent's own work even when Windows stays awake. No mode prevents forced restarts, power loss, explicit Sleep/shutdown, or critical system actions.

## Install

1. Open the [latest GitHub release](https://github.com/byassin/agent-latch/releases/latest).
2. Download the x64 setup executable for an Intel or AMD Windows PC, or the ARM64 setup executable for a Windows on Arm PC.
3. Double-click the setup executable.
4. Choose whether AgentLatch should start with Windows, then select **Install**.

Setup installs AgentLatch for the current user without an administrator prompt, creates normal Start menu and Windows uninstall entries, replaces an older running copy cleanly, and launches the new version. If AgentLatch later exits abnormally, a companion watchdog restarts it automatically; choosing **Exit** remains final. The exact stable version is always visible beside the AgentLatch name in the dashboard and in the window title.

Codex, Claude Code, Cursor, and Google Antigravity lifecycle integrations are installed automatically. Existing provider configuration is preserved, duplicate entries are avoided, and a timestamped backup is made before a changed JSON file is written. Claude Code hooks use its shell-free executable-and-arguments format, avoiding command-line quoting problems and returning AgentLatch's process status directly. The Windows uninstaller removes only AgentLatch's own integration entries.

For regular ChatGPT in **Tasks only**, keep the sidebar expanded. You can switch away before a reply starts if AgentLatch has recognized that idle chat and the same row remains accessible. With **both ChatGPT and Codex in Tasks only**, repeated work in a ChatGPT project or a new Working transition in Recents can also protect the PC under **OpenAI · background activity** for up to 10 minutes when neither provider already covers it. This is not a confirmed ChatGPT task. A collapsed sidebar or an app that exposes no activity can still hide replies. Use **While open** or a manual override for unattended work with no reliable signal. [Verify both agents](docs/INTEGRATIONS.md#verify-both-sources).

Windows may display a SmartScreen warning until project releases are Authenticode-signed.

### Verify a download

Each release includes a `.sha256` sidecar beside every setup executable and a combined `SHA256SUMS.txt`. Compare the installer hash with either published value before running it:

```powershell
$installer = Get-Item .\AgentLatch-Setup-*-x64.exe
Get-FileHash $installer.FullName -Algorithm SHA256
Get-Content "$($installer.FullName).sha256"
```

Replace the version and architecture in those filenames with the asset you downloaded.

## Command-line lease API

Any local tool can acquire a renewable latch:

```powershell
AgentLatch.exe --acquire --id build-42 --source external --label "Release build" --detail "ARM64 package" --ttl 900
AgentLatch.exe --release --id build-42
```

Leases are local to the signed-in Windows session, fields are bounded and sanitized, and TTLs must be 1–86,400 whole seconds (default 1,800; invalid duration returns 3). Repeating `--acquire` with the same ID renews that lease. A provider tag does not tie an explicit lease to its automatic tracking mode. IDs must be 1–191 characters without control characters; missing/malformed IDs fail instead of being silently truncated. Release of an already-stopped app succeeds without starting it. Delivery failures to a running app return 5 rather than false success. Unknown/duplicate options and mixed primary commands return 2; quoted option-looking label/detail values are data, not commands.

Other commands:

```text
--show           Open the dashboard
--quit           Exit the background app
--self-test      Run the built-in core tests
--hook PROVIDER  Accept one lifecycle event as JSON on stdin
```

Manual protection also supports `AgentLatch.exe --keep-awake --hours 8`, `AgentLatch.exe --keep-awake --indefinite`, and `AgentLatch.exe --stop-keep-awake`. These control the same saved manual session as the dashboard, not a separate external lease. Invalid/missing hours return exit code 2; a successful local delivery returns 0.

## Protection health and diagnostics

After detected work ends, Overview shows a **release grace** reason and a **Releasing in…** countdown during the default three-minute detector grace. Agents shows the remaining delay for each finishing provider. When only delays remain, the heading shows the last deadline. This counts as one protection reason, never as multiple running tasks. Fresh work resumes normal task counts; otherwise the detector latch releases when the countdown expires. Desktop Codex app servers and sandbox helpers do not renew this timer merely by doing background CPU or I/O work. **While open** instead shows **App open · keeping awake** when the provider is present.

When a protected provider disappears, **restart grace** shows a separate fixed ten-minute countdown and Agents describes it as **Waiting for restart**. It applies in **Open** mode, or in **Tasks** mode when protection was observed just before the process disappeared. An idle Tasks-mode app does not arm it. AgentLatch cannot distinguish an intentional close from an update, so both use the same bounded grace. The app returning clears restart grace and normal mode rules take over; repeated missing-process scans do not extend it. Switching the provider **Off** cancels it. Independent hook leases and manual sessions may still hold protection after a grace ends.

With **Default** selected, the final hook release also gets five seconds of settling grace, covering an updater sending SessionEnd immediately before the process disappears. Ordinary hook completion can therefore remain protected for roughly five seconds even without further work; expiry is processed on the next two-second reconciliation tick. An explicit per-agent delay replaces that five-second window.

The dashboard has three explicit system states:

- **Ready when your agents are** (READY in the tray) — no work is latched and normal Windows sleep policy applies.
- **Sleep protection is on** (PROTECTED) — one or more latches are active and Windows accepted the system keep-awake request.
- **Sleep protection needs attention** (ERROR) — work is active but Windows rejected the request; AgentLatch shows the error, alerts once, and retries every reconciliation cycle.

Lifecycle-hook rows show **Active** (or a concurrent active count). Their renewable safety timeout is not an estimate of task completion. A **Releasing in…** countdown describes detector, hook or restart grace; manual timers show their actual time remaining. The activity count describes agent/custom sources, not task totals: one row can contain several concurrent tasks. The built-in manual override is shown only in its separate group, not duplicated in the activity list. Custom requests remain visible, including external leases using the `manual` source key. The read-only list exposes every row through scrolling; unchanged refreshes preserve scroll position. Clicking rows does not select them or open details.

Use **Open diagnostic history** in the tray menu to inspect the bounded local event log. It contains timestamps, AgentLatch version and process ID, active latch counts and provider names, Windows error codes, detector release reasons, restart-grace transitions, and manual-session starts/stops/expiry. It never contains prompts, responses, workspace paths, terminal output, or conversation content. The current and previous log are each capped at 512 KiB.

### Screenshots without desktop control

`AgentLatch.exe --export-ui-screenshots C:\path\to\captures` exports `dashboard.png`, `agents.png`, and `settings.png` from one current state snapshot. It renders the real native controls in a hidden, non-activating window: no mouse/keyboard input, visible tab switch, desktop capture, or focus change. The developer wrapper is `scripts/capture-dashboard.ps1`. Exports reflect current provider settings and labels; review them before publishing. This is a UI capture, not an independent power-policy or overnight qualification test.

### Shareable status reports

Use **Settings → Save status report…** or `AgentLatch.exe --export-status C:\Reports\AgentLatch-status.json` (an existing folder and a new absolute `.json` filename). The report contains version/time, provider modes and aggregate counts, manual state, global and per-agent release delays, native errors and actual system/display request flags. It omits prompts, responses, labels, session/worker IDs, file paths and raw logs. No report is uploaded automatically. Review it before sharing.

CLI status export never starts a stopped app: exit 4 means no running instance, 5 means export/delivery failed, and 2 means invalid input. Existing files are not overwritten by CLI; the GUI explicitly asks before replacement. A report is a current snapshot, not a sleep-history or effective-power-policy guarantee. See the [report guide](docs/STATUS-REPORT.md).

## Build from source

Requirements:

- Windows 10 (version 1809 or newer) or Windows 11
- Visual Studio 2022 Build Tools with Desktop development with C++
- CMake 3.24 or newer
- Inno Setup 7 when building the Windows setup executable

```powershell
git clone https://github.com/byassin/agent-latch.git
cd agent-latch
.\scripts\build.ps1
```

The x64 build script runs the executable's self-test before reporting success. CI also compiles ARM64.

Build the setup executable after compiling AgentLatch:

```powershell
.\scripts\build-installer.ps1 -Executable .\build-x64\Release\AgentLatch.exe -Version 0.7.3
```

## Design principles

- A wake reason is a lease, never an unexplained global switch.
- The display is allowed to turn off by default while the system stays awake.
- Routine wake-status notifications can be disabled; a protection failure still raises one critical warning per failure episode.
- Unexpected process exits restart automatically, while a normal tray Exit remains final.
- Dashboard settings explain the difference between PC wake protection, keeping the screen on, and launching AgentLatch at Windows sign-in.
- Every automatic path has a timeout or observable process state.
- Manual indefinite protection is an explicit user choice, visibly labeled and independently stoppable.
- Provider integrations are additive and editable; existing hook configuration belongs to the user.
- Normal Windows sleep behavior returns when the last latch releases; activity and restart grace are bounded, while a manual session follows the duration you chose.

Read [Interface guide](docs/INTERFACE.md), [Architecture](docs/ARCHITECTURE.md), [Privacy](docs/PRIVACY.md), and [Contributing](CONTRIBUTING.md) for more.

## License

AgentLatch is available under the [MIT License](LICENSE).
