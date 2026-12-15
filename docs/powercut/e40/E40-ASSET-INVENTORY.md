# E40 — 阶段 0 只读证据资产盘点（不运行新实验）

**分支**：`e40-create-tx-commit-forensics`（自 E39 tip `3c64013`）
**盘点时间**：2026-12-16
**盘点范围**：校机 `WIN11-HV1`（SSH `school-guest`）`D:\yzd\leveldb-e2e-yhPf93BW\e34-imm`、
`D:\yzd`、`C:\Users\YiZhidi` 全树；本仓库 `docs/powercut/`。
**性质**：全程只读（`os.walk` + `sha256` + 读 `preimage.json`/`manifest`），未启动任何 VM、
未回放任何 journal、未改动任何证据。

---

## 0. 一句话结论

**离线事务链取证（阶段 1/2/4/5）所需证据 100% 在位且已核验；但「同 trial 的 ETW DiskIo
屏障证据」从未被保存**——全机零 `.etl` 文件、E33.1 的 ETW 分析产物（`target-page-writes.csv`、
`l3-attribution.json`）也在校机和仓库里都不存在。**结论 B 里"每个 tx 记录所在 RCRD 页被
ETW 观察到的 DiskIo 写、且写落在一次成功 flush 屏障之前"这一环，必须靠阶段 3 新采集 ETW
才能闭合；E33.1 的历史 ETW 不能拿来充当同 trial 证据。**

---

## 1. E34.2 trial 目录（90 个，逐 trial 齐全）

`D:\yzd\leveldb-e2e-yhPf93BW\e34-imm\` 下 90 个目录：`A-imm-*` 30、`B-imm-*` 30、`C-imm-*` 30。

| 类别 | 结果 |
|---|---|
| trial 目录数 | **90**（与 E34-RESULTS 声称的 90 trial 一致） |
| 关键文件缺失 | **0**（每个 trial 12 个关键文件 + 2 个 detect 记录全在） |
| 每 trial 体积 | 163.9 MB（90 × ≈14.75 GB） |
| `undecodable_pages > 0` | **0**（60 份 B/C + 30 份 A 全部解析干净） |
| `len(states) != 1` | 0 |

每 trial 文件清单（逐字相同）：

```
preimage.json          vm-prerecover.img.gz   journal.img.gz   logvol.img
manifest-trial.jsonl   manifest-recover.jsonl serial-trial.log serial-recover.log
kill-receipt.json      kill-receipt-rec.json  timing.txt        run.log
detect.txt             detect-rec.txt
```

- **`vm-prerecover.img.gz`**（约 150 MB）：LAST FLUSH 屏障后回放的崩溃镜像（pre-recovery）。
  这就是阶段 1/2/4/5 的离线分析对象——60 份 B/C 全部可用。
- **`journal.img.gz`**：blklogwrites 主机侧写日志。**只能证明"主机块设备层看到的写顺序"，
  不能证明 guest 内 NTFS 的 DiskIo 与 flush 屏障关系**（任务书明令禁止拿它冒充）。
- **`logvol.img`**：guest 写出的 manifest 证据卷；`manifest-trial.jsonl` 即从中 `strings` 提取。

## 2. preimage.json 结构（已核验，正是阶段 1 的输入）

```json
{"image": "vm-prerecover.img",
 "expected": ["e34_B_create_001.bin"],
 "parent_record": null,            // 注意：顶层字段是 null，parent 在 states[0] 里
 "log_bytes": 21467136,            // $LogFile = 20 MiB
 "states": [ {
     "filename": "e34_B_create_001.bin",
     "state": "positively identified",
     "lsn": 8396368,               // AddIndexEntryRoot 记录的 ThisLsn
     "rcrd_page": 2,               // 该记录所在 RCRD 物理页号 ← 阶段 4 与 ETW DiskIo 关联的键
     "rcrd_page_byte_offset": 8192,
     "redo": "AddIndexEntryRoot", "undo": "DeleteIndexEntryRoot",
     "transaction_id": 24,
     "parent_record": 66,          // $INDEX_ENTRY home = 父目录 FRS
     "child_record": 36,           // 新建文件 FRS
     "matches": 1 } ],
 "records_total": 183, "records_index": 24, "parsed_pages": 13, "undecodable_pages": 0}
