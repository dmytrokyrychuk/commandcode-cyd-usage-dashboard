# Attach the CYD's CH340 USB-serial adapter to WSL (run in Windows PowerShell).
#
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\wsl-serial.ps1          # attach
#   powershell.exe -NoProfile -ExecutionPolicy Bypass -File tools\wsl-serial.ps1 -Detach  # give back to Windows
#
# One-time admin step (bind is persisted; attach is per-boot):
#   Start-Process usbipd -ArgumentList 'bind','--busid','<BUSID>' -Verb RunAs -Wait
# After that, this script needs no elevation.
param(
    [string]$VidPid = "1a86:7523",  # CH340/CH341
    [switch]$Detach
)

$dev = (usbipd list) | Where-Object { $_ -match [regex]::Escape($VidPid) }
if (-not $dev) { Write-Error "No USB device with VID:PID $VidPid found. Is the CYD plugged in?"; exit 1 }
$busid = ($dev -split '\s+')[0]
Write-Host "BusID $busid ($VidPid)"

if (-not $Detach) {
    if ($dev -notmatch 'Shared') {
        Write-Host "Device not shared yet - elevation required for 'usbipd bind'."
        Start-Process usbipd -ArgumentList 'bind', '--busid', $busid -Verb RunAs -Wait
    }
    usbipd attach --wsl --busid $busid
    if ($LASTEXITCODE -eq 0) {
        Write-Host "Attached. In WSL it appears as /dev/ttyUSB0."
        Write-Host "If a stale node lingers, remove it: sudo rm /dev/ttyUSB*  (udev recreates on attach)"
    }
} else {
    usbipd detach --busid $busid
}
