////
// @file buffer.h
// @brief
// buffer管理层
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#pragma once

#include <cstddef>
#include <list>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>
#include <vector>
#include <waterfall/io/channel.h>
#include <waterfall/io/task.h>
#include <waterfall/io/uring.h>
#include "page_common.h"

namespace wf::storage {

// 用 <fd, page_id> 唯一定位一个文件页
struct buffer_page_id
{
    int fd = -1;
    page_id_t page_id = 0;

    bool operator==(const buffer_page_id &other) const
    {
        return fd == other.fd && page_id == other.page_id;
    }
};

struct buffer_page_id_hash
{
    size_t operator()(const buffer_page_id &id) const;
};

class buffer_frame
{
  public:
    // C++11 的“强类型枚举”
    // 枚举值不会泄漏到外层作用域，必须写 queue_state::idle
    enum class queue_state
    {
        idle,
        fix, // 表示页面已固定在内存中
        lru,
    };

  private:
    friend class buffer_manager;

    unsigned char *page_ = nullptr;
    error_info init_error_ = nullptr;
    bool page_locked_ = false;
    buffer_page_id page_id_;
    bool has_page_id_ = false;
    bool memory_page_ = false;
    bool dirty_ = false;
    bool io_pending_ = false; // true表示正在进行异步IO
    size_t pin_count_ = 0;
    queue_state state_ = queue_state::idle;
    std::shared_mutex latch_;
    std::list<buffer_frame *>::iterator lru_it_;
    std::list<buffer_frame *>::iterator dirty_it_;
    bool in_lru_ = false;
    bool in_dirty_ = false;

    explicit buffer_frame(size_t frame_id);
    void reset_page();

  public:
    const size_t frame_id;
    ~buffer_frame();

    unsigned char *data() { return page_; }
    const unsigned char *data() const { return page_; }

    const buffer_page_id &page_id() const { return page_id_; }
    bool has_page_id() const { return has_page_id_; }
    bool is_memory_page() const { return memory_page_; }
    bool is_dirty() const { return dirty_; }
    bool io_pending() const { return io_pending_; }
    error_info init_error() const { return init_error_; }
    size_t pin_count() const { return pin_count_; }
    queue_state state() const { return state_; }
    bool is_idle() const { return state_ == queue_state::idle; }
    bool is_fixed() const { return state_ == queue_state::fix; }
    bool is_lru() const { return state_ == queue_state::lru; }
    std::shared_mutex &latch() { return latch_; }
};

class buffer_manager;

// 管理 fix 页面，析构时自动 unfix
class buffer_page_guard
{
  private:
    // 允许 buffer_manager 访问当前类的 private 和 protected 成员。
    friend class buffer_manager;

    buffer_manager *manager_ = nullptr;
    buffer_frame *frame_ = nullptr;

    void reset(buffer_manager *manager, buffer_frame *frame);

  public:
    buffer_page_guard() = default;
    ~buffer_page_guard();

    buffer_page_guard(const buffer_page_guard &) = delete;
    buffer_page_guard &operator=(const buffer_page_guard &) = delete;

    buffer_page_guard(buffer_page_guard &&other) noexcept;
    buffer_page_guard &operator=(buffer_page_guard &&other) noexcept;

    void reset();

    bool valid() const { return frame_ != nullptr; }
    explicit operator bool() const { return valid(); }
    buffer_frame *get() { return frame_; }
    const buffer_frame *get() const { return frame_; }
    buffer_frame &operator*() { return *frame_; }
    const buffer_frame &operator*() const { return *frame_; }
    buffer_frame *operator->() { return frame_; }
    const buffer_frame *operator->() const { return frame_; }
    unsigned char *data()
    {
        return frame_ == nullptr ? nullptr : frame_->data();
    }
    const unsigned char *data() const
    {
        return frame_ == nullptr ? nullptr : frame_->data();
    }
};

// public 表示公有继承：父类里 public 的接口，在子类里仍然是 public。
class buffer_fix_page_op : public wf::io::async_task
{
  private:
    int fd_;
    page_id_t page_id_;
    buffer_page_guard guard_;

  public:
    buffer_fix_page_op(int fd, page_id_t page_id, callback_type complete_func);

    int fd() const { return fd_; }
    page_id_t page_id() const { return page_id_; }
    buffer_page_guard &guard() { return guard_; }
    const buffer_page_guard &guard() const { return guard_; }
    buffer_frame *frame() { return guard_.get(); }
    const buffer_frame *frame() const { return guard_.get(); }
    unsigned char *data() { return guard_.data(); }
    const unsigned char *data() const { return guard_.data(); }

