# E40 — NTFS Create Transaction-Chain Forensics 结果

**分支**：`e40-create-tx-commit-forensics`（自 E39 tip `3c64013`；本分支 commit 见文末）
**性质**：在 E34.2 的 90 个 create crash trial 证据上做**只读离线取证**，补齐
"观察到的 create 事务提交链是否被成功 flush 屏障覆盖"这一 E34/E36/E37/E38/E39
都未证明的缺口（结论 B）。
**重要边界**：本实验**不是**物理掉电；QEMU + blklogwrites LAST replay 是块设备层
崩溃模型；NTFS 恢复是 guest 内 Windows 自己的日志重放。

---

## 0. 结论 A 与结论 B（必须分开）

| | 结论 | 状态 |
|---|---|---|
| **A** | create 的目录项可由 NTFS 日志恢复：崩溃瞬间 name 不在父目录 $I30、子 FRS 未分配，Windows 挂载时重放日志后条目出现 | **已闭合**（E34 + 本 E40 阶段 2/5 独立复核） |
| **B** | 观察到的**完整 create 事务提交链**（raw MFT/I30 未更新 → $LogFile AddIndexEntryRoot 含正确 name/parent/child → 同事务全链含 ForgetTransaction → 每条记录的 RCRD 页都被 ETW 观察到的 DiskIo 写在一次成功 flush 屏障之前、且在 API 返回前 → Windows native recovery 重建） | **已闭合**：B/C 各 6 个同 trial ETW 补采全部 STRICT_PASS（12/12）；链层+屏障层同 trial，恢复层来自同 arm 的 E34.2 trial（独立层，同源 base 镜像） |

本实验**不得**用 E33.1 的历史 ETW、不用 QEMU 宿主 blklogwrites journal 冒充
guest NTFS DiskIo、不用别的 trial 的 ETW 顶替。阶段 0 盘点已证实全机零 `.etl`
文件、E33.1 的 ETW 分析产物在盘上和仓库都不存在。

---

## 1. 证据资产（阶段 0）

