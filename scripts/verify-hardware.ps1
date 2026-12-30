# Checks on a real machine that VigilanTune changes power settings correctly and
# puts everything back. Takes under a minute. Close VigilanTune first, then run:
#
#   powershell -ExecutionPolicy Bypass -File scripts\verify-hardware.ps1
#
# It switches to VigilanTune's own power plan for a few seconds, tries three
# profiles, and returns to your plan. It does this twice. Your plan is never edited. A plan named
# "VigilanTune" stays in the list; you may delete it afterwards.
# The report is printed and saved as vigilantune-report.txt in the current folder.

param(
    [string]$AgentPath,
    [string]$PowerCfg = (Join-Path "$env:SystemRoot" "System32\powercfg.exe"),
    [string]$ReportPath = (Join-Path (Get-Location).Path "vigilantune-report.txt")
)

Set-StrictMode -Version Latest
$ErrorActionPreference = "Stop"

$OurPlan = "7fbdc34d-3932-414f-8e34-4c5e095a6e4b"
$Processor = "54533251-82be-4824-96c1-47b60b740d00"
$EnergyPreference = "36687f9e-e3a5-4dbf-b1dc-15eb381c6863"
$BoostMode = "be337238-0d82-4146-a960-4f3749d470c7"
$GuidPattern = "[0-9a-fA-F]{8}(?:-[0-9a-fA-F]{4}){3}-[0-9a-fA-F]{12}"
$StepTimeoutMs = 30000

$report = New-Object System.Collections.Generic.List[string]
$script:failures = 0

function Add-Line([string]$Text = "") { $report.Add($Text) }

function Add-Check([string]$Name, [bool]$Passed, [string]$Detail = "") {
    if (-not $Passed) { $script:failures++ }
    $line = "[{0}] {1}" -f $(if ($Passed) { "PASS" } else { "FAIL" }), $Name
    if ($Detail) { $line += " ($Detail)" }
    Add-Line $line
}

function Invoke-PowerCfg {
    $output = & $PowerCfg @args
    if ($LASTEXITCODE -ne 0) { throw "powercfg $args failed with code $LASTEXITCODE" }
    return @($output | ForEach-Object { "$_" })
}

function Get-ActivePlan {
    $match = [regex]::Match(((Invoke-PowerCfg /getactivescheme) -join "`n"), $GuidPattern)
    if (-not $match.Success) { throw "The active power plan could not be read." }
    return $match.Value.ToLowerInvariant()
}

function Get-PlanIds {
    return @([regex]::Matches(((Invoke-PowerCfg /list) -join "`n"), $GuidPattern) |
        ForEach-Object { $_.Value.ToLowerInvariant() })
}

# Windows translates the text around these numbers, but the last two are always mains, then battery.
function Get-SettingValues([string]$Plan, [string]$Setting) {
    $numbers = [regex]::Matches(((Invoke-PowerCfg /qh $Plan $Processor $Setting) -join "`n"), "0x([0-9a-fA-F]{8})\b")
    if ($numbers.Count -lt 2) { return $null }
    return @($numbers | Select-Object -Last 2 | ForEach-Object { [Convert]::ToInt64($_.Groups[1].Value, 16) })
}

function Get-MachineFact([scriptblock]$Read) {
    try { return "$(& $Read)".Trim() } catch { return "unknown" }
}

function Find-Agent {
    if ($AgentPath) { return (Resolve-Path -LiteralPath $AgentPath).Path }
    $found = @(Get-ChildItem -LiteralPath (Split-Path -Parent $PSScriptRoot) -Recurse -File -Filter "VigilanTune.Agent.exe" |
        Where-Object { $_.FullName -notmatch "uninstall-fixture" })
    if ($found.Count -ne 1) {
        throw "Found $($found.Count) copies of VigilanTune.Agent.exe near this script. Pass the right one with -AgentPath."
    }
    return $found[0].FullName
}

function Read-Step($Reader) {
    $task = $Reader.ReadLineAsync()
    if (-not $task.Wait($StepTimeoutMs)) { throw "The self-test gave no answer for $($StepTimeoutMs / 1000) seconds." }
    return $task.Result
}

