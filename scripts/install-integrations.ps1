[CmdletBinding(SupportsShouldProcess)]
param(
    [Parameter(Mandatory = $true)]
    [string]$AgentLatchPath,

    [ValidateSet('All', 'Codex', 'Claude', 'Cursor', 'Antigravity')]
    [string[]]$Provider = @('All'),

    [switch]$Uninstall,

    [string]$ConfigRoot = $HOME,

    [string]$InstallMarkerPath,

    [string]$IntegrationStatusKeyOverride
)

$ErrorActionPreference = 'Stop'
$AgentLatchPath = [System.IO.Path]::GetFullPath($AgentLatchPath)
if (-not [string]::IsNullOrWhiteSpace($InstallMarkerPath)) {
    $InstallMarkerPath = [System.IO.Path]::GetFullPath($InstallMarkerPath)
}
if ($Uninstall -and -not [string]::IsNullOrWhiteSpace($InstallMarkerPath)) {
    if (-not (Test-Path -LiteralPath $InstallMarkerPath -PathType Leaf)) {
        Write-Host 'No managed AgentLatch integration marker. Leaving agent settings untouched.'
        return
    }
    try {
        $marker = [System.IO.File]::ReadAllText($InstallMarkerPath) | ConvertFrom-Json
        if ($marker.ConfigRoot -isnot [string] -or $marker.ConfigRoot -notmatch '^(?:[A-Za-z]:[\\/]|\\\\[^\\]+\\[^\\]+)') {
            throw 'Missing or invalid configuration root.'
        }
        $ConfigRoot = $marker.ConfigRoot
    } catch {
        Write-Warning 'Invalid AgentLatch integration marker. Leaving agent settings untouched.'
        return
    }
}
$ConfigRoot = [System.IO.Path]::GetFullPath($ConfigRoot)
if (-not (Test-Path -LiteralPath $AgentLatchPath -PathType Leaf)) {
    throw "AgentLatch executable not found: $AgentLatchPath"
}

function Get-OrAddObjectProperty {
    param(
        [Parameter(Mandatory = $true)]$Object,
        [Parameter(Mandatory = $true)][string]$Name
    )

    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property -or $null -eq $property.Value) {
        $value = [pscustomobject]@{}
        if ($null -eq $property) {
            $Object | Add-Member -MemberType NoteProperty -Name $Name -Value $value
        } else {
            $property.Value = $value
        }
        return $value
    }
    return $property.Value
}

function Get-ArrayProperty {
    param($Object, [string]$Name)
    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property -or $null -eq $property.Value) {
        return @()
    }
    return @($property.Value)
}

function Set-ArrayProperty {
    param($Object, [string]$Name, [object[]]$Value)
    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property) {
        $Object | Add-Member -MemberType NoteProperty -Name $Name -Value @($Value)
    } else {
        $property.Value = @($Value)
    }
}

function Set-ObjectProperty {
    param($Object, [string]$Name, $Value)
    $property = $Object.PSObject.Properties[$Name]
    if ($null -eq $property) {
        $Object | Add-Member -MemberType NoteProperty -Name $Name -Value $Value
    } else {
        $property.Value = $Value
    }
}

function Read-JsonObject {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path)) {
        return [pscustomobject]@{}
    }
    $text = [System.IO.File]::ReadAllText($Path)
    if ([string]::IsNullOrWhiteSpace($text)) {
        return [pscustomobject]@{}
    }
    try {
        $result = $text | ConvertFrom-Json
    } catch {
        throw "Cannot update invalid JSON in $Path. Fix the file or move it aside, then try again. $($_.Exception.Message)"
    }
    if ($null -eq $result) {
        return [pscustomobject]@{}
    }
    return $result
}

function Save-JsonObject {
    param([string]$Path, $Object)
    $directory = [System.IO.Path]::GetDirectoryName($Path)
    [System.IO.Directory]::CreateDirectory($directory) | Out-Null
    if (Test-Path -LiteralPath $Path) {
        $timestamp = Get-Date -Format 'yyyyMMdd-HHmmssfff'
        Copy-Item -LiteralPath $Path -Destination "$Path.agentlatch-backup-$timestamp" -Force
    }
    $json = $Object | ConvertTo-Json -Depth 32
    $tempPath = "$Path.agentlatch-tmp"
    $encoding = [System.Text.UTF8Encoding]::new($false)
    [System.IO.File]::WriteAllText($tempPath, $json + [Environment]::NewLine, $encoding)
    Move-Item -LiteralPath $tempPath -Destination $Path -Force
}

