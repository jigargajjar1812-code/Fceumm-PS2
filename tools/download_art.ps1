param(
    [string]$RomsDir = "G:\FCEUMM\NES",
    [string]$ArtDir  = "G:\FCEUMM\art",
    [switch]$Overwrite
)

$ErrorActionPreference = "Stop"
[Net.ServicePointManager]::SecurityProtocol = [Net.SecurityProtocolType]::Tls12
Add-Type -AssemblyName System.Drawing

Write-Host "=== FCEUmm-PS2 Box Art Downloader v3 ===" -ForegroundColor Cyan

$BaseUrls = @(
    "https://raw.githubusercontent.com/libretro-thumbnails/Nintendo_-_Nintendo_Entertainment_System/master/Named_Boxarts/",
    "https://thumbnails.libretro.com/Nintendo%20-%20Nintendo%20Entertainment%20System/Named_Boxarts/"
)
$RomExts = @(".nes", ".zip", ".fds", ".unf", ".unif")

function Encode-FileName([string]$name) {
    $enc = [Uri]::EscapeDataString($name)
    $enc = $enc.Replace("%28", "(").Replace("%29", ")").Replace("%27", "'").Replace("%2C", ",").Replace("%21", "!").Replace("%2D", "-").Replace("%2E", ".").Replace("%5F", "_")
    return $enc
}

function Save-ResizedJpeg([byte[]]$bytes, [string]$outPath) {
    $ms = New-Object System.IO.MemoryStream(,$bytes)
    $src = [System.Drawing.Image]::FromStream($ms)
    try {
        $maxDim = 256
        $w = $src.Width
        $h = $src.Height
        if ($w -gt $maxDim -or $h -gt $maxDim) {
            if ($w -ge $h) {
                $nw = $maxDim
                $nh = [int][Math]::Round($h * $maxDim / $w)
            } else {
                $nh = $maxDim
                $nw = [int][Math]::Round($w * $maxDim / $h)
            }
        } else {
            $nw = $w
            $nh = $h
        }
        if ($nw -lt 1) { $nw = 1 }
        if ($nh -lt 1) { $nh = 1 }

        $bmp = New-Object System.Drawing.Bitmap($nw, $nh)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        try {
            $g.Clear([System.Drawing.Color]::FromArgb(255, 16, 16, 24))
            $g.InterpolationMode = [System.Drawing.Drawing2D.InterpolationMode]::HighQualityBicubic
            $g.DrawImage($src, 0, 0, $nw, $nh)
        } finally {
            $g.Dispose()
        }

        $codec = [System.Drawing.Imaging.ImageCodecInfo]::GetImageEncoders() |
                 Where-Object { $_.MimeType -eq "image/jpeg" } |
                 Select-Object -First 1
        $encParams = New-Object System.Drawing.Imaging.EncoderParameters(1)
        $encParams.Param[0] = New-Object System.Drawing.Imaging.EncoderParameter(
            [System.Drawing.Imaging.Encoder]::Quality, [long]85
        )
        try {
            $bmp.Save($outPath, $codec, $encParams)
        } finally {
            $bmp.Dispose()
        }
    } finally {
        $src.Dispose()
        $ms.Dispose()
    }
}

if (-not (Test-Path -LiteralPath $RomsDir)) {
    Write-Host "ERROR: ROM folder not found: $RomsDir" -ForegroundColor Red
    exit 1
}

if (-not (Test-Path -LiteralPath $ArtDir)) {
    New-Item -ItemType Directory -Path $ArtDir -Force | Out-Null
}

$wc = New-Object System.Net.WebClient
$wc.Headers.Add("User-Agent", "FCEUmm-PS2-WinArtFetcher/3.0")

# Pick first reachable box art source
$ActiveBase = $null
foreach ($b in $BaseUrls) {
    $testUrl = $b + (Encode-FileName "Balloon Fight (USA).png")
    try {
        $tbytes = $wc.DownloadData($testUrl)
        if ($tbytes.Length -gt 1000) {
            $ActiveBase = $b
            Write-Host "Source OK: $b ($($tbytes.Length) bytes test)" -ForegroundColor Green
            break
        }
    } catch {
        Write-Host "Source check failed ($b): $($_.Exception.Message)" -ForegroundColor DarkYellow
    }
}

