# E39 — E38 严谨复核、跨平台持久性策略矩阵与数据库级恢复验证

**分支**：`e39-policy-matrix-db-recovery`（从 E38 tip `ab6b573063e881f661401bac97e1d149751b3cbf` 建立）
**基准仓库**：`takomitkm/leveldb`，E38 分支 `e34-ntfs-index-crash-replay`
**最终 commit / branch HEAD**：见本文末尾 commit 清单（`git rev-parse HEAD`）
**前置**：E37（生产形状 crash/replay）、E38（七 fs-order workload + 生产 Env 臂 E 36/36）
**性质**：审计 + 修复 + 能力探测 + 策略矩阵定义 + DB 级探针；**正式校机 crash 矩阵与物理掉电未执行**（见证据边界）。

---

## A. 代码改动清单

| commit | 内容 |
|---|---|
| `7cb63af` | 阶段 1：审计 E38（3 只读 agent）+ 全部测试缺陷修复 + E39-AUDIT.md + CI |
| `3778bfc` | 阶段 2：hosted-runner QEMU 能力探测 workflow |
| `6cec2b4` | 阶段 2/3：能力判定记录 + 五维策略矩阵 + 三组 arm + 三层 order + 严格 probe |
| `0ccf932` | 阶段 5：DB 级 crash probe + classifier + self-test |
| `0bf565c` | CI：DB self-test working-directory 修复 |
| `6a96b5d` | 阶段 7：可复用设计文档 + 校机 baseline prep 脚本 |

核心设计：`util/fs_order_workload.*` 的 `Workload`/`StepSession` 状态机与平台无关；
三适配器（POSIX / 原生 Win32 / 生产 `leveldb::Env`）；`VerifyStrict()` 由声明式状态表
（`docs/powercut/e39/e39_state_table.py` → 生成的 C++ 头）驱动，C++/Python 同源。
五维同步策略（文件内容 / 父目录 / rename / rename 后 target flush / volume-root）
取代宽泛的 `production` 标签。

## B. E38 复核（阶段 1）

**保留的结论**：E38 的 36 个 trial 对每个具体恢复快照的 PASS 标签**正确**——
用 E39 严格状态表逐条重跑（`docs/powercut/e39/e38-reclassified.{csv,json}`），
36/36 仍 PASS、0 STRICT_FAIL、0 INVALID，全部精确落在允许前缀集合内。
E38 历史证据（219 文件、`all.csv`/`all.json`）**未被修改**；基线副本
`e38-all-baseline.*` 以相同 sha256 归档。

**修正的 verifier 条件**：E38 的 `Verify()`/`invariant()` 不接收 step/cut、只查形状
（文件数、连续名、末值），且两份实现同构——会接受 `{999:()}`、`{0:(999,)}`、
step1 形状出现在 step0 等大量逻辑上不可能的状态。已以 `VerifyStrict()` +
精确状态表取代（E39 侧），8 个具体反例固化为回归测试。

**检测力降级表述**：E38 的 "36/36 PASS / Wilson 0.904–1.000 / 独立复算" 应理解为
"弱形状检查下 36 个快照标签正确"，不构成检测器对目标异常有检出力或统计可靠性
保证；"guest/Python 独立"降级为"两份同构规则的一致性检查"（BADG 对共同盲点无效）。

**三个只读审计 agent 的完整发现**：见 `docs/powercut/e39/E39-AUDIT.md` §2/5/5b/6。

## C. GitHub Actions（逐 workflow 结果）

- **E39 self-tests**（`.github/workflows/e39-selftests.yml`，两平台）：
  - `E39 self-tests (ubuntu-24.04)`：**success**（7 个 Python self-test + DB-core 真实编译运行）；
  - `E39 self-tests (windows-2025)`：**success**（Python self-test；DB-core 步骤 POSIX-only skip）；
  - 覆盖：state table 10+8、classifier 17 场景、DB classifier 5 场景、provenance 10 字段、
    matrix/order 完整性、E38 严格重分类断言。
