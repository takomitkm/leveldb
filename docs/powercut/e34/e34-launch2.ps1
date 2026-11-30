param(
  [string]$Disk = 'e34-vm.img',
  [string]$Log  = 'e34-log.img',
  [string]$LogDisk = 'e34-logvol.img',
  [string]$Iso  = 'pe-e34L.iso',
  [string]$ArmArg = 'E34ARM=C;OP=create;TOPO=large;TRIAL=1',
  [int]$Port = 4497,
  [string]$SerialOut = 'e34-serial.log'
)
# E34 launcher: E17's rig (blklogwrites on the tested data disk) plus a SECOND
# raw disk carrying the E34LOG manifest volume, so the manifest never touches
# the tested volume.  It only starts QEMU and prints "pid=<n>", which is the
# pid the host-side watcher kills.
#
# The crash itself is NOT initiated here: in MODE=immediate the probe writes
# the trigger token into the E34LOG image's fixed offset and e34-trigger-watch.py
# force-kills this pid (e34-run-immediate.sh wires the two together).  The
# pre-immediate path instead polled the E34LOG image for E34DONE.
$task = 'D:\yzd\leveldb-e2e-yhPf93BW'
$qemu = 'D:\yzd\MSYS2\ucrt64\bin\qemu-system-x86_64.exe'
$qargs = @(
  "`"$qemu`"",
  '-machine','pc','-accel','tcg,thread=multi','-cpu','max','-smp','8','-m','4096',
  '-no-reboot',
  '-smbios', "type=1,serial=$ArmArg",
  '-blockdev', "driver=file,node-name=d0,filename=$task\$Disk",
  '-blockdev', "driver=file,node-name=l0,filename=$task\$Log",
  '-blockdev', 'driver=blklogwrites,node-name=data,file=d0,log=l0,log-sector-size=512,log-super-update-interval=1',
  '-device', 'ide-hd,drive=data,bus=ide.0,unit=0',
  '-blockdev', "driver=file,node-name=m0,filename=$task\$LogDisk",
  '-device', 'ide-hd,drive=m0,bus=ide.0,unit=1',
  '-drive', "file=$task\$Iso,if=ide,media=cdrom,index=2",
  '-boot','order=d','-display','none',
  '-monitor',"telnet:127.0.0.1:$Port,server,nowait",
  '-serial',"file:$task\$SerialOut"
)
$cmd = ($qargs -join ' ')
$r = Invoke-CimMethod -ClassName Win32_Process -MethodName Create -Arguments @{ CommandLine = $cmd }
Write-Output ("wmi-return=$($r.ReturnValue) pid=$($r.ProcessId)")
