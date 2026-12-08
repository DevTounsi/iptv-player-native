$ErrorActionPreference = "Stop"

$RepoRoot = Split-Path -Parent $PSScriptRoot
$BuildDir = Join-Path $RepoRoot "build"
$DistDir = Join-Path $RepoRoot "dist\player_iptv-windows-x64"
$MsysUcrtBin = "C:\msys64\ucrt64\bin"
$MsysBash = "C:\msys64\usr\bin\bash.exe"

if (!(Test-Path $MsysUcrtBin) -or !(Test-Path $MsysBash)) {
    throw "MSYS2 UCRT64 introuvable sous C:\msys64"
}

$env:PATH = "$MsysUcrtBin;$env:PATH"

Write-Host "[1/4] Configuration et compilation Release..."
cmake -S $RepoRoot -B $BuildDir -G Ninja -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

cmake --build $BuildDir
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[2/4] Préparation du dossier bundle $DistDir..."
if (Test-Path $DistDir) {
    Remove-Item -Recurse -Force $DistDir
}
New-Item -ItemType Directory -Path $DistDir | Out-Null

$ExeDest = Join-Path $DistDir "player_iptv.exe"
Copy-Item (Join-Path $BuildDir "player_iptv.exe") $ExeDest

Write-Host "[3/4] Déploiement des plugins Qt6 via windeployqt6..."
$WinDeploy = Join-Path $MsysUcrtBin "windeployqt6.exe"
if (!(Test-Path $WinDeploy)) {
    throw "windeployqt6.exe introuvable dans $MsysUcrtBin"
}
& $WinDeploy --release --no-translations --no-system-d3d-compiler --no-opengl-sw $ExeDest
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

Write-Host "[4/4] Résolution et copie des DLL UCRT64 (libmpv, SQLite3, FFmpeg, Qt6)..."
$DistDirForBash = $DistDir.Replace('\', '/')
$LddScript = @"
export PATH="/ucrt64/bin:/usr/bin:/bin"
DIST_POSIX=`$(cygpath -u '$DistDirForBash')
find "`$DIST_POSIX" -type f \( -iname '*.exe' -o -iname '*.dll' \) -print0 \
  | xargs -0 ldd \
  | awk 'tolower(`$0) ~ /=> \/ucrt64\/bin\// { print `$3 }' \
  | sort -u
"@
$LddScript = $LddScript.Replace("`r`n", "`n")

$DllPaths = & $MsysBash -lc $LddScript
if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }

$CopiedCount = 0
foreach ($PosixPath in $DllPaths) {
    $Trimmed = $PosixPath.Trim()
    if ([string]::IsNullOrWhiteSpace($Trimmed)) { continue }
    $FileName = Split-Path -Leaf $Trimmed
    $WinSource = Join-Path $MsysUcrtBin $FileName
    $WinDest = Join-Path $DistDir $FileName
    if (Test-Path $WinSource) {
        Copy-Item -Force $WinSource $WinDest
        $CopiedCount++
    }
}

$TotalBytes = (Get-ChildItem -Recurse -File $DistDir | Measure-Object -Property Length -Sum).Sum
$TotalMiB = [Math]::Round($TotalBytes / 1MB, 2)
Write-Host "Bundle créé avec succès : $DistDir ($CopiedCount DLL UCRT64 copiées, taille totale : $TotalMiB MiB)"