- **capability probe**（`e39-capability-probe.yml`）：success。Ubuntu runner：
  `qemu=MISSING`、`/dev/kvm=absent`；Windows runner：`qemu/wimlib` 缺失。artifact：
  `e39-linux-capability.txt`、`e39-windows-capability.txt`。
- **既有 CI**（`build.yml`）：quick / win-quick（含新策略的 Windows fs_order 测试真跑）、
  full matrix 各 cell、fuzz / arm64 / no-exceptions / optional-deps 在代码 tip 上 success
  或仅 runner 事件失败：`CI ubuntu-24.04 gcc release` 因 `packages.microsoft.com 403
  Forbidden`（apt 源基础设施）失败，`CI macos-26 clang debug` 因 runner 队列 cancelled
  ——均如实记录为 runner 事件，不删记录、不拿其他平台替代；同代码在 E38 tip 曾全绿。
- 每个 workflow 失败时上传完整日志；self-tests artifact 含全部输出。

## D. Linux POSIX（阶段 4）

- 文件同步策略：no-sync / `fsync(file)` / `fsync(file)+fsync(dir)` /
  `fdatasync(file)+fsync(dir)`（HAVE_FDATASYNC 支持时；macOS 无 fdatasync 时降级 fsync）。
- 目录同步：显式 `open(dir, O_RDONLY)` + `fsync(fd)`，不用文件 fd 冒充。
- `PosixWritableFile::Sync()` = `SyncDirIfManifest()`（仅 MANIFEST）→ `FlushBuffer()` → `SyncFd`；
  POSIX `RenameFile()` 是普通 `std::rename`，不刷父目录（E38 审计已确认）。
- **实际 crash/replay 结果**：未在 GHA 执行（无 QEMU/KVM，能力探测坐实）；
  也未在本次校机执行（见 F）。本机 WSL QEMU 10.2.1 支持 blklogwrites 作为方案旁证。
- 文件系统版本：GHA Ubuntu 24.04（kernel 7.0.0-azure）；ext4 可用（`mkfs.ext4`）。
- 数据库 reopen：DB-core smoke（真实 libleveldb）在 Ubuntu runner 上 12/12 sync 写入
  跨 close+reopen+compact 可读——这是进程内正确性门，**不是 crash 结果**。

## E. Windows NTFS（阶段 3/5）

- 每个同步策略的调用序列与维度表：`docs/powercut/e39/E39-MATRIX.md` §1。
- workload 0–6 × step/cut 的精确允许状态：`E39-AUDIT.md` §3 + 生成的 C++ 表。
- 三组 arm：A/B/C（生产 Env）、D–K（原生 Win32 控制）、L–O（POSIX，另路径）。
- **实际 Windows NTFS crash 结果**：本次未跑（见 F）。E37/E38 的历史结果在其报告中。
- DB-level：`e39-db-probe.cpp` 链接真实 `libleveldb.a`（`DB::Open` / `DBImpl::WriteLevel0Table`
  生产符号已验证），驱动 sync=true WriteBatch + CompactRange + 重开逐 key 校验；
  `e39-db-classifier.py` 要求"DB::Open 成功 + 所有已确认提交值正确"，DB 能开但丢一个
  提交判 FAIL。本机 MinGW 交叉编译链接成功；真实 crash 未跑。

## F. 统计（分层，不混合）

- 无新的正式 crash 矩阵 trial，故无新的 Wilson 区间可报。
- E38 历史重分类（严格状态表）：36/36 PASS，作为"观测标签复核"而非可靠性统计。
- 三层 order 定义：pilot 90 / breadth 1080 / confirmation 1050（trial 唯一、arm/cut 合法、
  confirmation 每 (arm,workload) 恰 30 次重复，已由 `e39-order-selftest.py` 验证）。
- **禁止**把不同 policy/workload/cut 合成一个成功率；Wilson 仅对同条件重复计算。

## G. POSIX 与 Windows 的差异（定义层，非实测结论）