function Invoke-SelfTest([string]$Round) {
    # The program asks for administrator rights for now. Whether it needs them is one of the
    # questions this script answers, so start it with the rights of this window.
    $start = New-Object System.Diagnostics.ProcessStartInfo
    $start.FileName = $agent
    $start.Arguments = "--selftest --step"
    $start.UseShellExecute = $false
    $start.RedirectStandardInput = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $start.EnvironmentVariables["__COMPAT_LAYER"] = "RunAsInvoker"
    $process = [System.Diagnostics.Process]::Start($start)
    $script:process = $process
    $log = $process.StandardError.ReadToEndAsync()

    $seen = @{}
    $restored = $false
    while ($null -ne ($line = Read-Step $process.StandardOutput)) {
        Add-Line "self-test: $line"
        if ($line -match "^PROFILE (\w+) PASS epp_ac=(\d+) epp_dc=(\d+) boost_ac=(\d+) boost_dc=(\d+)$") {
            $name = $Matches[1]
            $said = @([int64]$Matches[2], [int64]$Matches[3], [int64]$Matches[4], [int64]$Matches[5])
            $energy = Get-SettingValues $OurPlan $EnergyPreference
            $boost = Get-SettingValues $OurPlan $BoostMode
            $windows = @($energy) + @($boost)
            Add-Check "${Round}, ${name}: Windows shows the same values" (($windows -join ",") -eq ($said -join ",")) `
                "energy preference $($energy -join '/'), boost mode $($boost -join '/'), mains/battery"
            Add-Check "${Round}, ${name}: VigilanTune's own plan is the active one" ((Get-ActivePlan) -eq $OurPlan)
            $seen[$name] = $windows
            $process.StandardInput.WriteLine("next")
        } elseif ($line -eq "RESTORE PASS") {
            $restored = $true
        }
    }
    if (-not $process.WaitForExit($StepTimeoutMs)) { throw "The self-test did not end." }
    Add-Check "${Round}: self-test finished without errors" (($process.ExitCode -eq 0) -and $restored) "exit code $($process.ExitCode)"
    if ($process.ExitCode -ne 0) {
        # Only these lines: others contain folder names, and so the user name.
        $log.Result -split "`r?`n" | Where-Object { $_ -match "\[Actuator\]" } | ForEach-Object { Add-Line "  log: $_" }
    }

    Add-Check "${Round}: all three profiles ran" ($seen.Count -eq 3)
    if ($seen.ContainsKey("Efficiency") -and $seen.ContainsKey("Performance")) {
        $low = $seen["Efficiency"]; $high = $seen["Performance"]
        Add-Check "${Round}: profiles differ on mains" (($low[0] -ne $high[0]) -or ($low[2] -ne $high[2]))
        Add-Check "${Round}: profiles differ on battery" (($low[1] -ne $high[1]) -or ($low[3] -ne $high[3]))
    }
}

$originalPlan = $null
$script:process = $null
try {
    if (@(Get-Process -Name "VigilanTune.Agent", "VigilanTune.Watchdog" -ErrorAction SilentlyContinue).Count -gt 0) {
        throw "VigilanTune is running. Close it first, then run this script again."
    }
    $agent = Find-Agent

    Add-Line "VigilanTune hardware report"
    Add-Line "Windows: $(Get-MachineFact { $os = Get-CimInstance Win32_OperatingSystem; "$($os.Caption) build $($os.BuildNumber)" })"
    Add-Line "Processor: $(Get-MachineFact { (Get-CimInstance Win32_Processor | Select-Object -First 1).Name })"
    Add-Line "Power source: $(Get-MachineFact {
        Add-Type -AssemblyName System.Windows.Forms
        $line = [System.Windows.Forms.SystemInformation]::PowerStatus.PowerLineStatus
        switch ("$line") { "Online" { "mains" } "Offline" { "battery" } default { "unknown" } } })"
    Add-Line "Running as administrator: $(Get-MachineFact {
        $me = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
        if ($me.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) { "yes" } else { "no" } })"
    Add-Line
    Add-Line "Sleep states (powercfg /a):"
    try { Invoke-PowerCfg /a | ForEach-Object { Add-Line "  $_" } } catch { Add-Line "  not available" }

    $originalPlan = Get-ActivePlan
    if ($originalPlan -eq $OurPlan) {
        $originalPlan = $null
        throw "VigilanTune's own plan is already active. Choose your normal power plan in Windows, then run this again."
    }
    $plansBefore = Get-PlanIds
    $contentBefore = (Invoke-PowerCfg /qh $originalPlan) -join "`n"
    Add-Line
    Add-Line "Active plan before: $originalPlan"
    Add-Line "Plans before:"
    Invoke-PowerCfg /list | ForEach-Object { Add-Line "  $_" }
    Add-Line

    # Twice, because only the second start has to replace the plan left by an earlier one.
    foreach ($round in "First run", "Second run") {
        Add-Line "${round}:"
        Invoke-SelfTest $round
        Add-Check "${round}: your original plan is active again" ((Get-ActivePlan) -eq $originalPlan)
        Add-Line
    }

    $activeAfter = Get-ActivePlan
    $plansAfter = Get-PlanIds
    Add-Line
    Add-Line "Active plan after: $activeAfter"
    Add-Line "Plans after:"
    Invoke-PowerCfg /list | ForEach-Object { Add-Line "  $_" }
    Add-Line
    Add-Check "None of your plans disappeared" (@($plansBefore | Where-Object { $plansAfter -notcontains $_ }).Count -eq 0)
    Add-Check "No plan was added except VigilanTune's own" `
        (@($plansAfter | Where-Object { ($plansBefore -notcontains $_) -and ($_ -ne $OurPlan) }).Count -eq 0)
    Add-Check "Nothing in your original plan changed" (((Invoke-PowerCfg /qh $originalPlan) -join "`n") -eq $contentBefore)
} catch {
    Add-Check "The script ran to the end" $false $_.Exception.Message
} finally {
    if ($script:process -and -not $script:process.HasExited) {
        try { $script:process.Kill(); [void]$script:process.WaitForExit(5000) } catch { Add-Line "The self-test could not be stopped." }
    }
    # Whatever went wrong above, do not leave the user on our plan.
    if ($originalPlan) {
        try {
            if ((Get-ActivePlan) -ne $originalPlan) {
                [void](Invoke-PowerCfg /setactive $originalPlan)
                Add-Check "The app restored your plan by itself" $false "this script had to do it"
            }
        } catch {
            Add-Check "Your original plan could be restored" $false "in Windows, choose the plan $originalPlan yourself"
        }
    }
    Add-Line
    Add-Line $(if ($script:failures -eq 0) { "RESULT: PASS" } else { "RESULT: FAIL ($($script:failures) failed)" })
    $report | ForEach-Object { Write-Host $_ }
    try { $report | Set-Content -LiteralPath $ReportPath -Encoding UTF8 } catch { Write-Host "The report could not be saved: $_" }
}
exit $(if ($script:failures -eq 0) { 0 } else { 1 })