function Test-AgentLatchProviderEntry {
    param(
        $Entry,
        [string]$ProviderKey
    )

    $Command = if ($null -ne $Entry.PSObject.Properties['command']) { [string]$Entry.command } else { '' }
    if ([string]::IsNullOrWhiteSpace($Command)) {
        return $false
    }
    # Own only the exact executable/arguments we install. A substring match
    # would also discard NotAgentLatch.exe, shell wrappers, or custom commands.
    $pattern = '(?i)^\s*(?:&\s*)?(?:"(?:[^"]*[\\/])?AgentLatch\.exe"|(?:[^\s"]*[\\/])?AgentLatch\.exe)\s+--hook\s+' +
        [regex]::Escape($ProviderKey) + '\s*$'
    $arguments = @(Get-ArrayProperty $Entry 'args')
    if ($ProviderKey -eq 'codex' -and $Command.StartsWith('cmd.exe /d /c call ', [StringComparison]::OrdinalIgnoreCase)) {
        $Command = $Command.Substring('cmd.exe /d /c call '.Length)
    }
    if ($Command -match $pattern) {
        return $arguments.Count -eq 0
    }

    if ($arguments.Count -ne 2) {
        return $false
    }
    $executableName = [System.IO.Path]::GetFileName($Command)
    return [string]::Equals($executableName, 'AgentLatch.exe', [StringComparison]::OrdinalIgnoreCase) -and
        [string]::Equals([string]$arguments[0], '--hook', [StringComparison]::Ordinal) -and
        [string]::Equals([string]$arguments[1], $ProviderKey, [StringComparison]::OrdinalIgnoreCase)
}

function Test-SafeCodexCommand {
    param([string]$Candidate)

    # Both forms work in Windows shells. Compare the path case-insensitively
    # but keep exact flags: a leading &, bare quotes or extra arguments do not
    # describe a supported command. Never execute a command from hooks.json.
    $suffix = ' --hook codex'
    if (-not $Candidate.EndsWith($suffix, [StringComparison]::Ordinal)) { return $false }
    $executable = $Candidate.Substring(0, $Candidate.Length - $suffix.Length)
    return [string]::Equals($executable, ('cmd.exe /d /c call "' + $AgentLatchPath + '"'), [StringComparison]::OrdinalIgnoreCase) -or
        ($AgentLatchPath -match '^[A-Za-z]:[\\A-Za-z0-9_.-]+$' -and
         [string]::Equals($executable, $AgentLatchPath, [StringComparison]::OrdinalIgnoreCase))
}

function Test-HookEntryMatches {
    param(
        $Entry,
        [string]$Command,
        [string[]]$CommandArguments
    )

    $entryCommand = if ($null -ne $Entry.PSObject.Properties['command']) { [string]$Entry.command } else { '' }
    if (-not [string]::Equals($entryCommand, $Command, [StringComparison]::Ordinal)) {
        return $false
    }
    $entryArguments = @(Get-ArrayProperty $Entry 'args')
    if ($entryArguments.Count -ne $CommandArguments.Count) {
        return $false
    }
    for ($index = 0; $index -lt $CommandArguments.Count; $index++) {
        if (-not [string]::Equals(
                [string]$entryArguments[$index],
                [string]$CommandArguments[$index],
                [StringComparison]::Ordinal)) {
            return $false
        }
    }
    return $true
}