```

**逐 trial 状态分布**：

| arm | 语义 | 状态 | 计数 | LSN / page / txid / par / child |
|---|---|---|---|---|
| A | 无 flush | `overwritten` | 30 | 全 None（记录已被环形日志覆盖） |
| B | `FlushFileBuffers(file)` | `positively identified` | 30 | 8396368 / 2 / 24 / 66 / 36 |
| C | `FlushFileBuffers(parent dir)` | `positively identified` | 30 | 8396368 / 2 / 24 / 66 / 36 |

- A 的 `overwritten` 是**天然阴性对照**：无屏障 → 日志环覆盖 → 记录不可辨识，
  证明该状态词汇确实有区分力，不是恒"identified"。
- B/C 全部落在同一 LSN/page/txid（同一 base 镜像 + 确定性 workload），
  **`records_total` 在 B 有 183/184 两种、C 恒 179**——链上其他记录数随 trial 略变，
  阶段 1 的事务链重建必须按 txid=24 过滤，不能假设固定记录数。
- **交叉核验（guest 观测 vs 日志取证）**：`manifest-trial.jsonl` 里
  `dir_record=281474976710722`（低 48 位 = 66）与 `file_record=281474976710692`
  （低 48 位 = 36）**逐 trial 等于** preimage 的 parent_record/child_record。
  即"guest API 看到的目录/文件句柄身份"与"$LogFile 里 AddIndexEntryRoot 的 home/child 引用"
  一致——这是链正确性的独立佐证（不依赖目录枚举）。

## 3. ETW / .etl 资产：全机零命中（决定性缺口）

在 `D:\yzd`、`C:\Users\YiZhidi`（Desktop/Downloads/Documents）全树、以及本仓库 `docs/powercut/`
搜 `.etl` / `target-page-writes` / `l3-attribution` / `e33-artifact*`：

- **`.etl` 文件数：0**
- **E33.1 ETW 分析产物：0**（E33.1-RESULTS.md 第 75/114 行引用的
  `target-page-writes.csv`、`l3-attribution.json` 在盘上和仓库里都不存在，只剩分析脚本
  `e33_etw_analyze.py` 与采集器 `run-e33.ps1`/`e33-profile.wprp`）

→ 分类：
- **可用于同 trial 屏障关联的既有 ETW**：**无**。
- **仅有"其他实验"的采集脚本/分析代码**：`docs/powercut/e33/run-e33.ps1`
  （logman Kernel-Disk / wpr DiskIO 采集器 + tracer 自检 `Test-TracerHasDiskIo`）——
  脚本可复用，但**绝不**把它过去产出的东西当作 E34 create trial 的同 trial 证据。

## 4. 阶段划分对资产的依赖（据本盘点定案）

| E40 阶段 | 依赖资产 | 现状 | 是否需新实验 |
|---|---|---|---|
| 1 create tx 解码（LFS 链） | `vm-prerecover.img.gz`（60 份 B/C） | ✅ 在位 | 否，离线可跑 |
| 2 pre-recovery 严格 MFT/I30 | 同上镜像 | ✅ 在位 | 否 |
| 3 同 trial ETW | `.etl`（Kernel-Disk DiskIo + flush） | ❌ 全机无 | **是，必须新采** |
| 4 tx↔flush 屏障按页关联 | 阶段 1 页号 + 阶段 3 ETW | ⚠ 半 | 依赖阶段 3 |
| 5 Windows native recovery | `vm-prerecover.img.gz` 复制件 | ✅ 在位（须复制后挂，不污染原图） | 部分 |
| 6 离线先行 / 按需补采 | 上面全部 | ✅ 60 份离线先行 | B/C 各 30 补 ETW |

## 5. 证据完整性措施

- 90 trial 小文件（preimage.json / manifest / kill-receipt）逐 trial `sha256` 已存
  校机 `D:\yzd\leveldb-e2e-yhPf93BW\e40-inventory.json`，供阶段 1 复跑时比对未被改动。
- 未删除、未移动、未解压任何 `.img.gz`；未挂载任何镜像；未触发任何 VM。
- 本盘点不宣称"记录已持久"（那是结论 B，待阶段 4/5 闭合），只宣称"离线取证输入齐备、
  同 trial ETW 缺失"。
