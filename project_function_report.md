# waterfall 项目功能报告

## 1. 报告范围与结论

本报告基于当前仓库的**静态代码阅读**生成，未进行编译、运行、单元测试或系统级联调。原因是当前环境为 Windows/PowerShell，而项目的设计、依赖和运行方式明显面向 **Debian/Fedora/Linux** 生态，且代码中直接使用了 `epoll`、`eventfd`、`timerfd`、`pthread`、`liburing`、`endian.h` 等 Linux 专属接口。

从仓库结构和源码实现看，`waterfall` 不是一个已经完整可运行的数据库产品，而是一个**数据库内核/教学实验平台**，重点覆盖：

- 自定义 Make 构建体系
- 底层工具库（arena、slice、LEB128、错误码）
- 异步 I/O 运行时（task/scheduler/reactor/timer/io_uring/coroutine）
- 存储层基础结构（tuple、record、page、segment）
- 元编程工具组件（type_index、tag_invoke、quote、static_hash）
- 配套课程讲义和模块设计文档

当前代码的成熟度并不均衡：

- `utils/`、`meta/`、`io/` 代码量和测试覆盖相对完整
- `storage/` 只实现了部分底层格式与辅助逻辑
- `schema/`、`transation/` 更接近接口草案或预研代码
- `docs/` 的内容范围显著大于当前源码实现范围，属于“设计/课程目标”而非“现状代码一一对应说明”

## 2. 根目录与整体结构

### 2.1 根目录文件

- `Makefile`
  - 项目总入口 Makefile。
  - 定义 `PROJECT_NAME := waterfall`、`VERSION := 0.1`、`BUILD_TYPE := DEBUG`。
  - 顶层只递归构建 `docs/` 和 `waterfall/`。
  - 通过 `rules/seperate.mk` 强制源码目录与构建目录分离，要求在独立 `build/` 目录执行编译。

- `readme.md`
  - 项目总说明。
  - 内容存在编码显示问题，但仍可确认其意图是说明：
    - 不能在源码目录直接编译
    - 需要使用单独 `build/` 目录
    - 项目按模块目录组织
    - 配套环境依赖为 Linux/Fedora/Docker/LaTeX/gtest 等

- `.gitignore`
  - 当前只包含基础忽略规则，内容很少。

### 2.2 目录职责

- `waterfall/`
  - 主源码目录。
  - 当前顶层 Makefile 实际纳入构建的子模块：`meta/`、`utils/`、`io/`、`storage/`。
  - 另外还存在 `schema/`、`transation/`，但未接入顶层构建。

- `rules/`
  - 自定义 Make 规则系统。
  - 管理编译、递归子目录、程序/静态库/共享库、调试选项、LaTeX 文档等规则。

- `docs/`
  - LaTeX 文档和课程讲义。
  - 既有模块文档，也有课程 handout 和环境安装手册。

- `resources/`
  - 辅助脚本。
  - 当前主要是自动提取 Linux `errno` 错误码并生成 C++ 源码的 Python 工具。

## 3. 构建系统分析

## 3.1 构建方式

项目使用**纯 Makefile 规则体系**，而不是 CMake。`rules/readme.md` 和 `docs/install.tex` 均说明作者是有意这样设计，以便更精细地控制编译过程。

关键特征：

- 强制“源码目录 / build 目录”分离
- 每个模块目录拥有自己的 Makefile
- 输出以静态库、测试程序、PDF 文档为主
- 规则文件拆分为多个独立 `.mk`

### 3.2 关键规则文件

- `rules/seperate.mk`
  - 检测是否误在源码目录直接执行构建。
  - 自动在构建目录生成一个包含源码 Makefile 的中间 Makefile。
  - 初始化 `BUILD_DIR`、`SOURCE_DIR`、`BINARY_DIR`。

- `rules/subdir.mk`
  - 递归构建子目录。
  - 在 build 目录中按源码目录结构镜像生成子目录。

- `rules/program.mk`
  - 构建可执行程序。
  - 管理对象文件、链接、本地库/系统库依赖、清理规则。

- `rules/staticlib.mk` / `rules/sharedlib.mk`
  - 构建静态库/共享库。

- `rules/c++.mk`
  - 全局 C/C++ 编译选项。
  - 使用 `c++20`、`-Wall -Werror`、`-fno-rtti -fno-exceptions`。
  - 自动包含 `config.h`。
  - 强制链接 `mimalloc`。

