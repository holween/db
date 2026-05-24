# 页面 + 段任务说明

## 0. 开发流程

本轮开发由三人同步进行，各自在对应的dev分支开发，完成开发，测试，文档工作以后提PR合并到主分支，禁止直接向主分支push：
- 页面公共层：公共页面结构集中在[page_common.cc](./waterfall/storage/page_common.cc)和[page_common.h](./waterfall/storage/page_common.h)，[page.h](./waterfall/storage/page.h)只作为页面接口聚合头，禁止在`heap`和`clustered`头文件中重复定义公共类型
- clustered页面开发：主要改动文件在[page_clustered.cc](./waterfall/storage/page_clustered.cc)和[page_clustered.h](./waterfall/storage/page_clustered.h),并负责编写测试[test_page_clustered.cc](./waterfall/storage/test_page_clustered.cc)以及文档[page_clustered.tex](./docs/page_clustered.tex)
- heap页面开发：主要改动文件在[page_heap.cc](./waterfall/storage/page_heap.cc)和[page_heap.h](./waterfall/storage/page_heap.h),并负责编写测试[test_page_heap.cc](./waterfall/storage/test_page_heap.cc)以及文档[page_heap.tex](./docs/page_heap.tex)
- 段开发：主要改动文件在[segment.cc](./waterfall/storage/segment.cc)和[segment.h](./waterfall/storage/segment.h),并负责编写测试[test_segment.cc](./waterfall/storage/test_segment.cc)以及文档[segment.tex](./docs/segment.tex)

## 1. 任务定位

本说明严格对应 `docs/storage.tex` 中的两个主题 TODO：

1. 页面，位于`docs/storage.tex` 63-98行
- 实现 `clustered` 页面
- 实现 `heap` 页面

2. 段，位于`docs/storage.tex` 100-119行
- 实现 `superblock` 双缓冲策略
- 实现段的管理操作，例如添加、删除、查询页面是否在段中等

**不负责**以下其余 TODO：

- 记录主题中的 `overflow` 记录方案
- 记录主题中的 `version` 记录方案
- `btree` 索引
- `buffer` 管理层

因此，本轮开发目标必须严格限制在“页面 + 段”范围内，不额外扩展到其他任务。实现也不能过于草率，至少要满足：

- 代码结构清晰
- 行为语义稳定
- 能通过编译和测试
- 不阻碍其余任务开发

即交付的不是完整存储引擎，而是**页面层与段层的可继续扩展版本**。

# 2. 严格任务目标

## 2.1 页面任务目标

页面主题的正式目标是同时完成以下两部分：

- `clustered page`
- `heap page`

这意味着不能只做 `heap page` 而把 `clustered page` 留空，也不能只补一些通用页面工具而不落实到两类页面语义。

页面任务完成后，应至少具备：

1. 页面头和页内空间管理逻辑可工作。
2. `slots[]` 能正确组织页面中的记录定位信息。
3. `heap page` 体现“按插入顺序组织记录”的行为。
4. `clustered page` 体现“按 key 顺序组织 slot”的行为。
5. 页面内记录能够与现有 `record_payload` / `physical_record` 对接。

## 2.2 段任务目标

段主题的正式目标是同时完成以下两部分：

- `superblock` 双缓冲策略
- 段管理操作

这意味着不能只完成 `segment_bitmap` 的基础增删查，而完全不实现 `superblock`；也不能只写一个 superblock 结构，而不提供段成员管理能力。

段任务完成后，应至少具备：

1. 段能够表示一组页面成员关系。
2. 支持添加页面、删除页面、查询页面是否属于某段。
3. 段元数据能够写入 `superblock`。
4. `superblock` 至少有主/备两个版本，并具备明确切换规则。
5. 能在读取时判断哪个 `superblock` 版本有效。

## 3. 交付边界

为了避免侵入其他组任务，需要明确以下边界。

### 3.1 可以做的内容

- 补全页面基础设施
- 实现 `heap page`
- 实现 `clustered page`
- 完成段的成员管理
- 完成 `superblock` 双缓冲
- 增加页面与段的测试
- 为实现需要，适度扩展 `storage` 模块内部接口

### 3.2 不应该扩展的内容

- 不设计 `overflow` 跨页记录方案
- 不实现 `version` 链或 MVCC 可见性
- 不实现 btree 查找、分裂、合并
- 不实现 buffer manager、换页、脏页淘汰
- 不抢占其他主题的抽象设计权

### 3.3 可接受的预留

为了让后续功能接着开发，可以做以下“预留但不实现”：

- 在页面接口中保留以后支持 overflow / version 的扩展点
- 在 `clustered page` 中保留未来与 btree 叶子页融合的可能性
- 在 `superblock` 中保留未来扩展更多段元数据字段的空间

这类预留是允许的，但不能把“预留”冒充成“已实现”。

## 4. 开发原则

本轮实现遵循以下原则：

1. 严格只做页面和段，不越界承担其他组任务。
2. 实现必须能被后续组安全复用，而不是一次性演示代码。
3. 页面和段接口要尽量稳定，避免后续大面积返工。
4. 在当前项目现状下，优先保证“最小正确实现”，而不是一次性追求完整数据库语义。

这里的“最小正确实现”意思是：

- 行为定义明确
- 边界条件可测
- 结构能扩展
- 不依赖尚未实现的事务、btree、buffer

## 5. 页面任务的实现要求

## 5.1 通用页面基础

在实现 `heap page` 和 `clustered page` 之前，需要先补全通用页面设施。这部分属于页面 TODO 的必要组成，不属于额外扩展。

应完成：

- `page_slots` 的基础能力
- 页头中 `free_space`、`num_records`、`free_size` 的一致性维护
- 页内记录放置规则
- slot 区域增长规则
- 页面校验和计算的可复用逻辑

