#!/usr/bin/env bash
# Single stable waiter for matrix v5: poll every 2 min, finish on MATRIX5_DONE.
for i in $(seq 1 90); do
  line=$(ssh -o BatchMode=yes -o ConnectTimeout=20 school-guest "D:\yzd\MSYS2\usr\bin\bash.exe -lc \"echo -n end=; grep -c '^END' /d/yzd/e37-matrix5.log; echo -n done=; grep -c '^MATRIX5_DONE' /d/yzd/e37-matrix5.log\"" 2>/dev/null | tr -d '\r' | tr '\n' ' ')
  echo "poll$i $line"
  case "$line" in *done=1*) echo MATRIX5_FINISHED; exit 0;; esac
  sleep 120
done
echo TIMEOUT; exit 1