- `rules/debug.mk`
  - `DEBUG` 下启用调试与 sanitizer 相关选项。

- `rules/latex.mk`
  - 构建文档 PDF。

### 3.3 构建与运行依赖

从 Makefile、文档和源码可识别出以下 Linux 依赖：

- 编译工具链：`gcc`/`clang++`、`gdb`
- 测试：`gtest`
- 内存分配器：`mimalloc`
- 存储与工具库：`crc32c`、`roaring`
- 异步 I/O：`liburing`
- 文档：`texlive`、`latexmk` 等

### 3.4 平台限制

当前代码直接依赖：

- `pthread`
- `epoll`
- `eventfd`
- `timerfd`
- `io_uring`
- Linux 端字节序转换头文件和系统错误码布局

因此它不是跨平台项目，**至少 I/O 子系统和部分存储实现只能在 Linux 下工作**。

## 4. 主源码目录 `waterfall/`

### 4.1 顶层配置

- `waterfall/Makefile`
  - 只纳入 `meta/`、`utils/`、`io/`、`storage/`
  - 声明 `storage/` 依赖 `utils/`
  - 说明 `schema/` 和 `transation/` 尚未进入主线构建

- `waterfall/config.h`
  - 定义项目名常量 `waterfall-0.1`
  - 定义 `likely/unlikely`
  - 提供端序检测宏

---

## 5. `waterfall/utils/` 功能分析

### 5.1 目录定位

`utils` 是项目的基础工具模块，提供：

- 错误信息定义
- arena 内存分配器
- slice 轻量字符串视图
- LEB128 编解码
- 系统错误码映射
- 不可复制基类
- 调用栈上下文工具

### 5.2 已实现能力

- `error.h` / `error.cc`
  - 使用 `const char*` 作为统一错误信息类型 `error_info`
  - 定义 `OK = nullptr`
  - 提供若干 LEB128 相关错误常量

- `slice.h`
  - 实现 `char_slice`
  - 作用类似轻量 `string_view`
  - 提供长度、前缀裁剪、比较、转字符串、前缀匹配等能力

- `arena.h` / `arena.cc`
  - 提供 `object_arena`
  - 基于块分配管理内存，默认块大小 4096
  - 支持普通分配和对齐分配
  - 提供 `arena_allocator<T>` 以便与 STL 容器协作
  - 代码明确参考了 LevelDB 的 arena 设计

- `leb128.h`
  - 实现 ULEB128 / SLEB128 的编码、解码和长度计算
  - 使用 `error_info` 返回格式错误或超长错误
  - 代码注明取材于 LLVM

- `system_errors.h` / `system_errors.cc`
  - 自动生成的 Linux errno 错误码映射层
  - 为大量 `errno` 定义静态文本错误对象
  - 通过 `system_error(int errno_value)` 将整数错误码转换为 `error_info`

- `noncopyable.h`
  - 标准不可复制基类

- `call_stack.h`
  - 线程局部“当前上下文栈”工具
  - 被 `io::current_executor()` 用于维护运行时执行器上下文
  - 注释版权表明参考了 Boost.Asio 相关设计

### 5.3 测试情况

`utils/Makefile` 会构建：

- `libutils.a`
- `test_leb128`
- `test_arena`
- `test_slice`
- `test_crc32c`
- `test_roaring`
- `test_noncopyable`
- `test_call_stack`

说明该模块是当前仓库里较成熟、较稳定的基础层。

### 5.4 结论

`utils` 已具备作为底层公共库的功能完整度，尤其适合作为：

- 存储格式编码工具
- I/O 层错误桥接
- 小对象临时分配器
- 运行时上下文基础设施

---

## 6. `waterfall/meta/` 功能分析

### 6.1 目录定位

`meta` 是一个纯模板/编译期工具模块，用于支撑：

- 类型标识
- 静态哈希
- 类模板提升为高阶元函数
- tag_invoke 风格扩展点机制

### 6.2 已实现能力

- `static_hash.h`
  - 提供 FNV-1a 风格编译期哈希函数
  - 支持字符串、`string_view`、字节数组、整数、`std::array`

- `type_index.h`
  - 提供编译期类型标识 `type_index`
  - 用 `__PRETTY_FUNCTION__` 派生类型名
  - 通过哈希码实现比较和 `std::hash` 适配
  - 被 `io::service_registry` 用于服务查找键

- `quote.h`
  - 将类模板包装为统一“元函数对象”风格
  - 提供 `apply`、`bind_front`、`bind_back`