| 维度 | POSIX ext4 | Windows NTFS |
|---|---|---|
| 文件内容持久化 | `fsync(fd)` / `fdatasync(fd)` | `FlushFileBuffers(file)` |
| namespace | 需单独 `fsync(dirfd)`（man 7 fsync 明示） | 父目录 `GENERIC_WRITE`+backup semantics + flush；API 不保证 crash 后必然持久 |
| rename | `std::rename`，无 write-through 概念 | `MoveFileExW(WRITE_THROUGH)` ± target reopen/flush（F/G/H 隔离） |
| delete | `unlink` | `DeleteFileW` |
| CURRENT/MANIFEST | E37/E38 的 L1/L2/L3 生产路径 | 同左（Windows 侧） |
| DB commit ack | `WriteOptions.sync=true`（WAL fsync） | 同左（Win32 Sync 实现） |
| crash recovery | ext4 journal（本次未跑） | NTFS 自身日志重放（本次未跑） |

函数名相似不表示保证相同；ext4/NTFS 两环境不代表所有文件系统。

## H. 证据边界（必须分开）

1. **代码编译通过**：WSL 全量 ctest 5/5；MinGW Windows adapter/probe/DB-probe 链接通过；GHA 编译通过。
2. **单元测试通过**：E39 self-tests 两平台 success；fs_order/CurrentPublishTest 等随 build.yml 绿。
3. **API 调用顺序验证**：E38 的 Sync 子步 seam 测试（保留）+ E39 五维策略单测。
4. **QEMU crash/replay**：E37/E38 历史结果（136+36 有效 trial）；**E39 本次未跑**。
5. **数据库恢复验证**：DB-core smoke（进程内）通过；**crash 后 DB::Open + 已确认提交校验未跑**。
6. **真实硬件物理掉电**：**未完成，未声称**。
Windows API namespace durability 文档契约仍未确认（待微软回复），不得写成已有正式保证。

## I. 独立 Auditor 报告

独立只读审计（不信任实现方总结，重新取证）对 `ab6b573..8be02d5` 给出
11 项发现：**Critical 1 / High 5 / Medium 3 / Low 2**，并明确"E39 不得宣布完成"。
全部 Critical/High 已修复并重新测试（见下表）；Medium/Low 处理状态逐项注明。

| ID | 严重度 | 发现（摘要） | 修复 | 复测 |
|---|---|---|---|---|
| F-01 | Critical | classifier `TAG_RE`/ARMS 只认 E38 致 E/Z/Y/R/D/O；A–O 矩阵 80% tag 判 INVALID；selftest 恰用 E 掩盖 | 扩为全部 15 arm（+R/Y/Z legacy）；selftest 逐 arm 断言 | selftest 18 arm 全过 |
| F-02 | High | `VerifyStrict` 只按 step 取并集、不看 cut——错误 cut 的状态会被接受 | 签名加 `cut`；生成表改为 per-(w,step,cut) 精确 switch；probe 传 cut | 新增 `RejectsStatesFromLaterCuts`（含"早操作效果可丢失、晚操作效果不可提前"语义的正确断言）；ctest 5/5 |
| F-03 | High | build-id/provenance 闭环无效：provenance 不产 build_id、classifier `if prov` 静默跳过 | provenance 按输入 hash（probe_src‖lib‖compiler‖args）生成同一 `build_id`；build wrapper 落 `.provenance.json`；classifier 非 legacy 强制要求 provenance 且 build_id 匹配 | selftest：缺失/mismatch → INVALID |
| F-04 | High | L–O POSIX 臂无 probe | 新增 `e39-posix-probe.cpp`（L–O + VerifyStrict + build-id 事件），Linux 真实链接成功 | 本机 g++ 链接通过（Linux guest rig 仍待实施，见 F-08/Medium） |
| F-05 | High | DB classifier 只信 guest `ok` + 长度，不校验 value 内容 | probe 发 `fnv64(raw value)`；classifier 用 `ValueFor(i)` 规则独立重算并比对 | selftest：corrupted value（ok=true/长度对）→ FAIL |
| F-06 | High | `pre_snapshot` 内容从不与 durable baseline 比对 | classifier 要求 pre entries 与 `st._prepare(widx)` 精确相等 | selftest：wrong baseline → INVALID |
| F-07 | Medium | kill-token 上界宽松（24h）、recovery receipt 不比较 | 已知残留；真实 E39 trial 落地时收紧到秒级窗口并补 selftest | 待首个真实 trial |
| F-08 | Medium | 无真实 E39 crash trial（仅单测级证据） | **如实保留边界**：本文与 E39-AUDIT 均标注"未跑"；不把 selftest 说成 crash-consistency | 阶段 6 校机 pilot（规模待定） |
| F-09 | Medium | DB-core smoke 在 Windows skip | 已在报告标注 POSIX-only gate；Windows NTFS 路径依赖 cross-compile 链接 | 保持记录 |
| F-10 | Medium | 无真实 build.provenance.json/PE/ISO 工件 | 构建时生成链已就绪（wrapper + provenance.py）；首个校机 prep/构建时归档 | 阶段 6 |
| F-11 | Low | 若干表述过强 | E39-RESULTS/AUDIT/MATRIX/REUSABILITY 措辞已收紧为"implemented and unit-tested; crash validation pending" | 文本复核 |
| F-12 | Low | order 全部 STEP=0，step1 未被矩阵使用 | 保留 step1 于状态表/单测；matrix scope 已在 E39-MATRIX.md 注明 | 如扩展再启用 |

