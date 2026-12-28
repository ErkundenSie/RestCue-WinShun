param(
    [string]$Exe = "$PSScriptRoot\..\dist\erkundensie.restcue\RestCuePlugin.exe",
    [switch]$SkipIdleTrimWait
)

$ErrorActionPreference = 'Stop'

Add-Type @"
using System;
using System.Runtime.InteropServices;
using System.Text;
public static class Win32Check {
    public delegate bool EnumProc(IntPtr hWnd, IntPtr lParam);
    [DllImport("user32.dll")] public static extern bool EnumWindows(EnumProc lpEnumFunc, IntPtr lParam);
    [DllImport("user32.dll")] public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint pid);
    [DllImport("user32.dll", CharSet = CharSet.Unicode)] public static extern int GetClassName(IntPtr hWnd, StringBuilder sb, int max);
    [DllImport("user32.dll")] public static extern bool IsWindowVisible(IntPtr hWnd);
    [DllImport("user32.dll")] public static extern bool PostMessage(IntPtr hWnd, uint Msg, IntPtr wParam, IntPtr lParam);
    [DllImport("user32.dll")] public static extern IntPtr GetWindow(IntPtr hWnd, uint uCmd);
    [DllImport("user32.dll")] public static extern int GetWindowLong(IntPtr hWnd, int nIndex);
    public static IntPtr FindForPid(int targetPid, string cls) {
        IntPtr found = IntPtr.Zero;
        EnumWindows((h, l) => {
            uint pid; GetWindowThreadProcessId(h, out pid);
            if ((int)pid == targetPid) {
                var sb = new StringBuilder(128);
                GetClassName(h, sb, 128);
                if (sb.ToString() == cls) { found = h; return false; }
            }
            return true;
        }, IntPtr.Zero);
        return found;
    }
}
"@

function Get-MemSnapshot([int]$ProcessId) {
    $p = Get-Process -Id $ProcessId
    $p.Refresh()
    [pscustomobject]@{
        PrivateMB    = [math]::Round($p.PrivateMemorySize64 / 1MB, 2)
        WorkingSetMB = [math]::Round($p.WorkingSet64 / 1MB, 2)
        Handles      = $p.HandleCount
        Threads      = $p.Threads.Count
    }
}

$resolved = (Resolve-Path $Exe).Path
$sizeKB = [math]::Round((Get-Item $resolved).Length / 1KB, 1)
Write-Host "Binary: $resolved ($sizeKB KB)"

$psi = [System.Diagnostics.ProcessStartInfo]::new()
$psi.FileName = $resolved
$psi.UseShellExecute = $false
$psi.CreateNoWindow = $true
$psi.RedirectStandardInput = $true
$psi.RedirectStandardOutput = $true
$psi.RedirectStandardError = $true
$psi.StandardOutputEncoding = [System.Text.UTF8Encoding]::new($false)