if (-not $ActiveBase) {
    Write-Host "ERROR: Could not reach any box art server." -ForegroundColor Red
    $wc.Dispose()
    exit 1
}

$files = Get-ChildItem -LiteralPath $RomsDir -File |
         Where-Object { $RomExts -contains $_.Extension.ToLowerInvariant() } |
         Sort-Object Name

Write-Host "Found $($files.Count) NES game(s) in: $RomsDir"
Write-Host "Saving 256x256 JPG box art to: $ArtDir"
Write-Host ""

$saved = 0
$skipped = 0
$missing = 0
$seen = @{}

foreach ($file in $files) {
    $stem = [System.IO.Path]::GetFileNameWithoutExtension($file.Name)
    if (-not $stem -or $seen.ContainsKey($stem)) { continue }
    $seen[$stem] = $true

    $outJpg = Join-Path $ArtDir "$stem.jpg"
    $outPng = Join-Path $ArtDir "$stem.png"
    if (-not $Overwrite -and ((Test-Path -LiteralPath $outJpg) -or (Test-Path -LiteralPath $outPng))) {
        Write-Host "[SKIP] $stem" -ForegroundColor DarkGray
        $skipped++
        continue
    }

    # Build candidate names inline (avoids PowerShell array/List return wrapping bugs)
    $raw = $stem.Trim()
    $noBrackets = ($raw -replace '\s*\[[^\]]*\]', '').Trim()
    $noRev = ($noBrackets -replace '\s*\((Rev|Beta|Proto|Sample|Virtual Console|Switch Online|Unl|Alt)[^)]*\)', '').Trim()
    $spaced = ($noBrackets -creplace '([a-z])([A-Z])', '$1 $2').Trim()
    $baseTitle = (($noBrackets -replace '\s*\([^)]*\)', '').Trim() -replace '[&*/:`<>?\\|"]', '_').Trim()

    $tryItems = @(
        $raw,
        (($raw -replace '[&*/:`<>?\\|"]', '_').Trim()),
        $noBrackets,
        (($noBrackets -replace '[&*/:`<>?\\|"]', '_').Trim()),
        $noRev,
        $spaced,
        "$baseTitle (USA)",
        "$baseTitle (USA, Europe)",
        "$baseTitle (World)",
        "$baseTitle (Europe)",
        "$baseTitle (Japan)",
        "$baseTitle (Japan, USA)",
        $baseTitle
    )

    $cands = New-Object System.Collections.Generic.List[string]
    foreach ($it in $tryItems) {
        if ($it) {
            $clean = $it.Trim()
            if ($clean -and -not $cands.Contains($clean)) {
                $cands.Add($clean)
            }
        }
    }

    $found = $false
    foreach ($cand in $cands) {
        $url = $ActiveBase + (Encode-FileName "$cand.png")
        try {
            $bytes = $wc.DownloadData($url)
            if ($bytes.Length -ge 8) {
                Save-ResizedJpeg $bytes $outJpg
                $kb = [int][Math]::Ceiling((Get-Item -LiteralPath $outJpg).Length / 1024)
                Write-Host "[OK]   $stem ($kb KB)" -ForegroundColor Green
                $saved++
                $found = $true
                break
            }
        } catch [System.Net.WebException] {
            $resp = $_.Exception.Response
            if ($resp -and [int]$resp.StatusCode -eq 404) {
                continue
            }
            Write-Host "[ERR]  $stem ($($_.Exception.Message))" -ForegroundColor Red
            break
        } catch {
            Write-Host "[ERR]  $stem ($($_.Exception.Message))" -ForegroundColor Red
            break
        }
    }

    if (-not $found) {
        Write-Host "[MISS] $stem" -ForegroundColor Yellow
        $missing++
    }
}

$wc.Dispose()
Write-Host ""
Write-Host "Done! Saved: $saved  |  Skipped: $skipped  |  Missing: $missing" -ForegroundColor Cyan
Write-Host "Your box art is ready in: $ArtDir"
Write-Host "Safely eject G:, plug into PS2, open fceu-packed.elf, and highlight a game!"
