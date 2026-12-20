[CmdletBinding(SupportsShouldProcess)]
param(
    [string]$InstallDirectory = (Join-Path $env:LOCALAPPDATA 'AgentLatch'),
    [switch]$StartWithWindows,
    [switch]$SkipHooks,
    [switch]$NoStop,
    [switch]$NoLaunch,
    [string]$ConfigRoot = ([Environment]::GetFolderPath('UserProfile')),
    [Parameter(DontShow)]
    [string]$StartupRegistryPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
)

$ErrorActionPreference = 'Stop'
$sourceRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$sourceExecutable = Join-Path $sourceRoot 'AgentLatch.exe'
if (-not (Test-Path -LiteralPath $sourceExecutable -PathType Leaf)) {
    $sourceExecutable = Join-Path $PSScriptRoot 'AgentLatch.exe'
}
if (-not (Test-Path -LiteralPath $sourceExecutable -PathType Leaf)) {
    throw 'AgentLatch.exe must be beside install.ps1 or in the release root.'
}

$InstallDirectory = [System.IO.Path]::GetFullPath($InstallDirectory)
$installedExecutable = Join-Path $InstallDirectory 'AgentLatch.exe'
$scriptNames = @('install-integrations.ps1', 'uninstall.ps1')
# Check the destination before stopping a running monitor or replacing any file.
if (-not [System.IO.Directory]::GetParent($InstallDirectory) -or
    ((Test-Path -LiteralPath $InstallDirectory) -and
     ((Get-Item -LiteralPath $InstallDirectory -Force).Attributes -band [IO.FileAttributes]::ReparsePoint))) {
    throw 'Choose a dedicated AgentLatch directory, not a drive root or link.'
}
foreach ($path in @($sourceExecutable, $installedExecutable)) {
    if (Test-Path -LiteralPath $path) {
        $file = Get-Item -LiteralPath $path -Force
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            $file.VersionInfo.ProductName -ne 'AgentLatch' -or $file.VersionInfo.OriginalFilename -ne 'AgentLatch.exe') {
            throw "Expected a regular AgentLatch executable: $path"
        }
    }
}
foreach ($scriptName in $scriptNames) {
    $destination = Join-Path $InstallDirectory $scriptName
    if (Test-Path -LiteralPath $destination) {
        $file = Get-Item -LiteralPath $destination -Force
        # Legacy portable releases have no manifest. Don't claim a shared
        # folder's generic uninstall.ps1 based on its filename alone.
        $identifier = if ($scriptName -eq 'uninstall.ps1') { 'AgentLatch.exe' } else { '$AgentLatchPath' }
        if ($file.PSIsContainer -or ($file.Attributes -band [IO.FileAttributes]::ReparsePoint) -or
            -not (Test-Path -LiteralPath $installedExecutable -PathType Leaf) -or
            -not (Select-String -LiteralPath $destination -SimpleMatch $identifier -Quiet)) {
            throw "Refusing to overwrite an unrelated script or link: $destination"
        }
    }
}
if ($PSCmdlet.ShouldProcess($InstallDirectory, 'Install AgentLatch')) {
    if (-not $NoStop) {
        $quitProcess = Start-Process -FilePath $sourceExecutable -ArgumentList '--quit' -WindowStyle Hidden -Wait -PassThru
        if ($quitProcess.ExitCode -ne 0) {
            throw "Could not stop the current AgentLatch instance (exit code $($quitProcess.ExitCode))."
        }
        Start-Sleep -Milliseconds 300
    }

    [System.IO.Directory]::CreateDirectory($InstallDirectory) | Out-Null
    if (-not [string]::Equals(
            [System.IO.Path]::GetFullPath($sourceExecutable),
            [System.IO.Path]::GetFullPath($installedExecutable),
            [StringComparison]::OrdinalIgnoreCase)) {
        for ($attempt = 0; $attempt -lt 20; $attempt++) {
            try {
                Copy-Item -LiteralPath $sourceExecutable -Destination $installedExecutable -Force -ErrorAction Stop
                break
            } catch {
                if ($attempt -eq 19) { throw }
                Start-Sleep -Milliseconds 100
            }
        }
    }
    foreach ($scriptName in $scriptNames) {
        $candidate = Join-Path $PSScriptRoot $scriptName
        $destination = Join-Path $InstallDirectory $scriptName
        if ((Test-Path -LiteralPath $candidate -PathType Leaf) -and $candidate -ne $destination) {
            Copy-Item -LiteralPath $candidate -Destination $destination -Force
        }
    }
    if ($StartWithWindows) {
        # New-Item -Force can replace an existing registry key and all its
        # values. Only the AgentLatch value belongs to us.
        if (-not (Test-Path -LiteralPath $StartupRegistryPath)) {
            New-Item -Path $StartupRegistryPath | Out-Null
        }
        New-ItemProperty -LiteralPath $StartupRegistryPath -Name 'AgentLatch' -Value ('"{0}" --background' -f $installedExecutable) -PropertyType String -Force | Out-Null
    }
    if (-not $SkipHooks) {
        $integrationInstaller = Join-Path $InstallDirectory 'install-integrations.ps1'
        if (-not (Test-Path -LiteralPath $integrationInstaller -PathType Leaf)) {
            throw 'install-integrations.ps1 is required unless -SkipHooks is specified.'
        }
        & $integrationInstaller -AgentLatchPath $installedExecutable -ConfigRoot $ConfigRoot
    }
    if (-not $NoLaunch) {
        Start-Process -FilePath $installedExecutable
    }
    Write-Host "AgentLatch installed to $InstallDirectory"
    if ($SkipHooks) {
        Write-Host 'Agent integrations were skipped by request.'
    } else {
        Write-Host 'Agent integrations were installed for Codex, Claude Code, Cursor, and Google Antigravity.'
        Write-Host 'Unified OpenAI app response and Codex task detection work automatically; no chat command or manual hook review is required.'
    }
}