- `tag_invoke.h`
  - 实现 tag_invoke 风格调用协议
  - 支持优先调用 CPO 自身 `operator()`，否则 ADL `tag_invoke`
  - 提供结果类型和概念判断

### 6.3 测试情况

该模块只构建测试程序，不产出库：

- `test_static_hash`
- `test_type_index`
- `test_quote`
- `test_tag_invoke`

说明它主要承担“基础模板设施”的角色，更多是给其他模块提供编译期能力。

### 6.4 结论

`meta` 的功能偏通用库，不是数据库特有逻辑。它对本项目的主要价值在于：

- 为服务注册、协程扩展点等提供更现代的 C++20 元编程能力
- 降低运行时字符串 ID 或 RTTI 依赖

---

## 7. `waterfall/io/` 功能分析

### 7.1 目录定位

`io` 是当前仓库最复杂、实现最深入的模块，实质上是一套自研的**Linux 异步运行时框架**。文档 `docs/io.tex` 明确说明其设计目标类似 Asio，但由于项目关闭异常等约束，作者选择自行实现。

模块主要组成：

- 异步任务抽象
- 运行时执行器
- 服务注册表
- 线程封装与线程池
- 调度器
- epoll reactor
- timerfd 定时器服务
- io_uring 服务
- strand 串行执行上下文
- C++20 协程封装

### 7.2 核心组件

#### 7.2.1 任务与执行器

- `task.h`
  - `async_task` 是所有异步工作单元的基类
  - 每个任务持有：
    - 回调函数
    - 下一节点指针
    - 运行时执行器指针
    - 执行结果 `result_`
  - `task_queue` 是单链式任务队列，支持：
    - `enqueue`
    - `dequeue`
    - `merge`
    - 队空判断

- `executor.h`
  - `runtime_executor` 是统一执行器接口
  - 支持执行单个任务或整个任务队列
  - `current_executor()` 通过 `utils::call_stack` 获取当前执行器

#### 7.2.2 服务体系

- `service.h` / `service.cc`
  - `service_base` 是服务基类
  - `service_registry` 负责服务单例化、查找、销毁和关闭
  - 使用 `meta::type_id<Service>().name()` 作为服务键
  - 是整个 I/O 子系统的对象管理中心

#### 7.2.3 线程与线程池

- `thread.h` / `thread.cc`
  - 对 `pthread` 进行 RAII 封装
  - 支持：
    - 普通线程启动
    - CPU 亲和性线程启动
    - join / detach
    - 设置亲和性
    - 获取硬件并发数

- `thread_pool.h` / `thread_pool.cc`
  - 实际行为更像“线程集合管理器”，不是经典任务窃取型线程池
  - 每次 `execute/affinity_execute` 都会创建一个新线程，并存入 `workers_`
  - 支持：
    - 预执行回调 `preloader`
    - 后执行回调 `sweeper`
    - `join_all`
  - 用于承载调度器 worker 线程等后台执行实体

#### 7.2.4 调度器

- `scheduler.h` / `scheduler.cc`
  - `scheduler_service` 是全局任务调度中心
  - 管理：
    - 全局任务队列
    - worker 本地队列
    - 条件变量唤醒
    - reactor 虚拟任务
    - stop/restart 状态
  - `scheduler_executor` 将任务投递回调度器

其角色可概括为：

- 负责多线程消费异步任务
- 将 reactor 事件和普通任务统一到同一调度模型
- 为协程“离线恢复”提供执行承载

#### 7.2.5 Reactor 与 Channel

- `channel.h` / `channel.cc`
  - `channel_task`：对某个文件描述符上的读/写/异常操作抽象
  - `reactor_channel`：一个 fd 在 reactor 中的注册实体
  - 每个 channel 内部分三类操作队列：
    - `read_op`
    - `write_op`
    - `except_op`

- `reactor.h` / `reactor.cc`
  - 基于 `epoll`
  - 管理 descriptor 注册/注销
  - 管理 `eventfd` 中断
  - 将就绪事件转成异步任务重新送回调度器
  - 内部维护 `reactor_channel_pool`

这是整个异步 I/O 框架的事件驱动核心。

#### 7.2.6 定时器

- `timer.h` / `timer.cc`
  - `timer_queue` 维护最小堆 + 双向链表的定时器结构
  - `system_timer_service` 基于 `timerfd`
  - 支持：
    - 定时任务入队
    - 取消全部/取消一个
    - 超时后投递任务回调度器

