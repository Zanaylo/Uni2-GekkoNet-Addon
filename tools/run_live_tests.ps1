param(
	[string]$GameDir = 'D:\Jogos\steam\steamapps\common\UNDER NIGHT IN-BIRTH II Sys Celes',
	[string]$AddonRepo = 'D:\Hobby\Uni2\UNI2-GekkoNet',
	[string]$PlaylistMode = 'default',
	[int]$TimeoutSec = 360,
	[bool]$Deploy = $true,
	[bool]$InjectP1Inputs = $true,
	[string]$ReportPath = ''
)

$ErrorActionPreference = 'Stop'
$PipeName = 'uni2-im-harness'
$ModIniPath = Join-Path $GameDir 'UNI2-IM\Config\Mod.ini'
$LogsDir = Join-Path $GameDir 'UNI2-IM\Logs'
$AddonDestDir = Join-Path $GameDir 'UNI2-IM\Addons\GekkoNet'

function Send-Harness([string]$Line, [int]$ConnectMs = 2000) {
	$pipe = [System.IO.Pipes.NamedPipeClientStream]::new('.', $PipeName, [System.IO.Pipes.PipeDirection]::InOut)
	try {
		$pipe.Connect($ConnectMs)
	} catch {
		$pipe.Dispose()
		return $null
	}
	try {
		$writer = [System.IO.StreamWriter]::new($pipe, [System.Text.UTF8Encoding]::new($false))
		$writer.NewLine = "`n"
		$writer.AutoFlush = $true
		$reader = [System.IO.StreamReader]::new($pipe)
		$writer.WriteLine($Line)
		return $reader.ReadLine()
	} finally {
		$pipe.Dispose()
	}
}

function Get-CurrentScene {
	$reply = Send-Harness 'scene' 1500
	if ($reply -match '^ok\s+(-?\d+)') {
		return [int64]$Matches[1]
	}
	return [int64]-999
}

function Set-IniKey([string[]]$Lines, [string]$Section, [string]$Key, [string]$Value) {
	$sectionHeader = "[$Section]"
	$inSection = $false
	$sectionFound = $false
	$keyFound = $false
	$out = [System.Collections.Generic.List[string]]::new()

	for ($i = 0; $i -lt $Lines.Count; $i++) {
		$line = $Lines[$i]
		if ($line -match '^\s*\[(.+)\]\s*$') {
			if ($inSection -and -not $keyFound) {
				$out.Add("$Key=$Value")
				$keyFound = $true
			}
			$inSection = ($Matches[1].Trim() -ieq $Section)
			if ($inSection) { $sectionFound = $true }
			$out.Add($line)
			continue
		}

		if ($inSection -and $line -match "^\s*$([regex]::Escape($Key))\s*=") {
			$out.Add("$Key=$Value")
			$keyFound = $true
			continue
		}

		$out.Add($line)
	}

	if ($inSection -and -not $keyFound) {
		$out.Add("$Key=$Value")
		$keyFound = $true
	} elseif (-not $sectionFound) {
		$out.Add($sectionHeader)
		$out.Add("$Key=$Value")
	}

	return ,$out.ToArray()
}

function Stop-GameCleanly {
	$proc = Get-Process -Name uni2 -ErrorAction SilentlyContinue
	if (-not $proc) { return }
	try {
		$proc.CloseMainWindow() | Out-Null
		if (-not $proc.WaitForExit(10000)) {
			Stop-Process -Id $proc.Id -Force -ErrorAction SilentlyContinue
		}
	} catch {
		Stop-Process -Name uni2 -Force -ErrorAction SilentlyContinue
	}
	Start-Sleep -Milliseconds 500
}

$existingProc = Get-Process -Name uni2 -ErrorAction SilentlyContinue
if ($existingProc) {
	Write-Host "[runner] Closing existing uni2.exe..."
	Stop-GameCleanly
}

if ($Deploy) {
	$dllSrc = Join-Path $AddonRepo 'bin\Release\GekkoNet.dll'
	$iniSrc = Join-Path $AddonRepo 'addon.ini'
	if (-not (Test-Path $dllSrc)) {
		throw "GekkoNet.dll not found at $dllSrc - run build.bat Release first"
	}
	New-Item -ItemType Directory -Force -Path $AddonDestDir | Out-Null
	Copy-Item -Path $dllSrc -Destination (Join-Path $AddonDestDir 'GekkoNet.dll') -Force
	Copy-Item -Path $iniSrc -Destination (Join-Path $AddonDestDir 'addon.ini') -Force
	Write-Host "[runner] Deployed GekkoNet.dll + addon.ini to $AddonDestDir"
}

