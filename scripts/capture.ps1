# Launch LoopyMSE with a ROM, optionally drive it with the keyboard, and
# screenshot the emulator window. Useful for checking rendering changes
# without having to flash a cart. Nothing here needs the window in front: the
# shots are the window drawing itself (PrintWindow) and the keys are messages
# posted to the window, so the desktop stays yours while it runs.
#
# The emulator is the LoopyMSE-mouse build in ..\..\LoopyMSE-mouse (LoopyMSE.exe
# beside loopymse.ini and the two BIOS images). Point -LoopyMSEPath elsewhere,
# or set the LOOPYMSE_PATH environment variable, to use another copy. Neither
# the emulator nor the BIOS is part of this repository.
#
# Usage:
#   ./scripts/capture.ps1 -Rom ..\LoopyShamus.bin -Out title.png
#   ./scripts/capture.ps1 -Rom ..\LoopyShamus.bin -Keys "Z,WAIT:1500,RIGHT:900" -Shots 3
#
# A relative -Out or -Log is saved in the screenshots folder beside the repo,
# created if missing, so runs never litter the repo. An absolute path is used
# as given.
#
# Keys are comma separated, from: ENTER UP DOWN LEFT RIGHT Z X A S Q W
# (as bound in the emulator's loopymse.ini: Enter=Start, Z=A, X=B, A=C, S=D,
# Q=L, W=R). Those letters belong to that file, not to this script: rebind a
# pad button there and the $vk table below has to follow.
# Append ":milliseconds" to hold a key longer, e.g. "RIGHT:2000".
# WAIT:milliseconds presses nothing and just waits, e.g. "WAIT:1500".
#
# The emulator's log (serial bytes and the trace-register writes, from
# --verbose) is left in cap_out.txt in the emulator folder; -Log copies it
# somewhere of your choosing once the run is over.

param(
    [Parameter(Mandatory = $true)]
    [string]$Rom,
    [string]$LoopyMSEPath = $env:LOOPYMSE_PATH,
    [string]$Bios = "hd6437021.lsi302",
    [string]$SoundBios = "hn62434fa.lsi352",
    [int]$WaitSeconds = 8,
    [string]$Out = "shot.png",
    [string]$Keys = "",
    # Take a burst of frames instead of one, so motion is visible. Files are
    # named <Out-basename>_1.png, _2.png, ...
    [int]$Shots = 1,
    [int]$ShotIntervalMs = 700,
    # A key to hold *down across the screenshots* and release afterwards.
    # -Keys runs to completion before any shot is taken, so it cannot capture
    # anything that only exists while a button is held -- a directional sprite,
    # for instance, or the fact that holding fire stops the player moving.
    [string]$HoldKey = "",
    # Shoot the raw VDP raster instead of the window as the user sees it.
    #
    # The default emulator settings are for looking, not for measuring: with
    # correct_aspect_ratio the horizontal scale is 4.57x against a vertical 4x,
    # antialias blends the seams, and crop_overscan shows only the 256x224
    # window of the 280x240 raster starting at (12, 8).
    #
    # -Native runs the emulator with those three off at int_scale = -NativeScale
    # and grabs the *client* area (no title bar, no invisible Win11 border), so
    # at the default scale of 1 the PNG is the 280x240 raster pixel for pixel,
    # and Loopy screen pixel (x, y) is PNG (x + 12, y + 8). loopymse.ini is
    # restored afterwards.
    [switch]$Native,
    [int]$NativeScale = 1,
    # Copy the emulator's log here after the run (absolute, or relative to the
    # caller's directory).
    [string]$Log = ""
)

# Only one project may run LoopyMSE at a time (G:\Locks\README.md). Holding the
# lock is safe to repeat, and it is kept for the next run: the caller releases it.
$lockScript = "G:\Locks\loopymse-lock.ps1"
if (Test-Path $lockScript) {
    & pwsh -NoProfile -File $lockScript acquire -Owner LoopyShamus | Out-Null
    if ($LASTEXITCODE -ne 0) {
        Write-Error "LoopyMSE lock is held by another project; not starting the emulator."
        & pwsh -NoProfile -File $lockScript status
        exit 3
    }
}

