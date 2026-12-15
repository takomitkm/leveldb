# E39 阶段 1 审计：E38 结果复核与测试缺陷

**日期**：2026-12-16
**分支**：`e39-policy-matrix-db-recovery`（从 E38 tip `ab6b573063e881f661401bac97e1d149751b3cbf` 建立）
**基准**：`takomitkm/leveldb` 的 `e34-ntfs-index-crash-replay`，HEAD `ab6b573`，本地/远端 0/0 同步；E38 的 219 个证据文件已提交。
**性质**：只读审计 + 独立重新分类。本文件不修改任何 E38 历史证据。

## 1. E38 原始结论

E38 报告（`docs/powercut/E38-RESULTS.md`）声称：

- 便携 workload 库（`util/fs_order_*`）实现 MySQL PR #895 参考的七个 fs-order 场景；
  三后端（POSIX / 原生 Win32 / 生产 `leveldb::Env`）+ 步内子操作切点（`StepSession`）
  + `Verify()`；
- 校机 QEMU crash rig 在生产 Env 臂 E 上跑 36 trial（35 矩阵 + 1 pilot），
  `analyze_e38.py` 独立复算后 **36/36 PASS，0 INVALID / 0 FAIL / 0 BADG**，
  Wilson 95% 0.904–1.000；
- guest `recover_verify` 与 Python `invariant()` 被描述为"独立实现、交叉核对"。

机器复核（本次审计）：`all.json` / `all.csv` 都是 36 行全 PASS，36 个 trial 目录的
六类证据（双 manifest、双 kill receipt、run.log、probe.txt）齐全；报告数字与原始
artifact 一致。基线副本保存在 `docs/powercut/e39/e38-all-baseline.{json,csv}`
（sha256 与原件相同，`cc61bd28…` / `aea9e5d5…`）。

## 2. E38 classifier / verifier 的弱条件（已确认）

四个只读审计发现（逐条附证据与严重度，见下各节）。最关键的结构性问题：

- **GLOBAL Critical**：`Verify()` 无 `step` / `cut` 参数
  （`util/fs_order_workload.h:165`、`e38-probe.cpp:416` 不传），
  `analyze_e38.py:109,317` 的 `invariant(widx, entries)` 也不传 step/cut。
  因此"文件名/值是否属于当前 step"在结构上无法检查。
- 两份 verifier 逐字段同构（`fs_order_workload.cc` 各 Verify ↔ `analyze_e38.py`
  各分支），不是独立实现；BADG 自校验对"两份都接受的非法状态"永远失效。

## 3. 七种 workload 的正式状态表

记号 `{文件名: (完整记录序列,)}`；尾随不足 8 字节的记录按设计忽略
（`util/fs_order_leveldb_env.cc` 的 `data.size() - data.size()%8`）。
每 step 的合法状态是"该 step 各 sub 前缀执行后的状态并集"（crash 后可能停留在
任一前缀，也可能该步全部未可见）。完整可执行规格在
`docs/powercut/e39/e39_state_table.py`（`allowed_states(w, step, cut)` /
`check(w, step, cut, observed)`，`e39_state_table.py` self-test 通过：
10 个精确合法状态 + 8 个反例）。

