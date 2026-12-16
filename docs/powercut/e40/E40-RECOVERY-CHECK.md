# E40 — 阶段 5 Windows native recovery 复核（静态证据，不重跑 VM）

**分支**：`e40-create-tx-commit-forensics`
**结论**：E34.2 原始 trial 已满足阶段 5 的"独立复制镜像、不污染 preimage"约束；
Windows native recovery 的目录级证据可信。本阶段以静态证据闭合，不另起 VM
（另跑只会产生新 trial、不增加信息，且违背"不重复 E34"的纪律）。

## 1. preimage 未被挂载（不污染约束）

`e34-run-immediate.sh`：

- 崩溃快照 `CUT="$D/vm-prerecover.img"` 在 recovery boot **前**就被
  `gzip -1 -c "$CUT" > "$D/vm-prerecover.img.gz" && rm -f "$CUT"` 归档；
- recovery 用独立复制件：`cp "$CUT" "$RVM"`（第 53 行），QEMU 挂的是 `$RVM`
  (`-Disk "$RVM"`, 第 55 行)，不是 `$CUT`、更不是归档的 `.gz`；
- 卷日志也用独立复制件：`cp /c/Users/YiZhidi/e34log2.img "$RLOG"`。

因此 E40 阶段 1/2 分析的 `vm-prerecover.img.gz` 自始至终是 recovery 前的快照，
未被 Windows 挂载或日志重放改写。

## 2. recovery 结果是目录级枚举，不是句柄自证

`e34-probe.cpp` recover 模式（第 561–596 行）：

- `OpenDirectory(wdir)` 成功后用 `FindFirstFileW(wdir + L"\\*")` 遍历目录；
- 对每个非 `.`/`..` 条目发 `recover_entry{name,size,dir}`；
- 期望名匹配时 `present=1`；并对目标文件 `CreateFileW(GENERIC_READ)` 回读 payload 大小；
- `recover_result ok=true` 只在 `present=1` 且能打开目录时给出。

实测 `B-imm-001/manifest-recover.jsonl`：
```
{"ev":"recover_entry","name":"e34_B_create_001.bin","size":4096,"dir":0}
{"ev":"recover_result","ok":true,"present":1,"entries":1,"size":4096}
```

## 3. 与 pre-recovery 状态的对照（阶段 2 静态证据）

同一 trial 的 pre-recovery 镜像（阶段 2 实测）：父目录 FRS66 `$INDEX_ROOT` 条目
**0**、child FRS36 `in_use=0`、`i30_entry_present=false`。recovery 后目录里出现
4096 字节的 `e34_B_create_001.bin`。

这组"pre 无 / post 有"由 Windows 自身在挂载时对 NTFS `$LogFile` 做日志重放完成——
probe 在 recover 模式**不修复任何东西**，只观察。

## 4. 边界

- 这闭合的是**结论 A**（create 的目录项可经 NTFS recovery 重建）中的"恢复"环节，
  与 E40 核心缺口（结论 B：完整事务链是否被成功 flush 屏障覆盖）**正交**。
  阶段 3 的 ETW 采集仍被宿主权限阻塞，结论 B 保持未闭合。
- recovery guest 对 expected name 的判定只按文件名字符串；E40 阶段 1 的日志取证
  独立核对了 parent/child FRS 引用（66/36）与 guest `dir_record`/`file_record`
  一致，所以"恢复出来的就是那条 create 事务建的文件"有跨层佐证。
