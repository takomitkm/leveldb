#!/usr/bin/env bash
# Record the identity of the baseline image every E37 trial starts from.
cd /d/yzd/leveldb-e2e-yhPf93BW || exit 2
echo "e35-base.img $(md5sum e35-base.img | cut -d' ' -f1) $(stat -c %s e35-base.img)"
echo "e34log2.img $(md5sum /c/Users/YiZhidi/e34log2.img | cut -d' ' -f1) $(stat -c %s /c/Users/YiZhidi/e34log2.img)"
for iso in pe-e37.iso pe-e37b.iso pe-e37c.iso pe-e37d.iso; do
  [ -e "$iso" ] && echo "$iso $(md5sum "$iso" | cut -d' ' -f1) $(stat -c %s "$iso")"
done
