# Read-only admin/UAC capability check for E40 ETW capture.
$ErrorActionPreference = 'Continue'
$id = [Security.Principal.WindowsIdentity]::GetCurrent()
$pr = New-Object Security.Principal.WindowsPrincipal($id)
$admin = $pr.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
Write-Output ("user=" + $id.Name)
Write-Output ("is_admin_elevated=" + $admin)
Write-Output ("integrity=" + $(whoami /groups | Select-String -Pattern 'Mandatory Label' | ForEach-Object { $_.Line.Trim() }))
$uac = Get-ItemProperty -Path 'HKLM:\SOFTWARE\Microsoft\Windows\CurrentVersion\Policies\System' -ErrorAction SilentlyContinue
Write-Output ("EnableLUA=" + $uac.EnableLUA)
Write-Output ("ConsentPromptBehaviorAdmin=" + $uac.ConsentPromptBehaviorAdmin)
$task = & schtasks /query /tn '\Microsoft\Windows\DiskDiagnostic\Microsoft-Windows-DiskDiagnosticResolver' 2>&1
Write-Output ("schtasks_query_rc=" + $LASTEXITCODE)
