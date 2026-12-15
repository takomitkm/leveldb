# E39 阶段 3/4：严格同步策略对照矩阵定义

**分支**：`e39-policy-matrix-db-recovery`
**前置**：阶段 1 审计与修复完成（E38 验证器检测力缺陷已修），阶段 2 已确认
GHA 无 QEMU/KVM（见 E39-AUDIT.md §8），正式 crash 实验在校机。

## 1. 五个正交维度（不再用一个宽泛的 "production" 标签）

| 维度 | 取值 | 平台 |
|---|---|---|
| 文件内容同步 | `none` / `file-flush` | Win: `FlushFileBuffers(file)`；POSIX: `fsync(fd)` / `fdatasync(fd)` |
| 父目录同步 | `none` / `dir-flush` | Win: `CreateFileW(dir, GENERIC_WRITE, FILE_FLAG_BACKUP_SEMANTICS)` + `FlushFileBuffers`；POSIX: `open(dir, O_RDONLY)` + `fsync(fd)` |
| rename 方式 | `plain` / `write-through` | Win: `MoveFileExW(REPLACE_EXISTING)` vs `+MOVEFILE_WRITE_THROUGH`；POSIX: `std::rename`（无 write-through 概念） |
| rename 后目标 flush | `none` / `target-flush` | Win: 重开目标 `GENERIC_WRITE` + `FlushFileBuffers`；POSIX: 无此步骤 |
| volume-root | `none` / `experimental-only` | Win: `FlushFileBuffers(root)`，仅实验对照，非产品路径 |

`SyncPolicy` 枚举（`util/fs_order_workload.h`）把每个 arm 映射到这五个维度的
一个**明确组合**，禁止把不存在的调用写进策略描述。E38 的 0–5 保持不变
（历史兼容），E39 追加 6–8 隔离单个维度：

| policy | 值 | 文件 flush | 父目录 flush | rename | rename 后 target flush | volume-root |
|---|---|---|---|---|---|---|
| `no-sync` | 0 | 无 | 无 | plain | 无 | 无 |
| `file-only` | 1 | 有 | 无 | plain | 无 | 无 |
| `parent-dir` | 2 | 有 | 有 | plain | 无 | 无 |
| `production` | 3 | 有 | 无 | write-through | 有 | 无 |
| `production+dir` | 4 | 有 | 有 | write-through | 有 | 无 |
| `experimental-volume-root` | 5 | 有 | 有 | plain | 无 | 有（实验） |
| `wt-no-target` | 6 | 有 | 无 | write-through | **无** | 无 |
| `plain-rename-target-flush` | 7 | 有 | 无 | **plain** | 有 | 无 |
| `plain-rename-only` | 8 | 有 | 无 | plain | 无 | 无 |

对照逻辑：`production`(3) vs `wt-no-target`(6) 隔离 "rename 后 target flush"；
`production`(3) vs `plain-rename-target-flush`(7) 隔离 "write-through"；
`plain-rename-only`(8) vs `plain-rename-target-flush`(7) 也隔离 target flush；
`file-only`(1) vs `parent-dir`(2) 隔离父目录 flush。
`wt-no-target`(6) 就是 E36 的 C3 形状（write-through 单独），已知在该 NTFS
build 上 0/30 发布——是验证检测器"能否抓到真实差异"的关键负对照。

## 2. 三组 arm

- **A 组（生产 Env）**：`E`=kProduction、`Y`=kFileOnly、`Z`=kNoSync。
  通过真实 `leveldb::Env`（`util/fs_order_leveldb_env.cc`）驱动，禁止手工替换生产代码。
- **B 组（原生 Win32 控制）**：上表 0–8 全部（除 volume-root 仅实验），
  通过 `util/fs_order_windows.cc` 驱动；这是分析各操作贡献的控制组，**不能替代 A 组**。
- **C 组（POSIX 控制）**：`no-sync`、`fsync(file)`、`fsync(file)+fsync(dir)`、
  `fdatasync(file)+fsync(dir)`（系统支持时）；由 `util/fs_order_posix.cc` +
  `PosixSyncMode` 表达。Windows 的 `FlushFileBuffers` **不伪装成 fdatasync**。