function Update-NestedHook {
    param(
        $Hooks,
        [string]$EventName,
        [string]$Command,
        [string[]]$CommandArguments,
        [string]$ProviderKey,
        [bool]$Remove
    )

    $groups = @(Get-ArrayProperty $Hooks $EventName)
    $changed = $false
    $found = $false
    $updatedGroups = @()
    $shortTimeout = $ProviderKey -eq 'codex' -and $EventName -in @('Interrupt', 'SessionEnd')
    $timeout = if ($shortTimeout) { 3 } else { 5 }

    foreach ($group in $groups) {
        $commands = @(Get-ArrayProperty $group 'hooks')
        $keptCommands = @()
        foreach ($entry in $commands) {
            if (Test-AgentLatchProviderEntry $entry $ProviderKey) {
                if (-not $Remove -and -not $found -and $ProviderKey -eq 'codex') {
                    # Codex approvals depend on the hook definition and its
                    # position. Repair only broken fields, never reorder the
                    # group or drop user choices such as matcher or disabled.
                    if (-not (Test-SafeCodexCommand $entry.command) -or @(Get-ArrayProperty $entry 'args').Count) {
                        $entry.command = $Command
                        $entry.PSObject.Properties.Remove('args')
                        $changed = $true
                    }
                    if ($entry.type -cne 'command') {
                        Set-ObjectProperty $entry 'type' 'command'
                        $changed = $true
                    }
                    if ($null -ne $entry.PSObject.Properties['timeout'] -and
                        (($entry.timeout -isnot [int] -and $entry.timeout -isnot [long]) -or
                         $entry.timeout -lt 1 -or ($shortTimeout -and $entry.timeout -gt 3))) {
                        $entry.timeout = $timeout
                        $changed = $true
                    }
                    $found = $true
                    $keptCommands += $entry
                } elseif (-not $Remove -and -not $found -and
                    (Test-HookEntryMatches $entry $Command $CommandArguments)) {
                    $found = $true
                    $keptCommands += $entry
                } else {
                    $changed = $true
                }
                continue
            }
            $keptCommands += $entry
        }
        if ($keptCommands.Count -eq 0 -and $commands.Count -gt 0) {
            continue
        }
        if ($keptCommands.Count -ne $commands.Count) {
            Set-ArrayProperty $group 'hooks' $keptCommands
        }
        $updatedGroups += $group
    }

    if (-not $Remove -and -not $found) {
        $handler = [ordered]@{
            type = 'command'
            command = $Command
        }
        if ($CommandArguments.Count -gt 0) {
            $handler['args'] = @($CommandArguments)
        }
        $handler['timeout'] = $timeout
        $updatedGroups += [pscustomobject]@{
            hooks = @([pscustomobject]$handler)
        }
        $changed = $true
    }

    if ($changed) {
        Set-ArrayProperty $Hooks $EventName $updatedGroups
    }
    return $changed
}

function Update-DirectHook {
    param(
        $Hooks,
        [string]$EventName,
        [string]$Command,
        [string[]]$CommandArguments,
        [string]$ProviderKey,
        [bool]$Remove
    )

    $entries = @(Get-ArrayProperty $Hooks $EventName)
    $found = $false
    $changed = $false
    $updated = @()
    foreach ($entry in $entries) {
        if (Test-AgentLatchProviderEntry $entry $ProviderKey) {
            if (-not $Remove -and -not $found -and
                (Test-HookEntryMatches $entry $Command $CommandArguments)) {
                $found = $true
                $updated += $entry
            } else {
                $changed = $true
            }
            continue
        }
        $updated += $entry
    }
    if (-not $Remove -and -not $found) {
        $handler = [ordered]@{ command = $Command }
        if ($CommandArguments.Count -gt 0) {
            $handler['args'] = @($CommandArguments)
        }
        $updated += [pscustomobject]$handler
        $changed = $true
    }
    if ($changed) {
        Set-ArrayProperty $Hooks $EventName $updated
    }
    return $changed
}

function Update-ProviderConfig {
    param(
        [string]$Name,
        [string]$Path,
        [string]$Command,
        [string[]]$CommandArguments = @(),
        [string]$ProviderKey,
        [string[]]$Events,
        [bool]$Direct
    )

    $root = Read-JsonObject $Path
    if ($Name -eq 'Cursor' -and $null -eq $root.PSObject.Properties['version']) {
        $root | Add-Member -MemberType NoteProperty -Name 'version' -Value 1
    }
    $hooks = Get-OrAddObjectProperty $root 'hooks'
    $changed = $false
    foreach ($eventName in $Events) {
        if ($Direct) {
            $changed = (Update-DirectHook $hooks $eventName $Command $CommandArguments $ProviderKey ([bool]$Uninstall)) -or $changed
        } else {
            $changed = (Update-NestedHook $hooks $eventName $Command $CommandArguments $ProviderKey ([bool]$Uninstall)) -or $changed
        }
    }

    if (-not $changed) {
        Write-Host "$Name integration already in the requested state."
        return
    }

    $verb = if ($Uninstall) { 'Remove AgentLatch hooks from' } else { 'Install AgentLatch hooks in' }
    if ($PSCmdlet.ShouldProcess($Path, $verb)) {
        Save-JsonObject $Path $root
        Write-Host "Updated $Name hooks: $Path"
    }
}

