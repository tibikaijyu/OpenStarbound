param(
  [Parameter(Mandatory)] [string] $Run,
  [ValidateRange(0, 3600)] [int] $WarmSeconds = 120,
  [ValidateRange(1, 28800)] [int] $Seconds = 600,
  [ValidateRange(1, 600)] [int] $ReadyTimeoutSeconds = 60,
  [ValidateRange(1, 600)] [int] $ShutdownTimeoutSeconds = 15,
  [switch] $TitleOnly,
  [string] $PresentMon,
  [switch] $PresentMonQpcTime,
  [switch] $PresentMonDisplayMetadata,
  [uint32] $PresentMonEventBufferSize,
  [ValidatePattern('^[0-9A-Fa-f]{1,16}$')] [string] $AffinityMask,
  [scriptblock] $OnWorldReady,
  [scriptblock] $OnMeasurementBoundary
)

$ErrorActionPreference = 'Stop'
$runPath = (Resolve-Path -LiteralPath $Run).Path
$fixture = Get-Content -LiteralPath (Join-Path $runPath 'fixture.json') -Raw | ConvertFrom-Json
if (!$TitleOnly -and $fixture.config.performanceFixtureAutoJoin -notin @('singleplayer', 'loopback')) {
  throw 'Stage an automatic benchmark run with an offline checkpoint first.'
}
if ($TitleOnly -and $fixture.config.performanceFixtureAutoJoin) {
  throw 'Use a staging directory without automatic world entry for a title run.'
}
$bin = $fixture.binary.path
if ((Get-FileHash -LiteralPath $bin).Hash -ne $fixture.binary.sha256) {
  throw 'The benchmark executable does not match the fixture manifest.'
}
$log = Join-Path $runPath 'logs/starbound.log'
if (Test-Path -LiteralPath $log) {
  throw 'Use a new staging directory for each benchmark run.'
}

