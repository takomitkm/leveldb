$ErrorActionPreference = 'Continue'
$w = Join-Path $env:SystemRoot 'System32\wpr.exe'
Write-Output ("wpr_exists=" + (Test-Path $w))
$o = & $w -start DiskIO -filemode 2>&1
Write-Output ("wpr_start_rc=" + $LASTEXITCODE)
Write-Output ("wpr_start_out=" + ($o -join ' | '))
Start-Sleep -Seconds 1
$o2 = & $w -cancel 2>&1
Write-Output ("wpr_cancel_rc=" + $LASTEXITCODE)
Write-Output ("wpr_cancel_out=" + ($o2 -join ' | '))
