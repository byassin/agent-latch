# Privacy

## Local status reports

Startup diagnostics record an unpackaged-context marker and six numeric tracking modes. The startup identity check requests only the size/status needed to distinguish packaged from unpackaged. The optional Codex approval check described below does verify package names and paths, but does not log them.

The optional JSON export includes version/time, preferences, provider modes, aggregate counts, manual status and actual power-request flags/errors. Since 0.7.1 the `chatgpt` and `codex` rows report their own delay and coarse composer state (responding, idle, unavailable or disabled). It excludes Health check results, last-signal times, Windows events, user labels/details, session/worker IDs, owner PIDs, usernames, paths, prompts/responses and raw logs. Exports remain at the chosen location and are never automatically uploaded; review aggregate usage/preferences before sharing. CLI inspection does not auto-start the app or acquire a latch. Report logging records only success/failure. User-chosen reports are not deleted on uninstall. See [schema and behavior](STATUS-REPORT.md).

## Local-only defaults

AgentLatch is local-only software.

It does not include analytics, advertising, telemetry, crash upload, an account system, a network server, or an auto-updater. It does not interpret, store, display, or transmit prompts, responses, source files, terminal output, clipboard data, browser content, or credentials.

## Data AgentLatch observes

- process IDs, creation times, executable names, parent-child relationships, CPU time, and I/O counters for detection and Claude owner-generation liveness;
- in Codex Tasks mode only, backward-read blocks from recent local Codex JSONL files, searched for lifecycle markers including start, completion and cancellation; other record contents are not retained;
- when ChatGPT or Codex uses Tasks, read-only Windows UI Automation metadata across the packaged app’s exposed composers: process ID, control type, class name, button label, enabled/offscreen state, the associated editor’s accessibility label and, if needed, the nearest Document name;
- provider lifecycle JSON sent directly to the hook command, from which it uses event name, session/subagent/task identity, Claude background-worker IDs/types/status and idle-notification type, and (for other providers) the leaf workspace folder name;
- on the first visit to **Health** or an explicit **Run check**, the current executable path, local profile location, supported home overrides and expected user-level hook files; only **Run check** can also inspect Codex approval as described below;
- when you open **History** or choose **Refresh**, recent power and startup/shutdown records from the Windows System log and the two local AgentLatch diagnostic files; and
- settings selected in the dashboard.

Appearance is another ordinary preference (System, Light or Dark) under the existing AgentLatch key. System mode reads Windows' app-color preference and high-contrast flag; it never changes Windows personalization settings. An export-only theme override affects the hidden clone, not saved settings or the visible window.

The shared desktop probe uses the editor’s accessibility **name**, not its value, text pattern or typed content, to distinguish regular ChatGPT from Codex in the same app. A Document name can be a conversation title. Unrecognized nonempty names are immediately reduced to “Other”; titles are never logged or exported. The probe keeps separate coarse observations, response counts and timestamps, plus in-memory button labels for idle-state recognition. It never reads conversation messages, clicks buttons, sends keystrokes or switches tabs. If one provider is Off, the other can still require this shared scan; only a provider in Tasks mode uses its observations for task detection. ChatGPT needs no hook and does not use Codex session files.

Background tracking also checks selected and working status, container class markers and transient accessibility runtime IDs of sidebar rows, including idle rows. It does not use conversation names to bind a row. For Codex, the UUID suffix of a rollout filename is compared in memory with hook session or worker IDs to avoid duplicate counts. These IDs are not added to exports or diagnostics. Only the coarse background state, a flag for unclassified protection, hidden-hold policy and reconciled counts appear in reports.

Codex session blocks and raw hook input are processed in memory and discarded. Optional Codex turn IDs and Claude prompt IDs are used in memory only for matching lifecycle events. Claude's reducer retains session/worker IDs, short types, owner PID/creation time and lifecycle state only in memory, to reconcile background completion without retaining task subjects, descriptions, shell commands, transcript paths or assistant messages. Its normalized local IPC contains only that metadata, never raw hook JSON or task content. The dashboard displays short provider/worker labels and, for other providers, a workspace leaf name. Automatic latches and restart-grace state are memory-only; the explicit manual keep-awake choice is saved as described below.