**修复后复核**：WSL 全量 ctest 5/5；7 个 Python self-test 全 PASS；
E38 历史重分类仍 36/36 PASS。Auditor 的"sounds good"清单（E38 证据未覆盖、
LAST replay 真实、Wilson 分母正确、capability 结论与 artifact 一致）保持有效。

## J. 阶段 6（校机正式 crash 矩阵）状态

校机 `WIN11-HV1` 在线（SSH `school-guest`），E38 的 36 个 trial 证据仍在。
E39 构建完成并部署：`pe-e39.iso`（md5 `630fed09…`，probe md5 `0a576c11…`
两 WIM index 一致，binary sha256 `980423bd…`，build_id `499ff5b9…`）；
`e39-base.img` sha256 `f0977518…`（prep 7/7 workload ok）。

**已跑的 trial**：
- `E39-A-w0s0c0-1`（arm A 生产 Env / w0 / cut0）：**PASS**——status OK、build_id
  与 provenance 一致、pre baseline 正确、cut-aware VerifyStrict 通过、LAST replay、
  recovery verify ok。（该 trial 首次运行时 provenance 尚未上传，故其
  `build.provenance.json` 为事后补入；正式 pilot 的 trial 在运行时自动携带，
  见下。该 trial 保留为"链路 smoke"证据。）
- **Pilot 矩阵**（`e39-order-pilot-rig.txt`，arms A–K × 6 主 workload = 66 trial，
  4 车道，cut0）**运行中**；lane 汇总输出 ok/fail/skip（audit A3/A6）。
  POSIX 臂 L–O 不在本 Windows rig（走 e39-posix-probe.cpp 的 Linux guest 路径，
  本轮未搭 Linux guest，如实记录）。

时间估算（4 车道，单 trial ~3.5 min）：pilot 66 ≈ 1 h；breadth 1080 ≈ 16h；
confirmation 1050 ≈ 15h。用户选定 **A（pilot）**；breadth/confirmation 未启动。

## 最终工作纪律声明

- Actions 能做的已在 Actions 做；QEMU crash 两平台已确认受阻才转校机。
- E38 历史证据未覆盖、未篡改；重分类结果并列保存。
- 每个 trial 唯一、不覆盖；incomplete 用新 tag retry（e39-run.sh 强制）。
- 未把 QEMU crash/replay 称为物理掉电；未把 LevelDB 验证推广到其他数据库。
- 未合并 main；未为 PASS 修改实验定义。