| w | step0 合法状态（按 sub 前缀） | step1 合法状态 | 不变量（每步并集内） |
|---|---|---|---|
| 0 create_before_delete | `{0:()}` → `{0:(),1:()}` → `{1:()}` | `{1:()}` → `{1:(),2:()}` → `{2:()}` | 名字 ⊆ {step,step+1}；所有文件记录序列必须为空 |
| 1 delete_before_create | `{0:()}` → `{}` → `{1:()}` | `{1:()}` → `{}` → `{2:()}` | 同上 |
| 2 rename_before_rename | `{0:(),1:()}` → `{1:(),2:()}` | `{1:(),2:()}` → `{2:(),3:()}` | 名字为 {step,step+1} 或 {step+1,step+2}；记录为空 |
| 3 rename_before_write_to_another_file | `{0:(2,),1:(1,)}` → `{1:(1,),2:(2,)}` → `{1:(1,3),2:(2,)}` | `{1:(1,3),2:(2,)}` → `{2:(2,),3:(1,3)}` → `{2:(2,4),3:(1,3)}` | 完整记录序列必须匹配 step 推导的前缀；只看末值不够 |
| 4 rename_before_write_to_log | `{0:(1,),1:()}` → `{0:(1,),2:()}` → `{0:(1,2),2:()}` | `{0:(1,2),2:()}` → `{0:(1,2),3:()}` → `{0:(1,2,3),3:()}` | 日志序列必须是 `[1..step+2]` 前缀；other 名 ∈ {step+1,step+2} 且记录为空 |
| 5 delete_before_write_to_log | `{0:(0,)}` → `{0:(0,),1:()}` → `{0:(0,1)}` | `{0:(0,1)}` → `{0:(0,1),2:()}` → `{0:(0,1,2)}` | 日志序列必须是 `[0..step+1]` 前缀；survivor 名 = step+1 且记录为空 |
| 6 create_before_write_to_log | `{0:(1,),1:()}` → `{0:(1,)}` → `{0:(1,),2:()}` → `{0:(1,2),2:()}` | `{0:(1,2),2:()}` → `{0:(1,2),3:()}` → `{0:(1,2,3),3:()}` | 同上；三文件分支也要查内容，不能只比 id |

### 已确认的错误（C++/Python 两份 verifier 共有的反例）

- W0 step0 恢复 `{999:()}` → E38 验器 PASS（只有一个文件、无连续对需检查），逻辑不可能。
- W0 step0 恢复 `{0:(999,)}` → PASS（该文件从未写入记录）。
- W1 step0 cut4 恢复 `{999:(42,)}` → PASS。
- W2 step0 恢复 `{5:(),6:()}` 或 `{0:(77,),1:()}` → PASS（step1 形状 / 非空记录）。
- W3 `{1:(99,3),2:(2,)}` → PASS（记录历史含从未写的值）。
- W4 `{0:(1,2),2:(999,)}` → PASS（other 文件永远为空）。
- W5 step0 cut8 `{0:(999,)}` → PASS（单文件分支不检查日志值）。
- W6 step0 cut8 `{0:(7,)}` → PASS（同上）。

这些都是检测力缺陷，不是 E38 已观测快照的错误（见下节重新分类）。

## 4. E38 历史证据的独立重新分类（关键结果）

`docs/powercut/e39/e38-reclassify.py` 用上表的严格 verifier 逐条重跑 E38 的
36 个恢复快照（不读 E38 的 all.csv 判定，只读原始 manifest），结果：

**36/36 仍 PASS，0 STRICT_FAIL，0 INVALID**（`e38-reclassified.{csv,json}`）。
按允许前缀索引分布：9 个停在"本步全未可见"，19 个在第一个 sub 后，4/6/7/2
个在更晚前缀——全部精确落在允许集合内，无 `-1`（非法）项。

**结论**：
1. 36 个 E38 标签对这 36 个具体观测是**正确的**，不应删除或改写历史证据；
2. 但"36/36 PASS"不能作为"verifier 对 fs-order 不变量有检测力"的证明——
   宽松验证器给出同样标签，而它对上节反例会误判 PASS；
3. "guest / Python 独立复算"应降级为"两份同构规则的一致性检查"；
4. Wilson 区间与 exact upper bound 只在检测器对目标异常有检出力时有意义，
   E38 原报告中的统计解释需加此限定。

## 5. Runner 错误处理审计（任务书重点 D）

（`runner/provenance` 审计 agent 结论已逐条与源码核对，确认属实。）

