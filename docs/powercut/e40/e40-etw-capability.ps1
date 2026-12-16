# E40 stage-3 capability probe: can the school-rig HOST open a Kernel-Disk
# ETW session and actually record DiskIo events?  (Read-only: creates and
# immediately deletes a short live session; writes one scratch ETL under e40/.)
# This is the host-side capability E40 needs for the same-trial flush barrier
# correlation.  It does NOT start any VM and does NOT touch E34 evidence.
$ErrorActionPreference = 'Stop'
$out = 'D:\yzd\leveldb-e2e-yhPf93BW\e40\capability-etw.txt'
$etl = 'D:\yzd\leveldb-e2e-yhPf93BW\e40\etw-selftest.etl'
$lines = @()
function W($s) { $script:lines += $s; Write-Host $s }
W ("os=" + (Get-CimInstance Win32_OperatingSystem).Caption)
W ("build=" + [Environment]::OSVersion.Version.Build)
W ("logman=" + (Join-Path $env:SystemRoot 'System32\logman.exe'))
W ("wpr=" + (Join-Path $env:SystemRoot 'System32\wpr.exe'))
if (-not (Test-Path (Join-Path $env:SystemRoot 'System32\logman.exe'))) {
  W 'logman=MISSING'
  [IO.File]::WriteAllLines($out, $lines, [Text.Encoding]::UTF8)
  exit 2
}
if (Test-Path $etl) { Remove-Item -LiteralPath $etl -Force }
& logman delete e40probe -ets 2>&1 | Out-Null
$create = & logman create trace e40probe -o $etl -ets -f bin -p 'Microsoft-Windows-Kernel-Disk' 0xffffffffffff 5 2>&1
W ("create_rc=" + $LASTEXITCODE)
W ("create_out=" + ($create -join ' | '))
Start-Sleep -Seconds 2
# generate a little disk IO on a scratch file
$scratch = 'D:\yzd\leveldb-e2e-yhPf93BW\e40\capability-io.bin'
$fs = [IO.File]::Open($scratch, 'Create', 'Write', 'None')
$buf = New-Object byte[] 1048576
for ($i=0; $i -lt 8; $i++) { $fs.Write($buf, 0, $buf.Length); $fs.Flush($true) }
$fs.Close()
Remove-Item -LiteralPath $scratch -Force
& logman stop e40probe -ets 2>&1 | Out-Null
W ("stop_rc=" + $LASTEXITCODE)
& logman delete e40probe -ets 2>&1 | Out-Null
if (Test-Path $etl) {
  W ("etl_bytes=" + (Get-Item $etl).Length)
  $p = Start-Process -FilePath (Join-Path $env:SystemRoot 'System32\wevtutil.exe') `
        -ArgumentList @('qp', $etl, '/f:xml') -NoNewWindow -Wait -PassThru `
        -RedirectStandardOutput 'D:\yzd\leveldb-e2e-yhPf93BW\e40\etw-cap-dump.xml' `
        -RedirectStandardError 'D:\yzd\leveldb-e2e-yhPf93BW\e40\etw-cap-dump.err'
  W ("wevtutil_rc=" + $p.ExitCode)
  $hits = (Select-String -Path 'D:\yzd\leveldb-e2e-yhPf93BW\e40\etw-cap-dump.xml' `
            -Pattern 'DiskIo|FlushInit|FlushBuffers' -SimpleMatch -ErrorAction SilentlyContinue | Measure-Object).Count
  W ("diskio_like_lines=" + $hits)
} else {
  W 'etl=MISSING'
}
[IO.File]::WriteAllLines($out, $lines, [Text.Encoding]::UTF8)
W ('wrote ' + $out)