$boot = Join-Path $runPath 'sbinit.config'
$marker = if ($TitleOnly) { 'Title world is' } else { 'Performance fixture entered world' }
if ($AffinityMask) {
  . (Join-Path $PSScriptRoot 'windows_affinity.ps1')
  $AffinityMask = ([Convert]::ToUInt64($AffinityMask, 16)).ToString('X')
  $child = [OpenStarboundBenchmarkAffinity]::Start($bin, $boot, (Split-Path -Parent $bin), $AffinityMask)
} else {
  $child = Start-Process -FilePath $bin -ArgumentList '-bootconfig', ('"' + $boot + '"') `
      -WorkingDirectory (Split-Path -Parent $bin) -WindowStyle Hidden -PassThru
}
$ready = $false
$clock = [Diagnostics.Stopwatch]::StartNew()
$memory = [Collections.Generic.List[object]]::new()
$affinitySamples = [Collections.Generic.List[object]]::new()
function Confirm-GameAffinity([string] $Boundary) {
  if (!$AffinityMask) { return }
  $observed = [OpenStarboundBenchmarkAffinity]::ReadMask($child)
  $affinitySamples.Add([ordered]@{ boundary = $Boundary; mask_hex = $observed; pid = $child.Id })
  if ($observed -ne $AffinityMask) { throw "Game affinity changed at $Boundary in $runPath" }
}
function Wait-WithMemory([int] $Milliseconds) {
  $deadline = $clock.ElapsedMilliseconds + $Milliseconds
  while ($clock.ElapsedMilliseconds -lt $deadline) {
    $child.Refresh()
    if ($child.HasExited) {
      return $true
    }
    $memory.Add([pscustomobject] @{
      elapsed_seconds = [Math]::Round($clock.Elapsed.TotalSeconds, 3)
      working_set_bytes = $child.WorkingSet64
      private_bytes = $child.PrivateMemorySize64
    })
    $remaining = [Math]::Max(0, $deadline - $clock.ElapsedMilliseconds)
    if ($child.WaitForExit([int][Math]::Min(5000, $remaining))) {
      return $true
    }
  }
  return $child.HasExited
}

try {
  Confirm-GameAffinity 'startup'
  while (!$child.HasExited -and $clock.Elapsed.TotalSeconds -lt $ReadyTimeoutSeconds) {
    if ((Test-Path -LiteralPath $log) -and
        (Select-String -LiteralPath $log -SimpleMatch $marker -Quiet)) {
      $ready = $true
      break
    }
    Start-Sleep -Milliseconds 250
  }
  if (!$ready) {
    throw "The benchmark client did not reach its marker: $marker"
  }
  if ($OnWorldReady) {
    & $OnWorldReady $child.Id $runPath
  }
  if (Wait-WithMemory (1000 * $WarmSeconds)) {
    throw 'The benchmark client exited during warmup.'
  }
  Confirm-GameAffinity 'measurement-start'
  if ($OnMeasurementBoundary) {
    & $OnMeasurementBoundary $child.Id $runPath 'start'
  }
  if ($PresentMon) {
    $csv = Join-Path $runPath 'presentmon.csv'
    $presentMonError = Join-Path $runPath 'presentmon-error.log'
    $presentMonOptions = @('--process_id', $child.Id, '--session_name', ('OpenStarboundP0-' + $child.Id),
      '--timed', $Seconds, '--terminate_after_timed', '--no_console_stats', '--no_track_input',
      '--output_file', ('"' + $csv + '"'))
    if ($PresentMonEventBufferSize) {
      $presentMonOptions += @('--set_circular_buffer_size', $PresentMonEventBufferSize)
    }
    if ($PresentMonQpcTime) {
      $presentMonOptions += '--qpc_time'
    }
    if ($PresentMonDisplayMetadata) {
      $presentMonOptions += @('--v2_metrics', '--write_display_metadata')
    } else {
      $presentMonOptions += '--v1_metrics'
    }
    $pm = Start-Process -FilePath (Resolve-Path -LiteralPath $PresentMon).Path -WindowStyle Hidden -PassThru `
      -ArgumentList $presentMonOptions `
      -RedirectStandardOutput (Join-Path $runPath 'presentmon.log') `
      -RedirectStandardError $presentMonError
    try {
      $deadline = $clock.ElapsedMilliseconds + 1000L * ($Seconds + 20)
      while (!$pm.WaitForExit([int][Math]::Clamp($deadline - $clock.ElapsedMilliseconds, 0L, 15000L))) {
        if ($clock.ElapsedMilliseconds -ge $deadline) { throw 'PresentMon did not finish recording.' }
        Confirm-GameAffinity 'measurement-sample'
      }
    } finally {
      if (!$pm.HasExited) {
        $pm.Kill()
        $pm.WaitForExit()
      }
    }
    if ($pm.ExitCode -ne 0 -or !(Test-Path -LiteralPath $csv) -or $child.HasExited) {
      throw 'The benchmark did not collect a complete PresentMon run.'
    }
    if (Select-String -LiteralPath $presentMonError -Pattern '\b[1-9][\d,]* overflowed present events\b' -Quiet) {
      throw 'PresentMon overflowed its present event buffer.'
    }
  } elseif (Wait-WithMemory (1000 * ($Seconds + 1))) {
    throw 'The benchmark client exited before the measurement window ended.'
  }
  Confirm-GameAffinity 'measurement-end'
  if ($OnMeasurementBoundary) {
    & $OnMeasurementBoundary $child.Id $runPath 'end'
  }
} finally {
  $forced = $false
  if (!$child.HasExited) {
    [void] $child.CloseMainWindow()
    if (!$child.WaitForExit(1000 * $ShutdownTimeoutSeconds)) {
      $forced = $true
      $child.Kill()
      $child.WaitForExit()
    }
  }
  $report = @{
    expected_source_id = $fixture.revision
    reached_marker = $ready
    marker = $marker
    warmup_seconds = $WarmSeconds
    requested_measurement_seconds = $Seconds
    shutdown_timeout_seconds = $ShutdownTimeoutSeconds
    presentmon_event_buffer_size = $PresentMonEventBufferSize
    requested_affinity_hex = $AffinityMask
    affinity_observations = $affinitySamples.ToArray()
    forced_shutdown = $forced
    exit_code = $child.ExitCode
  } | ConvertTo-Json -Depth 4
  [IO.File]::WriteAllText((Join-Path $runPath 'execution.json'), $report)
  if ($memory.Count) {
    $memory | Export-Csv -LiteralPath (Join-Path $runPath 'memory.csv') -NoTypeInformation
  }
  $captureDirectory = Join-Path $runPath 'storage/performance'
  if (Test-Path -LiteralPath (Join-Path $captureDirectory 'capture.json')) {
    $manifest = Join-Path $captureDirectory 'manifest.json'
    Copy-Item -LiteralPath (Join-Path $runPath 'fixture.json') -Destination $manifest
  }
}
if ($forced) {
  throw 'The benchmark client exceeded its shutdown timeout.'
}
if ($child.ExitCode -ne 0) {
  throw 'The benchmark client did not shut down cleanly.'
}