| ID | 严重度 | 发现 | 证据 | 修复 |
|---|---|---|---|---|
| A1 | High | `e38-run.sh` 用 `set -uo pipefail`（无 `-e`），恢复阶段失败（无 PID2、watcher timeout、空 manifest、gzip 失败）都不致命，末尾 `echo DONE` 使脚本恒 exit 0 且写 DONE 标记 | `e38-run.sh:9,66-76` | 每阶段记录 rc；任一失败非零退出；DONE 仅在全链成功时写；写 `status.json` |
| A2 | Medium | replay 管道 `\| tail -2` 的 rc 被丢弃，只检查 `-s CUTIMG` | `e38-run.sh:56-57` | 检查 `PIPESTATUS[0]` + 成功 token |
| A3 | High | `e38-matrix.sh` 抓了 per-trial rc 但只 echo，lane 永远 `finished` 且 exit 0 | `e38-matrix.sh:26-29`；lane*.log | 汇总 rc，失败则非零退出 |
| A4 | High | 每 trial 无独立退出码或显式最终状态文件 | `e38-run.sh:23-34`；trial 目录 | 写 `status.json`（rc/status/stage/hashes） |
| A5 | High | DONE 文本标记被 classifier 当完成证据；A1 会让 incomplete 满足该标记（只靠 kill receipt 偶然拦截） | `analyze_e38.py:13,228,292-296` | classifier 读 `status.json` 并显式校验四阶段 |
| A6 | Medium | lane 汇总无成功/失败/无效/未执行分解 | `e38-matrix.sh:21-29` | 输出 tally |
| A7 | Medium | `--skip-done` 按目录存在跳过，INVALID/incomplete 也被当 done；无新 tag retry 文档 | `e38-matrix.sh:15,21-24` | 仅跳过 status==OK；文档化新 tag retry |
| A8 | Info(正) | split 正确：35 order 与 4 lane 文件并集一致，9/9/9/8，无重复/遗漏 | `e38-order-E.txt:9-44` | 保留；可加 union 自检 |

## 5b. Verifier / classifier 审计（任务书重点 B/C，第三个 agent）

独立 agent 对 `analyze_e38.py` 做了 monkeypatch 实测（未写文件），确认
**"证据缺失 / 损坏自动 PASS" 的风险真实存在**。HIGH 级：

| ID | finding（实测） | 证据 | 修复 |
|---|---|---|---|
| F01 | `probe.txt` 从未被读取：删掉它或篡改 arm/workload/step/cut，trial 仍 PASS | `analyze_e38.py:237-310` 无 probe.txt 读取 | 强制读 probe.txt 且与 tag 逐字段比对 |
| F02 | run.log 头部 `arm/w/step/cut/trial` 不校验；换成别的 trial 头部仍 PASS | `:290-296` | 正则解析头部并与 tag 比对 |
| F03/F04/F05 | `trial_start.step/cut/trial`、`sub_plan.cut` 不与 tag 比对 | `:245-250,258-266` | 逐一校验 |
| F06 | `sub_end` 只数数量，不查 sub 编号/顺序：重复 sub=0 也 PASS | `:265-270` | 要求 subs 恰为 `0..cut` |
| F08 | `recover_start` 只查 workload，不查 arm/dir | `:299-303` | 校验 arm==tag arm、dir==trial dir |
| F09 | `one()` 取首条：追加第二条 `recover_verify ok=false` 被静默忽略 → PASS | `:80-81,318-328` | 关键 event 用 `all_of()` 要求恰一条 |

MED：F07（sub name 不查）、F10（snapshot entries 与 entry 行数不交叉校验，证据截断误报 BADG）、
F11（`detected_mono_ns` 缺失抛 KeyError 崩溃）、F12（时间戳无上界/无 kill_done>detected/recovery 不比较）、
F13（run.log 与 receipt 不交叉）、F14（坏 JSON 行静默丢弃）、F15（w4/w5/w6 的 `else ids[0]` 死代码）、
F17（Wilson 分母混 PASS/FAIL/BADG）、F18（重复 trial `-1`/`-101` 当独立样本）、
F20（`ok=true` 但 err 非空不查）。LOW：F16（w7-w9 越界抛 IndexError）、F19（classify 命名不存在）。

