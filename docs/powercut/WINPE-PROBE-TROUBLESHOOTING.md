# WinPE 19041 探针"注入后完全不执行"的排查与修复（E40 实战）

**适用**：往校机 WinPE（E14/E17/E34 系列 ISO，`pe-e34I.iso` 等）里注入一个
新编译的 C++ 探针（`e13pe.exe`），QEMU 启动后探针**完全不执行**——不写 manifest、
不写 trigger、串口无输出、`trigger-watch` 超时；但同样的 ISO 流程用旧探针能跑。

**结论（根因）**：不是提权、不是 WIM ACL、不是 genisoimage/引导，而是
**MinGW 动态链接了 `libgcc_s_seh-1.dll` / `libstdc++-6.dll`，WinPE 19041 里没有
这两个 DLL，exe 加载即失败**。用 `-static-libgcc -static-libstdc++` 重编译即可。

---

## 1. 症状（容易误判成别的）

- trial 启动正常（QEMU pid 有、`vm.img` 在跑），但 `detect.txt` 空、
  `kill-receipt` 无、`logvol.img` 里只有预置的 `E34LOG`/`E34TRIG`，没有
  manifest、没有 ETL。
- 用同一套 `e34-launch2.ps1` + `e34-trigger-watch.py` 跑**未改动的原版 ISO**
  完全正常 → 排除 launcher / trigger offset / 数据盘问题。
- 换成"只写结果的极简探针"注入同一 ISO → 能写 marker → 排除 ISO/WIM 引导问题。
- 因此罪魁是**新探针的二进制本身加载不了**。

## 2. 决定性判据：看 DLL import 表

```sh
x86_64-w64-mingw32-objdump -p <new-probe.exe> | grep -i 'DLL Name'
```

有问题的（动态 C++ 运行时）：
```
DLL Name: ADVAPI32.dll
DLL Name: KERNEL32.dll
DLL Name: msvcrt.dll
DLL Name: WS2_32.dll
DLL Name: libgcc_s_seh-1.dll      <-- WinPE 没有
DLL Name: libstdc++-6.dll         <-- WinPE 没有
```
正常的（对照：能跑的极简探针 / 修复后的探针）：
```
DLL Name: ADVAPI32.dll
DLL Name: KERNEL32.dll
DLL Name: msvcrt.dll
DLL Name: WS2_32.dll
```

只要出现 `libgcc_s_seh-1.dll` / `libstdc++-6.dll`，WinPE 里就会加载失败，
表现为"探针完全不执行"。

## 3. 修复：静态链接 C++ 运行时

```sh
x86_64-w64-mingw32-g++ -std=c++17 -O2 \
  -static-libgcc -static-libstdc++ \
  e40-probe.cpp -lws2_32 -o e40-probe.exe
```

编译后**重新检查 import 表**，确认只剩系统 DLL（ADVAPI32/KERNEL32/msvcrt/WS2_32）。
注意：加了 `-static-libgcc -static-libstdc++` 后 exe 会变大（本例 306 KB → 696 KB），
但 WIM 有空间（in-place patch 时新 WIM ≤ ISO 里 BOOT.WIM 的 extent 即可）。

## 4. 注入配方（用 deja 搜到的历史流程，别在 Windows host 上瞎试）

历史上成功、且本次复现成功的配方是**在 Linux（本机 WSL Ubuntu）里用 Linux
wimlib**，不是 Windows host 的 wimlib：

```sh
# 从原始 ISO 解出 tree（xorriso），拿到 tree/SOURCES/BOOT.WIM
xorriso -osirrox on -indev pe-e34I.iso -extract / tree/
chmod -R u+w tree

# 两个 image index 都替换 /e13pe.exe（delete 再 add，注意是正斜杠路径）
for IDX in 1 2; do
  wimlib-imagex update tree/SOURCES/BOOT.WIM "$IDX" --command="delete /e13pe.exe"
  wimlib-imagex update tree/SOURCES/BOOT.WIM "$IDX" --command="add /path/e40-probe.exe /e13pe.exe"
done

# 验证：to-stdout 提取，确认是自己的 probe
wimlib-imagex extract tree/SOURCES/BOOT.WIM 2 /e13pe.exe --to-stdout > /tmp/v.exe
objdump ... /tmp/v.exe | grep 'DLL Name'   # 必须无 libgcc/libstdc++
```

然后把改好的 WIM **in-place patch 回原 ISO**（`e40-isopatch.py`：改写 ISO9660
里 BOOT.WIM 那个 extent，padding 到原大小），**不要重建 ISO**——重建 ISO 的
El-Torito 隐藏引导镜像容易坏（`xorriso` 会警告 hidden El-Torito image，
genisoimage 重建后本环境实测不引导）。

### 踩过的坑（按时间线，供避坑）

1. **用错 WIM**：`e34tools\isoB34i-boot.wim`（761 MB）和 `pe-e34I.iso` 里真实
   BOOT.WIM（789,454,898 B）**不是同一份**。用 xorriso 从 ISO 提取真实那份。
2. **wimlib `add` 不覆盖已存在的路径**：必须先 `delete /e13pe.exe` 再 `add`，且路径用
   正斜杠；两个 index 都做。
3. **Windows host wimlib + 反斜杠路径**反复失败，迁到 WSL Linux wimlib + 正斜杠成功。
4. **genisoimage 重建 ISO 不引导**：保留原 ISO 结构、只 in-place patch BOOT.WIM。
5. 以上全是表象，**真凶是 #2 节的 DLL 依赖**——即使注入成功，动态链接的 probe 也不执行。
   先用 objdump 看 import 表，能省掉前面所有弯路。

## 5. 验证探针真的在跑

- `e34-trigger-watch.py` 检测到 token → `kill-receipt.json` 有内容。
- E34LOG（FAT32）卷里出现 `MANIFEST~1.JSO`（用 `e40-fat-extract.py` 按 8.3 短名提取），
  含 `trial_start / op_start / flush_end / etw_start / etw_stop` 事件。
- 若 probe 带 ETW：`E40.ETL` 出现，`tracerpt` 能解析出 Kernel-Disk 事件
  (`e40-guest-etw.py` / `e40-guest-correlate.py`)。

---

_来源：E40 实验 2026-12-17，探针 `docs/powercut/e40/e40-probe.cpp`；
完整证据与结论见 `E40-RESULTS.md` §5/§6b。_
