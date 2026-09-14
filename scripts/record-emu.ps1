# Launch LoopyMSE with a ROM and record its window as 60 fps video, for
# motion analysis with tools/motion_metrics.py -- the same tool that measures
# the original, so the two can be compared number for number.
#
# Records the client area via ffmpeg's gdigrab at a constant 60 fps. Verify
# the result really is CFR 60 with ffprobe before trusting frame-domain
# measurements; gdigrab can drop frames on a loaded machine.
#
# Usage:
#   ./scripts/record-emu.ps1 -Rom ..\LoopyShamus.bin -Seconds 90 -Out play.mp4
#   ./scripts/record-emu.ps1 -Rom ..\LoopyShamus.bin -Keys "Z" -Seconds 60
#
# An AUTOPILOT=1 ROM needs no -Keys: it plays itself, deterministically in
# game tics.

param(
    [Parameter(Mandatory = $true)]
    [string]$Rom,
    [string]$LoopyMSEPath = $env:LOOPYMSE_PATH,
    [string]$Bios = "hd6437021.lsi302",
    [string]$SoundBios = "hn62434fa.lsi352",
    [int]$WaitSeconds = 6,
    [int]$Seconds = 60,
    [string]$Keys = "",
    [string]$Out = "emu.mp4"
)

$sig = @'
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
[DllImport("user32.dll")] public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint uCode, uint uMapType);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
'@
if (-not ("Win32Rec" -as [type])) {
    Add-Type -MemberDefinition $sig -Name Win32Rec -Namespace ""
}

$romFull = (Resolve-Path -LiteralPath $Rom -ErrorAction Stop).Path
$outFull = Join-Path (Get-Location) $Out

# The emulator is the LoopyMSE-mouse build in ..\..\LoopyMSE-mouse; see capture.ps1.
if (-not $LoopyMSEPath) { $LoopyMSEPath = Join-Path $PSScriptRoot "..\..\LoopyMSE-mouse" }
if (-not (Test-Path (Join-Path $LoopyMSEPath "LoopyMSE.exe"))) {
    Write-Error "LoopyMSE.exe not found in '$LoopyMSEPath'. Pass -LoopyMSEPath or set LOOPYMSE_PATH."
    exit 1
}
if (-not [System.IO.Path]::IsPathRooted($Bios)) { $Bios = Join-Path $LoopyMSEPath $Bios }
if (-not [System.IO.Path]::IsPathRooted($SoundBios)) { $SoundBios = Join-Path $LoopyMSEPath $SoundBios }

Push-Location $LoopyMSEPath
$p = Start-Process -FilePath .\LoopyMSE.exe `
    -ArgumentList "`"$romFull`"", '--bios', "`"$Bios`"", '--sound_bios', "`"$SoundBios`"", '--verbose' `
    -RedirectStandardOutput rec_out.txt -RedirectStandardError rec_err.txt `
    -PassThru -NoNewWindow
Pop-Location

Start-Sleep -Seconds 3
Start-Sleep -Seconds $WaitSeconds

if ($p.HasExited) {
    Write-Output "EMULATOR EXITED EARLY code=$($p.ExitCode)"
    exit 1
}

$p.Refresh()
$h = $p.MainWindowHandle
if ($h -eq [IntPtr]::Zero) { Write-Output "NO WINDOW HANDLE"; $p.Kill(); exit 1 }
[Win32Rec]::SetForegroundWindow($h) | Out-Null
Start-Sleep -Milliseconds 500

$r = New-Object Win32Rec+RECT
[Win32Rec]::GetWindowRect($h, [ref]$r) | Out-Null
# Even dimensions for the encoder; trim the title bar rather than the picture.
$x = $r.Left; $y = $r.Top
$w = ($r.Right - $r.Left) -band -2
$ht = ($r.Bottom - $r.Top) -band -2
Write-Output "recording ${w}x${ht} at $x,$y for $Seconds s -> $outFull"

# Recording starts *first*, keys go in while it rolls -- so a scripted
# sequence (starting the game, a walk, a death) is on the tape, not before it.
$ff = Start-Process -FilePath ffmpeg -PassThru -NoNewWindow -ArgumentList @(
    '-hide_banner', '-loglevel', 'error', '-y',
    '-f', 'gdigrab', '-framerate', '60',
    '-offset_x', $x, '-offset_y', $y, '-video_size', "${w}x${ht}",
    '-i', 'desktop', '-t', $Seconds, '-fps_mode', 'cfr', '-r', '60',
    '-c:v', 'libx264', '-preset', 'veryfast', '-crf', '18',
    '-pix_fmt', 'yuv420p', $outFull)
Start-Sleep -Milliseconds 800

# Same key synthesis as capture.ps1: SDL wants real key events.
$vk = @{
    'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25; 'RIGHT' = 0x27
    'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53; 'Q' = 0x51; 'W' = 0x57
}
if ($Keys -ne "") {
    foreach ($k in $Keys.Split(',')) {
        $name = $k.Trim().ToUpper()
        $hold = 200
        if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
        if ($vk.ContainsKey($name)) {
            $code = $vk[$name]
            $scan = [Win32Rec]::MapVirtualKey([uint32]$code, 0)
            $ext = 0
            if ($code -in 0x25, 0x26, 0x27, 0x28) { $ext = 0x1 }
            [Win32Rec]::keybd_event([byte]$code, [byte]$scan, [uint32]$ext, [UIntPtr]::Zero)
            Start-Sleep -Milliseconds $hold
            [Win32Rec]::keybd_event([byte]$code, [byte]$scan, [uint32]($ext -bor 0x2), [UIntPtr]::Zero)
            Start-Sleep -Milliseconds 250
        }
    }
}

$ff.WaitForExit()
$p.Kill()

ffprobe -v error -select_streams v:0 `
    -show_entries "stream=r_frame_rate,avg_frame_rate,nb_frames" `
    -of default=noprint_wrappers=1 $outFull
