# E39 — 阶段 6 校机 pilot 矩阵结果（收尾）

**分支**：`e39-policy-matrix-db-recovery`（tip 见下）
**运行时间**：2026-12-16，校机 `WIN11-HV1`，4 车道 `e39-matrix.sh --skip-done`
**候选**：`e39-order-pilot-rig.txt` 的 arms A–K × 6 主 workload（w0,w2,w3,w4,w5,w6），cut0/step0 = 66 trial。
**证据根**：校机 `D:\yzd\leveldb-e2e-yhPf93BW\e39\`；分类结果副本本仓
`docs/powercut/e39/e39-pilot-classification.{csv,json}`（校机原样副本）：

| 文件 | SHA-256 |
|---|---|
| `e39-pilot-classification.csv` | `4aee90cd266c466b3f7a5948c2166efc55ed401368ab734a09ae252e33626793` |
| `e39-pilot-classification.json` | `4ae51c8de2bd1a44efd7a01bf44ad21493d78a73366d56be51f22732edf4f4cb` |

## A. 运行结果

- 目录数 **63**（66 个计划 trial 中，armed lane 实际落地 63 个目录）：
  **status OK = 63 / FAILED = 0 / 无 status.json = 0**。
  按 arm：A–J 各 6 个、K 3 个。
- 说明：pilot order 文件含 66 行，但 K 臂仅 3 个目录落地（K-w0/K-w2/K-w3），
  K-w4/w5/w6 从未启动（车道在 63 个目录后收尾）。**不把"未启动"伪装成 PASS 或
  FAIL**——它们根本不存在，分类分母只含实际存在的 63 个。若需 K 全量，须另起
  tag 补跑，不覆盖既有 trial。

## B. 严格分类（`e39-classifier.py`）

```
classified 63 trials: {'INVALID': 1, 'PASS': 62}
overall: attempted=63 comparable=62 classes={PASS:62, INVALID:1}
PASS Wilson 95% = [0.9417, 1.0]
```

- **62 PASS**：每个都有 status.json OK、probe.txt/run.log 身份一致、
  pre-baseline 与声明式状态表 `_prepare(w)` 精确相等、cut-aware `VerifyStrict`
  通过（recover_snapshot 精确落在允许前缀集合）、LAST replay、
  guest `recover_verify ok`、provenance build_id 与 runtime_identity 一致、
  kill token 与上界校验、无重复事件。
- **1 INVALID**：`E39-A-w0s0c0-1`（链路 smoke trial）——它先于 provenance wrapper 运行，
  trial 目录里**没有** `build.provenance.json`，分类器按 F-03 规则拒绝绑定二进制，
  正确判 INVALID。它是 E39-RESULTS.md §J 记录的"链路 smoke"证据，保留不删、不算入
  comparable 分母。该 trial 的 C++ VerifyStrict 与恢复本身是 PASS 的（见 §J），
  但**没有 provenance 就不能作为正式比较样本**。

## C. 统计口径

- Wilson 只对 comparable（PASS+FAIL）计算；本 pilot FAIL=0，62 个 PASS 的区间是
  [0.9417, 1.0]。**这不是"检测力"或"可靠性"结论**——每个 (arm, workload) 仅 1 个
  trial，区间宽；不同 arm/workload/cut 不合并。
- 检测力对照（F臂 wt-no-target / E臂 production / A臂 Env）需每个条件多次重复
  才有意义；pilot 规模仅验证链路与状态表一致，不支持跨臂比率比较。
- breadth（1080）/ confirmation（1050）**未启动**（用户只选 pilot）。

## D. 修复（本收尾提交）

- `e39-run.sh`：补上 F-03 的 provenance 拷贝（构建产物绑定 trial）。此改动先前
  未随 `3c64013` 提交，本次收尾一并提交——后续任何 trial 都在运行时携带
  `build.provenance.json`，不再出现 smoke trial 那种事后缺失。
- `e39-classifier.py`：replay 检查放宽到两种合法形状——完整 `cut=LAST` 行，
  或被 rig tee 截成 `replay: total=N` 的行（DONE marker 拼到同一行、丢掉尾部）；
  cut 身份已由 probe.txt + status.json 权威绑定，故截断形状不构成证据缺口。
  显式出现非 LAST cut 仍判 INVALID。

## E. 证据边界（继承 E39-RESULTS.md §H）

这是 **QEMU + blklogwrites LAST replay 的 crash/replay** 结果，不是物理掉电；
Windows API namespace durability 文档契约仍未确认（待微软）。POSIX 臂 L–O 不在本
Windows rig。DB 级 crash 后的 `DB::Open` + 已确认提交校验未在本 pilot 跑。
