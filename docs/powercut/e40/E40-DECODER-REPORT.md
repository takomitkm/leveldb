# E40 — 阶段 1–2 与阶段 3 能力探测报告

**分支**：`e40-create-tx-commit-forensics`
**状态**：阶段 0/1/2/7（解码与分类器）完成；阶段 3/4（同 trial ETW 屏障）**被宿主权限阻塞**；阶段 6 离线批量运行中。

---

## 1. 阶段 1 — create 事务链解码（`e40-txdecode.py`）

E33 的 `walk_chains()` 从 RCRD 页 `data_offset` 线性步进，会漏掉页首陈旧区之后的 live 记录；本解码器改为**全页 8 字节对齐穷举 + 链场自洽打分**（ThisLsn 在一圈日志跨度内、data_len/type 合法、PreviousLsn/UndoNextLsn/next-LSN 指向存在的记录或越界末端），保留 LFS 头的 `PreviousLsn`/`UndoNextLsn`/`transaction_id`。

对 `B-imm-001` 的实测结果（2026-12-16，校机）：

- 解码 243 条 client 记录；`PreviousLsn` 链 **216 同事务 / 0 跨事务 / 0 悬空**（线性 walk 时为 154/1/7）。
- `AddIndexEntryRoot` LSN **8396368**：redo=`AddIndexEntryRoot`，undo=`DeleteIndexEntryRoot`，
  parent_record=**66**，child_record=**36**，文件名 `e34_B_create_001.bin`，PrevLsn=UndoNextLsn=**8396357**。
- **事务边界按结构而非硬编码模板**：本 NTFS 构建的 LFS `transaction_id` 是常量 **24**（跨全日志），
  不能单独界定一次 create。用 `PreviousLsn==0` 起链 + 观测到的控制记录（本样本为 `ForgetTransaction`）
  收尾切段；create 段（8 条，全在 RCRD **page 2**）：
  ```
  8396316 SetBitsInNonresidentBitMap (prev=0)
  8396328 Noop/DeallocateFRS          (frs 36)
  8396340 OpenNonresidentAttribute
  8396357 Noop
  8396368 AddIndexEntryRoot  name=e34_B_create_001.bin  frs=66
  8396395 AddIndexEntryRoot  name=E34_B_~1.BIN (DOS 短名) frs=66
  8396420 InitializeFileRecordSegment frs=36
  8396486 ForgetTransaction (undo_next=0)  ← 事务收尾
  ```
  随后两个相关子段（属性/父目录元数据，frs 36/66）各以 ForgetTransaction 收尾：
  `8396497..8396584`、`8396595..8396662`。三个段的全部记录都在 **page 2**
  （`create_family_pages=[2]`）——这是阶段 4 与 ETW 关联的页键。
- **交叉核验**：日志里 index entry 的 parent=66 / child=36 与 guest manifest 的
  `dir_record=281474976710722`（低 48 位 66）、`file_record=281474976710692`（低 48 位 36）
  逐 trial 一致；不依赖目录枚举。

`A-imm-002`（无 flush 对照）：无 AddIndexEntryRoot → 正确判为无事务链证据。

## 2. 阶段 2 — pre-recovery 严格 MFT/I30（`e40-mftcheck.py`）

直接按 run map 读父目录 FRS 66 与子 FRS 36，手工解析 `$INDEX_ROOT` 与每个 `$INDEX_ALLOCATION` INDX 块，**不挂载、不枚举目录**。

`B-imm-001` / `C-imm-003` 的 pre-recovery 镜像（崩溃后、recovery 前）：

- parent FRS 66：`in_use=1`、`file_name='large'`、`i30_nonresident=false`、
  `$INDEX_ROOT` 条目数 **0**、INDX 块 **0**、`names=[]`。
- child FRS 36：`in_use=0`（未分配）、`file_name=None`。
- `i30_entry_present=false`。

即：崩溃瞬间新建文件的**目录项与文件记录都不在 home**，只存在于 $LogFile 的 create 事务里；
而 E34 的 `manifest-recover.jsonl` 在 recovery 后报告
`recover_entry name=e34_B_create_001.bin`、`recover_result ok=true`。
这正是结论 A（"create 可恢复"）与结论 B（"完整 create 事务提交链被成功屏障覆盖"）之间的缺口。

## 3. 阶段 3 — 同 trial ETW 屏障：被宿主权限阻塞

任务书要求：不得用 E33.1 的历史 ETW（阶段 0 已证实全机无 `.etl`、无 E33.1 分析产物），
必须在 E34 create 的**同一 trial** 上采集宿主侧 `Kernel-Disk` ETW，
以证明 create 事务各 RCRD 页的 DiskIo 写落在一次成功 flush 屏障之前、且在 API 返回之前。

**能力探测（只读，校机 `WIN11-HV1`，SSH `school-guest` 非提权）**：

| 采集器 | 命令 | 结果 |
|---|---|---|
| logman | `logman create trace e40probe -p Microsoft-Windows-Kernel-Disk ... -ets` | `create_rc=-2147024891` = **0x80070005 Access is denied** |
| wpr | `wpr -start DiskIO -filemode` | `wpr_start_rc=-2147024891` = **0x80070005 Access is denied**（Profile DiskIO.Verbose.File, Error code 0x80070005） |

两者都需要管理员权限；当前 SSH 会话为非提权 Medium IL。
证据：`e40/capability-etw.txt`、`e40/etw-cap-dump.err`（capability probe 输出）。

**结论**：在获得提权前，无法采集同 trial 的 DiskIo/FlushInit ETW。
按证据边界，本 E40 分支**不得**给出 STRICT_PASS（结论 B）：所有链完整 + 恢复成功的 trial
只能判 `BARRIER_UNPROVEN`。这不是工具缺陷，而是权限硬约束，需由用户决定是否走上提权路径
（一次性计划任务 /IT 交互式 token）或把结论 B 明确标为"未闭合"。

## 4. 阶段 7 — 严格分类器（`e40-classifier.py`）

标签：`STRICT_PASS` / `TRANSACTION_INCOMPLETE` / `BARRIER_UNPROVEN` / `RECOVERY_FAIL` / `INVALID`，
**不改 E34 的 R0..R4**。R4 = "日志有记录 + 恢复正确" 弱于 E40 STRICT_PASS（后者还要求
完整链 + 每页屏障覆盖），因此 E34-R4 trial 在 E40 下正确落 `BARRIER_UNPROVEN`。
`--selftest` **17/17**（1 正例 + 16 反例，覆盖任务书 13 反例：缺输入/身份不符/无 add/无 init/
无控制记录/悬空 prev/跨事务 prev/无 ETW/写无屏障/屏障晚于返回/恢复缺失/恢复失败等）。

## 5. 阶段 6 — 离线批量（进行中）

`e40-batch-all.py` 对 90 份 `vm-prerecover.img.gz` 逐份生成 `<trial>.tx.json` 与 `<trial>.mft.json`
存于校机 `e40/results/`，每份 ~30s（主要开销为 4GiB 解压），预计 ~40min；
完成后 `e40-classify-all.py` 出逐 arm 分类统计。B/C 预期全部 `BARRIER_UNPROVEN`、
A 预期 `INVALID`（无 add）；若出现其他标签即为异常，需查证。
