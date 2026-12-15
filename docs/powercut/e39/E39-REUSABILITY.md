# E39 阶段 7：可复用的跨数据库持久性测试基础设施

**目标**：判断把 `util/fs_order_workload.*` 从 LevelDB 解耦为独立可嵌入
测试组件是否值得，并给出对其他数据库复用时的审计清单。本阶段**不给其他
数据库打补丁**，只形成方法与边界。

## 1. 当前耦合点（诚实评估）

`util/fs_order_workload.{h,cc}` 目前依赖：
- `leveldb::Status`（返回值类型）；
- `leveldb::Env`（生产路径适配器 `fs_order_leveldb_env.cc`）；
- `leveldb::FileSystem`/`FileHandle` 抽象（本库自己的接口，非 LevelDB 核心 API）。

其中 workload 状态机（`StepSession` 子操作序列）与 verifier（`VerifyStrict`
+ 生成状态表）**不依赖任何具体数据库**：它们只看 `FileSystem` 抽象上的
create/append/rename/delete/list/read 和记录值。因此解耦是可行的，工作量
集中在把 `Status` 换成通用 result 类型，以及把三适配器移出 `util/`。

## 2. 解耦方案（建议，未实施）

```
fs-order-core (无数据库依赖)
  ├── Workload / StepSession / 7 场景状态机
  ├── FileSystem / FileHandle 抽象（宿主实现）
  ├── VerifyStrict + 生成状态表（声明式模型 -> C++/Python 同源）
  └── Recovery snapshot 格式（文件名 -> 完整记录序列）
  adapters/
  ├── leveldb::Env 适配器（生产路径，证明"真实 DB 的 Env 做了什么"）
  ├── POSIX 适配器（fsync/fdatasync + dir fsync）
  ├── Win32 适配器（FlushFileBuffers + write-through + target）
  └── 未来数据库适配器（由目标 DB 提供）
  classifier/
  ├── e39-classifier.py（严格：tag/probe/run.log/重复 event 一致性）
  └── e39-db-classifier.py（DB 级：DB::Open + 已确认提交）
```

复用时的纪律：
1. workload 不依赖任何具体数据库；
2. I/O adapter 由目标数据库提供；
3. adapter **不得偷偷增加额外同步**（否则测的不是生产路径）；
4. 记录目标数据库实际运行的生产调用序列（事件日志）；
5. 同一 verifier 检查不同数据库的恢复快照；
6. 允许数据库定义自己的 commit acknowledgment 与恢复不变量
   （`e39-db-classifier.py` 的 acknowledged set 概念可推广）。

## 3. 每个未来数据库的审计项（任务书表格）

| 问题 | 目标 | LevelDB 现状（E39 证据） |
|---|---|---|
| WAL/redo 数据文件同步 | 明确何时调用 | `log::Writer` 追加后 `WritableFile::Sync()`；W1 已测 |
| 文件创建 | 目录项何时同步 | MANIFEST `SyncDirIfManifest()` 刷父目录；SST create 由 file flush 发布 |
| 文件删除 | 删除的 namespace 何时持久 | `RemoveFile` 无显式 dir sync；fs-order w0/w1/w5/w6 覆盖 |
| rename/replace | 是否原子，是否需额外同步 | `MoveFileExW(WRITE_THROUGH)` + target reopen flush；策略 F/G/H 隔离各步 |
| MANIFEST/metadata 更新 | 先后顺序 | E37 L1/L2/L3：`Sync` → `SetCurrentFile` 背靠背 |
| commit acknowledgment | 返回前必须持久什么 | `WriteOptions.sync=true` 保证 WAL 落盘；E39 DB probe 校验已确认提交 |
| crash recovery | 哪些旧/新/中间状态合法 | 严格状态表（7 workload × step）定义精确允许集合 |
| reopen | 能否真正重开 | `DB::Open` 后读所有 acknowledged key |
| 数据校验 | 已确认提交全部正确 | value/hash 逐 key 校验；丢一个即 FAIL |

## 4. Linux 与 Windows 分别检查

不要先假设两边缺的是同一条 API 调用：
- Linux `fsync(2)` 文档明确：文件同步不保证父目录项，需单独 `fsync(dirfd)`；
- Windows `FlushFileBuffers` 要求 `GENERIC_WRITE`，但不提供"目录项 crash 后必然
  持久"的应用层契约（见 E38-E39 引用的 MS 文档/Q&A，契约仍未确认）。

## 5. 结论与边界

- 框架的设计（workload 状态机 + 严格 verifier + 双分类器 + provenance）是
  数据库无关的，可作为其他 DB 的测试基础设施基础；
- 真正的"可嵌入库"解耦**未实施**（本轮不为其他 DB 打补丁）；
- 跨数据库推广时必须重做本审计表，不得把 LevelDB 的 E39 PASS 当成
  其他数据库的保证；ext4/NTFS 两环境不代表所有文件系统。