说明项目不仅支持 I/O 事件，也支持时间事件。

#### 7.2.7 io_uring

- `uring.h` / `uring.cc`
  - `uring_task` 描述一个 io_uring 异步请求
  - `io_uring_service` 封装 ring 初始化、SQE 提交、CQE harvest、取消操作
  - 通过 eventfd + reactor 组合，把 io_uring 完成事件纳入统一调度体系

其设计思想是：

- 先尝试同步快速路径 `perform(false)`
- 不成功再真正提交到 io_uring
- 完成后 `perform_io(result)` 回填结果，再交由调度器继续处理

#### 7.2.8 Strand

- `strand.h` / `strand.cc`
  - `strand_instance_impl` 管理等待队列、就绪队列、串行锁定状态
  - `strand_executor` 保证一组任务在逻辑上串行执行

该机制类似 Asio strand，用于避免在同一逻辑上下文中大量显式加锁。

#### 7.2.9 协程

- `coro.h` / `coro.cc`
  - 自定义 `promise_base`
  - `async_promise<Return>`
  - `coroutine_type<Return>`
  - `coroutine_wrapper<Return>`
  - `final_awaiter` / `yield_awaiter` / `await_awaiter`

功能重点：

- 支持 inline/offline 两种恢复模式
- 支持 continuation 协程链
- 支持 executor 驱动恢复
- 支持 `co_await` / `co_yield`
- 提供 `await_transform` 扩展机制

整体上这是一个面向该异步运行时量身定制的轻量协程框架。

### 7.3 测试覆盖

`io/Makefile` 会构建：

- `libio.a`
- `test_task`
- `test_service`
- `test_thread`
- `test_thread_pool`
- `test_scheduler`
- `test_reactor`
- `test_timer`
- `test_strand`
- `test_uring`
- `test_coro`

说明 `io` 是当前仓库中测试投入最多的模块之一。

### 7.4 结论

`io/` 是当前仓库最接近“可复用核心框架”的部分。它承担的不是数据库 SQL 逻辑，而是：

- 数据库服务端未来所需的异步执行底座
- 网络/文件/定时器/协程统一调度基础
- 高并发会话模型的运行时基础设施

---

## 8. `waterfall/storage/` 功能分析

### 8.1 目录定位

`storage` 是数据库底层存储模块，当前实现重点在**存储格式定义**和部分编码/校验逻辑，而不是完整的文件管理或缓冲池系统。

### 8.2 核心组件

#### 8.2.1 tuple

- `tuple.h`
  - `logical_tuple` 使用 `std::vector<char_slice, arena_allocator<char_slice>>`
  - 表示逻辑记录的一组字段
  - 提供：
    - `append_tuple`
    - `sizeof_tuple`

作用是把上层逻辑元组和底层物理记录编码连接起来。

#### 8.2.2 record

- `record.h` / `record.cc`
  - `record_payload`
    - 将逻辑 tuple 编码为 payload
    - payload 结构为：
      - 所有字段总长度（ULEB128）
      - 各字段倒序偏移量序列（ULEB128）
      - 字段数据区
    - 支持：
      - 计算所需大小
      - 编码 tuple
      - 解码为 tuple
      - 按字段索引提取单字段

  - `physical_record`
    - 管理完整物理记录布局
    - 支持记录头标记：
      - tombstone
      - overflow
      - versioned
      - btree
    - 支持：
      - 记录头读写
      - overflow RID 读写
      - version SCN 读写
      - 获取 payload 起始位置
      - 计算物理记录对齐后总大小

该部分是当前 `storage` 中实现最完整的一块。

#### 8.2.3 page

- `page.h` / `page.cc`
  - 定义页面头 `page_header_t`
    - magic
    - LSN
    - CRC32
    - next_page
    - free_space
    - num_records
    - free_size
    - type
  - 定义页面大小 `64 * 1024`
  - 支持页面类型：
    - clustered
    - heap
  - `page_base` 支持 CRC32 校验计算
  - `page_slots`、`data_page`、`heap_page`、`catalog_page` 都有接口，但实现极少

当前现状：

- 页面头结构已定
- 校验逻辑已定
- 页面插槽和记录插入/更新/删除仍未完成

#### 8.2.4 segment

