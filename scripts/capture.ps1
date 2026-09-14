# Launch LoopyMSE with a ROM, optionally drive it with the keyboard, and
# screenshot the emulator window. Useful for checking rendering changes
# without having to flash a cart.
#
# The emulator is the LoopyMSE-mouse build in ..\..\LoopyMSE-mouse (LoopyMSE.exe
# beside loopymse.ini and the two BIOS images). Point -LoopyMSEPath elsewhere,
# or set the LOOPYMSE_PATH environment variable, to use another copy. Neither
# the emulator nor the BIOS is part of this repository.
#
# Usage:
#   ./scripts/capture.ps1 -Rom ..\LoopyShamus.bin -Out title.png
#   ./scripts/capture.ps1 -Rom ..\LoopyShamus.bin -Keys "ENTER,ENTER,W:3000,LEFT:900" -Shots 3
#
# Keys are comma separated, from: ENTER UP DOWN LEFT RIGHT Z X A S Q W
# (as bound in the emulator's loopymse.ini: Enter=Start, Z=A, X=B, A=C, S=D,
# Q=L, W=R).
# Append ":milliseconds" to hold a key longer, e.g. "RIGHT:2000".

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
    [string]$HoldKey = ""
)

Add-Type -AssemblyName System.Drawing

$sig = @'
[DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);
[DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr hWnd);
[DllImport("user32.dll")] public static extern void keybd_event(byte bVk, byte bScan, uint dwFlags, UIntPtr dwExtraInfo);
[DllImport("user32.dll")] public static extern uint MapVirtualKey(uint uCode, uint uMapType);
[StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }
'@
if (-not ("Win32Cap" -as [type])) {
    Add-Type -MemberDefinition $sig -Name Win32Cap -Namespace ""
}

# Resolve the ROM before changing directory, so relative paths work.
$romFull = (Resolve-Path -LiteralPath $Rom -ErrorAction Stop).Path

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
    Set-Location $outDir
    exit 1
}

$p.Refresh()
$h = $p.MainWindowHandle
if ($h -eq [IntPtr]::Zero) {
    Write-Output "NO WINDOW HANDLE"
    $p.Kill(); Set-Location $outDir; exit 1
}

[Win32Cap]::SetForegroundWindow($h) | Out-Null
Start-Sleep -Milliseconds 700

# SDL reads the keyboard from the low-level input queue, which SendKeys does
# not reach reliably, so synthesise real key events with keybd_event. The game
# samples the pad once per field, so hold each key long enough to be seen.
$vk = @{
    'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25; 'RIGHT' = 0x27
    'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53; 'Q' = 0x51; 'W' = 0x57
}
$KEYEVENTF_KEYUP = 0x2
$KEYEVENTF_EXTENDEDKEY = 0x1

function Send-Key([int]$code, [int]$holdMs) {
    $scan = [Win32Cap]::MapVirtualKey([uint32]$code, 0)
    # Arrow keys need the extended-key flag.
    $ext = 0
    if ($code -in 0x25, 0x26, 0x27, 0x28) { $ext = $KEYEVENTF_EXTENDEDKEY }
    [Win32Cap]::keybd_event([byte]$code, [byte]$scan, [uint32]$ext, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds $holdMs
    [Win32Cap]::keybd_event([byte]$code, [byte]$scan, [uint32]($ext -bor $KEYEVENTF_KEYUP), [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 250
}

if ($Keys -ne "") {
    foreach ($k in $Keys.Split(',')) {
        $name = $k.Trim().ToUpper()
        $hold = 200
        if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
        if ($vk.ContainsKey($name)) {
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
        $hscan = [Win32Cap]::MapVirtualKey([uint32]$holdCode, 0)
        $hext = 0
        if ($holdCode -in 0x25, 0x26, 0x27, 0x28) { $hext = $KEYEVENTF_EXTENDEDKEY }
        [Win32Cap]::keybd_event([byte]$holdCode, [byte]$hscan, [uint32]$hext, [UIntPtr]::Zero)
        # The pad is sampled once a field, so give it a few fields to register
        # and for the game to redraw at the new facing.
        Start-Sleep -Milliseconds 500
    } else {
        Write-Output "unknown hold key: $hk"
    }
}

$r = New-Object Win32Cap+RECT
[Win32Cap]::GetWindowRect($h, [ref]$r) | Out-Null
$w = $r.Right - $r.Left
$ht = $r.Bottom - $r.Top
Write-Output "window ${w}x${ht} at $($r.Left),$($r.Top)"

$base = [System.IO.Path]::GetFileNameWithoutExtension($Out)
$ext = [System.IO.Path]::GetExtension($Out)

for ($s = 1; $s -le $Shots; $s++) {
    $bmp = New-Object System.Drawing.Bitmap $w, $ht
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $g.CopyFromScreen($r.Left, $r.Top, 0, 0, $bmp.Size)

    $name = if ($Shots -eq 1) { $Out } else { "${base}_${s}${ext}" }
    $bmp.Save((Join-Path $outDir $name), [System.Drawing.Imaging.ImageFormat]::Png)
    $g.Dispose(); $bmp.Dispose()
    Write-Output "saved $name"

    if ($s -lt $Shots) { Start-Sleep -Milliseconds $ShotIntervalMs }
}

if ($holdCode -ne 0) {
    [Win32Cap]::keybd_event([byte]$holdCode, [byte]$hscan,
        [uint32]($hext -bor $KEYEVENTF_KEYUP), [UIntPtr]::Zero)
}

$p.Kill()
Set-Location $outDir