Add-Type -AssemblyName System.Drawing

$sig = @'
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
[DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdcBlt, uint nFlags);
[DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
[DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int nCmdShow);
[DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, UIntPtr wParam, IntPtr lParam);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint uCode, uint uMapType);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
'@
if (-not ("Win32Cap" -as [type])) {
    Add-Type -MemberDefinition $sig -Name Win32Cap -Namespace ""
}

# Resolve the ROM before changing directory, so relative paths work.
$romFull = (Resolve-Path -LiteralPath $Rom -ErrorAction Stop).Path
$logFull = ""
if ($Log -ne "") {
    # A relative -Log goes beside the screenshots, as a relative -Out does:
    # resolved against the working directory it once landed in the repo.
    $logFull = if ([System.IO.Path]::IsPathRooted($Log)) { $Log } else { [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "../../screenshots/$Log")) }
    New-Item -ItemType Directory -Force (Split-Path $logFull) | Out-Null
}

if (-not $LoopyMSEPath) { $LoopyMSEPath = Join-Path $PSScriptRoot "..\..\LoopyMSE-mouse" }
if (-not (Test-Path (Join-Path $LoopyMSEPath "LoopyMSE.exe"))) {
    Write-Error "LoopyMSE.exe not found in '$LoopyMSEPath'. Pass -LoopyMSEPath or set LOOPYMSE_PATH."
    exit 1
}
# BIOS names are resolved against the emulator folder; absolute paths pass through.
if (-not [System.IO.Path]::IsPathRooted($Bios)) { $Bios = Join-Path $LoopyMSEPath $Bios }
if (-not [System.IO.Path]::IsPathRooted($SoundBios)) { $SoundBios = Join-Path $LoopyMSEPath $SoundBios }

$outDir = Get-Location
Set-Location $LoopyMSEPath

# The run's settings, restored afterwards. A window behind others has no focus,
# and LoopyMSE pauses itself on losing focus unless run_in_background is on, so
# that is on for every run. -Native swaps in the measuring settings as well.
$iniPath = Join-Path $LoopyMSEPath "loopymse.ini"
$iniSaved = Get-Content $iniPath -Raw
$iniRun = $iniSaved
if ($iniRun -match '(?m)^run_in_background\s*=') {
    $iniRun = $iniRun -replace '(?m)^run_in_background\s*=.*$', 'run_in_background=true'
} else {
    $iniRun = $iniRun -replace '(?m)^\[emulator\]\s*$', "[emulator]`r`nrun_in_background=true"
}
if ($Native) {
    $iniRun = $iniRun `
        -replace '(?m)^correct_aspect_ratio\s*=.*$', 'correct_aspect_ratio=false' `
        -replace '(?m)^antialias\s*=.*$', 'antialias=false' `
        -replace '(?m)^crop_overscan\s*=.*$', 'crop_overscan=false' `
        -replace '(?m)^int_scale\s*=.*$', "int_scale=$NativeScale"
}
Set-Content $iniPath $iniRun -NoNewline

$status = 0

