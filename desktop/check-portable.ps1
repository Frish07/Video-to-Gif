$ErrorActionPreference = 'Stop'
Add-Type @'
using System;
using System.Runtime.InteropServices;
public static class PlayerControls {
    [DllImport("user32.dll")] public static extern IntPtr GetDlgItem(IntPtr window, int id);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr window, uint msg, IntPtr w, IntPtr l);
    [DllImport("user32.dll")] public static extern IntPtr SendMessage(IntPtr window, uint msg, IntPtr w, IntPtr l);
}
'@
$folder = New-Item -ItemType Directory -Path (Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid()))
$exe = Join-Path $folder.FullName 'Loopcut.exe'
Copy-Item (Join-Path $PSScriptRoot 'build/Loopcut.exe') $exe
$start = [Diagnostics.ProcessStartInfo]::new($exe)
$start.WorkingDirectory = $folder.FullName
$start.UseShellExecute = $false
$start.EnvironmentVariables['PATH'] = "$env:SystemRoot\System32;$env:SystemRoot"
$player = [Diagnostics.Process]::Start($start)
try {
    $deadline = [datetime]::UtcNow.AddSeconds(30)
    do {
        Start-Sleep -Milliseconds 200
        $player.Refresh()
        if ($player.HasExited) { throw "Startup failed: $($player.ExitCode)" }
        $window = $player.MainWindowHandle
        $slider = [PlayerControls]::GetDlgItem($window, 103)
    } until ($slider -ne 0 -or [datetime]::UtcNow -gt $deadline)
    if ($slider -eq 0) { throw 'Editor window did not open.' }
    [void][PlayerControls]::PostMessage($window, 0x111, 102, 0)
    do {
        Start-Sleep -Milliseconds 200
        $position = [PlayerControls]::SendMessage($slider, 0x400, 0, 0).ToInt64()
    } until ($position -gt 0 -or [datetime]::UtcNow -gt $deadline)
    if ($position -le 0) { throw 'Bundled video did not play.' }
} finally {
    if (!$player.HasExited) { $player.Kill(); $player.WaitForExit() }
    $player.Dispose()
    Remove-Item -LiteralPath $exe
    Remove-Item -LiteralPath $folder.FullName
}
