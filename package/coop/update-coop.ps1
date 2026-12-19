# SA:COOP Hard Mode edition: updater. Run it through update-coop.bat in the game folder, with the game closed.
# It installs the latest release of github.com/Zeythar/sa-coop: downloads its SA-COOP-update.zip, checks the
# SHA-256 that GitHub publishes for it (or its .sha256 file), keeps the files it replaces in coop-update-backup\,
# and notes the version in coop\version.txt. Your settings (coop.ini) and the server's data are never touched.
# It also installs CLEO 5 (github.com/cleolibrary/CLEO5, MIT licence) from CLEO's own release when the game has no
# CLEO yet: a host's server can share CLEO scripts (a drift mod), which need it. A CLEO you have is left alone.
$ErrorActionPreference = 'Stop'
$Repo = 'Zeythar/sa-coop'
$Asset = 'SA-COOP-update.zip'
$Agent = @{ 'User-Agent' = 'sa-coop-updater' }
$KeepBackups = 5
# CLEO: one release, pinned with the SHA-256 its release page publishes. Its .asi loads only at the game's start.
$CleoRepo = 'cleolibrary/CLEO5'
$CleoTag = 'v5.5.1'
$CleoAsset = 'SA.CLEO-v5.5.1.zip'
$CleoSha256 = '3CCF9EBA2D5AF5C70FE79B4F338988E394FBD370630BA16B6402B33716C150F4'

function Install-Cleo([string]$game, [string]$tmp) {
    if (Test-Path (Join-Path $game 'cleo.asi')) { return }  # any CLEO the player has (CLEO.asi too: Windows ignores case)
    Write-Host "Installing CLEO $CleoTag (for the CLEO scripts a server can share)..."
    $dir = Join-Path $tmp 'cleo'
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $zip = Join-Path $dir $CleoAsset
    Invoke-WebRequest -Uri "https://github.com/$CleoRepo/releases/download/$CleoTag/$CleoAsset" -OutFile $zip -UseBasicParsing -Headers $Agent
    if ((Get-FileHash -Path $zip -Algorithm SHA256).Hash -ne $CleoSha256) { throw 'The CLEO download is damaged (checksum mismatch). Run the update again.' }
    $unpacked = Join-Path $dir 'files'
    Expand-Archive -Path $zip -DestinationPath $unpacked -Force
    foreach ($f in Get-ChildItem -Path $unpacked -Recurse -File) {
        $relPath = $f.FullName.Substring($unpacked.Length + 1)
        if ($relPath -like 'cleo_readme\*') { continue }
        $dst = Join-Path $game $relPath
        if (Test-Path $dst) { continue }  # nothing of the player's is replaced
        New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        Copy-Item -Path $f.FullName -Destination $dst
    }
    foreach ($d in 'cleo\cleo_modules', 'cleo\cleo_saves', 'cleo\cleo_text') { New-Item -ItemType Directory -Force -Path (Join-Path $game $d) | Out-Null }
    Write-Host "CLEO $CleoTag is installed." -ForegroundColor Green
}

$game = Split-Path -Parent $PSScriptRoot  # this file lives in coop\
$tmp = Join-Path $env:TEMP ("sa-coop-update-" + $PID)
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
    if (-not (Test-Path (Join-Path $game 'models\gta3.img'))) {
        throw 'This is not the game folder. update-coop.bat must be in the GTA San Andreas folder.'
    }
    if (Get-Process -Name 'gta_sa', 'gta-sa', 'coop-server' -ErrorAction SilentlyContinue) {
        throw 'Close the game (and its co-op server) first, then run the update again.'
    }

    Write-Host 'Checking for the latest version...'
    try { $rel = Invoke-RestMethod -Uri "https://api.github.com/repos/$Repo/releases/latest" -Headers $Agent }
    catch { throw "No release found at github.com/$Repo (none published yet, or no internet connection)." }
    $tag = $rel.tag_name
    $verFile = Join-Path $game 'coop\version.txt'
    $have = if (Test-Path $verFile) { (Get-Content $verFile -Raw).Trim() } else { '' }
    if ($have -eq $tag) {
        Install-Cleo $game $tmp
        Write-Host "You already have the latest version ($tag)." -ForegroundColor Green
        exit 0
    }
    $zipAsset = $rel.assets | Where-Object { $_.name -eq $Asset } | Select-Object -First 1
    if (-not $zipAsset) { throw "The release $tag has no $Asset." }

    New-Item -ItemType Directory -Force -Path $tmp | Out-Null
    $zip = Join-Path $tmp $Asset
    $from = if ($have) { $have } else { 'unknown version' }
    Write-Host "Downloading $tag (you have $from)..."
    Invoke-WebRequest -Uri $zipAsset.browser_download_url -OutFile $zip -UseBasicParsing -Headers $Agent

    $expected = $null
    if ($zipAsset.digest -and $zipAsset.digest -like 'sha256:*') { $expected = $zipAsset.digest.Substring(7) }
    else {
        $sumAsset = $rel.assets | Where-Object { $_.name -eq "$Asset.sha256" } | Select-Object -First 1
        if ($sumAsset) {
            $sumFile = Join-Path $tmp 'sum.txt'
            Invoke-WebRequest -Uri $sumAsset.browser_download_url -OutFile $sumFile -UseBasicParsing -Headers $Agent
            $expected = ((Get-Content $sumFile -Raw).Trim() -split '\s+')[0]
        }
    }
    if (-not $expected) { throw 'The release has no checksum, so it is not installed.' }
    $actual = (Get-FileHash -Path $zip -Algorithm SHA256).Hash
    if ($actual -ne $expected.ToUpperInvariant()) { throw 'The download is damaged (checksum mismatch). Run the update again.' }

    $unpacked = Join-Path $tmp 'files'
    Expand-Archive -Path $zip -DestinationPath $unpacked -Force
    $backup = Join-Path $game ('coop-update-backup\' + (Get-Date -Format 'yyyy-MM-dd_HH-mm-ss'))
    $count = 0
    foreach ($f in Get-ChildItem -Path $unpacked -Recurse -File) {
        $relPath = $f.FullName.Substring($unpacked.Length + 1)
        if ($relPath -ieq 'update-coop.bat' -and (Test-Path (Join-Path $game $relPath))) { continue }  # the running one
        if ($relPath -like '*.ini') { continue }                                                         # your settings
        $dst = Join-Path $game $relPath
        if (Test-Path $dst) {
            $old = Join-Path $backup $relPath
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $old) | Out-Null
            Copy-Item -Path $dst -Destination $old -Force
        } else {
            New-Item -ItemType Directory -Force -Path (Split-Path -Parent $dst) | Out-Null
        }
        Copy-Item -Path $f.FullName -Destination $dst -Force
        $count++
    }
    Set-Content -Path $verFile -Value $tag -Encoding ASCII
    Install-Cleo $game $tmp
    $backups = Join-Path $game 'coop-update-backup'
    if (Test-Path $backups) {
        Get-ChildItem -Path $backups -Directory | Sort-Object Name -Descending | Select-Object -Skip $KeepBackups |
            Remove-Item -Recurse -Force
    }
    Write-Host "Updated to $tag ($count files). The old files are in coop-update-backup\." -ForegroundColor Green
    if ($rel.body) { Write-Host ''; Write-Host 'What is new:'; Write-Host $rel.body }
} catch {
    Write-Host ('Update failed: ' + $_.Exception.Message) -ForegroundColor Red
    exit 1
} finally {
    if (Test-Path $tmp) { Remove-Item -Path $tmp -Recurse -Force -ErrorAction SilentlyContinue }
}
