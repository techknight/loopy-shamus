# Launch LoopyMSE with a ROM and record its picture as 60 fps video, for
# motion analysis with tools/motion_metrics.py -- the same tool that measures
# the original, so the two can be compared number for number.
#
# Nothing here needs the window in front. Each frame is the window drawing
# itself (PrintWindow, client area) at the raw 280x240 raster times -Scale,
# piped to ffmpeg as raw video; keys are messages posted to the window. The
# screen is never grabbed, so whatever is on top of the emulator stays out of
# the recording.
#
# The frames are taken on a 60 Hz schedule by a stopwatch, not by the
# emulator's vsync, so a frame can be shot twice or skipped. The run reports
# how many slots it missed (late by more than a frame; the previous picture is
# repeated to keep the rate constant). A few in a thousand is harmless to a
# tic-rate measurement; many means the machine was busy and the take is no
# good.
#
# Usage:
#   ./scripts/record-emu.ps1 -Rom ..\LoopyShamus.bin -Seconds 90 -Out play.mp4
#   ./scripts/record-emu.ps1 -Rom ..\LoopyShamus.bin -Keys "Z" -Seconds 60
#
# A relative -Out is saved in the screenshots folder beside the repo.
# An AUTOPILOT=1 ROM needs no -Keys: it plays itself, deterministically in
# game tics. Keys are as in capture.ps1, WAIT:ms included.

param(
    [Parameter(Mandatory = $true)]
    [string]$Rom,
    [string]$LoopyMSEPath = $env:LOOPYMSE_PATH,
    [string]$Bios = "hd6437021.lsi302",
    [string]$SoundBios = "hn62434fa.lsi352",
    [int]$WaitSeconds = 6,
    [int]$Seconds = 60,
    [int]$Scale = 2,
    [string]$Keys = "",
    [string]$Out = "emu.mp4"
)

# Only one project may run LoopyMSE at a time (G:\Locks\README.md). The lock
# is kept for the next run: the caller releases it.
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

$src = @'
using System;
using System.Diagnostics;
using System.Drawing;
using System.Drawing.Imaging;
using System.IO;
using System.Runtime.InteropServices;
using System.Threading;

public static class WinRec
{
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr hWnd, out RECT r);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr hWnd, IntPtr hdc, uint flags);
    [DllImport("user32.dll")] public static extern bool IsIconic(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr hWnd, int cmd);
    [DllImport("user32.dll")] public static extern bool SetWindowPos(IntPtr hWnd, IntPtr after, int x, int y, int cx, int cy, uint flags);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint msg, UIntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int Left, Top, Right, Bottom; }

    public static int Missed, Frames, Failed;
    static Thread thread;

    // One client-area shot (PW_CLIENTONLY | PW_RENDERFULLCONTENT) into buf,
    // as top-down BGRA. False when the window did not draw.
    static bool Shoot(IntPtr h, Bitmap bmp, byte[] buf)
    {
        bool ok;
        using (Graphics g = Graphics.FromImage(bmp)) {
            IntPtr hdc = g.GetHdc();
            ok = PrintWindow(h, hdc, 3);
            g.ReleaseHdc(hdc);
        }
        if (!ok) return false;
        BitmapData d = bmp.LockBits(new Rectangle(0, 0, bmp.Width, bmp.Height),
                                    ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        Marshal.Copy(d.Scan0, buf, 0, buf.Length);
        bmp.UnlockBits(d);
        return true;
    }

    // Distinct values in a coarse sample of a shot: a draw that failed is flat.
    public static int Variety(IntPtr h, int w, int ht)
    {
        using (Bitmap bmp = new Bitmap(w, ht, PixelFormat.Format32bppArgb)) {
            byte[] buf = new byte[w * ht * 4];
            if (!Shoot(h, bmp, buf)) return 0;
            int first = BitConverter.ToInt32(buf, 0) & 0xFFFFFF, n = 1;
            for (int i = 0; i < buf.Length; i += 4 * 37)
                if ((BitConverter.ToInt32(buf, i) & 0xFFFFFF) != first) ++n;
            return n;
        }
    }

    public static void Start(IntPtr h, int w, int ht, int seconds, Stream sink)
    {
        Missed = Frames = Failed = 0;
        thread = new Thread(() => {
            using (Bitmap bmp = new Bitmap(w, ht, PixelFormat.Format32bppArgb)) {
                byte[] buf = new byte[w * ht * 4];
                int total = seconds * 60;
                Stopwatch sw = Stopwatch.StartNew();
                for (int n = 0; n < total; ++n) {
                    double due = n * (1000.0 / 60.0);
                    double now = sw.Elapsed.TotalMilliseconds;
                    if (now > due + 1000.0 / 60.0) {
                        // Late by a whole slot: repeat the last picture.
                        ++Missed;
                    } else {
                        while (sw.Elapsed.TotalMilliseconds < due)
                            Thread.SpinWait(200);
                        if (!Shoot(h, bmp, buf)) ++Failed;
                    }
                    try { sink.Write(buf, 0, buf.Length); } catch (IOException) { break; }
                    ++Frames;
                }
            }
            try { sink.Flush(); sink.Close(); } catch (IOException) { }
        });
        thread.Priority = ThreadPriority.AboveNormal;
        thread.Start();
    }

    public static void Wait() { thread.Join(); }
}
'@
if (-not ("WinRec" -as [type])) {
    # Naming any reference replaces PowerShell 7's default set, so everything
    # the helper touches is listed. System.Drawing is split across two
    # assemblies there.
    Add-Type -TypeDefinition $src -ReferencedAssemblies @(
        [System.Drawing.Bitmap].Assembly.Location,
        [System.Drawing.Rectangle].Assembly.Location,
        "System.Runtime", "System.Runtime.InteropServices",
        "System.Runtime.Extensions", "System.Threading",
        "System.Threading.Thread"
    )
}