**现有 `e38-selftest.py` 的覆盖缺口**：上述 F01–F14 几乎全未覆盖，包括
check_kill 的任何单测、重复事件、probe.txt、run.log 头部、sub 编号/name、
recover arm/dir、snapshot 行数、坏 JSON 行、w7/w9 越界、重复 trial、
Wilson 分母混合。它只覆盖了 7 个 invariant 的基础 PASS/FAIL + judge 完整链 PASS +
BADG + 缺 sub_end INVALID 四类。

**E39 修复方案**：新建 `e39-classifier.py`（不修改 E38 历史分类器），把
"step/cut 进入 verifier + 精确状态表 + probe.txt/run.log 头部/tag 一致性 +
重复 event 拒绝 + SHA-256 provenance/status.json 校验"一次性落实；配套
`e39-classifier-selftest.py` 覆盖 F01–F21 全部场景。

## 6. Provenance 审计（任务书重点 E）

E38-RESULTS.md 的澄清依赖截断 MD5（`7ad83968…`/`ec5b2f15…`/`be86e7d0…`），
任务书要求的 SHA-256 证据链 10 个字段中只有 git commit SHA 存在。

| ID | 严重度 | 缺失 | 修复 |
|---|---|---|---|
| B1 | High | probe source / library / PE binary / ISO / WIM 提取全部无 SHA-256；dirty 状态、编译器、参数、guest 身份均缺 | 每次构建写 `build.provenance.json`（10 字段全记录） |
| B2 | High | "运行 binary 已验证"无归档证据，无 WIM index1/2 提取 hash | 两个 WIM index 分别提取并 SHA-256，归档提取日志 |
| B3 | High | guest 无 runtime 身份事件；kill receipt 只证明 trigger 路径 | probe 每次 boot 发自身 PE SHA256/build-id 事件；classifier 校验 |
| B4 | Medium | ISO/base 只记 MD5 | 全部改 SHA-256 并归档 `.sha256` |
| B5 | Medium | 无编译器版本、编译/链接命令、库 hash、符号表 | 归档 `--version`、命令、`sha256sum libleveldb.a`、`nm -C` |
| B6 | Medium | 构建时 dirty 状态未记录 | 构建时记录 `git rev-parse HEAD` + `git status --porcelain` + diff hash |
| B7 | Info(正) | 澄清事实自洽（ISO MD5 与所有 probe.txt 一致、当前 probe md5 匹配），只是归档不足 | 补全 full hash + 提取日志 |

**E39 改进方案**：`build.provenance.json`（构建期生成，10 字段）+
`trial.status.json`（运行期生成，rc/status/hash 校验）成对；
classifier 要求 `status==OK` 且 SHA-256 匹配，替代 DONE 文本标记推断。

## 7. 阶段 1 结论与门槛：已修复并通过自测

审计发现的缺陷已在进入大规模 crash matrix **之前**全部修复，并在本机
WSL 全量验证（ctest 5/5）与多个 self-test 中通过：

