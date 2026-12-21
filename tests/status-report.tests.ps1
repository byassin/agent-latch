param([Parameter(Mandatory)][string]$ReportPath)
$ErrorActionPreference='Stop'
$raw=Get-Content -LiteralPath $ReportPath -Raw
$report=$raw | ConvertFrom-Json
if($report.schema_version -ne 1 -or $report.captured_utc_ms -ne 100000){throw 'Wrong status schema or fixture'}
if($report.unclassified_openai_active -ne $false){throw 'Unexpected unclassified OpenAI activation or missing field'}
if($report.manual.active -ne $true -or $report.manual.until_windows_restarts -ne $true){throw 'Manual state missing'}
if($report.idle_sleep_request_confirmed -ne $true -or $report.power.system_request_set -ne $true){throw 'Power state missing'}
$codex=@($report.providers | Where-Object key -eq codex)
if($codex.Count -ne 1 -or $codex[0].instances -ne 3 -or $codex[0].grace_sources -ne 1){throw 'Provider counts wrong'}
if($codex[0].composer_state -ne 'idle'){throw 'Composer state missing'}
if($codex[0].hook_activity_this_run -ne $true){throw 'Current hook activity missing'}
$chat=@($report.providers | Where-Object key -eq chatgpt)
if($chat[0].hidden_hold_seconds -ne 30 -or $chat[0].background_state -ne 'none'){throw 'ChatGPT hidden reply policy missing'}
if($chat.Count -ne 1 -or $chat[0].composer_state -ne 'responding' -or $chat[0].sources -ne 1 -or
   $chat[0].instances -ne 1 -or $chat[0].release_delay_seconds -ne 30 -or $chat[0].grace_sources -ne 0){
    throw 'ChatGPT must report its own response state, counts and release delay'
}
if($codex[0].release_delay_seconds -ne 60 -or $codex[0].hook_delay_seconds -ne 60 -or $codex[0].delay_overridden -ne $true){throw 'Override missing'}
$claude=$report.providers | Where-Object key -eq claude
if($claude.hook_delay_seconds -ne 5 -or $claude.delay_overridden -ne $false -or $claude.release_delay_seconds -ne $report.preferences.release_delay_seconds){throw 'Inherited delay missing'}
if($raw -match 'SECRET|prompt|workspace|session_id|owner_pid'){throw 'Private fixture content in report'}
'Status report JSON/schema/privacy tests passed.'
