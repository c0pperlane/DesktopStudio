<#
.SYNOPSIS
Compares the idle desktop baseline with a minute clock and a fully covered CPU widget.
.DESCRIPTION
Run when the PC is idle, with Studio and its runtime closed. Uses one plain maximized test
window as the same backdrop throughout all three phases. Each phase lasts five minutes by
default. Process CPU/working set measurements need no tracing privileges. Add -CaptureWpr
to explicitly record CPU and GPU ETL traces under uniquely named WPR sessions.
#>
[CmdletBinding()]
param(
    [string]$Runtime = (Join-Path $PSScriptRoot '..\bin\Runtime.exe'),
    [ValidateRange(1,3600)][int]$Seconds = 300,
    [string]$OutDir = (Join-Path $env:TEMP ('DesktopStudio-measure-' + [DateTime]::Now.ToString('yyyyMMdd-HHmmss-fff'))),
    [switch]$CaptureWpr,
    [switch]$Status,
    [switch]$CoverOnly
)
$ErrorActionPreference = 'Stop'
if ($Status) {
    $wprTool = Get-Command wpr.exe -ErrorAction SilentlyContinue
    if ($wprTool) { & $wprTool.Source -status }
    Write-Output ('Running Desktop Studio runtimes: ' + @(Get-Process Runtime -ErrorAction SilentlyContinue).Count)
    return
}
if ($CoverOnly) {
    Add-Type 'using System; using System.Runtime.InteropServices; public static class StudioMeasureDpi { [DllImport("user32.dll")] public static extern bool SetProcessDpiAwarenessContext(IntPtr value); }'
    [void][StudioMeasureDpi]::SetProcessDpiAwarenessContext([IntPtr](-4))
    Add-Type -AssemblyName System.Windows.Forms
    Add-Type -AssemblyName System.Drawing
    $window = New-Object Windows.Forms.Form
    $window.Text = 'Desktop Studio idle measurement'
    $window.StartPosition = 'Manual'
    $window.Location = [Windows.Forms.Screen]::PrimaryScreen.WorkingArea.Location
    $window.WindowState = 'Maximized'
    $window.BackColor = [Drawing.Color]::FromArgb(32,32,32)
    [Windows.Forms.Application]::Run($window)
    $window.Dispose()
    return
}

$Runtime = (Resolve-Path -LiteralPath $Runtime).Path
if (Get-Process Runtime -ErrorAction SilentlyContinue | Where-Object { $_.SessionId -eq (Get-Process -Id $PID).SessionId }) {
    throw 'Close the running widget runtime before measuring the stock baseline.'
}
$OutDir = [IO.Path]::GetFullPath($OutDir)
[void][IO.Directory]::CreateDirectory($OutDir)
$sessionDir = Join-Path $OutDir ('run-' + [Guid]::NewGuid().ToString('N'))
[void][IO.Directory]::CreateDirectory($sessionDir)
$utf8 = New-Object Text.UTF8Encoding($false)
$phaseRows = New-Object Collections.Generic.List[object]
$coverProcess = $null
$runtimeProcess = $null
$wprTool = Get-Command wpr.exe -ErrorAction SilentlyContinue
$sessionId = (Get-Process -Id $PID).SessionId