$romFull = (Resolve-Path -LiteralPath $Rom -ErrorAction Stop).Path
$outFull = if ([System.IO.Path]::IsPathRooted($Out)) { $Out } else { [System.IO.Path]::GetFullPath((Join-Path $PSScriptRoot "../../screenshots/$Out")) }
New-Item -ItemType Directory -Force -Path (Split-Path -Parent $outFull) | Out-Null

# The emulator is the LoopyMSE-mouse build in ..\..\LoopyMSE-mouse; see capture.ps1.
if (-not $LoopyMSEPath) { $LoopyMSEPath = Join-Path $PSScriptRoot "..\..\LoopyMSE-mouse" }
if (-not (Test-Path (Join-Path $LoopyMSEPath "LoopyMSE.exe"))) {
    Write-Error "LoopyMSE.exe not found in '$LoopyMSEPath'. Pass -LoopyMSEPath or set LOOPYMSE_PATH."
    exit 1
}
if (-not [System.IO.Path]::IsPathRooted($Bios)) { $Bios = Join-Path $LoopyMSEPath $Bios }
if (-not [System.IO.Path]::IsPathRooted($SoundBios)) { $SoundBios = Join-Path $LoopyMSEPath $SoundBios }

$startDir = Get-Location
Set-Location $LoopyMSEPath

# The raw raster, unfiltered, and running without the focus; restored afterwards.
$iniPath = Join-Path $LoopyMSEPath "loopymse.ini"
$iniSaved = Get-Content $iniPath -Raw
$iniRun = $iniSaved
if ($iniRun -match '(?m)^run_in_background\s*=') {
    $iniRun = $iniRun -replace '(?m)^run_in_background\s*=.*$', 'run_in_background=true'
} else {
    $iniRun = $iniRun -replace '(?m)^\[emulator\]\s*$', "[emulator]`r`nrun_in_background=true"
}
$iniRun = $iniRun `
    -replace '(?m)^correct_aspect_ratio\s*=.*$', 'correct_aspect_ratio=false' `
    -replace '(?m)^antialias\s*=.*$', 'antialias=false' `
    -replace '(?m)^crop_overscan\s*=.*$', 'crop_overscan=false' `
    -replace '(?m)^int_scale\s*=.*$', "int_scale=$Scale"
Set-Content $iniPath $iniRun -NoNewline