function Update-AntigravityConfig {
    param(
        [string]$Path,
        [string]$ExecutableCommand
    )

    $root = Read-JsonObject $Path
    $propertyName = 'agent-latch'
    $existing = $root.PSObject.Properties[$propertyName]
    $changed = $false

    if ($Uninstall) {
        if ($null -ne $existing) {
            $root.PSObject.Properties.Remove($propertyName)
            $changed = $true
        }
    } else {
        $handler = {
            param([string]$EventName)
            [pscustomobject]@{
                type = 'command'
                command = "$ExecutableCommand --event $EventName"
                timeout = 5
            }
        }
        $definition = [pscustomobject]@{
            enabled = $true
            PreInvocation = @(& $handler 'PreInvocation')
            PostInvocation = @(& $handler 'PostInvocation')
            Stop = @(& $handler 'Stop')
        }
        $desiredJson = $definition | ConvertTo-Json -Depth 16 -Compress
        $existingJson = if ($null -eq $existing) { '' } else { $existing.Value | ConvertTo-Json -Depth 16 -Compress }
        if ($desiredJson -ne $existingJson) {
            Set-ObjectProperty $root $propertyName $definition
            $changed = $true
        }
    }

    if (-not $changed) {
        Write-Host 'Google Antigravity integration already in the requested state.'
        return
    }

    $verb = if ($Uninstall) { 'Remove AgentLatch hooks from' } else { 'Install AgentLatch hooks in' }
    if ($PSCmdlet.ShouldProcess($Path, $verb)) {
        Save-JsonObject $Path $root
        Write-Host "Updated Google Antigravity hooks: $Path"
    }
}

$providers = if ($Provider -contains 'All') { @('Codex', 'Claude', 'Cursor', 'Antigravity') } else { @($Provider | Select-Object -Unique) }
$quotedExecutable = '"' + $AgentLatchPath + '"'

