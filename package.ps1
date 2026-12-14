[CmdletBinding()]
param(
    [string]$Version = "",
    [switch]$SkipBuild
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
$iniPath = Join-Path $root "addon.ini"

function Parse-AddonIni {
    param([string]$Path)
    $meta = [ordered]@{
        id          = "gekkonet"
        name        = "GekkoNet Rollback"
        version     = ""
        author      = ""
        description = ""
        url         = ""
    }
    $inAddon = $false
    foreach ($raw in (Get-Content -Path $Path -Encoding UTF8)) {
        $line = $raw.Trim()
        if (-not $line -or $line.StartsWith(";") -or $line.StartsWith("#")) { continue }
        if ($line.StartsWith("[")) {
            $inAddon = ($line -ieq "[Addon]")
            continue
        }
        if (-not $inAddon) { continue }
        $eq = $line.IndexOf("=")
        if ($eq -lt 1) { continue }
        $k = $line.Substring(0, $eq).Trim().ToLower()
        $v = $line.Substring($eq + 1).Trim()
        if ($meta.Contains($k)) { $meta[$k] = $v }
    }
    return $meta
}

$meta = Parse-AddonIni -Path $iniPath
$rawVersion = if ($Version) { $Version.Trim() } else { $meta.version }
if (-not $rawVersion) { throw "Version not found in $iniPath" }

$cleanVersion = $rawVersion -replace '^[vV]', ''
$tag = "v$cleanVersion"
$folderName = "GekkoNet"
$zipName = "UNI2-GekkoNet-$cleanVersion.zip"

if (-not $SkipBuild) {
    $buildBat = Join-Path $root "build.bat"
    & cmd /c "`"$buildBat`" Release rebuild"
    if ($LASTEXITCODE -ne 0) { throw "Release build failed with exit code $LASTEXITCODE" }
}

$dllSrc = Join-Path $root "bin\Release\GekkoNet.dll"
if (-not (Test-Path $dllSrc)) { throw "Missing compiled Release DLL: $dllSrc" }

$dist = Join-Path $root "dist"
$stage = Join-Path $dist $folderName
$zip = Join-Path $dist $zipName
$manifestPath = Join-Path $dist "addon-manifest.json"

if (Test-Path $stage) { Remove-Item $stage -Recurse -Force }
if (Test-Path $zip) { Remove-Item $zip -Force }
New-Item -ItemType Directory -Force $stage | Out-Null

$stagedIni = Join-Path $stage "addon.ini"
$iniContent = Get-Content -Path $iniPath -Raw -Encoding UTF8
$iniUpdated = $iniContent -replace '(?m)^(\s*Version\s*=\s*).*$', "`${1}$cleanVersion"
[IO.File]::WriteAllText($stagedIni, $iniUpdated, (New-Object System.Text.UTF8Encoding $false))

Copy-Item $dllSrc (Join-Path $stage "GekkoNet.dll") -Force

Compress-Archive -Path $stage -DestinationPath $zip -Force
$hash = (Get-FileHash -Algorithm SHA256 -Path $zip).Hash.ToLower()
$size = (Get-Item $zip).Length

$manifest = [ordered]@{
    schemaVersion = 1
    id            = $meta.id
    folder        = $folderName
    name          = $meta.name
    version       = $cleanVersion
    tag           = $tag
    author        = $meta.author
    description   = $meta.description
    repo          = $meta.url
    assetName     = $zipName
    sha256        = $hash
}
$manifestJson = $manifest | ConvertTo-Json -Depth 4
[IO.File]::WriteAllText($manifestPath, $manifestJson, (New-Object System.Text.UTF8Encoding $false))

Write-Host "Packaged GekkoNet add-on $cleanVersion ($tag)"
Write-Host "  -> $zip ($size bytes)"
Write-Host "  -> $manifestPath"
Write-Host "  sha256: $hash"
