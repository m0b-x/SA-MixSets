<#
.SYNOPSIS
Starts the game with a test scenario, prints the results and closes it again. Needs GTA_SA_DIR and an installed MixSets.
.DESCRIPTION
The commands for scenarios are at the top of runner\TestRunner.cpp. Everything that is changed for a test is restored afterwards:
the ini, MixSets.asi, gta_sa.set, and the savegame that a test can create. If this script was interrupted, the next run restores it first.
.EXAMPLE
tests\run.ps1 procobj-same -Ini ProcObjDrawDist=500, ProcObjNaturalPlacement=1
.EXAMPLE
tests\run.ps1 C:\temp\my.txt -Asi C:\temp\build\MixSets.asi -Out C:\temp\results
#>
param(
	[Parameter(Mandatory)][string]$Scenario, # A name from tests\scenarios, or a path
	[string[]]$Ini = @(),                    # Changes of the ini before the game starts: KEY=VALUE, or !KEY to remove a line
	[string]$Asi,                            # Test this one instead of the installed one. With its .pdb next to it, scenarios can use "set" and "get"
	[string[]]$Without = @(),                # Folders in modloader which aren't loaded in this test
	[string[]]$Only = @(),                   # The only folders in modloader which are loaded, MixSets has to be one of them
	[string]$Server,                         # Joins this SA-MP or open.mp server as MixSetsTest, HOST:PORT. Needs the launcher of open.mp
	[string]$Out,                            # Folder for the results, its old files stay
	[int]$Limit = 300                        # Seconds
)
$ErrorActionPreference = 'Stop'
$work = Join-Path $env:TEMP 'MixSets-test'
$bin = Join-Path $work 'bin'
$restore = Join-Path $work 'restore'
$userFiles = Join-Path ([Environment]::GetFolderPath('MyDocuments')) 'GTA San Andreas User Files'

if (-not (Test-Path $Scenario)) { $Scenario = Join-Path $PSScriptRoot "scenarios\$Scenario.txt" }
$Scenario = (Resolve-Path $Scenario).Path
if (-not $Out) { $Out = Join-Path $work ([IO.Path]::GetFileNameWithoutExtension($Scenario)) }
$Out = (New-Item -ItemType Directory -Force $Out).FullName

if ($Asi) { $Asi = (Resolve-Path -LiteralPath $Asi).Path } # Before anything is changed
if (Get-Process gta_sa -ErrorAction SilentlyContinue) { 'somebody is playing, try it later'; exit 6 }

# Only files which were changed by a test are in there
function Restore-Files {
	if (-not (Test-Path "$restore\files.txt")) { return }
	$i = 0
	foreach ($file in Get-Content "$restore\files.txt" -Encoding UTF8) { Copy-Item -LiteralPath "$restore\$i" $file -Force; ++$i }
	Remove-Item "$restore\files.txt"
}
Restore-Files

# Other mods for this one game, without touching the settings of modloader
function Get-ModArguments {
	if (-not $Without -and -not $Only) { return '' }
	$priorities = @{}; $ignored = @(); $section = ''
	foreach ($line in Get-Content "$env:GTA_SA_DIR\modloader\modloader.ini") {
		if ($line -match '^\s*\[(.+)\]') { $section = $Matches[1] }
		elseif ($section -like '*.Priority' -and $line -match '^([^;#].*?)\s*=\s*(\d+)') { $priorities[$Matches[1].ToLower()] = $Matches[2] }
		elseif ($section -like '*.IgnoreMods' -and $line -match '^[^;#]') { $ignored += $line.Trim() }
	}
	$mods = Get-ChildItem "$env:GTA_SA_DIR\modloader" -Directory | Where-Object { $_.Name -notlike '.*' -and $_.Name -notin $ignored -and $_.Name -notin $Without -and (-not $Only -or $_.Name -in $Only) }
	($mods | ForEach-Object {
		$name = $_.Name.ToLower() # Otherwise it ignores the priority
		'-mod "{0}={1}"' -f $name, $(if ($priorities[$name]) { $priorities[$name] } else { 50 })
	}) -join ' '
}