function Invoke-OwnedWpr([string[]]$Arguments) {
    $start = New-Object Diagnostics.ProcessStartInfo
    $start.FileName = $wprTool.Source
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardError = $true
    $start.RedirectStandardOutput = $true
    $start.Arguments = (($Arguments | ForEach-Object { '"' + $_.Replace('"','\"') + '"' }) -join ' ')
    $command = [Diagnostics.Process]::Start($start)
    try {
        $output = $command.StandardOutput.ReadToEndAsync()
        $errors = $command.StandardError.ReadToEndAsync()
        $command.WaitForExit()
        return [pscustomobject]@{ code=$command.ExitCode; text=($output.Result + ' ' + $errors.Result).Trim() }
    } finally { $command.Dispose() }
}
function ProcessSnapshot {
    $values = @{}
    foreach ($p in @(Get-Process explorer,dwm,Runtime -ErrorAction SilentlyContinue | Where-Object SessionId -eq $sessionId)) {
        $values[$p.Id] = [pscustomobject]@{ name = $p.ProcessName; cpu = [double]$p.CPU; working = [long]$p.WorkingSet64 }
    }
    return $values
}
function RuntimeSnapshot([string]$Dir) {
    $inspect = Start-Process -FilePath $Runtime -ArgumentList @('--profile',('"' + (Join-Path $Dir 'layout.json') + '"'),'--inspect') -WindowStyle Hidden -Wait -PassThru
    if ($inspect.ExitCode -ne 0) { throw 'Could not read the live runtime inspector.' }
    return (Get-Content -Raw -LiteralPath (Join-Path $Dir 'performance.json') | ConvertFrom-Json)
}
function StopOwnedRuntime {
    if (!$runtimeProcess -or $runtimeProcess.HasExited) { return }
    $close = Start-Process -FilePath $Runtime -ArgumentList @('--stop','--expected-pid',[string]$runtimeProcess.Id) -WindowStyle Hidden -Wait -PassThru
    if (!$runtimeProcess.WaitForExit(5000)) { $runtimeProcess.Kill(); $runtimeProcess.WaitForExit() }
}
try {
    $engine = (Get-Process -Id $PID).Path
    $coverProcess = Start-Process -FilePath $engine -ArgumentList @('-NoProfile','-File',('"' + $PSCommandPath + '"'),'-CoverOnly') -WindowStyle Hidden -PassThru
    $ready = [Diagnostics.Stopwatch]::StartNew()
    do {
        Start-Sleep -Milliseconds 150
        $coverProcess.Refresh()
        if ($coverProcess.HasExited) { throw 'The test backdrop could not start.' }
    } while ($coverProcess.MainWindowHandle -eq 0 -and $ready.Elapsed.TotalSeconds -lt 15)
    if ($coverProcess.MainWindowHandle -eq 0) { throw 'The test backdrop did not become visible.' }
    foreach ($phase in @('baseline','clock','covered')) {
        $before = $null
        if ($phase -ne 'baseline') {
            $phaseDir = Join-Path $sessionDir $phase
            [void][IO.Directory]::CreateDirectory($phaseDir)
            $widget = if ($phase -eq 'clock') {
                @{ id='probe-clock'; type='clock'; surface='top'; group='right'; width=100; height=32 }
            } else {
                @{ id='probe-cpu'; type='cpu'; surface='desktop'; x=100; y=100; width=180; height=90 }
            }
            $profileFile = Join-Path $phaseDir 'layout.json'
            [IO.File]::WriteAllText($profileFile,(@{version=1; name='Measurement'; reserveEdge=$false; widgets=@($widget)} | ConvertTo-Json -Depth 5),$utf8)
            $runtimeProcess = Start-Process -FilePath $Runtime -ArgumentList @('--profile',('"' + $profileFile + '"')) -WindowStyle Hidden -PassThru
            Start-Sleep -Seconds 2
            if ($runtimeProcess.HasExited) { throw "The $phase runtime exited during startup." }
            $before = RuntimeSnapshot $phaseDir
            if ($before.widgets.Count -ne 1 -or [bool]$before.widgets[0].visible -ne ($phase -eq 'clock')) {
                throw "Unexpected widget visibility before the $phase recording. Keep the test backdrop on the primary display."
            }
        }
        $traceName = 'DesktopStudio-' + $phase + '-' + [Guid]::NewGuid().ToString('N')
        $traceOwned = $false
        $tracePath = $null
        $traceStatus = 'Disabled'
        try {
            if ($CaptureWpr -and $wprTool) {
                $startResult = Invoke-OwnedWpr @('-start','CPU.light','-start','GPU.light','-filemode','-instancename',$traceName)
                $traceOwned = $startResult.code -eq 0
                $traceStatus = if ($traceOwned) { 'Recording' } else { 'Unavailable: ' + $startResult.text }
            } elseif ($CaptureWpr) { $traceStatus = 'WPR unavailable' }
            Write-Output "Measuring $phase for $Seconds seconds."
            $start = ProcessSnapshot
            $elapsed = [Diagnostics.Stopwatch]::StartNew()
            Start-Sleep -Seconds $Seconds
            $elapsed.Stop()
            $finish = ProcessSnapshot
            if ($traceOwned) {
                $tracePath = Join-Path $sessionDir ($phase + '.etl')
                $stopResult = Invoke-OwnedWpr @('-stop',$tracePath,'-skipPdbGen','-instancename',$traceName)
                if ($stopResult.code -ne 0) { throw ('Stopping the owned WPR session failed: ' + $stopResult.text) }
                $traceOwned = $false
                $traceStatus = 'Captured'
            }
        } finally {
            if ($traceOwned) { Invoke-OwnedWpr @('-cancel','-instancename',$traceName) | Out-Null }
        }
        $stats = @(
            foreach ($id in $finish.Keys) {
                if ($start.ContainsKey($id)) {
                    [pscustomobject]@{ name=$finish[$id].name; pid=$id; cpuSeconds=$finish[$id].cpu-$start[$id].cpu; finalWorkingSetBytes=$finish[$id].working }
                }
            }
        )
        $after = if ($runtimeProcess) { RuntimeSnapshot $phaseDir } else { $null }
        $phaseRows.Add([pscustomobject]@{phase=$phase; durationSeconds=$elapsed.Elapsed.TotalSeconds; traceStatus=$traceStatus; tracePath=$tracePath; processes=$stats; before=$before; after=$after})
        StopOwnedRuntime
        $runtimeProcess = $null
    }
} finally {
    StopOwnedRuntime
    if ($coverProcess -and !$coverProcess.HasExited) {
        [void]$coverProcess.CloseMainWindow()
        if (!$coverProcess.WaitForExit(3500)) { $coverProcess.Kill() }
    }
    $result = Join-Path $sessionDir 'measurement.json'
    [IO.File]::WriteAllText($result,(ConvertTo-Json -InputObject @($phaseRows.ToArray()) -Depth 10),$utf8)
    Write-Output $result
}