- `segment.h` / `segment.cc`
  - `segment_bitmap` 用 Roaring Bitmap 管理页面集合
  - 已实现：
    - `add_page`
    - `del_page`
    - `serialize_to_slice`
  - `deserialize_from_slice` 只声明未实现
  - 注释中还能看到一版更早的 record 序列化设想，被 `#if 0` 注释掉

### 8.3 错误处理

- `error.h` / `error.cc`
  - 定义了存储层常见错误：
    - 空 payload
    - payload 长度不足
    - tuple 为空
    - 首字段为空
    - 非法索引
    - record 未对齐
    - 非 overflow record
    - 非 versioned record
    - 空 bitmap
    - 反序列化失败

### 8.4 测试覆盖

当前 Makefile 只构建：

- `libstorage.a`
- `test_tuple`
- `test_record`

没有把 `page.cc`、`segment.cc` 纳入静态库源文件，也没有针对页面和段的测试程序。

这说明：

- 已接入构建并相对可靠的是 `record` 相关编码逻辑
- 页面和段仍处于“设计已落地一部分，但未收口”的状态

### 8.5 结论

`storage/` 当前更像“数据库物理存储格式原型”，而不是完整存储引擎。它已经能够表达：

- tuple 到 record 的编码关系
- record 头部扩展位与版本/溢出记录概念
- page header 的物理布局
- segment 位图的压缩管理思路

但以下关键能力仍未形成完整闭环：

- 页面插槽管理
- 页面内记录插入/删除/更新
- clustered/heap 页面行为
- segment 反序列化与完整管理
- superblock、buffer manager、btree 等主体实现

---

## 9. `waterfall/schema/` 功能分析

### 9.1 目录定位

`schema/` 更像数据库元数据建模目录，但当前实现基本停留在**数据结构声明**层面，且未纳入主构建流程。

### 9.2 文件内容

- `datatype.h`
  - 定义枚举 `datatype_t`
  - 包含 `INT/FLOAT/CHAR/VARCHAR/DATE/TIME/DATETIME/TIMESTAMP`

- `relation.h`
  - `field_t`：字段名 + 类型
  - `relation_t`：关系名、路径、字段数量、主键下标、字段名数组
  - 尚无行为方法

- `db.h`
  - `database_t`：数据库名和目录

- `system.h`
  - `system_t`：配置文件、系统目录、版本、端口

- `user.h`
  - `user_t`：用户名与 shadow 密码

- `scn.h` / `scn.cc`
  - 唯一真正有实现逻辑的部分
  - 用原子计数器生成 `scn_t`
  - 可用于版本号、LSN/SCN 等逻辑时钟用途

### 9.3 结论

`schema/` 的当前作用主要是：

- 为存储层中的 `version`/`scn` 提供基础类型
- 为未来数据库目录、关系、用户管理保留元数据对象模型

就当前代码而言，它还不能支撑真正的 catalog/schema 管理功能。

---

## 10. `waterfall/transation/` 功能分析

### 10.1 命名情况

目录名是 `transation/`，并非通常拼写的 `transaction/`，看起来像是目录命名笔误沿用。

### 10.2 当前内容

- `hold_rw_latch.h`
  - 定义了一个持有读写闩锁对象的骨架
  - 包含：
    - `mutex_`
    - `condition_variable`
    - `is_reading_`
    - `is_writing_`
  - 没有任何接口方法实现

### 10.3 结论

该目录目前只是并发控制模块的占位符，尚无可用功能。

---

## 11. `docs/` 文档体系分析

### 11.1 总体定位

`docs/` 不是简单 README，而是一套比较完整的 LaTeX 文档体系，包含：

- 课程讲义 `handout.tex`
- 环境安装文档 `install.tex`
- 模块文档 `utils.tex`、`storage.tex`、`io.tex`
- 大量插图、示意图和参考文献

### 11.2 关键文档

- `docs/Makefile`
  - 可生成：
    - `install.pdf`
    - `handout.pdf`
    - `utils.pdf`
    - `storage.pdf`
    - `io.pdf`

- `docs/handout.tex`
  - 一本“数据库系统实现”课程讲义
  - 章节包含：
    - introduction
    - layout
    - btree
    - buffer
    - operator
    - query
    - concurrent
    - recovery

- `docs/install.tex`
  - 详细说明实验平台安装方式
  - 明确提到：
    - Windows + Hyper-V
    - Fedora 虚拟机
    - Docker 镜像导入
    - SSH/VSCode 远程开发
  - 这进一步证明该项目依赖 Linux 环境开发

- `docs/utils.tex`
  - 对 `leb128`、`arena` 的设计做解释