| 缺陷 | 修复 | 验证 |
|---|---|---|
| GLOBAL 结构性：Verify/invariant 不看 step/cut、两份同构 | 新增 `VerifyStrict()`（`util/fs_order_workload.cc`）按生成状态表精确校验；状态表由 `e39_state_table.py` 声明式模型生成 `e39_state_table_generated.h`（C++/Python 同源，不再手写拷贝） | `StrictVerifyTest` 6 合法 + 8 反例全过；修复了生成表 `initializer_list` 悬空指针 bug |
| 检测力：七 workload 过宽 | `e39_state_table.py` 精确状态表；`e38-reclassify.py` 逐条重跑 E38 快照 | 36/36 仍 PASS、0 STRICT_FAIL；10 good + 8 bad self-test |
| A1–A7 runner | `e39-run.sh`：`set -euo pipefail` + 每阶段 rc + `status.json` 原子写 + DONE 仅全链成功 + SHA-256 + 新 tag retry（不动 E38 历史） | `bash -n` 通过 |
| B1–B6 provenance | `e39-provenance.py` 记录 10 字段全 SHA-256 + WIM index1/2 提取 + guest 身份方法/限制；`e39-provenance-selftest.py` | 10 字段/hash 正确/mismatch 拒绝全过 |
| F01–F21 classifier | `e39-classifier.py`：step/cut/trial/arm 与 tag/probe.txt/run.log 头部逐一比对、重复 event 拒绝、坏 JSON 行拒绝、Wilson 分母排除 BADG/INVALID | `e39-classifier-selftest.py`：good PASS + BADG + FAIL + 14 INVALID 场景全过 |
| matrix 可复现性 | `e39-matrix-selftest.py` 断言 order=lane 并集、trial 唯一 | 35 行/4 lane/union matches |

CI 接线：`.github/workflows/e39-selftests.yml`（Linux + Windows hosted runner
跑全部 Python self-test + E38 严格重分类断言）。C++ 严格 verifier 测试随
`fs_order_test` 在既有 `build.yml` 的 quick/win-quick/full matrix 中编译运行。

- E38 历史证据全部保留；重新分类结果（`e38-reclassified.*`）与原始报告并列，
  不覆盖 `docs/powercut/e38/results/all.{csv,json}`。
- 三个独立只读审计 agent 的结论已全部纳入第 2、5、5b、6 节（不变量 Critical、
  runner/provenance High、verifier/classifier 21 项）。

**阶段 1 门槛判定**：审计缺陷已修、self-test 全绿、CI 已接线 —— 满足进入
阶段 2（GitHub Actions 能力探测）的条件。大规模 crash matrix 仍未开始。

## 8. 阶段 2：hosted runner 能力探测结果（真实 runner artifact）

`.github/workflows/e39-capability-probe.yml` 在真实 GHA runner 上运行
（run `49634904306`，success），artifact 中的实测输出：

**Ubuntu 24.04 runner（`e39-linux-capability.txt`）**：
`qemu=MISSING`、`qemu_img=MISSING`、`blklogwrites_in_qemu_img=0`、
`kvm_dev=absent`；有 `/boot/vmlinuz-*`、`mkfs.ext4`。
→ **判定：Linux QEMU crash/replay 在 GHA 受阻**。runner 没有 QEMU/KVM；
即便 `apt install qemu-system-x86` 可行，也没有经过验证的 guest 启动 +
外部控制通道 + `blklogwrites` LAST replay 流程，按任务书"不得用较弱进程
kill 冒充"，正式 Linux ext4 crash 实验移到校机（本机 WSL 有 QEMU 10.2.1
且 `qemu-img --help` 列出 `blklogwrites`，可作为校机方案的能力旁证）。

**Windows 2025 runner（`e39-windows-capability.txt`）**：
`qemu=空`、`qemu_img=空`、`wimlib=空`（MSYS2 目录存在但无工具）。
→ **判定：Windows QEMU crash/replay 在 GHA 受阻**，正式 Windows NTFS
crash 矩阵必须用校机（沿用 E34–E38 已验证的 QEMU + blklogwrites rig）。

CI 能做的部分已完成并全绿：E39 self-tests（Linux + Windows 两平台 success）、
既有 fs_order/manager/Sync-order 单测在 quick/win-quick/full matrix 中编译运行。
一个 `CI ubuntu-24.04 gcc release` cell 因 `packages.microsoft.com 403
Forbidden`（apt 源基础设施）失败，与代码无关；macOS debug/release 在
fork 上反复被 runner 队列 cancelled/queued（同代码在 E38 tip 曾 success），
均如实记录为 runner 事件，不删记录、不拿其他平台替代。