  private:
    friend class buffer_manager;
};

class buffer_flush_page_op : public wf::io::async_task
{
  private:
    int fd_;
    page_id_t page_id_;

  public:
    buffer_flush_page_op(
        int fd,
        page_id_t page_id,
        callback_type complete_func);

    int fd() const { return fd_; }
    page_id_t page_id() const { return page_id_; }

  private:
    friend class buffer_manager;
};

class buffer_checkpoint_op : public wf::io::async_task
{
  private:
    size_t max_pages_;
    size_t flushed_pages_ = 0;

  public:
    explicit buffer_checkpoint_op(
        callback_type complete_func,
        size_t max_pages = 0);

    size_t max_pages() const { return max_pages_; }
    size_t flushed_pages() const { return flushed_pages_; }

  private:
    friend class buffer_manager;
};

class buffer_manager
{
  private:
    friend class buffer_page_guard;
    class page_read_task;
    class page_write_task;

    struct frame_table_entry
    {
        buffer_frame *frame = nullptr;
    };

    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<buffer_frame>> frames_;
    std::list<buffer_frame *> idle_list_; // 空闲 frame
    std::list<buffer_frame *>
        lru_list_; // 可淘汰的已缓存文件页，队头 MRU，队尾 LRU
    std::list<buffer_frame *> dirty_list_; // 脏页队列
    std::unordered_map<buffer_page_id, frame_table_entry, buffer_page_id_hash>
        frame_table_;
    wf::io::io_uring_service *uring_service_ = nullptr;
    error_info init_error_ = nullptr;

    error_info acquire_frame(buffer_frame *&frame);
    error_info read_page(int fd, page_id_t page_id, buffer_frame &frame);
    error_info write_page(buffer_frame &frame);
    error_info flush_frame(buffer_frame &frame);
    void bind_frame(buffer_frame &frame, int fd, page_id_t page_id);
    void make_idle(buffer_frame &frame);
    void leave_lru(buffer_frame &frame);
    void enter_lru_front(buffer_frame &frame);
    void leave_dirty(buffer_frame &frame);
    void mark_frame_dirty(buffer_frame &frame);
    error_info unfix_guard_frame(buffer_frame &frame);
    void complete_async(wf::io::async_task &op, error_info result);
    wf::io::channel_task::status
    start_page_read(buffer_fix_page_op &op, buffer_frame &frame);
    wf::io::channel_task::status
    start_victim_write_then_read(buffer_fix_page_op &op, buffer_frame &frame);
    wf::io::channel_task::status
    start_flush_write(buffer_flush_page_op &op, buffer_frame &frame);
    wf::io::channel_task::status
    start_checkpoint_write(buffer_checkpoint_op &op, buffer_frame &frame);
    void finish_fix_read(
        buffer_fix_page_op &op,
        buffer_frame &frame,
        error_info result);
    void finish_victim_write(
        buffer_fix_page_op &op,
        buffer_frame &frame,
        error_info result);
    void finish_flush_write(
        buffer_flush_page_op &op,
        buffer_frame &frame,
        error_info result);
    void finish_checkpoint_write(
        buffer_checkpoint_op &op,
        buffer_frame &frame,
        error_info result);
    wf::io::channel_task::status
    continue_async_checkpoint(buffer_checkpoint_op &op);

  public:
    explicit buffer_manager(
        size_t capacity,
        wf::io::io_uring_service *uring_service = nullptr);
    ~buffer_manager();

    buffer_manager(const buffer_manager &) = delete;
    buffer_manager &operator=(const buffer_manager &) = delete;

    size_t capacity() const;
    size_t idle_count() const;
    size_t lru_count() const;
    size_t dirty_count() const;
    size_t fix_count() const;
    size_t cached_count() const;

    error_info fix_page(int fd, page_id_t page_id, buffer_page_guard &guard);
    error_info new_memory_page(buffer_page_guard &guard);
    error_info mark_dirty(buffer_frame &frame);
    error_info unfix_page(buffer_frame &frame);
    error_info flush_page(int fd, page_id_t page_id);
    error_info checkpoint(size_t max_pages = 0);

    // 异步IO
    wf::io::channel_task::status async_fix_page(buffer_fix_page_op &op);
    wf::io::channel_task::status async_flush_page(buffer_flush_page_op &op);
    wf::io::channel_task::status async_checkpoint(buffer_checkpoint_op &op);
};

} // namespace wf::storage
