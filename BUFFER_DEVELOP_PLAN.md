# Buffer 管理层开发计划

## Summary

本轮目标对应 `docs/storage.tex:148` 的“实现 buffer 管理层”。在现有 `page`、`segment` 基础上新增 storage 内的 buffer manager，负责以 `<fd, page_id>` 定位页面，维护 idle/lru/dirty/fix 状态，支持页面 pin/unpin、dirty 标记、LRU 淘汰、flush/checkpoint，并预留后续异步 I/O 对接点。

LRU 必须采用标准平均 `O(1)` 算法：双向链表维护访问顺序，哈希表维护 `<fd,page_id> -> frame/list iterator` 查询。

## Key Changes

- 新增 `waterfall/storage/buffer.h`、`waterfall/storage/buffer.cc`，并在 `waterfall/storage/Makefile` 中接入 `libstorage.a`、`test_buffer` 和集成测试目标。
- 新增核心类型：
  - `buffer_page_id { int fd; page_id_t page_id; }`，作为 hash key。
  - `buffer_frame`，保存页面内存、页面标识、dirty/fixed 状态、pin count、latch、队列状态。
  - `buffer_manager`，管理固定数量的 `kPageSize` 页面帧。
  - `buffer_page_guard`，RAII pin 句柄，析构时自动 unpin。
- LRU 实现：
  - 使用 `std::list<buffer_frame*> lru_list_` 维护 MRU 到 LRU 顺序。
  - 使用 `std::unordered_map<buffer_page_id, frame_table_entry>` 支持平均 `O(1)` 命中查询。
  - `frame_table_entry` 保存 `buffer_frame*` 和该 frame 在 `lru_list_` 中的 iterator。
  - 页面命中或 unpin 后进入可淘汰状态时，通过 `splice` 移到 LRU 队头。
  - 淘汰从 `lru_list_` 队尾取 victim，平均 `O(1)`。
- `buffer_manager` 提供最小公共接口：
  - `buffer_manager(size_t capacity)`：初始化固定帧数量。
  - `error_info fix_page(int fd, page_id_t page_id, buffer_page_guard &guard)`：获取文件页；命中则 pin 并更新 LRU，未命中则从 idle 或 lru victim 分配。
  - `error_info new_memory_page(buffer_page_guard &guard)`：创建不绑定 `<fd,page_id>` 的 fixed 内存页，用于后续内存 btree。
  - `error_info mark_dirty(buffer_frame &frame)`：标记页面脏。
  - `error_info unfix_page(buffer_frame &frame)`：释放 pin；pin count 降到 0 后进入 lru 或 fix 管理状态。
  - `error_info flush_page(int fd, page_id_t page_id)`、`error_info checkpoint(size_t max_pages = 0)`：回写 dirty 页面；`max_pages == 0` 表示尽量刷完。
- 队列语义：
  - `idle` 保存未绑定空闲帧。
  - `lru` 保存可淘汰且 `pin_count == 0` 的文件页。
  - `dirty` 保存 dirty 文件页；clean 后移出 dirty。
  - `fix` 保存不可 swap 的内存页或固定页。
- I/O 策略：
  - 本轮使用 `pread/pwrite` 完成可验证的同步页读写封装，禁止 mmap 打开文件。
  - 页面缓存内存封装在 `buffer_manager` 内，测试不依赖具体分配方式。
  - 预留后续替换为 `io_uring_service` 的内部接口，不把异步调度暴露给当前 storage 页面 API。

## Test Plan

- 新增 `waterfall/storage/test_buffer.cc`，覆盖：
  - 初始化后 idle 帧数量等于 capacity。
  - 同一 `<fd,page_id>` 重复 `fix_page` 命中同一 frame，并正确维护 pin count。
  - unfix 后页面进入 lru，重新访问通过 hash 命中并移动到 lru 队头。
  - LRU victim 从队尾淘汰，访问顺序符合双链表语义。
  - dirty 页面淘汰前写回文件，重新读入能恢复内容。
  - clean victim 淘汰不触发写回但会替换 hash 绑定。
  - 所有帧都 pinned/fixed 时，新页面请求返回 `ENOSPC`。
  - `new_memory_page` 不绑定 fd/page_id，不进入 hash 和 lru，不被淘汰。
  - `checkpoint()` 刷新 dirty 队列，`checkpoint(max_pages)` 只刷新指定数量。
- 新增 buffer + segment + page 集成测试：
  - `segment_bitmap` 提供 `page_id`。
  - `buffer_manager.fix_page(fd, page_id)` 返回页面内存。
  - 在该内存上构造 `heap_page` 或 `clustered_page` 并写入记录。
  - 调用 `mark_dirty()` 和 `checkpoint()` 后重新 `fix_page()`。
  - 验证页面内容可读回。
  - 该测试只验证三层协作边界，不让 segment 依赖 buffer。
- 构建验证：
  - 在 `/home/apprentice/codes/db/build` 执行 `make -f ../Makefile`。
  - 运行 storage 相关测试，至少包括 `test_buffer`、页面/段测试、`test_storage_integration` 和新增集成测试。
- 文档验证：
  - 新增 `docs/buffer.tex` 记录接口、LRU 双链表+哈希表实现、队列语义、测试覆盖和本轮边界。
  - 如 `docs/develop_record.tex` 未引用该文件，则补充引用；不修改 `docs/storage.tex`。

## Assumptions

- 本文件只记录 buffer 开发计划，不代表已经执行实现。
- LRU 的复杂度目标是页面命中、移动到队头、选择 victim、删除 victim 均为平均 `O(1)`。
- 本轮选择“同步 I/O 核心 + 异步 I/O 预留”的实现路线，后续再接入 `io_uring_service`。
- latch 使用标准库 `std::shared_mutex`；如后续事务层 latch 稳定，再替换为项目统一封装。
- 页面大小固定复用 `wf::storage::kPageSize`，文件偏移为 `page_id * kPageSize`。