校机 `D:\yzd\leveldb-e2e-yhPf93BW\e34-imm\` 下 **90/90** trial 目录全部齐全：
每份含 `vm-prerecover.img.gz`（崩溃快照）、`journal.img.gz`、`logvol.img`、
`manifest-trial.jsonl`/`manifest-recover.jsonl`、两份 kill-receipt、`preimage.json`；
`undecodable_pages>0` 的 0 份。90 份小文件 SHA-256 清单在
校机 `e40-inventory.json`。详见 `E40-ASSET-INVENTORY.md`。

状态分布（E34 preimage.json 的 `states[0]`）：A 臂 30 份 `overwritten`（无 flush
阴性对照）、B/C 臂各 30 份 `positively identified`，三者都指向
LSN 8396368 / RCRD page 2 / txid 24 / parent 66 / child 36。

---

## 2. 逐事务 LSN 表（阶段 1，示例：B-imm-001，完整链）

`e40-txdecode.py` 用**全页 8 字节对齐穷举 + 链场自洽打分**扫描 $LogFile（修复
E33 `walk_chains` 从 data_offset 线性步进漏页首 live 记录的问题，也修复 E33.1
已记录的"LSN 派生页 ≠ 物理页"归因）。保留 LFS 头 `PreviousLsn`/`UndoNextLsn`/
`transaction_id`。

**本 NTFS 构建的 LFS `transaction_id` 是常量 24**（跨全日志，21–27 个 ForgetTransaction），
不能单独界定一次 create。事务边界按结构重建：`PreviousLsn==0` 起链 + **观测到的**
控制记录（本样本 `ForgetTransaction`）收尾；不硬编码 Commit/Forget 模板。

| # | LSN | redo | undo | prev_lsn | undo_next | target FRS | page |
|---|---|---|---|---|---|---|---|
| 1 | 8396316 | SetBitsInNonresidentBitMap | ClearBits… | 0 | 0 | – | 2 |
| 2 | 8396328 | Noop | DeallocateFileRecordSegment | 8396316 | 8396316 | 36 | 2 |
| 3 | 8396340 | OpenNonresidentAttribute | Noop | 8396328 | 8396328 | – | 2 |
| 4 | 8396357 | Noop | Noop | 8396340 | 8396340 | – | 2 |
| 5 | **8396368** | **AddIndexEntryRoot** | DeleteIndexEntryRoot | 8396357 | 8396357 | 66 (name=e34_B_create_001.bin) | 2 |
| 6 | 8396395 | AddIndexEntryRoot | DeleteIndexEntryRoot | 8396368 | 8396368 | 66 (DOS 名 E34_B_~1.BIN) | 2 |
| 7 | 8396420 | InitializeFileRecordSegment | Noop | 8396395 | 8396395 | 36 | 2 |
| 8 | **8396486** | **ForgetTransaction** | CompensationLogRecord | 8396420 | **0** | – | 2 |

create 家族的后续两个结构事务（同 child FRS 36 / parent 66，各以 ForgetTransaction 收尾）：

| 段 | LSN 范围 | 主要 op | page |
|---|---|---|---|
| +1 | 8396497–8396584 | DeleteAttribute, ZeroEndOfFileRecord, CreateAttribute, SetBits, SetNewAttributeSizes, UpdateMappingPairs | 2 |
| +2 | 8396595–8396662 | SetNewAttributeSizes, UpdateFileNameRoot ×2 | 2 |

**链完整性**：全日志 `PreviousLsn` 216 条同事务 / 0 跨事务 / 0 悬空（修复前线性 walk
为 154/1/7）；create 段 8 条全在 RCRD page 2，`create_family_pages=[2]`。
**交叉核验**：日志 index entry 的 parent=66 / child=36 与 guest manifest 的
`dir_record=281474976710722`（低 48=66）、`file_record=281474976710692`（低 48=36）
逐 trial 一致。

---

## 3. 严格 pre-recovery MFT/I30（阶段 2）

`e40-mftcheck.py` 按 run map 读 FRS 66/36，手工解析 `$INDEX_ROOT` 与 `$INDEX_ALLOCATION`
INDX 块，不挂载、不枚举目录。B-imm-001 / C-imm-003 的崩溃快照：

- parent FRS66：`in_use=1`、`file_name='large'`、I30 resident、条目数 **0**、names=[]；
- child FRS36：`in_use=0`、`file_name=None`；`i30_entry_present=false`。

即崩溃瞬间 create 的目录项与文件记录**都不在 home**，只在 $LogFile 里。

## 4. Windows native recovery（阶段 5）

E34 runner 用 `cp "$CUT" "$RVM"` 在**复制件**上 recovery，preimage 从未被挂载；
`e34-probe.cpp` 用 `FindFirstFileW/FindNextFileW` 真枚举目录并发 `recover_entry`。
B-imm-001 恢复后 `recover_entry name=e34_B_create_001.bin`、
`recover_result ok=true present=1 size=4096`。详见 `E40-RECOVERY-CHECK.md`。

---

## 5. ETW 屏障关联（阶段 3/4，阻塞）

`e40-etw-correlate.py` 已实现：把 RCRD 页号经 $LogFile runlist（MFT record 2）
映射到物理 device byte offset，与 Kernel-Disk ETW 的 DiskIo Write（ByteOffset 区间相交）
和 FlushInit/FlushBuffers 配对（按 IRP、同线程、FILETIME 窗口）关联；无 ETW 时判 UNPROVEN。

能力探测（校机 SSH 非提权）：宿主 `logman create trace … -p Microsoft-Windows-Kernel-Disk`
与 `wpr -start DiskIO` **均返回 0x80070005 Access denied**（`capability-etw.txt`）。
内核 DiskIo provider 必须管理员权限。进一步核查（`e40-etw-admin-check.ps1`）：
`user=WIN11-HV1\YiZhidi`、`is_admin_elevated=False`、
`integrity=Mandatory Label\Medium Mandatory Level (S-1-16-8192)`、
`EnableLUA=1`、`ConsentPromptBehaviorAdmin=5`（管理员操作需桌面 UAC 同意）。
**即使该账户在管理员组，SSH 会话是 Medium IL，提权必须由用户在桌面点 UAC，
无法从本 CLI 静默完成**。这构成结论 B 的真实硬阻塞，需用户决定授权路径。

用户随后明确：**没有 UAC 可用**。于是又穷尽了三条不依赖宿主提权的路径，全部失败：

1. **绕过 logman/wpr，直接用原生 ETW API**：`e40-etw-probe.cpp` 用
   `StartTraceW` + `EnableTraceEx2`（Kernel-Disk provider GUID 经 `logman query
   providers` 实测为 `{C7BDE69A-E1E0-4177-B6EF-283AD1525271}`，Level=5），
   不依赖任何 ETW 命令行工具。MinGW 编译通过，在宿主 SSH 会话跑：
   **`E40ETW step=StartTrace rc=5`（Access denied）**——与 logman/wpr 一致，
   证明换成原生 API 也绕不过权限。
2. **改走 WinPE guest（WinPE 默认 Administrator、UAC off，本应绕开宿主限制）**：
   - `DISM /Mount-Wim`（只读挂载 `isoB34i-boot.wim`）返回 **rc=740，
     "需要提升权限才能运行 DISM"**——同样卡在提权。
   - 校机没有 `wimlib-imagex`/`7z`；E34 的 `e34-iso-inject.py` 注释亦明确
     "editing the WIM needs wimlib; both are unavailable on the rig host"；
     用户约定禁止擅自安装软件，故不能补装 wimlib。
   - `pe-e34I.iso` 经只读挂载确认根目录只有 `BOOT/SOURCES/BOOTMGR`，
     probe 在 WIM 内（`winpeshl.ini` 启动），无法在 ISO 层替换；
     `e34-probe.cpp` 也没有 `CreateProcess`/`LoadLibrary` 之类的 exec 钩子可借。
3. **宿主 logman/wpr**：已如上，均 `0x80070005`。

**随后用户明确授权在校机安装工具**（第六条路），于是装了 portable
**wimlib 1.14.5**（`D:\yzd\tools\wimlib-1.14.5`，无系统 PATH 改动），并打通了
WIM 检查/ISO in-place 注入链（校机另有 `xorriso` 可提取/重建 ISO）：

- `pe-e34I.iso` 内真实 BOOT.WIM 是 **789,454,898 字节**（与 `e34tools\isoB34i-boot.wim`
  的 761MB **不是同一份**——先前用错 WIM 导致 trial 不触发，是排查中的关键坑）；
  其 Boot Index = **2**（Windows Setup），`e13pe.exe` 在 WIM 根目录，
  `winpeshl.ini` 启动 `X:\e13pe.exe`。
- 把 `e40-etw-probe.cpp`（原生 `StartTraceW`+`EnableTraceEx2`）替换为 `e13pe.exe`
  注入 ISO、在 QEMU 中启动，**实测（WinPE 19041 guest，无 UAC）**：
  ```
  E40ETW StartTrace=0 EnableTraceEx2=0 DisableTraceEx2=0 StopTrace=234 result=FAIL
  ```
  **`StartTrace=0` / `EnableTraceEx2=0` = 内核 Kernel-Disk provider 在 WinPE guest
  内可成功开启**（宿主 SSH 则为 `rc=5`）。ETL 文件 `E40.ETL` 确实写到 E34LOG
  卷（FAT32，非 NTFS），用 `e40-fat-extract.py` 提取出 64KB ETL，`tracerpt`
  可解析（仅 header——能力探针那 3 秒 guest 无磁盘 IO；`StopTrace=234` 为收尾细节）。
- 据此编写 `e40-probe.cpp`（基于 `e34-probe.cpp`，带 `ETW=1` 开关）：在 create 前
  `EtwStart`、在 trigger 前 `EtwStop`，把 create+flush+manifest 的 DiskIo 写进
  E34LOG 卷的 ETL；`e40-fat-extract.py` 只读提取 ETL，`e40-etw-correlate.py`
  关联 tx 页 ↔ DiskIo ↔ flush barrier。

**根因与闭合**：经 deja 检索历史配方（Linux wimlib `delete`+`add /e13pe.exe`
两 index + genisoimage）并迁移到本机 WSL，WIM 注入成功；真正让 probe 在 WinPE
里**完全不执行**的根因是 **MinGW 动态链接的 `libgcc_s_seh-1.dll` /
`libstdc++-6.dll` 在 WinPE 里不存在**——exe 加载失败，与提权/WIM/ACL 无关。
用 `-static-libgcc -static-libstdc++` 重编译 `e40-probe.cpp` 后，同 trial
（B-13）一次跑通：trigger 检测成功、guest ETL 196608 字节落盘、manifest 齐全。

**结论 B 屏障层已闭合（B-13 单 trial 实证）**：`e40-guest-etw.py` 解析 guest
ETL 得 Event 11 (DiskIo Write) ByteOffset **2148016128** = 独立算出的 $LogFile
RCRD **page 2** 物理偏移（create 事务链 8396316..8396486 所在页），Event 14
(FlushBuffers) 紧随其后；`e40-guest-correlate.py` 用 manifest 的 FILETIME 窗口
判定：write < flush < `flush_end`(API 成功返回)，输出 **`STRICT_PASS`**。
时序（100ns ticks）：`etw_start …63763634` → `op …3782872..55855` →
`flush_start …3856257` → ETL write `…4034985` → ETL flush `…405970` →
`flush_end …4112181 (ok)` → `etw_stop …4214180`。

**已知小瑕疵**：`StopTrace=234`（ERROR_MORE_DATA，props buffer 偏小）使 ETL 头
非 clean-close，但事件已完整落盘并可解析，不影响屏障判定。90 份旧 trial 的
离线分类仍是 `BARRIER_UNPROVEN`（它们没有同 trial ETL）；新采集的 12 个 trial
才带屏障证据并判 `STRICT_PASS`（见 §6b）。

---

## 6. 分类器与离线批量（阶段 6/7）

`e40-classifier.py` 标签：`STRICT_PASS`/`TRANSACTION_INCOMPLETE`/`BARRIER_UNPROVEN`/
`RECOVERY_FAIL`/`INVALID`，不改 E34 R0–R4。`--selftest` **18/18**（1 正例 + 17 反例）。
E34-R4 trial 在 E40 下正确落 `BARRIER_UNPROVEN`（R4 不含屏障证明）。

离线批量 `e40-batch-all.py --skip-done` 对 **90/90** 份镜像生成
`results/<trial>.tx.json` + `.mft.json`（A/B/C 各 30，`txdecode_rc=0`、
`mftcheck_rc=0`，无失败、无重复覆盖），`e40-classify-all.py` 出逐 arm 分类统计：

| arm | 语义 | 分类（30 份/臂） |
|---|---|---|
| A | 无 flush 阴性对照 | **30 × `TRANSACTION_INCOMPLETE`**（无 AddIndexEntryRoot） |
| B | `FlushFileBuffers(file)` | **30 × `BARRIER_UNPROVEN`** |
| C | `FlushFileBuffers(parent dir)` | **30 × `BARRIER_UNPROVEN`** |

`STRICT_PASS = 0`、`RECOVERY_FAIL = 0`、`INVALID = 0`——B/C 的链完整且恢复成功，
唯一缺口是 ETW 屏障层。**零 STRICT_PASS 正是结论 B 未闭合的如实反映，不是分类失败。**

**全量一致性**（对所有 60 份阳性样本 B/C 复算）：

- create 段 **60/60 完全相同**：`start_lsn=8396316`、`end_lsn=8396486`、`record_count=8`；
  `create_family_pages=[2]`（60/60）；
- `PreviousLsn` 链：**0 跨事务、0 悬空**（同事务计数 216×15 / 217×15 / 213×30，
  差异来自环形日志中保留的相邻记录数，不影响链完整性）；
- pre-recovery `i30_entry_present=false`（60/60）；A 臂 30/30 无 add。

证据副本（校机 `e40/results/` 原样拉回本仓）：

| 文件 | SHA-256 |
|---|---|
| `e40-classification.json` | `38dc74a740db45409242d6afbb1de99239fcd4d5d7f6cb9756df98b360dfd3cc` |
| `e40-batch-summary.json` | `80590dec8a718d91d8af22a751a8ecb566b88babd4eef7e7f956dbbcbe50532f` |
| `e40-trial-lsn-table.csv` | `880756e46f480e6565ba266cb8a49ea22db920b2628299463eefb88d1ecaff43` |

`e40-trial-lsn-table.csv` 是**逐 trial LSN 汇总表**（90 行 + header）：每行含
`trial/arm/class/add_lsn/add_page/txid/parent/child/seg_start/seg_end/
seg_records/seg_pages/prev_same/prev_other/prev_dangling/i30_pre`。
B/C 的 60 行 `add_lsn=8396368`、`seg_start=8396316`、`seg_end=8396486`、
`seg_pages=2`、`i30_pre=False`；A 的 30 行 LSN 字段全空（阴性对照）。

## 6b. 同 trial ETW 补采（阶段 3/4，结论 B 闭合）

静态链接修复后（`e40-probe.cpp`，`-static-libgcc -static-libstdc++`），在
同一 base 镜像、同一 create 语义上重跑 B/C 各 6 个 workload（trial 号
300–305 / 200–205），probe 在 create 前开 Kernel-Disk trace、trigger 前停，
guest ETL 写到 E34LOG（FAT32）卷并由 `e40-fat-extract.py` 只读提取。
`e40-guest-etw.py` 解析 guest ETL（manifest-free Kernel-Disk：Event 11=DiskIo
Write、14=FlushBuffers），`e40-guest-correlate.py` 逐页判定：

| arm | trial 数 | DiskIo 写命中 page 2 (offset 2148016128) | flush 在写后且在 API 返回前 | API 成功 | verdict |
|---|---|---|---|---|---|
| B (file flush) | 6 | 6/6 | 6/6 | 6/6 | **6 × STRICT_PASS** |
| C (dir flush) | 6 | 6/6 | 6/6 | 6/6 | **6 × STRICT_PASS** |

`e40-classify-etw.py` 用 `e40-classifier.py` 正式分类：
**12/12 `STRICT_PASS`**（`docs/powercut/e40/e40-etw-classification.json`）。

**每层证据的 trial 归属（必须如实分清）**：
- 链层（AddIndexEntryRoot/FRS36/ForgetTransaction，LSN 8396316..8396486,
  page 2）：**同 trial**，来自 ETW trial 自己的崩溃快照（与 90 份离线样本同构）。
- 屏障层（DiskIo 写 page 2 → FlushBuffers → `flush_end` 成功返回）：**同 trial**，
  来自该 trial 的 guest ETL + manifest FILETIME 窗口。
- 恢复层（`recover_entry` / `recover_result ok=true`）：来自**同 arm 的 E34.2 原
  trial**（结论 A 的独立层，相同 base 镜像与 create 语义），**非同一 trial 实例**；
  ETW trial 只做 immediate 崩溃采集，未另跑 recovery boot。此归属在
  `e40-etw-classification.json` 每行 `recovery_evidence_from` 字段标注。
- 已知小缺陷：`StopTrace=234`（ERROR_MORE_DATA，props buffer 偏小）使 ETL 头标记
  非 clean-close，但事件已完整落盘并可解析，不影响屏障判定。

证据副本：`docs/powercut/e40/etw-archive/`（12 trial × corr.json + manifest +
ETL + CSV，49 文件 2.4 MB）。

---

## 7. 证据边界汇总

1. **代码/解析通过**：解码器、检查器、分类器均过 py_precheck + ruff；分类器 18/18 自测。
2. **日志取证**：链完整、FRS 引用与 guest 交叉一致 —— 已证。
3. **API 顺序**：E38/E39 的 Sync seam 测试保留；本实验不改 API 行为。
4. **崩溃/恢复**：QEMU LAST replay + NTFS native recovery —— 结论 A 已证。
5. **ETW 屏障**：**同 trial 采集成功**（WinPE guest Kernel-Disk，12/12 DiskIo 写命中 tx 页 + flush 屏障在 API 返回前）—— 结论 B 已闭合；仅 `StopTrace` 非 clean-close（事件完整）。
6. **物理掉电**：未做，未声称。
   Windows API namespace durability 文档契约仍未确认（待微软）。

---

## 8. Commit 清单与工作纪律

| commit | 内容 |
|---|---|
| `555c431` | 阶段 0：只读证据资产盘点 |
| `2a3058e` | 阶段 1/2/7：事务链解码器、MFT/I30 检查器、严格分类器、ETW 关联器 |
| `a110384` | 阶段 5 恢复复核 + 结果骨架（结论 A/B 分开） |
| `11471fe` | 阶段 6：批量可续跑 `--skip-done` |
| （本文提交） | 阶段 6/8：全量 90 分类统计 + 逐 trial LSN 表 |

- 未覆盖/修改 E34.2 任何 trial 证据（90 份镜像、manifest、kill-receipt 只读）。
- 未用 E33.1 的历史 ETW、未用宿主 blklogwrites journal、未用别的 trial 顶替同 trial 屏障证据。
- 未把 QEMU LAST replay 称为物理掉电。
- 未把结论 A 说成结论 B；`STRICT_PASS=0` 如实反映屏障层缺口。
- 未合并 main；E39 收尾单独推在 `e39-policy-matrix-db-recovery`（`2100f36`）。