try {

$env:SDL_WINDOW_NO_ACTIVATION_WHEN_SHOWN = "1"
$p = Start-Process -FilePath .\LoopyMSE.exe `
    -ArgumentList "`"$romFull`"", '--bios', "`"$Bios`"", '--sound_bios', "`"$SoundBios`"", '--verbose' `
    -RedirectStandardOutput rec_out.txt -RedirectStandardError rec_err.txt `
    -PassThru -NoNewWindow

Start-Sleep -Seconds 3
Start-Sleep -Seconds $WaitSeconds

if ($p.HasExited) {
    Write-Output "EMULATOR EXITED EARLY code=$($p.ExitCode)"
    exit 1
}

$p.Refresh()
$h = $p.MainWindowHandle
if ($h -eq [IntPtr]::Zero) { Write-Output "NO WINDOW HANDLE"; exit 1 }

# A minimized window draws nothing: restore it without activating it and send
# it behind everything.
if ([WinRec]::IsIconic($h)) {
    [WinRec]::ShowWindow($h, 4) | Out-Null
    [WinRec]::SetWindowPos($h, [IntPtr]1, 0, 0, 0, 0, 0x13) | Out-Null
    Start-Sleep -Milliseconds 500
}

$c = New-Object WinRec+RECT
[WinRec]::GetClientRect($h, [ref]$c) | Out-Null
# Even dimensions for the encoder.
$w = ($c.Right - $c.Left) -band -2
$ht = ($c.Bottom - $c.Top) -band -2

# A renderer that does not answer PrintWindow gives a flat picture. A screen
# grab is never the fallback: it would record whatever is in front.
if ([WinRec]::Variety($h, $w, $ht) -le 1) {
    Write-Output "PrintWindow gave nothing for the emulator's window: nothing recorded"
    exit 1
}
Write-Output "recording ${w}x${ht} for $Seconds s -> $outFull"

$psi = New-Object System.Diagnostics.ProcessStartInfo
$psi.FileName = "ffmpeg"
$psi.Arguments = "-hide_banner -loglevel error -y -f rawvideo -pix_fmt bgra -video_size ${w}x${ht} -framerate 60 -i - -c:v libx264 -preset veryfast -crf 16 -pix_fmt yuv420p -r 60 `"$outFull`""
$psi.RedirectStandardInput = $true
$psi.UseShellExecute = $false
$ff = [System.Diagnostics.Process]::Start($psi)

# Recording starts *first*, keys go in while it rolls -- so a scripted
# sequence (starting the game, a walk, a death) is on the tape, not before it.
[WinRec]::Start($h, $w, $ht, $Seconds, $ff.StandardInput.BaseStream)
Start-Sleep -Milliseconds 800

$vk = @{
    'ENTER' = 0x0D; 'UP' = 0x26; 'DOWN' = 0x28; 'LEFT' = 0x25; 'RIGHT' = 0x27
    'Z' = 0x5A; 'X' = 0x58; 'A' = 0x41; 'S' = 0x53; 'Q' = 0x51; 'W' = 0x57
}
function Post-Key([int]$code, [bool]$up) {
    $scan = [WinRec]::MapVirtualKey([uint32]$code, 0)
    $lp = [int64](1 -bor ($scan -shl 16))
    if ($up) { $lp = $lp -bor 0xC0000000L }
    if ($code -in 0x25, 0x26, 0x27, 0x28) { $lp = $lp -bor (1 -shl 24) }
    $msg = if ($up) { 0x101 } else { 0x100 }
    [WinRec]::PostMessage($h, [uint32]$msg, [UIntPtr]$code, [IntPtr]$lp) | Out-Null
}
if ($Keys -ne "") {
    foreach ($k in $Keys.Split(',')) {
        $name = $k.Trim().ToUpper()
        $hold = 200
        if ($name -match '^(.*):(\d+)$') { $name = $Matches[1]; $hold = [int]$Matches[2] }
        if ($name -eq 'WAIT') {
            Start-Sleep -Milliseconds $hold
        } elseif ($vk.ContainsKey($name)) {
            Post-Key $vk[$name] $false
            Start-Sleep -Milliseconds $hold
            Post-Key $vk[$name] $true
            Start-Sleep -Milliseconds 250
        } else {
            Write-Output "unknown key: $name"
        }
    }
}

[WinRec]::Wait()
$ff.WaitForExit()
Write-Output "frames $([WinRec]::Frames), late slots $([WinRec]::Missed), failed draws $([WinRec]::Failed)"

ffprobe -v error -select_streams v:0 `
    -show_entries "stream=r_frame_rate,avg_frame_rate,nb_frames" `
    -of default=noprint_wrappers=1 $outFull

} finally {
    # Any exit, error included, closes the emulator this run started.
    if ($p -and -not $p.HasExited) { $p.Kill() }
    Start-Sleep -Milliseconds 200
    Set-Content $iniPath $iniSaved -NoNewline
    Set-Location $startDir
}
