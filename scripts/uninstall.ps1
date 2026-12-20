[CmdletBinding(SupportsShouldProcess, ConfirmImpact = 'High')]
param(
    [string]$InstallDirectory = (Join-Path $env:LOCALAPPDATA 'AgentLatch'),
    [switch]$KeepHooks,
    [Parameter(DontShow)]
    [switch]$RemoveHooks,
    [switch]$RemoveSettings,
    [string]$ConfigRoot = ([Environment]::GetFolderPath('UserProfile')),
    [Parameter(DontShow)]
    [switch]$NoStop,
    [Parameter(DontShow)]
    [string]$StartupRegistryPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
)

$ErrorActionPreference = 'Stop'
if ($KeepHooks -and $RemoveHooks) {
    throw '-KeepHooks and the legacy -RemoveHooks switch cannot be used together.'
}
$InstallDirectory = [System.IO.Path]::GetFullPath($InstallDirectory)
$executable = Join-Path $InstallDirectory 'AgentLatch.exe'
$hookScript = Join-Path $InstallDirectory 'install-integrations.ps1'
$removalScript = Join-Path $InstallDirectory 'uninstall.ps1'

# Validate the portable installation before running a helper or touching user
# configuration. A custom path can be a shared folder, not an owned tree.
if (-not [System.IO.Directory]::GetParent($InstallDirectory) -or
    -not (Test-Path -LiteralPath $executable -PathType Leaf) -or
    ((Get-Item -LiteralPath $InstallDirectory -Force).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
    throw 'No regular AgentLatch installation was found in the selected directory.'
}
$binary = Get-Item -LiteralPath $executable -Force
if (($binary.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
    $binary.VersionInfo.ProductName -ne 'AgentLatch' -or $binary.VersionInfo.OriginalFilename -ne 'AgentLatch.exe') {
    throw 'The selected executable is not a regular AgentLatch installation.'
}
$installedFiles = @($executable)
foreach ($scriptFile in @($hookScript, $removalScript)) {
    if (Test-Path -LiteralPath $scriptFile) {
        $file = Get-Item -LiteralPath $scriptFile -Force
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw "Expected a regular AgentLatch script: $scriptFile"
        }
        $identifier = if ($scriptFile -eq $removalScript) { 'AgentLatch.exe' } else { '$AgentLatchPath' }
        if (Select-String -LiteralPath $scriptFile -SimpleMatch $identifier -Quiet) {
            $installedFiles += $scriptFile
        }
    }
}

if ($PSCmdlet.ShouldProcess($InstallDirectory, 'Uninstall AgentLatch')) {
    if (-not $NoStop) {
        $quit = Start-Process -FilePath $executable -ArgumentList '--quit' -WindowStyle Hidden -Wait -PassThru
        if ($quit.ExitCode -ne 0) {
            throw "Could not stop AgentLatch (exit code $($quit.ExitCode))."
        }
        Start-Sleep -Milliseconds 250
    }
    if (-not $KeepHooks -and $installedFiles -contains $hookScript) {
        & $hookScript -AgentLatchPath $executable -ConfigRoot $ConfigRoot -Uninstall
    }

    $expectedStartupCommand = '"{0}" --background' -f $executable
    $currentStartupCommand = (Get-ItemProperty -LiteralPath $StartupRegistryPath -Name AgentLatch -ErrorAction SilentlyContinue).AgentLatch
    if ([string]::Equals(
            [string]$currentStartupCommand,
            $expectedStartupCommand,
            [StringComparison]::OrdinalIgnoreCase)) {
        Remove-ItemProperty -LiteralPath $StartupRegistryPath -Name 'AgentLatch'
    }
    if ($RemoveSettings) {
        Remove-Item -Path 'HKCU:\Software\AgentLatch' -Recurse -Force -ErrorAction SilentlyContinue
    }
    foreach ($file in $installedFiles) {
        Remove-Item -LiteralPath $file -Force
    }
    if (-not (Get-ChildItem -LiteralPath $InstallDirectory -Force | Select-Object -First 1)) {
        # Non-recursive even if something is added after the emptiness check.
        [System.IO.Directory]::Delete($InstallDirectory, $false)
    } else {
        Write-Host "Other files remain in $InstallDirectory and were not removed."
    }
    Write-Host 'AgentLatch was uninstalled.'
    if ($KeepHooks) {
        Write-Host 'Agent integrations were kept by request.'
    } elseif ($installedFiles -contains $hookScript) {
        Write-Host 'AgentLatch entries were removed from supported agent configurations.'
    }
}
