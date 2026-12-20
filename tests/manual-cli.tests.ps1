[CmdletBinding()]
param([Parameter(Mandatory)][string]$AgentLatchPath)

$ErrorActionPreference = 'Stop'
$AgentLatchPath = (Resolve-Path -LiteralPath $AgentLatchPath).Path
# All of these must fail before starting or messaging a background instance.
$cases = @(
    '--keep-awake',
    '--keep-awake --hours',
    '--keep-awake --hours 0',
    '--keep-awake --hours -1',
    '--keep-awake --hours 169',
    '--keep-awake --hours 1.5',
    '--keep-awake --hours invalid',
    '--keep-awake --indefinite --hours 8',
    '--keep-awake --stop-keep-awake',
    '--export-ui-screenshots',
    '--export-ui-screenshots unused --capture-theme',
    '--export-ui-screenshots unused --capture-theme invalid',
    '--export-status',
    '--export-status relative.json',
    '--export-status C:\test.txt',
    '--export-status C:\test:stream.json',
    '--release',
    '--release --id',
    ('--release --id ' + ('x' * 192)),
    '--acquire --id',
    '--unknown',
    '--keep-awake --indefinite --quit',
    '--self-test --quit',
    '--release --id one --id two',
    '--acquire --label --quit --id',
    '--startup-relay --quit',
    '--startup-relay --hook claude',
    '--startup-relay --self-test',
    '--startup-relay --export-status C:\unused.json',
    '--startup-relay --startup-check --background',
    '--startup-relay --watchdog --quit',
    '--startup-relay --restart-attempt 2'
)
# An older or regressed executable may *accept* these and contact an
# installed monitor. Run the end-to-end variants only on disposable runners.
# The native self-test exercises the parsers locally without sending IPC.
$invalidSeconds = @()
if ($env:GITHUB_ACTIONS -eq 'true' -and $env:RUNNER_ENVIRONMENT -eq 'github-hosted') {
    $cases += @(
        '--keep-awake --hours +2',
        '--keep-awake --hours " 2"',
        '--keep-awake --hours 1 --id unwanted',
        '--stop-keep-awake --indefinite',
        '--show --test-render-dir unused',
        '--quit --hours 1',
        '--background --event idle',
        '--startup-check --capture-theme dark',
        '--export-status unused.json --restart-attempt 1',
        '--release --id test --ttl 10',
        '--hook codex --source codex'
    )
    $invalidSeconds = @('0', '-1', '86401', '+3', '3.5', 'invalid')
}
foreach ($arguments in $cases) {
    $process = Start-Process -FilePath $AgentLatchPath -ArgumentList $arguments -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 2) {
        throw "Expected validation exit 2 for '$arguments'; got $($process.ExitCode)."
    }
}
foreach ($ttl in $invalidSeconds) {
    $process = Start-Process -FilePath $AgentLatchPath -ArgumentList "--acquire --id test --ttl $ttl" -WindowStyle Hidden -Wait -PassThru
    if ($process.ExitCode -ne 3) { throw "Expected validation exit 3 for invalid TTL $ttl." }
}
Write-Host ('CLI validation tests passed ({0} cases).' -f ($cases.Count + $invalidSeconds.Count))
