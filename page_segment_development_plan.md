# 页面 + 段开发计划

## 1. 协作方式

本轮开发由三人并行完成。每个人从最新 `main` 新建自己的开发分支，完成代码、测试和文档后提交 PR 合并到主分支，**不要直接向 `main` push**。

> 开发前建议先把本仓库的 Git 作者信息改成自己的 GitHub 账户，避免 commit / PR 无法显示为实际贡献者：
>
> ```bash
> git config user.name "你的GitHub用户名"
> git config user.email "你的GitHub邮箱"
> ```

> 开始新任务时，先拉取最新 `main`，再从 `main` 创建自己的开发分支：
>
> ```bash
> git checkout main
> git pull origin main
> git checkout -b dev/你的任务名
> ```
>
> 分支名示例：
>
> ```bash
> git checkout -b dev/page-common
> git checkout -b dev/page-heap
> git checkout -b dev/page-clustered
> git checkout -b dev/segment
> ```

> 开发过程中如果 `main` 有更新，建议先提交或暂存当前改动，再把最新 `main` 合入自己的分支：
>
> ```bash
> git status
> git add 相关文件
> git commit -m "简要说明本次改动"
> git fetch origin
> git merge origin/main
> ```
>
> 如果发生冲突，解决冲突后执行：
>
> ```bash
> git add 冲突文件
> git commit
> ```

> 完成开发后，先在本地运行构建和测试，再推送分支并发起 PR：
>
> ```bash
> make
> git status
> git add 相关文件
> git commit -m "实现页面或段功能"
> git push origin dev/你的任务名
> ```
>
> PR 描述中写清楚：完成了哪些功能、改了哪些主要文件、跑过哪些测试。

分工及相关文件如下：

- 页面公共层：公共页面结构集中在 [page_common.cc](./waterfall/storage/page_common.cc) 和 [page_common.h](./waterfall/storage/page_common.h)，[page.h](./waterfall/storage/page.h) 只作为页面接口聚合头，禁止在 `heap` 和 `clustered` 头文件中重复定义公共类型。
- `clustered page`：主要改 [page_clustered.cc](./waterfall/storage/page_clustered.cc) 和 [page_clustered.h](./waterfall/storage/page_clustered.h)，并负责编写 [test_page_clustered.cc](./waterfall/storage/test_page_clustered.cc) 和 [page_clustered.tex](./docs/page_clustered.tex)。
- `heap page`：主要改 [page_heap.cc](./waterfall/storage/page_heap.cc) 和 [page_heap.h](./waterfall/storage/page_heap.h)，并负责编写 [test_page_heap.cc](./waterfall/storage/test_page_heap.cc) 和 [page_heap.tex](./docs/page_heap.tex)。
- 段开发：主要改 [segment.cc](./waterfall/storage/segment.cc) 和 [segment.h](./waterfall/storage/segment.h)，并负责编写 [test_segment.cc](./waterfall/storage/test_segment.cc) 和 [segment.tex](./docs/segment.tex)。

## 2. 范围与目标

本计划只对应 `docs/storage.tex` 中的两个 TODO 主题：

- 页面：实现 `clustered page` 和 `heap page`。
- 段：实现 `superblock` 双缓冲策略，以及添加、删除、查询页面是否在段中等管理操作。

本轮不负责：

- `overflow` 记录存储方案。
- `version` 记录方案或 MVCC 版本链。
- `btree` 查找、分裂、合并。
- `buffer manager`、换页、脏页淘汰。

交付目标是一个可继续扩展的页面层与段层版本：代码结构清晰、行为语义稳定、能编译和测试、不阻碍后续任务开发。

## 3. 当前仓库状态

仓库已经完成并行开发前的文件拆分，本轮不是从零拆文件，而是在现有拆分基础上补齐实现、测试和构建接入。

当前已有文件：

- 页面公共层：[page_common.h](./waterfall/storage/page_common.h)、[page_common.cc](./waterfall/storage/page_common.cc)。
- 页面聚合头：[page.h](./waterfall/storage/page.h)。
- `heap page`：[page_heap.h](./waterfall/storage/page_heap.h)、[page_heap.cc](./waterfall/storage/page_heap.cc)、[test_page_heap.cc](./waterfall/storage/test_page_heap.cc)、[page_heap.tex](./docs/page_heap.tex)。
- `clustered page`：[page_clustered.h](./waterfall/storage/page_clustered.h)、[page_clustered.cc](./waterfall/storage/page_clustered.cc)、[test_page_clustered.cc](./waterfall/storage/test_page_clustered.cc)、[page_clustered.tex](./docs/page_clustered.tex)。
- 段：[segment.h](./waterfall/storage/segment.h)、[segment.cc](./waterfall/storage/segment.cc)、[test_segment.cc](./waterfall/storage/test_segment.cc)、[segment.tex](./docs/segment.tex)。

当前构建状态：

- [Makefile](./waterfall/storage/Makefile) 已将 `page_common.cc`、`page_clustered.cc`、`page_heap.cc` 接入 `libstorage.a`。
- `test_page_clustered` 和 `test_page_heap` 已作为测试程序接入构建。
- `segment.cc` 和 `test_segment` 尚未接入构建，需要段开发者补齐。

当前实现状态：

- 页面公共层已有页头、slot、记录写入、tombstone、checksum 等初版实现。
- `heap page` 已有初始化、插入、按 slot 取记录、按 slot tombstone 删除的初版实现。
- `clustered page` 已有初始化、按 key 插入、查找、删除、更新的初版实现。
- 段模块只有 `segment_bitmap` 的部分接口和序列化初版；生命周期、contains、计数、反序列化、`superblock` 双缓冲仍需完成。
- [test_segment.cc](./waterfall/storage/test_segment.cc) 目前只是最小可运行骨架，不是有效段测试。

