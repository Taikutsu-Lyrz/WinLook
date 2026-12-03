param(
    [Parameter(Mandatory)]
    [ValidateSet('codex', 'claude')]
    [string] $Client
)

$ErrorActionPreference = 'Stop'
$node = (Get-Command node.exe -ErrorAction Stop).Source
$hook = Join-Path $PSScriptRoot 'hook.cjs'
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