- `docs/io.tex`
  - 详细阐述异步框架、executor、协程、awaiter/awaitable 等设计思想
  - 与 `waterfall/io/` 的源码高度相关

- `docs/storage.tex`
  - 详细阐述 record/page/segment/btree/buffer 的设计目标
  - 其中很多内容目前**尚未在代码中完整实现**

- `docs/schema.tex`
  - 当前为空文件，长度为 0

### 11.3 文档与代码的关系

该仓库的文档具有明显“设计先行 / 教学先行”特征：

- `io.tex` 与当前 `io` 代码较为贴合
- `storage.tex` 描述的目标明显大于当前 `storage` 实现
- `handout.tex` 的课程内容覆盖完整数据库系统，但当前代码只实现了其中一小部分底层基础设施

### 11.4 结论

`docs/` 的主要价值有两点：

- 说明项目并非普通练手仓库，而是有教学体系支持的课程/实验平台
- 可以帮助理解“当前代码想长成什么样”，即使很多功能还未写完

---

## 12. `resources/` 辅助脚本分析

### 12.1 `extract_errno_info.py`

该脚本用途明确：从 Linux 系统头文件中提取 errno 定义，生成：

- `system_errors.h`
- `system_errors.cc`

功能流程包括：

- 找到 `errno.h` 及相关头文件
- 用 gcc 预处理获取错误码宏
- 构建错误码到说明文本的映射
- 生成分离的头文件和源文件

它解释了为什么 `waterfall/utils/system_errors.*` 呈现为大规模自动生成代码。

### 12.2 结论

`resources/` 目前规模很小，但体现出项目倾向于：

- 用脚本生成平台相关的重复性样板代码
- 把 Linux 错误码映射标准化为项目内部错误对象

---

## 13. 当前功能完成度评估

### 13.1 相对完成的部分

- Make 构建系统
- 基础工具库 `utils`
- 元编程组件 `meta`
- Linux 异步运行时 `io`
- record 编解码与部分物理记录结构
- 单元测试基础框架

### 13.2 部分实现的部分

- 存储页结构
- 段位图管理
- SCN 逻辑时钟
- schema 元数据对象声明

### 13.3 基本未实现或未接入主线的部分

- 完整页面管理
- clustered / heap page 行为
- btree 索引
- buffer manager
- catalog/superblock
- 事务并发控制
- 恢复系统
- SQL、查询优化、执行器、网络协议层

---

## 14. 从“项目功能”角度的总体判断

如果把该项目理解成“数据库系统”，那么它当前能提供的实际功能是：

- 一个 Linux 平台下的底层异步执行框架
- 一组数据库底层物理格式原型
- 一套用于教学和继续扩展的工程骨架

如果把它理解成“可运行数据库产品”，那么当前状态明显还不够，因为缺少：

- 可执行服务器入口
- catalog 生命周期管理
- 文件/页缓冲池闭环
- 索引闭环
- SQL 接口
- 事务恢复闭环

因此更准确的定位应为：

> 一个面向数据库系统课程/实验的 C++20/Linux 内核框架与设计原型仓库。

---

## 15. 当前环境下的使用限制

由于本次分析环境无法编译或运行 Debian/Linux 项目，以下判断无法被动态验证：

- Make 规则是否能在当前仓库状态下完整通过
- 所有测试是否全部通过
- `io_uring`、`epoll`、`timerfd` 路径的运行时行为
- 文档与代码是否存在进一步偏差

因此本报告中的“已实现”定义是：

- **源码中存在明确实现逻辑**
- **并且在 Makefile 中已纳入主线构建或测试**

而非“已经在本环境中实际运行验证通过”。

## 16. 最终结论

该仓库最有价值、最成熟的部分不是“数据库业务层”，而是：

- `rules/` 的工程化构建体系
- `utils/` 的基础设施
- `io/` 的 Linux 异步运行时
- `storage/` 中 record/page/segment 的底层格式设计
- `docs/` 中完整的课程/设计文档体系

如果后续继续开发，这个仓库比较适合沿着以下路线推进：

1. 先在 Linux/Debian 或 Fedora 环境恢复构建与测试。
2. 补全 `storage/page`、`segment`、`buffer manager`。
3. 将 `schema/` 接入主构建，形成 catalog 元数据管理。
4. 再推进 btree、事务与恢复模块。

在当前状态下，它更像“数据库内核实验平台的地基”，而不是最终成品。
