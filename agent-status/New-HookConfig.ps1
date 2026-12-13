param(
    [Parameter(Mandatory)]
    [ValidateSet('codex', 'claude', 'cursor')]
    [string] $Client
)

$ErrorActionPreference = 'Stop'
$node = (Get-Command node.exe -ErrorAction Stop).Source
$hook = Join-Path $PSScriptRoot 'hook.cjs'
if ($Client -eq 'cursor') {
    $launcher = $node
    if ($launcher -match '\s') {
        $launcher = (New-Object -ComObject Scripting.FileSystemObject).GetFile($node).ShortPath
        if (!$launcher -or $launcher -match '\s') { $launcher = 'node' }
    }
    $cursorCommand = '{0} "{1}" cursor' -f $launcher, $hook
    $cursorEvents = @('sessionStart', 'sessionEnd', 'beforeSubmitPrompt', 'preToolUse', 'postToolUse',
        'postToolUseFailure', 'afterAgentThought', 'afterAgentResponse', 'stop')
    $cursorHooks = [ordered]@{}
    foreach ($event in $cursorEvents) { $cursorHooks[$event] = @(@{ command = $cursorCommand }) }
    @{ version = 1; hooks = $cursorHooks } | ConvertTo-Json -Depth 6
    return
}
$command = "& '{0}' '{1}' {2}" -f $node.Replace("'", "''"), $hook.Replace("'", "''"), $Client
$handler = if ($Client -eq 'claude') { @{ type = 'command'; command = $node; args = @($hook, $Client) } }
else { @{ type = 'command'; command = $command } }
$events = @('SessionStart', 'UserPromptSubmit', 'PreToolUse', 'PostToolUse', 'PermissionRequest', 'Stop', 'SessionEnd')
if ($Client -eq 'codex') { $events += 'Interrupt' }
if ($Client -eq 'claude') { $events += @('Notification', 'PostToolUseFailure') }
$hooks = [ordered]@{}
foreach ($event in $events) {
    $hooks[$event] = @(@{ hooks = @($handler) })
}
@{ hooks = $hooks } | ConvertTo-Json -Depth 7