$modIniBackup = $null
if (Test-Path $ModIniPath) {
	$modIniBackup = [System.IO.File]::ReadAllBytes($ModIniPath)
}

$playlistCompleted = $false
$crashed = $false
$activeLogPath = $null

try {
	$iniLines = if (Test-Path $ModIniPath) { Get-Content -Path $ModIniPath } else { @() }
	$iniLines = Set-IniKey $iniLines 'Addon.gekkonet' 'Enabled' '1'
	$iniLines = Set-IniKey $iniLines 'Addon.gekkonet' 'LoopbackAutoStart' '1'
	$iniLines = Set-IniKey $iniLines 'Addon.gekkonet' 'LoopbackPlaylist' $PlaylistMode
	$iniLines = Set-IniKey $iniLines 'Addon.gekkonet' 'ShowReadout' '1'
	$iniLines = Set-IniKey $iniLines 'Addon.gekkonet' 'ShowToast' '1'
	Set-Content -Path $ModIniPath -Value $iniLines -Encoding ASCII

	$beforeLogs = @{}
	if (Test-Path $LogsDir) {
		Get-ChildItem $LogsDir -Filter 'UNI2_IM_*.log' | ForEach-Object { $beforeLogs[$_.FullName] = $true }
	}

	Write-Host "[runner] Launching uni2.exe with UNI2_IM_HARNESS=1 (playlist=$PlaylistMode)..."
	$env:UNI2_IM_HARNESS = '1'
	$launchTime = Get-Date
	$gameProc = Start-Process -FilePath (Join-Path $GameDir 'uni2.exe') -WorkingDirectory $GameDir -PassThru

	$harnessUp = $false
	$harnessDeadline = (Get-Date).AddSeconds(60)
	while ((Get-Date) -lt $harnessDeadline) {
		if ($gameProc.HasExited) {
			throw "uni2.exe exited prematurely during boot (exit code $($gameProc.ExitCode))"
		}
		$ping = Send-Harness 'ping' 1000
		if ($ping -like 'ok*') {
			$harnessUp = $true
			Write-Host "[runner] Harness up: $ping"
			break
		}
		Start-Sleep -Milliseconds 500
	}
	if (-not $harnessUp) {
		throw "Harness never came up within 60s"
	}

	$winReply = Send-Harness 'window' 2000
	Write-Host "[runner] Window: $winReply"

	$logWaitDeadline = (Get-Date).AddSeconds(15)
	while ((Get-Date) -lt $logWaitDeadline -and -not $activeLogPath) {
		$newest = Get-ChildItem $LogsDir -Filter 'UNI2_IM_*.log' -ErrorAction SilentlyContinue |
			Where-Object { -not $beforeLogs.ContainsKey($_.FullName) -and $_.LastWriteTime -ge $launchTime.AddSeconds(-2) } |
			Sort-Object LastWriteTime -Descending | Select-Object -First 1
		if ($newest) {
			$activeLogPath = $newest.FullName
			Write-Host "[runner] Tracking log: $activeLogPath"
			break
		}
		Start-Sleep -Milliseconds 250
	}

	Write-Host "[runner] Navigating boot/title screens to Main Menu (scene 5)..."
	$menuDeadline = (Get-Date).AddSeconds(60)
	$lastKeyMs = [Environment]::TickCount
	while ((Get-Date) -lt $menuDeadline) {
		if ($gameProc.HasExited) {
			throw "uni2.exe exited before reaching main menu"
		}
		$sc = Get-CurrentScene
		if ($sc -eq 5) {
			Write-Host "[runner] Reached Main Menu (scene 5)!"
			break
		}
		$nowMs = [Environment]::TickCount
		if ($nowMs - $lastKeyMs -ge 1500) {
			Send-Harness 'keys hold=4 gap=8 ENTER' 1500 | Out-Null
			$lastKeyMs = $nowMs
		}
		Start-Sleep -Milliseconds 400
	}

	if ((Get-CurrentScene) -ne 5) {
		throw "Failed to reach Main Menu (scene 5), current scene: $(Get-CurrentScene)"
	}

	Write-Host "[runner] Waiting for GekkoNet automated playlist (timeout ${TimeoutSec}s)..."
	$suiteDeadline = (Get-Date).AddSeconds($TimeoutSec)
	$lastLineCount = 0
	$lastInputInjectMs = [Environment]::TickCount
	$inputPatternIndex = 0
	$inputPatterns = @(
		'keys hold=8 gap=4 D,D,J',
		'keys hold=8 gap=4 A,S,K',
		'keys hold=6 gap=4 D,J,K,L',
		'keys hold=10 gap=4 A,A,J'
	)

	while ((Get-Date) -lt $suiteDeadline) {
		if ($gameProc.HasExited) {
			Write-Host "[runner] WARNING: uni2.exe exited while playlist was running (code $($gameProc.ExitCode))"
			break
		}

		if ($activeLogPath -and (Test-Path $activeLogPath)) {
			$lines = Get-Content -Path $activeLogPath -ErrorAction SilentlyContinue
			if ($lines -and $lines.Count -gt $lastLineCount) {
				for ($i = $lastLineCount; $i -lt $lines.Count; $i++) {
					$ln = $lines[$i]
					if ($ln -match 'GekkoNet:|CRASH:|unhandled|SceneWatch:') {
						Write-Host "  $ln"
					}
					if ($ln -match 'CRASH:') {
						$crashed = $true
					}
					if ($ln -match 'GekkoNet: automated playlist complete') {
						$playlistCompleted = $true
					}
				}
				$lastLineCount = $lines.Count
			}
		}

		if ($crashed -or $playlistCompleted) {
			break
		}

		if ($InjectP1Inputs) {
			$nowMs = [Environment]::TickCount
			if ($nowMs - $lastInputInjectMs -ge 1200) {
				$sc = Get-CurrentScene
				if ($sc -eq 1) {
					$cmd = $inputPatterns[$inputPatternIndex % $inputPatterns.Count]
					Send-Harness $cmd 1000 | Out-Null
					$inputPatternIndex++
				}
				$lastInputInjectMs = $nowMs
			}
		}

		Start-Sleep -Milliseconds 350
	}

	if (-not $playlistCompleted -and -not $crashed) {
		Write-Host "[runner] Timed out after ${TimeoutSec}s waiting for playlist completion."
	}
} finally {
	Write-Host "[runner] Closing uni2.exe cleanly..."
	Stop-GameCleanly

	if ($null -ne $modIniBackup) {
		[System.IO.File]::WriteAllBytes($ModIniPath, $modIniBackup)
		Write-Host "[runner] Restored original Mod.ini"
	}
}

