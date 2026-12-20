# Privacy

## Local status reports

The 0.6.1 startup fix logs only an unpackaged-context marker and the five loaded numeric tracking modes. It does not log package names, raw registry contents, usernames or additional task identifiers. Package-identity checks request only the size/status needed to distinguish packaged from unpackaged, not the package-name string.

The optional JSON export includes version/time, preferences, provider modes, aggregate counts, manual status and actual power-request flags/errors. In 0.7.0 it also reports per-agent delay choices and the coarse state of the OpenAI composer. It excludes Health check results, last-signal times, Windows events, user labels/details, session/worker IDs, owner PIDs, usernames, paths, prompts/responses and raw logs. Exports remain at the chosen location and are never automatically uploaded; review aggregate usage/preferences before sharing. CLI inspection does not auto-start the app or acquire a latch. Report logging records only success/failure. User-chosen reports are not deleted on uninstall. See [schema and behavior](STATUS-REPORT.md).

## Local-only defaults

AgentLatch is local-only software.

It does not include analytics, advertising, telemetry, crash upload, an account system, a network server, or an auto-updater. It does not interpret, store, display, or transmit prompts, responses, source files, terminal output, clipboard data, browser content, or credentials.

## Data AgentLatch observes

- process IDs, creation times, executable names, parent-child relationships, CPU time, and I/O counters for detection and Claude owner-generation liveness;
- in Tasks mode, backward-read blocks from recent Codex JSONL files, searched for lifecycle markers including start, completion and cancellation; other record contents are not retained;
- in Tasks mode, read-only Windows UI Automation metadata for the packaged unified OpenAI app's primary composer command: control type, class name, enabled/offscreen state, accessibility command name, nearest Document name, and owning process ID;
- provider lifecycle JSON sent directly to the hook command, from which it uses event name, session/subagent/task identity, Claude background-worker IDs/types/status and idle-notification type, and (for other providers) the leaf workspace folder name;
- when you open **Health** or choose **Run check**, the current executable path, local profile location, supported home overrides and expected user-level hook files;
- when you open **History** or choose **Refresh**, recent power and startup/shutdown records from the Windows System log and the two local AgentLatch diagnostic files; and
- settings selected in the dashboard.

Appearance is another ordinary preference (System, Light or Dark) under the existing AgentLatch key. System mode reads Windows' app-color preference and high-contrast flag; it never changes Windows personalization settings. An export-only theme override affects the hidden clone, not saved settings or the visible window.

Codex session blocks, OpenAI composer metadata, and hook input are processed in memory and discarded. Document names can be conversation titles; only the response classification survives the query. Reports include the coarse composer state, never a title. Optional Codex turn IDs and Claude prompt IDs are used in memory only for matching lifecycle events. Claude's reducer retains session/worker IDs, short types, owner PID/creation time and lifecycle state only in memory, to reconcile background completion without retaining task subjects, descriptions, shell commands, transcript paths or assistant messages. Its normalized local IPC contains only that metadata, never raw hook JSON or task content. For English UI, the OpenAI command name is expected to be Send or Stop; for other locales, the learned disabled-idle command name remains in memory only. AgentLatch does not enumerate or read conversation-message or prompt-edit controls. The dashboard displays short provider/worker labels and, for other providers, a workspace leaf name. Automatic latches and restart-grace state are memory-only; the explicit manual keep-awake choice is saved as described below.

## Local diagnostics in 0.7.0

**Health** compares local hook configuration with the command and event set for this copy of AgentLatch. A check may read up to 2 MiB per supported file, including bytes unrelated to AgentLatch. Only matching hook fields and configuration status are used. The check does not execute commands, modify files, start tasks, grant trust, or save configuration content. It skips linked/offline files and does not search alternate homes. The most recent hook and detection times on this page are held only in memory since AgentLatch started; the historical Codex/Claude hook-seen flags and rotating diagnostic logs remain separate.

**History** displays a local 24-hour timeline. It combines selected event times, types and numeric power state/reason fields with AgentLatch state transitions. It does not change Windows logging, create a second permanent history, or include the timeline in status reports. Records may reveal when this PC was awake or in use. Uninstalling AgentLatch does not remove Windows event records.

## Data AgentLatch stores

Preferences (including global and per-agent delays) and installer-maintained integration markers are stored in `HKCU\Software\AgentLatch`. Manual keep-awake uses the volatile `ManualSession` subkey: Off, no clock deadline (Until Windows restarts), or an absolute UTC timer end. It survives app-only restarts without storing agent content, but Windows restart/user-hive unload clears it; ordinary preferences remain persistent. The old permanent manual value is ignored and written Off on saves. Stopping manual protection clears the saved active session; uninstalling removes AgentLatch settings. If enabled, Windows startup stores the executable path in the current user's Run key. The integration installer writes AgentLatch commands into provider-owned JSON files and creates timestamped backup copies beside changed files. Those backups preserve the provider configuration as it existed before AgentLatch changed it and remain under the user's profile until the user removes them.

AgentLatch keeps a bounded local diagnostic history at `%LOCALAPPDATA%\AgentLatch\diagnostics.log`, with one rotated `diagnostics.previous.log`. Each file is limited to 512 KiB. Records contain UTC timestamps, AgentLatch version and process ID, active latch counts and provider names, power-request desired/accepted state and Windows error codes, watchdog restart outcomes, detector release causes, restart-grace transitions, content-free Claude event names/session counts/background counts/owner-tracked flags, and manual session mode/duration/start/stop/expiry or settings-save failures. They do not contain latch/session/worker IDs, owner PIDs, workspace paths, prompts, responses, terminal output, source content, or conversation data. The normal uninstaller removes both logs. The same log records the current power state about every 15 minutes while running, even if unchanged, so recent evidence can survive rotation.

## Optional UI exports

`--export-ui-screenshots` saves five PNGs locally from the running app's current state. It renders only AgentLatch's own native controls in a hidden non-activating window; it does not capture the desktop, other apps, chats, or input. Exports can include current tracking settings, source status, custom external-lease labels, Health signals and cached History events already available in AgentLatch. Review all five images before sharing. Export logging records success/failure, not paths or image content.

AgentLatch has no automatic upload. Captures remain wherever the user chooses to save them until explicitly shared by the user or a user-authorized workflow.
