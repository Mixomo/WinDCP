<#
.SYNOPSIS
  Scripted GUI smoke test: starts WinDCP on each page, checks the window appears and stays alive,
  and saves a screenshot of its window (only its own; other WinDCP copies are left alone). Exit 0 only if all pages pass.
.EXAMPLE
  powershell -File tools\gui_smoke_test.ps1 -OutDir C:\temp\gui
#>
param(
    [string]$Exe = '',
    [string]$OutDir = (Join-Path $env:TEMP 'WinDCP-gui'),
    [string]$Dcp = ''   # optional: a DCP folder; adds a run that plays it in the monitor (muted) and checks the window stays alive
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System; using System.Runtime.InteropServices;
public class GuiWin {
  [StructLayout(LayoutKind.Sequential)] public struct RECT { public int L, T, R, B; }
  [DllImport("user32.dll")] public static extern bool SetProcessDPIAware();
  [DllImport("user32.dll")] public static extern bool GetWindowRect(IntPtr h, out RECT r);
  [DllImport("user32.dll")] public static extern bool PrintWindow(IntPtr h, IntPtr dc, uint flags);
}
"@
[GuiWin]::SetProcessDPIAware() | Out-Null
if (-not $Exe) { $Exe = Join-Path $PSScriptRoot '..\build\Release\WinDCP.exe' }
$Exe = (Resolve-Path $Exe).Path
New-Item -ItemType Directory -Force -Path $OutDir | Out-Null
$failures = 0
$pages = @('convert', 'tools', 'queue', 'log', 'settings')
if ($Dcp) { $pages += 'player' }
foreach ($page in $pages) {
    $p = Start-Process -FilePath $Exe -ArgumentList $(if ($page -eq 'player') { @('--page', 'player', '--open-dcp', "`"$Dcp`"", '--autoplay', '--mute') } else { @('--page', $page) }) -PassThru
    Start-Sleep -Seconds 6
    $p.Refresh()
    $alive = -not $p.HasExited
    $window = ($p.MainWindowHandle -ne [IntPtr]::Zero)
    $shot = Join-Path $OutDir "$page.png"
    if ($window) {
        $r = New-Object GuiWin+RECT
        [GuiWin]::GetWindowRect($p.MainWindowHandle, [ref]$r) | Out-Null
        $bmp = New-Object System.Drawing.Bitmap ($r.R - $r.L), ($r.B - $r.T)
        $g = [System.Drawing.Graphics]::FromImage($bmp)
        $dc = $g.GetHdc()
        [GuiWin]::PrintWindow($p.MainWindowHandle, $dc, 2) | Out-Null
        $g.ReleaseHdc($dc)
        $bmp.Save($shot, [System.Drawing.Imaging.ImageFormat]::Png)
        $g.Dispose(); $bmp.Dispose()
    }
    $ok = $alive -and $window
    if (-not $ok) { $failures++ }
    Write-Host ("[{0}] alive={1} window={2} screenshot={3} -> {4}" -f $page, $alive, $window, $shot, $(if ($ok) { 'PASS' } else { 'FAIL' }))
    if (-not $p.HasExited) { $p.Kill() }
}
Write-Host ''
Write-Host ("Result: {0} of {1} pages passed" -f ($pages.Count - $failures), $pages.Count)
if ($failures -gt 0) { exit 1 } else { exit 0 }