## 4. 页面要求

通用页面基础应完成：

- 核对并稳定 `page_slots` 的 append / insert / get 行为。
- 核对页头中 `free_space`、`num_records`、`free_size` 的一致性维护。
- 核对页内记录放置规则和 slot 区域增长规则。
- 核对 checksum 计算和更新时机。
- 页面内记录能够与现有 `record_payload` / `physical_record` 对接。

`heap page` 应体现非聚集页面语义：

- 记录按插入顺序组织。
- `slots[]` 按插入顺序排列。
- 支持插入记录、按 slot 访问记录、删除标记或记录失效标记。
- 页面空间不足时返回合理错误。

`clustered page` 应体现聚集页面语义：

- `slots[]` 按 key 顺序排列。
- 插入时保持 key 有序。
- 支持从记录中取 key、按 key 比较、按 key 查找。
- 只实现页面内部有序组织，不实现 btree 分裂、合并、父子节点传播。

页面开发重点不是重新拆文件，而是验证并补齐当前初版实现的边界行为、错误返回和测试覆盖。

## 5. 段要求

段管理应完成：

- 为 `segment_bitmap` 补齐构造、析构和拷贝/移动策略，避免 bitmap 生命周期错误。
- 添加页面到段。
- 从段删除页面。
- 查询页面是否属于段。
- 获取段内页面数量或导出集合。
- 序列化 / 反序列化。
- 将 `segment.cc` 接入 `libstorage.a`，将 `test_segment` 接入构建。

`superblock` 双缓冲应完成：

- 两个 `superblock` 实例。
- 可区分主/备的版本信息。
- 段元数据内容载荷。
- 写入备用页后切换有效页的规则。
- 读取时选择有效版本的规则。

这里不要求完整恢复协议，但结构和切换规则必须清楚，便于后续恢复或事务相关任务继续扩展。

## 6. 边界与预留

- 页面接口可以为未来 `overflow` / `version` 保留扩展点，但不能实现或声称完成这些功能。
- `clustered page` 可以保留未来与 btree 叶子页融合的可能性，但本轮不实现 btree 行为。
- 页面对象应围绕“单页内存视图”设计，不把文件 I/O、缓存替换策略硬编码到页面层。
- `superblock` 和页面头字段不要与将来的 LSN / 版本语义冲突，可以预留必要元数据字段。

## 7. 推荐实现顺序

1. 核对构建接入：确认页面文件和页面测试已正常构建，补齐 `segment.cc` 和 `test_segment` 的构建目标。
2. 稳定页面公共层：检查 `page_slots`、页头一致性、页内布局、checksum、错误返回。
3. 稳定 `heap page`：补齐插入顺序、slot 访问、空间不足、删除/失效语义和测试。
4. 稳定 `clustered page`：补齐 key 有序 slot、重复 key、按 key 查找/删除/更新、空间不足和测试。
5. 完成段管理：补齐 `segment_bitmap` 的生命周期、add/remove/contains、计数或导出、序列化/反序列化。
6. 实现 `superblock` 双缓冲：建立主/备版本、写入备用页、切换和读取选择规则。
7. 测试收口：补齐页面、段、`superblock` 单元测试，并确保相关代码进入主构建。

## 8. 测试要求

页面测试至少覆盖：

- 页面头初始化。
- slot 插入与布局正确。
- `heap page` 插入顺序正确。
- `clustered page` key 有序插入正确。
- 页面空间不足时返回合理错误。
- 删除标记或基础失效逻辑可验证。

段测试至少覆盖：

- add/remove/contains。
- serialize/deserialize 往返一致。
- 空段与非空段场景。

`superblock` 测试至少覆盖：

- 主备页版本选择。
- 备页更新后切换为有效版本。
- 损坏页或旧版本页不应被优先选中。

## 9. 验收标准

1. 已同时实现 `heap page` 和 `clustered page`。
2. 已同时实现段管理操作和 `superblock` 双缓冲。
3. 相关代码已接入 `storage` 主构建。
4. 新功能具备单元测试。
5. 实现边界没有越过其他组 TODO。
6. 代码质量达到后续其他组可继续迭代的水平。

## 10. 集成测试小轮开发计划

在两种页面和段功能完成后，下一小轮只补充轻量 storage 集成测试，用于验证三块已交付能力能在同一模块内协作。该轮不实现文件 I/O、恢复协议、页面分配器或 buffer manager。

建议新增 [test_storage_integration.cc](./waterfall/storage/test_storage_integration.cc)，并接入 [waterfall/storage/Makefile](./waterfall/storage/Makefile)。测试重点：

1. `segment_bitmap + clustered_page`：初始化 clustered page，插入记录，将对应 `page_id_t` 加入段，验证段成员关系与 clustered page 的查找结果同时正确。
2. `segment_bitmap + heap_page`：初始化 heap page，插入并删除记录，将对应 `page_id_t` 加入/移出段，验证段成员关系不影响 heap page 的 slot/tombstone 行为。
3. `segment_bitmap serialize + superblock payload`：把段成员集合序列化后写入 `superblock.update()`，再从 `superblock.payload()` 反序列化，验证页面集合一致；多次 update 后应读取最新版本。

验收方式：

- `test_storage_integration` 接入 `PROGRAMS`，链接 `-lstorage -lutils -lroaring -lcrc32c`。
- 在 `/home/apprentice/codes/db/build` 执行 `make -f ../Makefile` 通过。
- storage 相关测试通过；若根 `make test` 受环境限制失败，应记录失败点，并单独运行 storage 测试说明结果。
- 集成测试说明写入 `docs/develop_record.tex` 引入的对应开发记录文档，不写入 `docs/storage.tex` 任务书。