$installed = Get-Item "$env:GTA_SA_DIR\MixSets.asi", "$env:GTA_SA_DIR\scripts\MixSets.asi", "$env:GTA_SA_DIR\modloader\*\MixSets.asi" -ErrorAction SilentlyContinue | Select-Object -First 1
if (-not $installed) { 'MixSets.asi is not installed'; exit 5 }
$iniFile = Join-Path $installed.DirectoryName 'MixSets.ini'

# The test runner
New-Item -ItemType Directory -Force $bin, $restore | Out-Null
$newest = (Get-ChildItem "$PSScriptRoot\runner" | Sort-Object LastWriteTime | Select-Object -Last 1).LastWriteTime
if (-not (Test-Path "$bin\Launcher.exe") -or (Get-Item "$bin\Launcher.exe").LastWriteTime -lt $newest) {
	$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -prerelease -property installationPath
	$env:VCVARS32 = "$vs\VC\Auxiliary\Build\vcvars32.bat"
	$build = & "$PSScriptRoot\build-runner.bat" $bin
	if ($LASTEXITCODE) { $build; exit 5 }
}

$cleoSave = "$env:GTA_SA_DIR\CLEO\cleo_saves\cs7.sav" # Belongs to the savegame of a test
$hadCleoSave = Test-Path $cleoSave
$changed = @($iniFile) + @(if ($Asi) { $installed.FullName }) + @(if (Test-Path "$userFiles\gta_sa.set") { "$userFiles\gta_sa.set" }) + @(if ($hadCleoSave) { $cleoSave }) +
	@(if ($Server) { Get-ChildItem "$userFiles\SAMP" -File -ErrorAction SilentlyContinue | ForEach-Object FullName })
for ($i = 0; $i -lt $changed.Count; ++$i) { Copy-Item -LiteralPath $changed[$i] "$restore\$i" -Force }
Set-Content "$restore\files.txt" $changed -Encoding UTF8
$oldSaves = @(Get-ChildItem $userFiles -File -ErrorAction SilentlyContinue | ForEach-Object Name)

$env:MIXSETS_TEST_SCENARIO = $Scenario
$env:MIXSETS_TEST_OUT = $Out
$env:MIXSETS_TEST_INI = $iniFile
$env:MIXSETS_TEST_PDB = ''
$env:MIXSETS_TEST_ARGUMENTS = Get-ModArguments
$env:MIXSETS_TEST_CLIENTS = ''
if ($Server) {
	$address, $port = $Server -split ':'
	$env:MIXSETS_TEST_ARGUMENTS += " -c -n MixSetsTest -h $address -p $port"
	$env:MIXSETS_TEST_CLIENTS = "$env:LOCALAPPDATA\mp.open.launcher\samp\0.3.7-R5\samp.dll;$env:LOCALAPPDATA\mp.open.launcher\omp\omp-client.dll"
}
Remove-Item -LiteralPath "$Out\result.txt" -ErrorAction SilentlyContinue
$code = 5
try {
	if ($Asi) {
		Copy-Item -LiteralPath $Asi $installed.FullName -Force
		$pdb = [IO.Path]::ChangeExtension($Asi, 'pdb')
		if (Test-Path $pdb) { $env:MIXSETS_TEST_PDB = $pdb }
	}
	& "$bin\Launcher.exe" $env:GTA_SA_DIR "$bin\TestRunner.dll" $Limit $Ini
	$code = $LASTEXITCODE
}
finally {
	Start-Sleep -Milliseconds 300
	Restore-Files
	Copy-Item -LiteralPath (Join-Path $installed.DirectoryName 'MixSets.log') $Out -Force -ErrorAction SilentlyContinue
	if (-not $hadCleoSave) { Remove-Item -LiteralPath $cleoSave -ErrorAction SilentlyContinue }
	foreach ($file in Get-ChildItem $userFiles -File -ErrorAction SilentlyContinue | Where-Object Name -notin $oldSaves) {
		if ($file.Name -in 'GTASAsf8.b', 'RepairGTASaveExtender8.dat') { Remove-Item -LiteralPath $file.FullName } else { "new file: $($file.FullName)" }
	}
}
Get-Content "$Out\result.txt" -ErrorAction SilentlyContinue
"exit code $code (0 = passed, 1 = a check failed, 3 = crash, 4 = time limit, 5 = not started)"
exit $code
