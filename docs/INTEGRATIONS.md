# Agent integrations

AgentLatch gives every provider one of three modes:

1. **Tasks** (default) latches only for active unified-app responses, native Codex lifecycle state, lifecycle-hook work, or conservative agent CLI activity when no authoritative managed integration exists.
2. **Open** latches whenever the selected app or CLI process exists.
3. **Off** ignores that provider and releases its automatic latches.

The unified OpenAI app has two independent rows. **Codex** uses task records, lifecycle hooks and recognized response controls. **ChatGPT** uses regular chat controls, never Codex files or CLI activity. On upgrade, ChatGPT inherits the prior Codex mode and delay if no ChatGPT preference is present. Both **While open** rows can see the same desktop app. CPU/I/O from an Electron shell is never evidence of a task.

## Check an integration

1. Open **Health** to check the local hook files. **Run check** also asks the packaged Codex runtime for the approval status of matching AgentLatch commands when the desktop app is open. It never issues a prompt, grants approval, invokes a hook or requests wake protection.
2. **Configured** means local entries match. **Trusted** means Codex reports them approved. **Awaiting approval** means at least one entry needs review. If trust is unavailable, open the desktop app and try again. **Built-in** is normal for ChatGPT and OpenCode.
3. Check the times alongside the status. **Hook** records an incoming lifecycle signal; **Task**, **Reply**, **Process** or **Open** is a separate detection. These times reset when AgentLatch restarts. **No signal yet** is normal before activity. **Tracking off** means that agent's automatic protection is disabled.
4. **Verified working** means AgentLatch has observed work from that integration since startup: a work hook, a recognized ChatGPT reply or OpenCode activity. A Codex task detected from its files is not proof of hook delivery. The status is not a guarantee about future tasks or every event.

The check looks for the expected 9 Codex, 15 Claude Code, 8 Cursor and 3 Antigravity events. **Incomplete** can mean a stale command, mismatched arguments, a duplicate or a missing event. For **Missing** or **Incomplete**, repair only integrations you use, then restart the affected agent session. **Disabled** means a supported configuration flag blocks hooks. For **Check file** or **Check path**, check access, JSON and the installation path. Only local, non-linked, non-offline user files up to 2 MiB are checked. For **Custom home**, review the provider's active profile: the check does not follow a nonstandard `CODEX_HOME` or `CLAUDE_CONFIG_DIR`.

## Installing hooks

The normal AgentLatch setup executable configures supported hooks automatically when the default user profiles and installation path are compatible. Provider-side approval may still be needed.

To update all supported hooks, use **Settings → Repair integrations…**, the tray's **Repair or update agent integrations** command, or the script below:

```powershell
.\scripts\install-integrations.ps1 -AgentLatchPath "C:\path\to\AgentLatch.exe"
```

Install only selected providers:

```powershell
.\scripts\install-integrations.ps1 `
  -AgentLatchPath "C:\path\to\AgentLatch.exe" `
  -Provider Codex,Claude,Cursor,Antigravity
```

Preview changes with PowerShell's `-WhatIf`. Remove only AgentLatch's entries with `-Uninstall`:

```powershell
.\scripts\install-integrations.ps1 `
  -AgentLatchPath "C:\path\to\AgentLatch.exe" `
  -Uninstall
```

The setup executable and repair script both:

- parse and preserve the existing JSON object;
- replace stale AgentLatch commands from older installation paths;
- append only missing AgentLatch commands;
- write no duplicate entries when run again;
- create a timestamped sibling backup before every changed file;
- write through a temporary file; and
- never require administrator rights.

The Windows uninstaller uses the recorded integration root. If the marker is missing or malformed it skips hook cleanup; use the explicit removal command above with the intended configuration root.

Restart affected agent sessions after changing hooks. ChatGPT response tracking and native Codex lifecycle detection do not depend on those hooks.

## OpenAI desktop and Codex CLI

Configuration: `%USERPROFILE%\.codex\hooks.json`

In **Tasks only**, AgentLatch checks the packaged `OpenAI.Codex` app for recognized Send/Stop controls, including the newer neutral Stop button. A supported composer label (for example, **Ask ChatGPT** or **Work with Codex**) or product document can distinguish regular chat from Codex. A titled but unidentified response is a Codex fallback, never a second ChatGPT latch. No conversation text is needed. A hidden chat, unrecognized language, UI change or stale sample can result in `unavailable`.