`SyncPolicyName()` / `ParseSyncPolicy()` 已覆盖全部值（含 E39 新增），
`PolicyNamesRoundTrip` 与 `EnvPoliciesThatNeedDirectorySyncAreRejected`、
Win 侧 `AllWorkloadsAllPolicies` 已更新并在 Linux WSL + MinGW 双编译通过。

## 3. 矩阵三层运行方式（任务书 3.2）

```
adapter/policy × workload(0..6) × step × sub-cut × repetition
```

- **第一层 Pilot**：每个策略 × 主要 workload（0,2,3,4,5,6）各 1 次完整 trial；
  验证 lane 调度、trigger、QEMU kill、LAST replay、guest recovery、
  guest verifier 与独立 classifier 一致。Pilot 不计入正式重复样本。
- **第二层 Breadth**：每个策略覆盖全部七个 workload 的关键 cut（create/sync-dir/
  rename/write-log 各一个），每组合先做 ≥3 次有效重复；确认不同策略是否出现
  不同恢复状态。
- **第三层 Confirmation**：对每个出现差异或对持久性结论有决定意义的组合
  ≥30 次有效重复，重点：file flush 前后、dir flush 前后、rename 前后、
  write-through rename 前后、target flush 前后、delete 前后、log 与目录顺序。

**交错执行**：order 文件按 policy 轮转（不是先跑完一个 policy），避免时间、温度、
缓存、负载偏差；每 trial 用相同干净 baseline（每段独立 copy）；trial tag 唯一，
incomplete 用新 tag retry，不覆盖原证据（e39-run.sh 已强制）。

## 4. 统计口径（任务书 3.2）

按 `policy / workload / step / cut / repetition` 分别报告：
attempted / valid / invalid / PASS / FAIL / BADG。
- Wilson 区间只对**同一个 (policy, workload, step, cut)** 的可比重复计算；
- 不同条件不得合成一个总成功率；
- `wt-no-target` 负对照若 0/30 发布而 `production` 30/30，说明检测器对
  "target flush 贡献" 有检出力——这是把 E38 弱验证器缺陷修好后的验收线。

## 5. 阶段 4（POSIX vs Windows 对照）与阶段 6（校机）的衔接

- POSIX 策略（C 组）优先在 GHA 编译/单测验证语义；正式 ext4 crash/replay 因
  GHA 无 QEMU/KVM（§8）移到校机（本机 WSL 有 QEMU 10.2.1 + blklogwrites 作为
  方案旁证）。
- Windows NTFS crash 矩阵用 E34–E38 已验证的 QEMU + blklogwrites rig；
  `e39-run.sh` 记录 status.json + SHA-256 provenance，`e39-classifier.py` 判定。
- 输出 POSIX↔Windows 差异矩阵：文件内容持久化、namespace、rename、delete、
  CURRENT/MANIFEST、DB commit acknowledgment、crash recovery 七项分别对照。
  函数名相似不表示保证相同；不把 ext4/NTFS 两个环境推广到所有文件系统。

## 6. 当前状态

- 五维度策略扩展 + 三组 arm 映射：已实现，Linux WSL 全量 ctest 5/5、
  MinGW Windows adapter/test 交叉编译通过。
- 三层 order 文件（`e39-order-{pilot,breadth,confirmation}.txt`，90/1080/1050
  行）：已由 `e39-gen-orders.py` 生成，`e39-order-selftest.py` 验证 trial 唯一、
  arm/cut 合法、pilot 覆盖全 arm×主 workload、confirmation 每 (arm,workload)
  恰 30 次重复。
- `e39-probe.cpp`：已实现（arm A–K Win32/Env，L–O 为 POSIX 另路径），切换
  `VerifyStrict()`、加 runtime build-id 身份事件；MinGW 链接 `libleveldb.a`
  成功，含 `VerifyStrict`/`WindowsEnv::RenameFile`/`SyncDirIfManifest` 生产符号。
- classifier 已加 runtime_identity/build.provenance build-id 一致性校验（B3 闭环）。
- 校机实际 trial：**未跑**；PE/ISO SHA-256 provenance 在跑前生成。
- 物理掉电：**未做**；Windows API namespace durability 文档契约：仍待微软回复。