try {

# SDL activates a window on showing it unless this hint says otherwise, and
# the emulator would then take the keys the user is typing.
$env:SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN = "1"

# The ROM is the only positional argument. --verbose is what makes the
# emulator log serial bytes and the BM0_BUFFER_CTRL trace writes to cap_out.txt.
$p = Start-Process -FilePath .\LoopyMSE.exe `
    -ArgumentList "`"$romFull`"", '--bios', "`"$Bios`"", '--sound_bios', "`"$SoundBios`"", '--verbose' `
    -RedirectStandardOutput cap_out.txt -RedirectStandardError cap_err.txt `
    -PassThru -NoNewWindow

Start-Sleep -Seconds 3
try { $p.WaitForInputIdle(3000) | Out-Null } catch {}

# Give the ROM time to boot and draw.
Start-Sleep -Seconds $WaitSeconds

if ($p.HasExited) {
    Write-Output "EMULATOR EXITED EARLY code=$($p.ExitCode)"
    Get-Content cap_err.txt -ErrorAction SilentlyContinue | Select-Object -First 10
    exit 1
}

$p.Refresh()
$h = $p.MainWindowHandle
if ($h -eq [IntPtr]::Zero) {
    Write-Output "NO WINDOW HANDLE"
    exit 1
}

# The keys go to the emulator's own window as WM_KEYDOWN / WM_KEYUP with the
# scan code SDL reads, so they cannot land in whatever the user has focused.
# The game samples the pad once per field, so hold each key long enough to be
# seen.
$vk = @{
    'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25; 'RIGHT' = 0x27
    'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53; 'Q' = 0x51; 'W' = 0x57
}

function Key-Down([int]$code) {
    $scan = [Win32Cap]::MapVirtualKey([uint32]$code, 0)
    $lp = [int64](1 -bor ($scan -shl 16))
    # Arrow keys need the extended-key bit.
    if ($code -in 0x25, 0x26, 0x27, 0x28) { $lp = $lp -bor (1 -shl 24) }
    [Win32Cap]::PostMessage($h, [uint32]0x100, [UIntPtr]$code, [IntPtr]$lp) | Out-Null
}

function Key-Up([int]$code) {
    $scan = [Win32Cap]::MapVirtualKey([uint32]$code, 0)
    $lp = [int64](1 -bor ($scan -shl 16) -bor 0xC0000000L)
    if ($code -in 0x25, 0x26, 0x27, 0x28) { $lp = $lp -bor (1 -shl 24) }
    [Win32Cap]::PostMessage($h, [uint32]0x101, [UIntPtr]$code, [IntPtr]$lp) | Out-Null
}

function Send-Key([int]$code, [int]$holdMs) {
    Key-Down $code
    Start-Sleep -Milliseconds $holdMs
    Key-Up $code
    Start-Sleep -Milliseconds 250
}

if ($Keys -ne "") {
    foreach ($k in $Keys.Split(',')) {
        $name = $k.Trim().ToUpper()
        $hold = 200
        if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
        if ($name -eq 'WAIT') {
            Start-Sleep -Milliseconds $hold
        } elseif ($vk.ContainsKey($name)) {
            Send-Key $vk[$name] $hold
        } else {
            Write-Output "unknown key: $name"
        }
    }
    # Settle before shooting. Kept short when a key is being held for the
    # capture: the game is running the whole time and the player is mortal,
    # so every idle second is a chance to die and end up back on the title --
    # which is what a "the input did not register" capture usually really is.
    if ($HoldKey -ne "") { Start-Sleep -Milliseconds 300 }
    else { Start-Sleep -Seconds 2 }
}

# Press and keep pressed. Released after the last shot.
$holdCode = 0
if ($HoldKey -ne "") {
    $hk = $HoldKey.Trim().ToUpper()
    if ($vk.ContainsKey($hk)) {
        $holdCode = $vk[$hk]
        Key-Down $holdCode
        # The pad is sampled once a field, so give it a few fields to register
        # and for the game to redraw at the new facing.
        Start-Sleep -Milliseconds 500
    } else {
        Write-Output "unknown hold key: $hk"
    }
}

# A minimized window draws nothing: restore it without activating it
# (SW_SHOWNOACTIVATE) and send it behind everything (HWND_BOTTOM; SWP_NOMOVE |
# SWP_NOSIZE | SWP_NOACTIVATE).
if ([Win32Cap]::IsIconic($h)) {
    Write-Output "the emulator's window was minimized: restored behind the other windows"
    [Win32Cap]::ShowWindow($h, 4) | Out-Null
    [Win32Cap]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x13) | Out-Null
    Start-Sleep -Milliseconds 500
}

$r = New-Object Win32Cap+RECT
[Win32Cap]::GetWindowRect($h, [ref]$r) | Out-Null
$winW = $r.Right - $r.Left
$winH = $r.Bottom - $r.Top
$w = $winW
$ht = $winH
Write-Output "window ${w}x${ht} at $($r.Left),$($r.Top)"

if ($Native) {
    # The client rect: the raster and nothing else.
    $c = New-Object Win32Cap+RECT
    [Win32Cap]::GetClientRect($h, [ref]$c) | Out-Null
    $w = $c.Right - $c.Left
    $ht = $c.Bottom - $c.Top
    Write-Output "client ${w}x${ht} (raster $($w / $NativeScale)x$($ht / $NativeScale) at ${NativeScale}x)"
}

# The shots ask the window to draw itself: PrintWindow with
# PW_RENDERFULLCONTENT (2), which ignores whatever is in front of it, plus
# PW_CLIENTONLY (1) with -Native.
$pwFlags = if ($Native) { 3 } else { 2 }

function Shoot-Window([int]$bw, [int]$bh, [uint32]$flags) {
    $bmp = New-Object System.Drawing.Bitmap $bw, $bh
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $hdc = $g.GetHdc()
    $ok = [Win32Cap]::PrintWindow($h, $hdc, $flags)
    $g.ReleaseHdc($hdc)
    $g.Dispose()
    if (-not $ok) { $bmp.Dispose(); return $null }
    return $bmp
}

# Distinct colours in a coarse sample: a draw that failed comes back flat.
function Get-Variety($bitmap) {
    $seen = @{}
    for ($y = 0; $y -lt $bitmap.Height; $y += 8) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) {
            $seen[$bitmap.GetPixel($x, $y).ToArgb()] = $true
        }
    }
    return $seen.Count
}

# A renderer that does not answer PrintWindow gives a blank bitmap. This test
# draw takes the whole window, title bar and all, so a game screen that is black
# still shows colours and only a failed draw comes back flat. A screen copy is
# never the fallback: it would shoot whatever the user has in front.
$probe = Shoot-Window $winW $winH 2
$flat = $probe -eq $null -or (Get-Variety $probe) -le 2
if ($probe -ne $null) { $probe.Dispose() }
if ($flat) {
    Write-Output "PrintWindow gave nothing for the emulator's window: no shots taken"
    if ($holdCode -ne 0) { Key-Up $holdCode }
    exit 1
}

$outPath = if ([System.IO.Path]::IsPathRooted($Out)) { $Out } else { [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "../../screenshots/$Out")) }
$saveDir = Split-Path -Parent $outPath
New-Item -ItemType Directory -Force -Path $saveDir | Out-Null
$base = [System.IO.Path]::GetFileNameWithoutExtension($outPath)
$ext = [System.IO.Path]::GetExtension($outPath)

for ($s = 1; $s -le $Shots; $s++) {
    $name = if ($Shots -eq 1) { "${base}${ext}" } else { "${base}_${s}${ext}" }
    $bmp = Shoot-Window $w $ht $pwFlags
    if ($bmp -eq $null) {
        Write-Output "NO SHOT for ${name} (PrintWindow failed)"
        $status = 1
    } else {
        $bmp.Save((Join-Path $saveDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
        $bmp.Dispose()
        Write-Output "saved $(Join-Path $saveDir $name)"
    }

    if ($s -lt $Shots) { Start-Sleep -Milliseconds $ShotIntervalMs }
}

if ($holdCode -ne 0) {
    Key-Up $holdCode
}

} finally {
    # Any exit, error included, closes the emulator this run started.
    if ($p -and -not $p.HasExited) { $p.Kill() }
    Start-Sleep -Milliseconds 200
    Set-Content $iniPath $iniSaved -NoNewline
    if ($logFull -ne "" -and (Test-Path cap_out.txt)) { Copy-Item -Force cap_out.txt $logFull }
    Set-Location $outDir
}

exit $status