**Background replies.** Leave the sidebar expanded. A recognized regular chat can start working after you switch away, even if AgentLatch saw only its idle Send control. The same sidebar row must remain accessible. **Background** means a matched hidden reply is reporting work. Two idle checks end it and normal release timing applies. If the reply disappears without a finish signal, **Safety hold** runs from the last positive sample. Under **Default**, the limit is the longer of 10 minutes and the global delay; an explicit ChatGPT delay replaces it. A continuously hidden chat can be followed for one hour from its last visible identification.

**When the reply started out of view.** Set **both ChatGPT and Codex to Tasks only**. If a ChatGPT project reports work, or a Recents row changes from idle to Working, two consecutive busy scans can provide protection even without a recognized composer. **OpenAI · background activity** appears as **Unclassified** only if neither agent already protects the PC. The fallback ends when the signal stops or goes stale, with no extra grace, and is capped at 10 minutes from first evidence. It is not proof that a specific provider is running. Local Codex project rows and generic Recents rows already busy at startup do not qualify. If the app hides all relevant controls, use **While open** or a manual override.

Codex lifecycle discovery runs every five seconds; watched files are sampled on normal monitor ticks. `task_started` / `turn_started` activate a file. `task_complete`, `turn_complete` or `turn_aborted` finish it. A recognized ChatGPT reply can stay active as Codex enters release grace, and vice versa. Use **While open** or manual protection for unattended work without a reliable local indicator.

**Why one task may have two signals.** A Codex session can publish a hook and a matching rollout. AgentLatch uses the session UUID in memory to count one task while keeping both protection paths. A parent-reported worker and tool hooks from that same worker also count once. A different session or a distinct worker counts separately. When both sources enter grace, only the later release deadline is shown.

Codex desktop app servers, execution servers, and sandbox helpers are presence-only even when their executable is installed under `%LOCALAPPDATA%\OpenAI\Codex\bin` rather than inside the Windows app package. Ownership is followed through intermediary processes so descendant helpers cannot renew task protection from background CPU or I/O. A separate standalone Codex CLI retains conservative process-activity detection.

Local Codex hooks cover session start/end, prompts, tools, subagent start/stop, Stop and Interrupt. Prompt turn IDs protect a newer turn against a late interruption. Ending the whole session clears its orphan worker hooks. Interrupt and SessionEnd use three-second timeouts. Review configured commands when Codex asks for trust; local command hooks do not cover cloud orchestration. The installer uses a bare command for plain Windows paths or a quoted path through `cmd.exe` for spaces. Paths with shell expansion characters may require relocating the installation.

### Verify both sources

