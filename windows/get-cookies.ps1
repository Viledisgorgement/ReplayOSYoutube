# YouTube cookies helper for ReplayOS (Windows).
#
# Exports YOUR YouTube sign-in from a browser on THIS PC to a cookies.txt the
# ReplayOS YouTube core reads. It uses yt-dlp's own --cookies-from-browser
# feature; nothing is sent anywhere. Double-click "Get YouTube Cookies.cmd".
#
# Put this folder (or just the .cmd and .ps1) in the "youtube" folder on your
# ReplayOS storage, e.g. X:\Games\replayos\youtube\, so cookies.txt lands in
# the right place. You can also pass a target folder as the first argument.

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'

function Line($c, $t) { Write-Host $t -ForegroundColor $c }

$here = Split-Path -Parent $MyInvocation.MyCommand.Path
# The core reads cookies.txt from the "youtube" folder. This helper ships inside
# youtube\pc-signin\, so write one level up unless a folder was passed in.
if ($args.Count -ge 1 -and $args[0]) {
  $dest = $args[0]
} elseif ((Split-Path -Leaf $here) -ieq 'pc-signin') {
  $dest = Split-Path -Parent $here
} else {
  $dest = $here
}
$out = Join-Path $dest 'cookies.txt'

Line Cyan   "================================================"
Line Cyan   "  YouTube sign-in for ReplayOS"
Line Cyan   "================================================"
Write-Host ""
Write-Host "This copies your YouTube sign-in from a browser on this PC into:"
Line Yellow "  $out"
Write-Host ""
Write-Host "It only reads your own cookies and writes that one file. Nothing is"
Write-Host "uploaded anywhere."
Write-Host ""

if (-not (Test-Path $dest)) {
  Line Red "Can't find the folder:"
  Line Red "  $dest"
  Write-Host "Put this helper in the 'youtube' folder on your ReplayOS storage,"
  Write-Host "or drag that folder onto this file. Then run it again."
  exit 1
}

# yt-dlp.exe: use one next to this helper, else download the latest to TEMP.
$yt = Join-Path $here 'yt-dlp.exe'
if (-not (Test-Path $yt)) {
  $yt = Join-Path $env:TEMP 'yt-dlp.exe'
  if (-not (Test-Path $yt)) {
    Write-Host "Downloading yt-dlp (one time)..."
    try {
      Invoke-WebRequest -UseBasicParsing `
        -Uri 'https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe' `
        -OutFile $yt
    } catch {
      Line Red "Couldn't download yt-dlp. Check your internet and try again."
      Line Red $_.Exception.Message
      exit 1
    }
  }
}
# A browser update may be needed for the newest sites; keep it current, best effort.
try { & $yt -U 2>$null | Out-Null } catch {}

# Firefox first: Chrome, Edge and other Chromium browsers encrypt their cookies
# in a way that often can't be read while they're installed/running on current
# Windows, so Firefox is the reliable one.
$browsers = @('firefox', 'chrome', 'edge', 'brave', 'vivaldi', 'opera', 'chromium')
$raw = Join-Path $env:TEMP 'ytcookies_raw.txt'
$testUrl = 'https://www.youtube.com/watch?v=jNQXAC9h4dY'   # the first-ever YouTube video; always there
$ok = $false

foreach ($b in $browsers) {
  Write-Host ("Trying {0}..." -f $b) -NoNewline
  if (Test-Path $raw) { Remove-Item $raw -ErrorAction SilentlyContinue }
  try {
    & $yt --quiet --no-warnings --ignore-config `
          --cookies-from-browser $b --cookies $raw `
          --skip-download --no-playlist $testUrl 2>$null | Out-Null
  } catch {}
  if (-not (Test-Path $raw)) { Write-Host " not found / can't read"; continue }

  $lines = Get-Content $raw
  # A signed-in YouTube jar has the SAPISID cookie. Keep only Google/YouTube
  # cookies in the file we write - the TV needs no others.
  $loggedIn = ($lines -join "`n") -match '(?m)\bSAPISID\b'
  $keep = $lines | Where-Object { $_ -match '^#' -or $_ -match '(?i)(youtube\.com|google\.com|googlevideo\.com)' }

  if ($loggedIn) {
    if (-not ($keep | Where-Object { $_ -match '^# Netscape' })) {
      $keep = @('# Netscape HTTP Cookie File') + $keep
    }
    Set-Content -Path $out -Value $keep -Encoding Ascii
    Remove-Item $raw -ErrorAction SilentlyContinue
    Write-Host " signed in!" -ForegroundColor Green
    $ok = $true
    $used = $b
    break
  } else {
    Write-Host " found, but not signed in to YouTube there"
    Remove-Item $raw -ErrorAction SilentlyContinue
  }
}

Write-Host ""
if ($ok) {
  Line Green "Done. Saved your YouTube sign-in from $used to:"
  Line Green "  $out"
  Write-Host ""
  Write-Host "On the TV: open YouTube, then Sign in and help, and press Start to"
  Write-Host "reload - or just reopen YouTube. Subscriptions, history, watch"
  Write-Host "later, liked videos and playlists will work."
  Write-Host ""
  Write-Host "Keep this file to yourself: it's a key to your account. Run this"
  Write-Host "helper again whenever the TV says your sign-in expired."
} else {
  Line Red "Couldn't read a signed-in YouTube browser on this PC."
  Write-Host ""
  Write-Host "The easiest fix:"
  Write-Host "  1. Install Firefox (free) and sign in to youtube.com in it."
  Write-Host "  2. Run this helper again."
  Write-Host ""
  Write-Host "Firefox works best because Chrome and Edge lock their cookies on"
  Write-Host "current Windows. If you only use Chrome, fully quit it (check the"
  Write-Host "system tray) and try once more, but Firefox is the sure way."
}
Write-Host ""
