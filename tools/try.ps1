# Runs the port for a while, grabs its window (PrintWindow, so it need not be in front) at the given moments, then closes it.
#
# usage: powershell -File tools\try.ps1 [-Seconds 40] [-At 15,30] [-Name run] [-Level debug] [-Config Release] [-Extra "--flag=value ..."]
#   -At     seconds after launch at which to grab the window; saved as analysis\<Name>-<seconds>.png
#   -Keys   pad presses as seconds:button pairs, e.g. "14:a,20:down,21:a" (a b x y start back up down left right);
#           sent to the game window as keyboard keys, with the keyboard bound to the pad for this run
#   -Level  runtime log level (trace, debug, info, warn); the log is copied to analysis\<Name>.log
param([int]$Seconds = 40, [string]$At = '', [string]$Name = 'run', [string]$Level = 'info', [string]$Config = 'Release', [string]$Extra = '', [string]$Keys = '')
Add-Type -AssemblyName System.Drawing
Add-Type @'
using System; using System.Runtime.InteropServices;
public class Win {
    [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
    [StructLayout(LayoutKind.Sequential)] public struct POINT { public int X, Y; }
    [DllImport("user32.dll")] public static extern bool GetClientRect(IntPtr h, out RECT r);
    [DllImport("user32.dll")] public static extern bool ClientToScreen(IntPtr h, ref POINT p);
    [DllImport("user32.dll")] public static extern bool SetForegroundWindow(IntPtr h);
    [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern uint MapVirtualKey(uint code, uint type);
    [DllImport("user32.dll")] public static extern IntPtr GetForegroundWindow();
    [DllImport("user32.dll")] public static extern bool ShowWindow(IntPtr h, int cmd);
    [DllImport("user32.dll")] public static extern void keybd_event(byte vk, byte scan, uint flags, UIntPtr extra);
    [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr hdc, uint flags);
}
'@
[Win]::SetProcessDPIAware() | Out-Null
$root = Split-Path $PSScriptRoot -Parent
$out = Join-Path $root "out\build\win-amd64\$Config"
$analysis = Join-Path $root 'analysis'
if (Get-Process thaw -ErrorAction SilentlyContinue) { 'thaw.exe is already running: close it first.'; exit 1 }
$gameArgs = @("--game_data_root=`"$(Join-Path $root 'game')`"", "--log.level=$Level")
$vk = @{ pgdn = 0x22; f1 = 0x70; esc = 0x1B; a = 0x0D; b = 0x08; x = 0x58; y = 0x59; start = 0x20; back = 0x09; up = 0x26; down = 0x28; left = 0x25; right = 0x27 }
if ($Keys) { $gameArgs += '--hid.mnk_mode=true', '--hid.keybind_a=Return', '--hid.keybind_b=Backspace', '--hid.keybind_x=X', '--hid.keybind_y=Y', '--hid.keybind_start=Space', '--hid.keybind_back=Tab', '--hid.keybind_dpad_up=Up', '--hid.keybind_dpad_down=Down', '--hid.keybind_dpad_left=Left', '--hid.keybind_dpad_right=Right' }
if ($Extra) { $gameArgs += $Extra -split ' ' }
$p = Start-Process -FilePath (Join-Path $out 'thaw.exe') -WorkingDirectory $out -ArgumentList $gameArgs -PassThru
$start = Get-Date
$events = @()
$events += @($At -split ',' | Where-Object { $_ } | ForEach-Object { [pscustomobject]@{ T = [double]$_; Key = '' } })
$events += @($Keys -split ',' | Where-Object { $_ } | ForEach-Object { $kv = $_ -split ':'; [pscustomobject]@{ T = [double]$kv[0]; Key = $kv[1] } })
foreach ($e in ($events | Sort-Object T)) {
    $t = $e.T
    $w = $t - ((Get-Date) - $start).TotalSeconds
    if ($w -gt 0) { Start-Sleep -Milliseconds ([int]($w * 1000)) }
    if ($e.Key) {
        $p.Refresh(); if ($p.HasExited) { break }
        $code = $vk[$e.Key]; $scan = [Win]::MapVirtualKey($code, 0); $h = $p.MainWindowHandle
        # The game reads keys only while its window has focus. Real key events go to whatever is in front,
        # so they are sent only once the game window is.
        if ([Win]::GetForegroundWindow() -ne $h) {
            [Win]::keybd_event(0x12, 0, 0, [UIntPtr]::Zero); [Win]::keybd_event(0x12, 0, 2, [UIntPtr]::Zero)   # Alt tap lifts the foreground lock
            [Win]::SetForegroundWindow($h) | Out-Null; Start-Sleep -Milliseconds 300
        }
        if ([Win]::GetForegroundWindow() -ne $h) { "key '$($e.Key)' at $t s skipped: game window is not in front"; continue }
        $ext = if ($code -ge 0x21 -and $code -le 0x28) { 1 } else { 0 }
        [Win]::keybd_event($code, $scan, $ext, [UIntPtr]::Zero)
        Start-Sleep -Milliseconds 150
        [Win]::keybd_event($code, $scan, ($ext -bor 2), [UIntPtr]::Zero)
        continue
    }
    $p.Refresh()
    if ($p.HasExited) { "exited before $t s (code $($p.ExitCode))"; break }
    $h = $p.MainWindowHandle
    if ($h -eq [IntPtr]::Zero) { "no window at $t s"; continue }
    $r = New-Object Win+RECT; [Win]::GetClientRect($h, [ref]$r) | Out-Null
    if ($r.R -le 0 -or $r.B -le 0) { "empty window at $t s"; continue }
    $bmp = New-Object System.Drawing.Bitmap $r.R, $r.B
    $g = [System.Drawing.Graphics]::FromImage($bmp)
    $dc = $g.GetHdc()
    [Win]::PrintWindow($h, $dc, 3) | Out-Null   # client area only, composited content (works when not in front)
    $g.ReleaseHdc($dc)
    $file = Join-Path $analysis "$Name-$t.png"
    $bmp.Save($file); $g.Dispose(); $bmp.Dispose()
    "saved $file ($($r.R)x$($r.B))"
}
$w = $Seconds - ((Get-Date) - $start).TotalSeconds
if ($w -gt 0 -and -not $p.HasExited) { Start-Sleep -Milliseconds ([int]($w * 1000)) }
$p.Refresh()
if ($p.HasExited) { "game exited by itself, code $($p.ExitCode)" } else { Stop-Process -Id $p.Id -Force; "closed after $Seconds s" }
Start-Sleep -Milliseconds 500
$log = Get-ChildItem (Join-Path $out 'logs') -Filter *.log -ErrorAction SilentlyContinue | Sort-Object LastWriteTime | Select-Object -Last 1
if ($log) { Copy-Item $log.FullName (Join-Path $analysis "$Name.log") -Force; "log: analysis\$Name.log ($($log.Length) bytes)" }