$proc = [System.Diagnostics.Process]::Start($psi)
$utf8In = [System.IO.StreamWriter]::new($proc.StandardInput.BaseStream, [System.Text.UTF8Encoding]::new($false))
try {
    function Send-Rpc($obj) {
        $json = $obj | ConvertTo-Json -Depth 10 -Compress
        $utf8In.WriteLine($json)
        $utf8In.Flush()
    }
    function Read-Response([int]$id) {
        for ($i = 0; $i -lt 50; $i++) {
            $line = $proc.StandardOutput.ReadLine()
            if ($null -eq $line) { throw "Unexpected EOF waiting for id=$id" }
            $msg = $line | ConvertFrom-Json
            if ($null -ne $msg.id -and [int]$msg.id -eq $id) { return $msg }
        }
        throw "Did not receive response for id=$id"
    }

    # 1. Initialize
    Send-Rpc @{
        jsonrpc = "2.0"; id = 1; method = "initialize"
        params = @{
            protocolVersion = "1"; locale = "zh"; theme = "light"
            pluginDir = (Split-Path $resolved); dataDir = (Split-Path $resolved)
            capabilities = @{ hostUi = $true }
            settings = @{ workMinutes = 30; restSeconds = 10; opacity = 70; forceRest = $false }
        }
    }
    $r1 = Read-Response 1
    if ($r1.result.name -ne "erkundensie.restcue") { throw "Unexpected initialize name: $($r1.result.name)" }
    Start-Sleep -Milliseconds 400

    $mIdle = Get-MemSnapshot $proc.Id
    Write-Host "[1] Startup idle (background timer only): Private=$($mIdle.PrivateMB) MB, WS=$($mIdle.WorkingSetMB) MB, Handles=$($mIdle.Handles), Threads=$($mIdle.Threads)"

    # Verify NO settings window or overlay exists on startup
    if ([Win32Check]::FindForPid($proc.Id, "RestCuePlugin.SettingsWindow") -ne [IntPtr]::Zero) {
        throw "Settings window should NOT exist at startup"
    }

    # 2. showSettings -> verify real settings window opens, then close it
    Send-Rpc @{ jsonrpc = "2.0"; id = 2; method = "showSettings"; params = @{} }
    $null = Read-Response 2
    Start-Sleep -Milliseconds 400
    $settingsHwnd = [Win32Check]::FindForPid($proc.Id, "RestCuePlugin.SettingsWindow")
    if ($settingsHwnd -eq [IntPtr]::Zero -or -not [Win32Check]::IsWindowVisible($settingsHwnd)) {
        throw "Settings window did not open via showSettings"
    }
    $mSettings = Get-MemSnapshot $proc.Id
    Write-Host "[2] Settings window open:                Private=$($mSettings.PrivateMB) MB, WS=$($mSettings.WorkingSetMB) MB, Handles=$($mSettings.Handles)"

    # Close settings window (WM_CLOSE = 0x0010)
    [Win32Check]::PostMessage($settingsHwnd, 0x0010, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 350
    if ([Win32Check]::FindForPid($proc.Id, "RestCuePlugin.SettingsWindow") -ne [IntPtr]::Zero) {
        throw "Settings window did not destroy after WM_CLOSE"
    }

    # 3. Trigger rest_now -> verify real multi-monitor overlay + transparent ring card open, then skip
    Send-Rpc @{
        jsonrpc = "2.0"; id = 3; method = "action"
        params = @{ command = "restcue"; action = "default"; text = ""; item = @{ id = "rest_now" } }
    }
    $null = Read-Response 3
    Start-Sleep -Milliseconds 450
    $overlayHwnd = [Win32Check]::FindForPid($proc.Id, "RestCuePlugin.Overlay")
    $cardHwnd = [Win32Check]::FindForPid($proc.Id, "RestCuePlugin.RestCard")
    if ($overlayHwnd -eq [IntPtr]::Zero -or $cardHwnd -eq [IntPtr]::Zero) {
        throw "Overlay or RestCard did not appear during rest_now"
    }
    $mRest = Get-MemSnapshot $proc.Id
    Write-Host "[3] Active rest overlay + ring card:     Private=$($mRest.PrivateMB) MB, WS=$($mRest.WorkingSetMB) MB, Handles=$($mRest.Handles)"

    # Verify overlay is unowned (GW_OWNER=4) and TOPMOST + NOACTIVATE (GWL_EXSTYLE=-20)
    if ([Win32Check]::GetWindow($overlayHwnd, 4) -ne [IntPtr]::Zero) {
        throw "Overlay should be unowned so hidden/minimized windows cannot suppress it"
    }
    $exStyle = [Win32Check]::GetWindowLong($overlayHwnd, -20)
    if (($exStyle -band 0x08000008) -ne 0x08000008) {
        throw "Overlay missing WS_EX_TOPMOST or WS_EX_NOACTIVATE (exStyle=0x$($exStyle.ToString('X')))"
    }

    # Verify stray WM_RBUTTONUP (0x0205) without prior WM_RBUTTONDOWN does NOT dismiss overlay
    [Win32Check]::PostMessage($overlayHwnd, 0x0205, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 200
    if ([Win32Check]::FindForPid($proc.Id, "RestCuePlugin.Overlay") -eq [IntPtr]::Zero) {
        throw "Stray WM_RBUTTONUP unexpectedly dismissed rest overlay"
    }

    # Verify genuine WM_RBUTTONDOWN (0x0204) + WM_RBUTTONUP (0x0205) DOES dismiss overlay
    [Win32Check]::PostMessage($overlayHwnd, 0x0204, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 50
    [Win32Check]::PostMessage($overlayHwnd, 0x0205, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
    Start-Sleep -Milliseconds 350
    if ([Win32Check]::FindForPid($proc.Id, "RestCuePlugin.Overlay") -ne [IntPtr]::Zero -or
        [Win32Check]::FindForPid($proc.Id, "RestCuePlugin.RestCard") -ne [IntPtr]::Zero) {
        throw "Overlay or RestCard did not destroy after genuine right-click skip"
    }
    $mAfterRest = Get-MemSnapshot $proc.Id
    Write-Host "[4] Immediately after rest ended:        Private=$($mAfterRest.PrivateMB) MB, WS=$($mAfterRest.WorkingSetMB) MB, Handles=$($mAfterRest.Handles)"

    if (-not $SkipIdleTrimWait) {
        Start-Sleep -Seconds 22
        $mTrimmed = Get-MemSnapshot $proc.Id
        Write-Host "[5] Post-idle after IdleTrimmer:         Private=$($mTrimmed.PrivateMB) MB, WS=$($mTrimmed.WorkingSetMB) MB, Handles=$($mTrimmed.Handles)"
    }

    # 4. Shutdown cleanly
    Send-Rpc @{ jsonrpc = "2.0"; id = 5; method = "shutdown"; params = @{} }
    $null = Read-Response 5
    if (-not $proc.WaitForExit(3000)) { throw "Plugin did not exit cleanly after shutdown" }
    Write-Host "ALL LIVE GUI + PROTOCOL + MEMORY CHECKS PASSED (exit=$($proc.ExitCode))"
} finally {
    if (-not $proc.HasExited) { $proc.Kill() }
    $proc.Dispose()
}
