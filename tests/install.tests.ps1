[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [string]$AgentLatchPath
)

$ErrorActionPreference = 'Stop'
$repoRoot = [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$AgentLatchPath = [System.IO.Path]::GetFullPath($AgentLatchPath)
$testRoot = Join-Path ([System.IO.Path]::GetTempPath()) ("AgentLatchInstallTests-" + [guid]::NewGuid().ToString('N'))
$startupTestKey = 'HKCU:\Software\AgentLatch-InstallTests-' + [guid]::NewGuid().ToString('N') + '\Run'

function Count-CommandPrefix {
    param($Value, [string]$ExpectedPrefix)
    if ($null -eq $Value) { return 0 }
    if ($Value -is [string] -or $Value -is [ValueType]) { return 0 }
    $count = 0
    if ($Value -is [System.Collections.IEnumerable] -and -not ($Value -is [pscustomobject])) {
        foreach ($item in $Value) { $count += Count-CommandPrefix $item $ExpectedPrefix }
        return $count
    }
    foreach ($property in $Value.PSObject.Properties) {
        if ($property.Name -eq 'command' -and ([string]$property.Value).StartsWith($ExpectedPrefix, [StringComparison]::Ordinal)) {
            $count++
        } else {
            $count += Count-CommandPrefix $property.Value $ExpectedPrefix
        }
    }
    return $count
}

function Test-ArgumentsEqual {
    param($Actual, [string[]]$Expected)
    $actualValues = @($Actual)
    if ($actualValues.Count -ne $Expected.Count) { return $false }
    for ($index = 0; $index -lt $Expected.Count; $index++) {
        if (-not [string]::Equals([string]$actualValues[$index], $Expected[$index], [StringComparison]::Ordinal)) {
            return $false
        }
    }
    return $true
}

function Count-ExecCommand {
    param($Value, [string]$ExpectedCommand, [string[]]$ExpectedArguments)
    if ($null -eq $Value) { return 0 }
    if ($Value -is [string] -or $Value -is [ValueType]) { return 0 }
    $count = 0
    if ($Value -is [System.Collections.IEnumerable] -and -not ($Value -is [pscustomobject])) {
        foreach ($item in $Value) { $count += Count-ExecCommand $item $ExpectedCommand $ExpectedArguments }
        return $count
    }
    $commandProperty = $Value.PSObject.Properties['command']
    $argumentsProperty = $Value.PSObject.Properties['args']
    $actualArguments = if ($null -eq $argumentsProperty) { @() } else { @($argumentsProperty.Value) }
    if ($null -ne $commandProperty -and
        [string]::Equals([string]$commandProperty.Value, $ExpectedCommand, [StringComparison]::Ordinal) -and
        (Test-ArgumentsEqual $actualArguments $ExpectedArguments)) {
        $count++
    }
    foreach ($property in $Value.PSObject.Properties) {
        if ($property.Name -notin @('command', 'args')) {
            $count += Count-ExecCommand $property.Value $ExpectedCommand $ExpectedArguments
        }
    }
    return $count
}

try {
    $releaseRoot = Join-Path $testRoot 'release'
    $releaseScripts = Join-Path $releaseRoot 'scripts'
    [System.IO.Directory]::CreateDirectory($releaseScripts) | Out-Null
    Copy-Item -LiteralPath $AgentLatchPath -Destination (Join-Path $releaseRoot 'AgentLatch.exe')
    foreach ($scriptName in @('install.ps1', 'install-integrations.ps1', 'uninstall.ps1')) {
        Copy-Item -LiteralPath (Join-Path $repoRoot "scripts\$scriptName") -Destination (Join-Path $releaseScripts $scriptName)
    }

    $installer = Join-Path $releaseScripts 'install.ps1'
    $installDirectory = Join-Path $testRoot 'installed-default'
    $configRoot = Join-Path $testRoot 'config-default'
    & $installer -InstallDirectory $installDirectory -ConfigRoot $configRoot -NoStop -NoLaunch

    $installedExecutable = [System.IO.Path]::GetFullPath((Join-Path $installDirectory 'AgentLatch.exe'))
    $expectedCodex = if ($installedExecutable -match '^[A-Za-z]:[\\A-Za-z0-9_.-]+$') {
        "$installedExecutable --hook codex"
    } else {
        'cmd.exe /d /c call "' + $installedExecutable + '" --hook codex'
    }
    if (-not (Test-Path -LiteralPath $installedExecutable -PathType Leaf)) {
        throw 'The normal installer did not copy AgentLatch.exe.'
    }
    foreach ($entry in @(
        @{ Name = 'Codex'; Path = (Join-Path $configRoot '.codex\hooks.json'); Provider = 'codex' },
        @{ Name = 'Claude'; Path = (Join-Path $configRoot '.claude\settings.json'); Provider = 'claude' },
        @{ Name = 'Cursor'; Path = (Join-Path $configRoot '.cursor\hooks.json'); Provider = 'cursor' },
        @{ Name = 'Antigravity'; Path = (Join-Path $configRoot '.gemini\config\hooks.json'); Provider = 'antigravity' }
    )) {
        if (-not (Test-Path -LiteralPath $entry.Path -PathType Leaf)) {
            throw "$($entry.Name) hooks were not installed by default."
        }
        $config = [System.IO.File]::ReadAllText($entry.Path) | ConvertFrom-Json
        $hookCount = if ($entry.Provider -eq 'claude') {
            Count-ExecCommand $config $installedExecutable @('--hook', 'claude')
        } else {
            $commandPrefix = '"' + $installedExecutable + '" --hook ' + $entry.Provider
            if ($entry.Provider -eq 'codex') { $commandPrefix = $expectedCodex }
            Count-CommandPrefix $config $commandPrefix
        }
        if ($hookCount -lt 1) {
            throw "$($entry.Name) does not reference the installed AgentLatch executable."
        }
    }

    New-Item -Path $startupTestKey -Force | Out-Null
    New-ItemProperty -LiteralPath $startupTestKey -Name OtherApp -Value 'preserve me' -PropertyType String | Out-Null
    $unrelatedStartup = '"C:\Keep\UnrelatedAgentLatch.exe" --background'
    New-ItemProperty -Path $startupTestKey -Name AgentLatch -Value $unrelatedStartup -PropertyType String -Force | Out-Null
    & (Join-Path $installDirectory 'uninstall.ps1') `
        -InstallDirectory $installDirectory `
        -ConfigRoot $configRoot `
        -NoStop `
        -StartupRegistryPath $startupTestKey `
        -Confirm:$false
    if (Test-Path -LiteralPath $installDirectory) {
        throw 'The uninstaller did not remove the AgentLatch installation directory.'
    }
    if ((Get-ItemPropertyValue -Path $startupTestKey -Name AgentLatch) -ne $unrelatedStartup) {
        throw 'The uninstaller removed an unrelated startup entry.'
    }
    foreach ($entry in @(
        @{ Name = 'Codex'; Path = (Join-Path $configRoot '.codex\hooks.json'); Provider = 'codex' },
        @{ Name = 'Claude'; Path = (Join-Path $configRoot '.claude\settings.json'); Provider = 'claude' },
        @{ Name = 'Cursor'; Path = (Join-Path $configRoot '.cursor\hooks.json'); Provider = 'cursor' },
        @{ Name = 'Antigravity'; Path = (Join-Path $configRoot '.gemini\config\hooks.json'); Provider = 'antigravity' }
    )) {
        $config = [System.IO.File]::ReadAllText($entry.Path) | ConvertFrom-Json
        $hookCount = if ($entry.Provider -eq 'claude') {
            Count-ExecCommand $config $installedExecutable @('--hook', 'claude')
        } else {
            $commandPrefix = '"' + $installedExecutable + '" --hook ' + $entry.Provider
            if ($entry.Provider -eq 'codex') { $commandPrefix = $expectedCodex }
            Count-CommandPrefix $config $commandPrefix
        }
        if ($hookCount -ne 0) {
            throw "$($entry.Name) hooks were not removed by the normal uninstaller."
        }
    }

    $skipInstallDirectory = Join-Path $testRoot 'shared [test] folder'
    $skipConfigRoot = Join-Path $testRoot 'config-skip-hooks'
    $otherDirectory = Join-Path $skipInstallDirectory 'other'
    [IO.Directory]::CreateDirectory($otherDirectory) | Out-Null
    $sentinel = Join-Path $otherDirectory 'keep.txt'
    [IO.File]::WriteAllText($sentinel, 'preserve me')
    $skipParameters = @{
        InstallDirectory = $skipInstallDirectory
        ConfigRoot = $skipConfigRoot
        SkipHooks = $true
        NoStop = $true
        NoLaunch = $true
        StartWithWindows = $true
        StartupRegistryPath = $startupTestKey
    }
    # First install and in-place upgrade must both leave unrelated Run values.
    & $installer @skipParameters
    & $installer @skipParameters
    if ((Get-ItemPropertyValue -LiteralPath $startupTestKey -Name OtherApp) -ne 'preserve me') {
        throw 'Portable startup registration overwrote another application.'
    }
    if (-not (Test-Path -LiteralPath (Join-Path $skipInstallDirectory 'AgentLatch.exe') -PathType Leaf)) {
        throw 'The process-only installer did not copy AgentLatch.exe.'
    }
    if (Test-Path -LiteralPath $skipConfigRoot) {
        throw '-SkipHooks unexpectedly changed agent configuration.'
    }
    $expectedStartup = '"{0}" --background' -f (Join-Path $skipInstallDirectory 'AgentLatch.exe')
    if ((Get-ItemPropertyValue -Path $startupTestKey -Name AgentLatch) -ne $expectedStartup) {
        throw 'The portable installer did not write its isolated startup entry.'
    }
    & (Join-Path $skipInstallDirectory 'uninstall.ps1') `
        -InstallDirectory $skipInstallDirectory `
        -KeepHooks `
        -NoStop `
        -StartupRegistryPath $startupTestKey `
        -Confirm:$false
    $remainingStartup = (Get-ItemProperty -Path $startupTestKey -ErrorAction SilentlyContinue).PSObject.Properties['AgentLatch']
    if ($null -ne $remainingStartup) {
        throw 'The uninstaller did not remove its matching isolated startup entry.'
    }
    if ((Get-ItemPropertyValue -LiteralPath $startupTestKey -Name OtherApp) -ne 'preserve me' -or
        [IO.File]::ReadAllText($sentinel) -ne 'preserve me') {
        throw 'Portable removal damaged unrelated startup values or files.'
    }
    foreach ($file in @('AgentLatch.exe', 'install-integrations.ps1', 'uninstall.ps1')) {
        if (Test-Path -LiteralPath (Join-Path $skipInstallDirectory $file)) {
            throw "The uninstaller left behind $file."
        }
    }
    # Removing without any startup value is normal. Missing or misnamed
    # installations must fail before touching startup entries or other files.
    $skipParameters.StartWithWindows = $false
    & $installer @skipParameters
    $uninstallParameters = @{
        InstallDirectory = $skipInstallDirectory
        ConfigRoot = $skipConfigRoot
        KeepHooks = $true
        NoStop = $true
        StartupRegistryPath = $startupTestKey
        Confirm = $false
    }
    $uninstall = Join-Path $releaseScripts 'uninstall.ps1'
    $unrelatedScript = Join-Path $skipInstallDirectory 'uninstall.ps1'
    [IO.File]::WriteAllText($unrelatedScript, '# Different app')
    $refused = $false
    try { & $installer @skipParameters } catch { $refused = $true }
    if (-not $refused) { throw 'Install did not reject an unrelated script collision.' }
    & $uninstall @uninstallParameters
    if ([IO.File]::ReadAllText($unrelatedScript) -ne '# Different app') {
        throw 'Portable removal deleted or changed an unrelated uninstall script.'
    }
    foreach ($wrongFile in @($false, $true)) {
        if ($wrongFile) {
            [IO.File]::WriteAllText((Join-Path $skipInstallDirectory 'AgentLatch.exe'), 'not the app')
        }
        $refused = $false
        try { & $uninstall @uninstallParameters } catch { $refused = $true }
        if (-not $refused -or [IO.File]::ReadAllText($sentinel) -ne 'preserve me') {
            throw 'Uninstall must refuse a directory without a valid AgentLatch executable.'
        }
    }
    $refused = $false
    try { & $installer @skipParameters } catch { $refused = $true }
    if (-not $refused -or [IO.File]::ReadAllText((Join-Path $skipInstallDirectory 'AgentLatch.exe')) -ne 'not the app') {
        throw 'Install must refuse to replace an unrelated executable.'
    }

    Write-Host 'Default installer tests passed.'
} finally {
    Remove-Item -Path ($startupTestKey -replace '\\Run$','') -Recurse -Force -ErrorAction SilentlyContinue
    if (Test-Path -LiteralPath $testRoot) {
        Remove-Item -LiteralPath $testRoot -Recurse -Force
    }
}