1. In Codex **Settings → Hooks**, inspect the AgentLatch commands ending in `--hook codex`. Approve only entries you trust. In the Codex CLI, use `/hooks`; it is not a chat prompt. [OpenAI’s hook review guide](https://learn.chatgpt.com/docs/hooks#review-and-trust-hooks) explains why modified commands may require fresh approval. AgentLatch preserves matching definitions in place on upgrades.
2. Select **Tasks only** for both agents and choose different delays, such as 30 seconds for ChatGPT and 1 minute for Codex. Run **Health → Run check**, then start a fresh Codex task. Look for a new **Hook** time and **Verified working**, not just a task row.
3. Keep the sidebar expanded. Start a regular chat and wait for **ChatGPT response** on Overview. Switch back to Codex while the reply is streaming. Watch for **Background**, or **Safety hold** if the app stopped exposing the row. After the reply and release delay, only the Codex task should remain. Repeat in the other order to check both release paths.
4. For troubleshooting, save a [status report](STATUS-REPORT.md). Compare `codex` and `chatgpt` by key. `hook_activity_this_run` distinguishes a recent monitor run from an old saved `hook_seen` marker. An idle or unavailable composer does not invalidate a running background Codex task.

AgentLatch accepts Codex hook JSON on standard input:

```text
C:\path\to\AgentLatch.exe --hook codex
```

Codex CLI also has conservative process-activity detection as a fallback. See the official [Codex hooks reference](https://learn.chatgpt.com/docs/hooks).

## Claude Code

Configuration: `%USERPROFILE%\.claude\settings.json`

Configured events include prompt submission, individual/batched tool use and tool failure, subagent start/stop, task creation/completion, teammate idle, notifications, stop failure, interruption, session end, and normal stop. Session and `agent_id` fields give concurrent executing Claude work independent latches. `TaskCreated` is deliberately not an acquisition signal: a planned to-do is not necessarily running.

Claude includes an in-flight `background_tasks` summary on `Stop` and `SubagentStop` when shell work, subagents, monitors, workflows, teammates, cloud sessions, or MCP tasks are still running. AgentLatch reconciles worker IDs, short types and terminal status from this parent-session summary instead of retaining a duplicate aggregate session latch. The final worker's completion/empty summary clears background protection; `SessionEnd` clears all descendants of that exact session. Child tool activity renews that worker, not the foreground parent, and late post-tool events cannot recreate completed work. `TaskCompleted` retires a matching worker but does not stop unrelated foreground work. Subjects, descriptions, commands, model output and transcript content are ignored.

Native Claude hooks attach the owning `claude.exe` PID and creation time. A matching live owner prevents a long-running tool/model call from expiring merely because 30 minutes passed; process exit removes its session on reconciliation. If ownership cannot be determined (for example an older Node-hosted CLI) or queried, protection instead uses a fixed 30-minute fallback from the latest activity event. The `Notification` hook clears foreground work on `idle_prompt` and recognizes actual `quota_auto_resume_fired` continuations. Scheduled or stale continuations are not activity. `Interrupt` (Claude Code 2.1.335+) retires the interrupted foreground while preserving workers. Where prompt IDs are provided, a stale terminal event cannot release a newer prompt. Older versions can lack this event. Hooks remain necessary: a missed completion and missed idle notification can leave state stale while the owner is still alive. An unmatched task completion does not renew the fallback deadline. These limitations are why shortening all leases is not a safe replacement for lifecycle tracking. See the official [Claude hook reference](https://code.claude.com/docs/en/hooks).

AgentLatch installs Claude commands using Claude Code's shell-free executable-and-arguments form:

```json
{
  "type": "command",
  "command": "C:\\path\\to\\AgentLatch.exe",
  "args": ["--hook", "claude"],
  "timeout": 5
}
```

Claude invokes the executable directly, so Windows paths containing spaces do not depend on PowerShell or Git Bash quoting, and Claude receives AgentLatch's process exit code directly. Repairing integrations automatically replaces both the older quoted shell command and manually repaired bare-path variants.

For a normal setup installation, these managed hooks are authoritative in **Tasks** mode. AgentLatch does not treat CPU or I/O from Claude's surviving transient daemon, background PTY host, or resumed helper processes as proof that a task is still running. **Open** mode still latches on Claude process presence. Portable copies without managed hooks retain conservative Claude CLI activity detection as a fallback; run the integration installer to opt into precise lifecycle behavior.

See the official [Claude Code hooks documentation](https://code.claude.com/docs/en/hooks).

The native Claude desktop app is intentionally treated as presence-only. It can latch in **Open** mode, but it is never mistaken for an active Claude Code task.

## Cursor

Configuration: `%USERPROFILE%\.cursor\hooks.json`

AgentLatch uses Cursor's version 1 hook format for prompt, tool, response, stop, and subagent events:

```text
"C:\path\to\AgentLatch.exe" --hook cursor
```

Hook availability varies across Cursor surfaces and versions. The Cursor IDE is recognized in **Open** mode, while **Tasks** mode uses lifecycle events and activity from the separate Cursor agent CLI when present. See Cursor's official [hooks documentation](https://cursor.com/docs/hooks).

## Google Antigravity

Configuration: `%USERPROFILE%\.gemini\config\hooks.json`

AgentLatch installs one namespaced global hook definition and preserves every unrelated Antigravity customization. `PreInvocation` acquires the conversation latch, `PostInvocation` renews it, and `Stop` releases it only when Antigravity reports `fullyIdle: true`. A stop with background work still running keeps a bounded lease.

```text
"C:\path\to\AgentLatch.exe" --hook antigravity --event PreInvocation
```

The installer creates a timestamped backup before changing the global Antigravity hook file. See Google's official [Antigravity hooks documentation](https://www.antigravity.google/docs/hooks).

## OpenCode and Gemini CLI

AgentLatch detects activity in these CLI process trees. Tools can add precise lifecycle support through the generic lease API:

```powershell
AgentLatch.exe --acquire --id my-session --source opencode --label "OpenCode task" --ttl 1800
AgentLatch.exe --release --id my-session
```

Supported source keys are `codex`, `claude`, `cursor`, `opencode`, `gemini`, `antigravity`, `manual`, and `external`.

## Lease behavior

On the **Agents** tab, explicit **Tasks only**, **While open**, and **Off** dropdowns map to the internal Tasks, Open, and Off modes. Rows no longer cycle through modes when clicked. Switching tabs never changes integration or detection settings.

Use each agent's **Release delay** in **Tasks only** mode:

| Selection | After the last activity sample | After the final hook completes |
|---|---|---|
| **Default** | **Default release delay** (3 min initially) | 5 sec |
| **30 sec**, **1 min**, **3 min**, **5 min**, **10 min**, **30 min** | Selected interval | Selected interval |

For example, give ChatGPT a 30-second delay for brief chats and Claude a five-minute delay between tool runs. Codex has its own delay. A change adjusts an existing countdown from the original activity or completion time; a shorter interval may end it immediately. Fresh work can start another countdown. Choosing **Default** restores both source-specific defaults. These delays do not limit running tasks, change **While open** behavior or shorten restart, manual or external leases.

- Native detector state is refreshed every two seconds; Codex lifecycle files are rediscovered every five seconds.
- Detector activity retains a 180-second safety grace by default while the provider remains open. A protected provider disappearing, including during a release countdown, receives a separate fixed ten-minute restart grace in Open mode, or Tasks mode if protected work was just observed. Both intentional closes and updates receive this bounded grace. A returning process clears it; repeated missing-process scans do not extend it. Switching a provider **Off** cancels its automatic protection immediately.
- During release or restart grace, individual sources show countdowns rather than task estimates. Several independent sources can coexist for one provider. The overall countdown appears only when all remaining sources are expiring grace periods. Another task or a manual session can continue protection.
- Generic hook leases and unverified-owner Claude state default to 30 minutes from useful lifecycle activity. A verified live Claude owner can retain lifecycle protection beyond 30 minutes. Completion, session end, idle-prompt notification or owner exit releases the corresponding state. Missing completion/idle events can leave stale protection while that owner remains alive.
- That timeout is crash recovery, not a task-duration prediction. Hook rows show **Active** or an active instance count; detector and restart grace display release countdowns. Manual timers display the actual manual session time remaining.
- External leases default to 30 minutes and accept an explicit whole-second TTL of 1–86,400. Zero is rejected.
- A stop event releases its matching hook session or subagent immediately. Releasing the final provider hook adds the settling delay above so an event just before updater-driven process removal cannot briefly drop protection. An independent detector, restart grace, or manual session may continue holding protection.
- Disabling a provider in the dashboard removes that provider's automatic and hook latches immediately.
- Manual keep-awake is independent of provider integration and Off settings. Select **Until Windows restarts** or 1–168 hours from the dashboard or tray; Stop cancels only the manual session. Both timed/unlimited overrides reset after a Windows restart. App-only restarts/updates preserve the same-session choice, while automatic leases do not. The CLI's `--indefinite` option still means no clock deadline, not survival across a Windows restart.

## Diagnosing a missed latch or sleep

Check **Overview**. **Ready when your agents are** means no active source was detected. **Agent tracking is off** means only manual or explicit leases can protect the PC. **Sleep protection is on** means Windows accepted the system keep-awake request. A final release countdown is conditional on no new work. **Sleep protection needs attention** means a power operation failed and AgentLatch is retrying; **Display needs attention** can appear while the PC itself remains protected.

Open **History** for the last 24 hours. Select a sleep, standby or shutdown event to see the last recorded AgentLatch request before that transition and any known active providers. **No prior request record** means the history cannot establish the state; it does not mean the request was off. Check earlier rows for a release, failure, manual override ending or monitor exit. **Refresh** reads a new snapshot. An accepted request before sleep is not proof of the cause of sleep. Missing, inaccessible or rotated records can leave gaps. Use **Health** to check whether the agent is now sending signals.

Use **Open diagnostic history** from the tray menu to correlate application starts, latch counts and provider names, power-request results, and watchdog restarts. The log intentionally omits session IDs, workspace paths, prompts, responses, and conversation content. For an independent operating-system view, run `powercfg /requests` from an elevated Windows Terminal while the dashboard says **Sleep protection is on**.

Latch-state records include `grace=Codex` (or another provider name) when protection is in release or restart grace. `detector_released` records distinguish disabled, absent-process, and finished-activity releases; explicit policy changes also emit `provider_mode_changed`. `restart_grace_started` / `restart_grace_ended` explain disappearance, return, or deadline expiry; manual-session events identify starts, explicit stops, and timer expiry. Grace is a temporary keep-awake reason; **While open** means presence protection. Neither means a task is currently running.

`claude_lifecycle` records contain the event name, remaining session count, whether a background snapshot was supplied, its entry count, and whether native ownership was identified. `claude_sessions_released` distinguishes an exited owner from an unverifiable-owner timeout. These records omit all session/worker identities and task content.

If a provider updated overnight, correlate these records with Windows AppX deployment events and Kernel-Power sleep events. An update may force-close the provider; a ten-minute grace covers a brief return, not an indefinitely failed update. Use a manual overnight session when wake protection must not depend on agent presence. AgentLatch cannot stop another app updating or guarantee the agent's task survives its update.