## 5.2 `heap page` 的最低要求

`heap page` 必须体现文档中的堆页面语义：

- 记录按插入顺序组织
- `slots[]` 按插入顺序排列
- 页面访问依赖 `record_id` 或 slot 定位

建议至少实现：

- 插入记录
- 按 slot 访问记录
- 删除标记或记录失效标记
- 基础空间不足判断

## 5.3 `clustered page` 的最低要求

`clustered page` 必须体现文档中的聚集页面语义：

- `slots[]` 按 key 顺序排列
- 页内查找依赖 key
- 插入时保持 key 有序

建议至少实现：

- 从记录中取出 key
- 按 key 比较已有记录
- 按 key 顺序插入 slot
- 支持基础查找

注意：

- 这里的 `clustered page` 只需要做到“页面内部的有序记录组织”
- 不要求扩展到真正的 btree 页面分裂、父子节点传播等逻辑


## 6. 段任务的实现要求

## 6.1 段管理操作最低要求

段管理操作必须体现文档原意，即“管理多个页面是否属于一个段”。

建议至少实现：

- 添加页面到段
- 从段删除页面
- 查询页面是否属于段
- 获取段内页面数量或导出集合
- 序列化 / 反序列化

当前代码中 `segment_bitmap` 已经有 Roaring Bitmap 基础，因此本轮应把它补成完整可用模块。

## 6.2 `superblock` 双缓冲最低要求

`superblock` 双缓冲必须体现“两个版本并存、可切换”的设计，而不是单页元数据占位。

至少应有：

- 两个 superblock 实例
- 可区分主/备的版本信息
- 段元数据内容载荷
- 写入备用页再切换有效页的规则
- 读取时选择有效版本的规则

这里不要求完整恢复协议，但要求：

- 结构清楚
- 切换规则清楚
- 后续恢复组可以在其基础上扩展

## 7. 推荐实现流程

虽然任务范围必须严格覆盖 TODO，但实现顺序仍然可以工程化安排。推荐按下面顺序推进。

### 阶段 1：接入构建

目标：

- 把 `page_common.cc`、`page_clustered.cc`、`page_heap.cc`、`segment.cc` 纳入 `libstorage.a`
- 增加页面与段的测试目标

原因：

- 当前 `storage/Makefile` 只编译 `error.cc`、`record.cc`
- 如果不先接入构建，后续页面和段实现无法进入正式产物

### 阶段 2：完成页面基础设施

目标：

- 补齐 `page_slots`
- 明确页内布局与 slot 约束
- 公共页面结构只在 `page_common.h` / `page_common.cc` 中维护

这一步是 `heap page` 与 `clustered page` 的共同前置。

### 阶段 3：实现 `heap page`

目标：

- 落实非聚集页面语义

建议先做 `heap page`，因为它比 `clustered page` 简单，能够先验证页面基础设施是否可靠。

### 阶段 4：实现 `clustered page`

目标：

- 在页面层实现有序 slot 管理
- 支持按 key 查找/插入

这一阶段完成后，页面主题的两部分才算完成。

### 阶段 5：完成段管理操作

目标：

- 补齐 `segment_bitmap` 的完整管理语义

### 阶段 6：实现 `superblock` 双缓冲

目标：

- 让段元数据有稳定承载页
- 建立主/备切换规则

### 阶段 7：测试收口

目标：

- 补齐单元测试
- 明确接口行为
- 为其他组提供可依赖版本

## 8. 对后续其他功能的兼容要求

由于其他 TODO 是后续任务，本轮开发应注意可扩展性。

### 8.1 对记录的兼容

- 页面接口不能假定所有记录都是非 overflow、非 version
- 至少要允许已有 `physical_record` 头部格式继续扩展

### 8.2 对 btree 的兼容

- `clustered page` 的 key 有序语义要稳定
- 不要把页面接口写死成只能服务堆页面
- 允许以后把 `clustered page` 与 btree 叶节点进一步对接

### 8.3 对 buffer 的兼容

- 页面对象应尽量围绕“单页内存视图”设计
- 不把文件 I/O、缓存替换策略硬编码到页面层

### 8.4 对恢复/事务方向的兼容

- `superblock` 和页面头字段不要与将来的 LSN/版本语义冲突
- 预留必要元数据字段空间是合理的

## 9. 测试要求

本轮实现至少应补以下测试。

### 9.1 页面测试

- 页面头初始化
- slot 插入与布局正确
- `heap page` 插入顺序正确
- `clustered page` key 有序插入正确
- 页面空间不足时返回合理错误
- 删除标记或基础失效逻辑可验证

### 9.2 段测试

- add/remove/contains
- serialize/deserialize 往返一致
- 空段与非空段场景

### 9.3 `superblock` 测试

- 主备页版本选择
- 备页更新后切换为有效版本
- 损坏页或旧版本页不应被优先选中

## 10. 验收标准

页面 + 段任务完成的验收标准应为：

1. 页面主题已同时实现 `heap page` 和 `clustered page`。
2. 段主题已同时实现段管理操作和 `superblock` 双缓冲。
3. 相关代码已接入 `storage` 主构建。
4. 新功能具备单元测试。
5. 实现边界没有越过其他组 TODO。
6. 代码质量达到“后续其他组可继续迭代”的水平。

## 11. 最终结论

本轮任务不是“尽量多做”，而是：

- **严格完成页面主题**
- **严格完成段主题**
- **明确不做其余 TODO**
- **把交付质量控制在能继续接手开发的水平**

因此，本轮开发的正确目标不是做成完整数据库，而是交付一个：

- 范围准确
- 结构稳定
- 可编译测试
- 不阻塞后续开发

的页面层与段层实现版本。