## Local diagnostics in 0.7.3

**Health** compares user hook files with the expected commands and events. A check may read up to 2 MiB per supported file, including bytes unrelated to AgentLatch. It skips linked/offline files and does not search alternate homes. Opening the page checks local configuration only; returning to it shows cached results. A configuration match is not proof of approval or delivery.

**Run check** repeats the file check. Only if all nine Codex hooks match can AgentLatch start a hidden copy of the registered desktop package’s `codex.exe app-server` to ask about approval. It checks the running app’s package identity and executable location, uses the package resources directory as the working directory rather than your project, and communicates over local standard input/output. It sends only `initialize`, `initialized` and `hooks/list`. There are no prompts, permission grants, task starts or hook executions. AgentLatch does not edit Codex settings during the check. Codex is separate software and may perform its normal startup behavior.

The reply can include unrelated hook commands and paths. AgentLatch limits the read to 2 MiB in total and waits roughly six seconds for replies. It checks matching user hooks in memory, discards the raw reply and shows only the result. If approval cannot be verified, AgentLatch does not assume trust. The latest hook and detection times are held only in memory since startup; historical Codex/Claude hook-seen flags and rotating diagnostic logs remain separate.

**History** displays a local 24-hour timeline. It combines selected event times, types and numeric power state/reason fields with AgentLatch state transitions. It does not change Windows logging, create a second permanent history, or include the timeline in status reports. Records may reveal when this PC was awake or in use. Uninstalling AgentLatch does not remove Windows event records.

## Data AgentLatch stores

Preferences (including global and per-agent delays) and installer-maintained integration markers are stored in `HKCU\Software\AgentLatch`. On upgrade, missing ChatGPT tracking and delay preferences are copied from the former combined Codex settings, including Off. Subsequent changes are independent.

Manual keep-awake uses the volatile `ManualSession` subkey: Off, no clock deadline (Until Windows restarts), or an absolute UTC timer end. It survives app-only restarts without storing agent content, but Windows restart/user-hive unload clears it; ordinary preferences remain persistent. The old permanent manual value is ignored and written Off on saves. Stopping manual protection clears the saved active session; uninstalling removes AgentLatch settings. If enabled, Windows startup stores the executable path in the current user's Run key.

The integration installer writes AgentLatch commands into provider-owned JSON files and creates timestamped backup copies beside changed files. Those backups preserve the provider configuration as it existed before AgentLatch changed it and remain under the user's profile until the user removes them. Working Codex definitions are kept in place where possible. New or repaired hooks may require your approval; the installer never grants it.

AgentLatch keeps a bounded local diagnostic history at `%LOCALAPPDATA%\AgentLatch\diagnostics.log`, with one rotated `diagnostics.previous.log`. Each file is limited to 512 KiB. Records contain UTC timestamps, AgentLatch version and process ID, active latch counts and provider names, power-request desired/accepted state and Windows error codes, watchdog restart outcomes, detector release causes, restart-grace transitions, content-free Claude event names/session counts/background counts/owner-tracked flags, and manual session mode/duration/start/stop/expiry or settings-save failures. They do not contain latch/session/worker IDs, owner PIDs, workspace paths, prompts, responses, terminal output, source content, or conversation data. The normal uninstaller removes both logs. The same log records the current power state about every 15 minutes while running, even if unchanged, so recent evidence can survive rotation.

## Optional UI exports

`--export-ui-screenshots` saves five PNGs locally from the running app's current state. It renders only AgentLatch's own native controls in a hidden non-activating window; it does not capture the desktop, other apps, chats, or input. Exports can include current tracking settings, source status, custom external-lease labels, Health signals and cached History events already available in AgentLatch. Review all five images before sharing. Export logging records success/failure, not paths or image content.

AgentLatch has no automatic upload. Captures remain wherever the user chooses to save them until explicitly shared by the user or a user-authorized workflow.
