# Buffer 管理层开发计划

## Summary

本轮目标对应 `docs/storage.tex` 的 buffer 管理层任务书。实现以
`<fd, page_id>` 定位的固定容量 buffer manager，维护 idle/LRU/dirty/fix 状态，
支持 pin/unpin、dirty 标记、LRU 淘汰、flush/checkpoint，并以
`io_uring_service` 异步文件 I/O 作为主路径。

文件不得使用 `mmap` 打开；buffer frame 的页面内存使用匿名 `mmap` 分配，并尝试
`mlock` 固定。`mlock` 受系统 memlock 限制影响，失败时不阻断匿名映射页面使用。
同步接口仅保留为旧测试和非 scheduler 场景的兼容辅助。

## Key Changes

- 核心类型：
  - `buffer_page_id { int fd; page_id_t page_id; }`，作为 hash key。
  - `buffer_frame`，保存页面内存、页面标识、dirty、`io_pending`、pin count、latch 和队列状态。
  - `buffer_page_guard`，RAII pin 句柄，析构时自动 unpin。
  - `buffer_manager`，管理固定数量的 `kPageSize` 页面帧，并保存可选 `wf::io::io_uring_service*`。
- 异步主接口：
  - `buffer_fix_page_op`、`buffer_flush_page_op`、`buffer_checkpoint_op` 继承 `wf::io::async_task`。
  - `async_fix_page(op)`、`async_flush_page(op)`、`async_checkpoint(op)` 完成后通过 op 读取 `result_`、guard 或刷页数量。
- 异步文件 I/O：
  - 内部 `page_read_task`、`page_write_task` 继承 `wf::io::uring_task`。
  - `prepare()` 使用 `io_uring_prep_read` / `io_uring_prep_write`，偏移为 `page_id * kPageSize`。
  - 短读继续补零；短写继续提交剩余部分；错误通过 op 的 `result_` 返回。
  - dirty victim 淘汰先异步写回，写回期间为目标页插入 `io_pending` 占位，再绑定并异步读入目标页。
- LRU 实现：
  - `std::list<buffer_frame*> lru_list_` 维护 MRU 到 LRU 顺序。
  - `std::unordered_map<buffer_page_id, frame_table_entry>` 支持平均 `O(1)` 命中查询。
  - 页面命中或 unpin 后进入可淘汰状态时移动到 LRU 队头；victim 从队尾选择。
- pending I/O 状态：
  - 正在异步读写的 frame 设置 `io_pending`，不进入 LRU，不作为 victim。
  - 同一 `<fd,page_id>` 正在加载时返回 `EBUSY`，当前版本不实现等待队列。
  - dirty victim 写回期间，旧页和目标页都会在页表中指向同一个 `io_pending` frame；写回失败删除目标占位并恢复旧页 LRU 状态。
  - 异步 `flush_page` 和 `checkpoint` 只写回 `pin_count == 0` 的 dirty frame；live pinned dirty frame 返回 `EBUSY`。
  - I/O 完成回调持有 buffer mutex 后更新页表、LRU、dirty、pin count。
- 内存分配：
  - `buffer_frame` 使用 `mmap(MAP_PRIVATE | MAP_ANONYMOUS)` 分配 `kPageSize`。
  - 分配后尽力调用 `mlock`；失败不设置 manager 初始化错误，避免常见 `RLIMIT_MEMLOCK` 配额让多 frame buffer 不可用。
  - 析构对已锁定页面使用 `munlock`，并对所有成功映射页面使用 `munmap`。
- 同步兼容接口：
  - `fix_page()`、`flush_page()`、`checkpoint()` 保留，用于旧测试或非 scheduler 场景。
  - 不把同步接口作为任务书主路径；不得在 scheduler 工作线程内同步等待包装异步 I/O。

## Test Plan

- `test_buffer` 覆盖：
  - 初始化后 idle 帧数量等于 capacity。
  - 同一 `<fd,page_id>` 重复 fix 命中同一 frame，并维护 pin count。
  - unfix 后页面进入 LRU，重新访问通过 hash 命中。
  - LRU victim 从队尾淘汰，dirty victim 写回，clean victim 不写回。
  - 所有帧 pinned/fixed 时返回 `ENOSPC`。
  - `new_memory_page` 不绑定 fd/page_id，不进入 hash 和 LRU，不被淘汰。
  - 同步兼容 `checkpoint()` 和 `checkpoint(max_pages)`。
  - 异步 `fix_page` 命中、未命中、短读补零。
  - 同一页面加载中重复异步 fix 返回 `EBUSY`。
  - dirty victim 异步写回期间重复请求目标页返回 `EBUSY`，写回后再淘汰。
  - 异步 `flush_page` 和 `checkpoint(max_pages)`。
  - 异步 flush/checkpoint 遇到 pinned dirty frame 返回 `EBUSY`，避免写回期间页面仍被 guard 修改。
- 异步测试启动 `service_registry + thread_pool + scheduler + reactor + io_uring_service`。
  当前环境若禁止 `io_uring_queue_init`，异步用例会跳过，避免触发服务初始化断言。
- 集成测试继续验证 buffer 返回的页面内存可承载 `heap_page` 记录并持久化。
- 构建验证：
  - 在 `/home/apprentice/codes/db/build` 执行 `make -f ../Makefile all`。
  - 运行 `ASAN_OPTIONS=detect_leaks=0 ./waterfall/storage/test_buffer`。

## Assumptions

- v1 使用回调 `async_task` 形态，直接复用现有 `io_uring_service`，暂不新增协程 awaiter。
- 不使用 `mmap` 打开文件；只对 buffer 页面内存使用匿名 `mmap`。
- `mlock` 是固定物理内存的优化，失败不影响匿名映射页面读写正确性。
- 析构不隐式等待异步 flush；调用方必须显式完成 `async_checkpoint()` 后销毁 manager。