if ($activeLogPath -and (Test-Path $activeLogPath)) {
	$allLines = Get-Content -Path $activeLogPath
	$gekkoLines = $allLines | Where-Object { $_ -match 'GekkoNet:' }
	$crashLines = $allLines | Where-Object { $_ -match 'CRASH:' }
	$hitchLines = $allLines | Where-Object { $_ -match 'Net: hitch:' }

	Write-Host ""
	Write-Host "==================== LIVE TEST SUMMARY ===================="
	Write-Host "Log: $activeLogPath"
	Write-Host "Playlist completed: $playlistCompleted | Crashed: $crashed | Hitches: $($hitchLines.Count)"
	Write-Host ""
	foreach ($gl in $gekkoLines) {
		Write-Host $gl
	}
	Write-Host "==========================================================="

	if ($ReportPath) {
		$report = [System.Collections.Generic.List[string]]::new()
		$report.Add("# GekkoNet Live Test Run ($PlaylistMode)")
		$report.Add("")
		$report.Add("- Log: ``$activeLogPath``")
		$report.Add("- Completed: ``$playlistCompleted`` | Crashed: ``$crashed`` | Hitches: ``$($hitchLines.Count)``")
		$report.Add("")
		$report.Add('```')
		foreach ($gl in $gekkoLines) { $report.Add($gl) }
		$report.Add('```')
		Set-Content -Path $ReportPath -Value $report -Encoding UTF8
	}
}

if ($crashed -or -not $playlistCompleted) {
	exit 1
}
exit 0
