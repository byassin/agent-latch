# Local status reports

AgentLatch 0.7.3 adds an unclassified OpenAI protection flag to schema 1. Match providers by key, not position. Readers should tolerate extra fields and missing fields in older reports.

Settings has **Save status report…**, using a native Save dialog. Choose a `.json` filename in an existing writable folder. The GUI asks before replacing an existing file. A sibling temporary file and final rename prevent a failed write from truncating the previous report. Cancel does nothing; no file is uploaded or opened automatically.

For scripts:

```powershell
AgentLatch.exe --export-status C:\Reports\AgentLatch-status.json
```

The folder must exist. Use an ordinary absolute filesystem path ending in `.json`; device paths, alternate streams and relative paths are rejected. CLI export refuses to overwrite an existing report and does not auto-start monitoring, acquire a latch or change preferences. Exit codes: 0 saved; 2 invalid input; 4 app not running; 5 file/delivery failure. A timeout can occur while the main process is busy; check the chosen destination before retrying.

## Schema 1

- `schema_version`, `app_version`, `captured_utc_ms`: format/version and UTC capture time. The timestamp is milliseconds since 1601-01-01 UTC (Windows FILETIME epoch), not Unix milliseconds.
- `protection_requested`: whether any current latch is present.
- `unclassified_openai_active` (optional): one temporary OpenAI background fallback is providing protection. It is not counted in any provider row, including external. False does not rule out a busy sidebar row already covered by ChatGPT or Codex.
- `idle_sleep_request_confirmed`: requested protection plus an available handle, set system request and no reported system error.
- `power`: actual handle availability, system/display request flags and native error codes. A request may remain set if Windows failed to clear it; do not infer actual flags from the requested setting alone.
- `preferences`: display behavior, sign-in startup, notifications and the global detector `release_delay_seconds` (180 by default).
- `manual`: active state, until-Windows-restart choice and rounded-up remaining seconds for a timed session. Zero remaining seconds is not a duration estimate for agents.
- `providers`: fixed provider keys, configured mode and aggregate source/instance/grace counts. Codex and Claude additionally expose `hook_expected` (managed integration expected) and `hook_seen` (historical signal, reset when the managed command changes). Neither proves current end-to-end delivery. `hook_activity_this_run` means a work hook contributed activity in Tasks mode since this monitor started. It is not a trust decision or a statement that work is still active.
- For `codex`, `chatgpt`, `claude`, `cursor`, `opencode` and `gemini`, `release_delay_seconds` is the effective delay after detected activity, `hook_delay_seconds` is the settling delay after the last lifecycle hook ends, and `delay_overridden` is true only for an explicit per-agent choice. These describe policy even when tracking is off or a provider has no managed hook. `manual` and `external` do not have these fields.
- Codex and ChatGPT independently report `composer_state`: `disabled` (not in Tasks), `unavailable` (no fresh recognized indicator), `idle`, or `responding`. This describes only the recognized app control, not background tasks or whether a hook is trusted. No button name or document title is exported.
- ChatGPT also reports `background_state`: `working` for a matched sidebar reply, `safety_hold` for temporary protection after losing visibility, or `none`. `hidden_hold_seconds` is the policy limit, never a completion estimate. An unavailable composer can coexist with active background work. A safety hold counts as grace, not observed work.
- Codex counts use the same deduplicated view as Overview. A hook and a matching desktop task count once. An independently identified task is still counted. Hook and file leases remain separate internally.
- Provider totals group all matching leases; the separate `manual` object describes only the built-in override, not custom external leases tagged with the manual source key.
- `limitations`: explicit reminder that this is a snapshot, not effective Windows policy or overnight qualification.

For example, with a global three-minute delay, a provider set to **Default** reports `180`, `5`, `false` for the three delay fields above. Setting that provider explicitly to **3 min** reports `180`, `180`, `true`. Neither setting alters ten-minute restart protection. The values are delays in seconds, not a countdown or an estimate of work remaining.

The report never serializes latch labels/details/IDs, owner PIDs, paths, usernames, prompts, responses, transcripts, raw diagnostic history, event log entries, Health check results or last-signal times. It still reveals app usage counts and preferences; review it before sharing. Export logging records only success/failure.

Native tests exercise schema, redaction, counts, timers, failure state and atomic replacement. PowerShell parses the generated JSON fixture and verifies both inherited and overridden delays. Hosted-only tests additionally exercise live IPC without changing the running manual session and verify no-overwrite/no-auto-start behavior.