if (-not $Uninstall -and $providers -contains 'Codex' -and $AgentLatchPath -match '[%$`!^&]') {
    Write-Warning 'Skipped Codex shell hooks: use an install folder without shell expansion characters. Other integrations are unchanged by this check.'
    $providers = @($providers | Where-Object { $_ -ne 'Codex' })
}
if ($providers -contains 'Codex') {
    # A quoted path alone is a string expression in PowerShell. Use a
    # direct command for plain paths, otherwise a quoted native argument.
    $codexCommand = if ($AgentLatchPath -match '^[A-Za-z]:[\\A-Za-z0-9_.-]+$') {
        "$AgentLatchPath --hook codex"
    } else {
        'cmd.exe /d /c call ' + $quotedExecutable + ' --hook codex'
    }
    Update-ProviderConfig `
        -Name 'Codex' `
        -Path (Join-Path $ConfigRoot '.codex\hooks.json') `
        -Command $codexCommand `
        -ProviderKey 'codex' `
        -Events @('SessionStart', 'UserPromptSubmit', 'PreToolUse', 'PostToolUse', 'SubagentStart', 'SubagentStop', 'Stop', 'Interrupt', 'SessionEnd') `
        -Direct $false
}
if ($providers -contains 'Claude') {
    Update-ProviderConfig `
        -Name 'Claude Code' `
        -Path (Join-Path $ConfigRoot '.claude\settings.json') `
        -Command $AgentLatchPath `
        -CommandArguments @('--hook', 'claude') `
        -ProviderKey 'claude' `
        -Events @(
            'UserPromptSubmit',
            'PreToolUse',
            'PostToolUse',
            'PostToolUseFailure',
            'PostToolBatch',
            'SubagentStart',
            'SubagentStop',
            'TaskCreated',
            'TaskCompleted',
            'TeammateIdle',
            'Notification',
            'Stop',
            'StopFailure',
            'Interrupt',
            'SessionEnd'
        ) `
        -Direct $false
}
if ($providers -contains 'Cursor') {
    Update-ProviderConfig `
        -Name 'Cursor' `
        -Path (Join-Path $ConfigRoot '.cursor\hooks.json') `
        -Command "$quotedExecutable --hook cursor" `
        -ProviderKey 'cursor' `
        -Events @('beforeSubmitPrompt', 'preToolUse', 'postToolUse', 'subagentStart', 'subagentStop', 'afterAgentThought', 'afterAgentResponse', 'stop') `
        -Direct $true
}
if ($providers -contains 'Antigravity') {
    Update-AntigravityConfig `
        -Path (Join-Path $ConfigRoot '.gemini\config\hooks.json') `
        -ExecutableCommand "$quotedExecutable --hook antigravity"
}

$userProfile = [System.IO.Path]::GetFullPath([Environment]::GetFolderPath('UserProfile'))
$hasStatusKeyOverride = -not [string]::IsNullOrWhiteSpace($IntegrationStatusKeyOverride)
if ($hasStatusKeyOverride -or
    [string]::Equals($ConfigRoot.TrimEnd('\'), $userProfile.TrimEnd('\'), [StringComparison]::OrdinalIgnoreCase)) {
    $statusKey = if ($hasStatusKeyOverride) { $IntegrationStatusKeyOverride } else { 'HKCU:\Software\AgentLatch' }
    foreach ($integration in @(
        @{ Name = 'Codex'; ProviderKey = 'codex' },
        @{ Name = 'Claude'; ProviderKey = 'claude' }
    )) {
        if ($providers -contains $integration.Name -and
            $PSCmdlet.ShouldProcess($statusKey, "Update $($integration.Name) integration health status")) {
            if (-not (Test-Path -LiteralPath $statusKey)) {
                New-Item -Path $statusKey -Force | Out-Null
            }
            $expectedValueName = "IntegrationExpected$($integration.Name)"
            $commandValueName = "IntegrationCommand$($integration.Name)"
            $hookSeenValueName = "HookSeen$($integration.Name)"
            if ($Uninstall) {
                New-ItemProperty -Path $statusKey -Name $expectedValueName -Value 0 -PropertyType DWord -Force | Out-Null
                Remove-ItemProperty -Path $statusKey -Name $commandValueName -ErrorAction SilentlyContinue
            } else {
                $integrationCommand = if ($integration.Name -eq 'Claude') {
                    [ordered]@{
                        command = $AgentLatchPath
                        args = @('--hook', 'claude')
                    } | ConvertTo-Json -Compress
                } else {
                    $codexCommand
                }
                $previousCommand = ''
                $existingStatus = Get-ItemProperty -Path $statusKey -ErrorAction SilentlyContinue
                if ($null -ne $existingStatus) {
                    $existingCommandProperty = $existingStatus.PSObject.Properties[$commandValueName]
                    if ($null -ne $existingCommandProperty) {
                        $previousCommand = [string]$existingCommandProperty.Value
                    }
                }
                if (-not [string]::Equals($previousCommand, $integrationCommand, [StringComparison]::Ordinal) -and
                    -not ($integration.Name -eq 'Codex' -and (Test-SafeCodexCommand $previousCommand))) {
                    New-ItemProperty -Path $statusKey -Name $hookSeenValueName -Value 0 -PropertyType DWord -Force | Out-Null
                }
                New-ItemProperty -Path $statusKey -Name $expectedValueName -Value 1 -PropertyType DWord -Force | Out-Null
                New-ItemProperty -Path $statusKey -Name $commandValueName -Value $integrationCommand -PropertyType String -Force | Out-Null
            }
        }
    }
}

Write-Host ''
if (-not $WhatIfPreference -and -not [string]::IsNullOrWhiteSpace($InstallMarkerPath)) {
    if ($Uninstall) {
        Remove-Item -LiteralPath $InstallMarkerPath -Force -ErrorAction SilentlyContinue
    } else {
        [System.IO.Directory]::CreateDirectory([System.IO.Path]::GetDirectoryName($InstallMarkerPath)) | Out-Null
        $marker = [pscustomobject]@{
            ConfigRoot = $ConfigRoot
            InstalledAt = [DateTimeOffset]::Now.ToString('O')
        }
        [System.IO.File]::WriteAllText(
            $InstallMarkerPath,
            (($marker | ConvertTo-Json) + [Environment]::NewLine),
            [System.Text.UTF8Encoding]::new($false))
    }
}

if ($WhatIfPreference) {
    Write-Host 'Preview complete. No configuration files were written.'
} elseif ($Uninstall) {
    Write-Host 'Selected AgentLatch lifecycle hooks were removed.'
} else {
    Write-Host 'AgentLatch lifecycle hooks are configured. Restart active agent sessions so they reload their configuration.'
    if ($providers -contains 'Codex') {
        Write-Host 'Review new or changed AgentLatch hooks in Codex before relying on hook signals. Automatic activity detection requires no chat command.'
    }
}
