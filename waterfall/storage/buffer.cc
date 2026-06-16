////
// @file buffer.cc
// @brief
// buffer管理层实现
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include "buffer.h"

#include <cerrno>
#include <cstring>
#include <sys/mman.h>
#include <unistd.h>
#include <waterfall/io/error.h>
#include <waterfall/utils/system_errors.h>

namespace wf::storage {

namespace {

off_t page_offset(page_id_t page_id)
{
    return static_cast<off_t>(page_id) * static_cast<off_t>(kPageSize);
}

error_info errno_error() { return utils::system_error(errno); }

} // namespace

size_t buffer_page_id_hash::operator()(const buffer_page_id &id) const
{
    size_t fd_hash = std::hash<int>{}(id.fd);
    size_t page_hash = std::hash<page_id_t>{}(id.page_id);
    return fd_hash ^ (page_hash + 0x9e3779b97f4a7c15ULL + (fd_hash << 6) +
                      (fd_hash >> 2));
}

buffer_frame::buffer_frame(size_t id)
    : frame_id(id)
{
    void *mapped = ::mmap(
        nullptr,
        kPageSize,
        PROT_READ | PROT_WRITE,
        MAP_PRIVATE | MAP_ANONYMOUS,
        -1,
        0);
    if (mapped == MAP_FAILED) {
        page_ = nullptr;
        init_error_ = errno_error();
        return;
    }

    page_ = static_cast<unsigned char *>(mapped);
    page_locked_ = (::mlock(page_, kPageSize) == 0);

    reset_page();
}

buffer_frame::~buffer_frame()
{
    if (page_ == nullptr) return;
    if (page_locked_) (void) ::munlock(page_, kPageSize);
    (void) ::munmap(page_, kPageSize);
}

void buffer_frame::reset_page()
{
    if (page_ != nullptr) ::memset(page_, 0, kPageSize);
}

buffer_fix_page_op::buffer_fix_page_op(
    int fd,
    page_id_t page_id,
    callback_type complete_func)
    : async_task(complete_func)
    , fd_(fd)
    , page_id_(page_id)
{}

buffer_flush_page_op::buffer_flush_page_op(
    int fd,
    page_id_t page_id,
    callback_type complete_func)
    : async_task(complete_func)
    , fd_(fd)
    , page_id_(page_id)
{}

buffer_checkpoint_op::buffer_checkpoint_op(
    callback_type complete_func,
    size_t max_pages)
    : async_task(complete_func)
    , max_pages_(max_pages)
{}

buffer_page_guard::~buffer_page_guard() { reset(); }

buffer_page_guard::buffer_page_guard(buffer_page_guard &&other) noexcept
    : manager_(other.manager_)
    , frame_(other.frame_)
{
    other.manager_ = nullptr;
    other.frame_ = nullptr;
}

buffer_page_guard &
buffer_page_guard::operator=(buffer_page_guard &&other) noexcept
{
    if (this == &other) return *this;
    reset();
    manager_ = other.manager_;
    frame_ = other.frame_;
    other.manager_ = nullptr;
    other.frame_ = nullptr;
    return *this;
}

void buffer_page_guard::reset(buffer_manager *manager, buffer_frame *frame)
{
    reset();
    manager_ = manager;
    frame_ = frame;
}

void buffer_page_guard::reset()
{
    if (manager_ != nullptr && frame_ != nullptr)
        (void) manager_->unfix_page(*frame_);
    manager_ = nullptr;
    frame_ = nullptr;
}

class buffer_manager::page_read_task : public wf::io::uring_task
{
  private:
    buffer_manager *manager_;
    buffer_fix_page_op *op_;
    buffer_frame *frame_;
    size_t bytes_done_ = 0;

  public:
    page_read_task(
        buffer_manager *manager,
        buffer_fix_page_op *op,
        buffer_frame *frame)
        : uring_task(
              &page_read_task::do_complete,
              &page_read_task::do_prepare,
              &page_read_task::do_perform)
        , manager_(manager)
        , op_(op)
        , frame_(frame)
    {}

  private:
    static void do_prepare(wf::io::uring_task *base, ::io_uring_sqe *sqe)
    {
        page_read_task *self = static_cast<page_read_task *>(base);
        off_t offset = page_offset(self->op_->page_id()) +
                       static_cast<off_t>(self->bytes_done_);
        ::io_uring_prep_read(
            sqe,
            self->op_->fd(),
            self->frame_->data() + self->bytes_done_,
            kPageSize - self->bytes_done_,
            offset);
    }

    static bool do_perform(wf::io::uring_task *, bool after) { return after; }

    static void do_complete(void *owner, wf::io::async_task *base, void *result)
    {
        page_read_task *self = static_cast<page_read_task *>(base);
        if (owner == nullptr) {
            delete self;
            return;
        }

        error_info err = wf::io::ptr_to_info(result);
        if (err != utils::OK) {
            self->manager_->finish_fix_read(*self->op_, *self->frame_, err);
            delete self;
            return;
        }

        if (self->bytes_transferred_ == 0) {
            ::memset(
                self->frame_->data() + self->bytes_done_,
                0,
                kPageSize - self->bytes_done_);
            self->manager_->finish_fix_read(
                *self->op_, *self->frame_, utils::OK);
            delete self;
            return;
        }

        self->bytes_done_ += self->bytes_transferred_;
        if (self->bytes_done_ >= kPageSize) {
            self->manager_->finish_fix_read(
                *self->op_, *self->frame_, utils::OK);
            delete self;
            return;
        }

        self->manager_->uring_service_->async_request(self);
    }
};

class buffer_manager::page_write_task : public wf::io::uring_task
{
  public:
    enum class purpose
    {
        victim_then_read,
        flush_page,
        checkpoint,
    };

  private:
    buffer_manager *manager_;
    wf::io::async_task *op_;
    buffer_frame *frame_;
    purpose purpose_;
    buffer_page_id page_id_;
    size_t bytes_done_ = 0;

  public:
    page_write_task(
        buffer_manager *manager,
        wf::io::async_task *op,
        buffer_frame *frame,
        purpose task_purpose)
        : uring_task(
              &page_write_task::do_complete,
              &page_write_task::do_prepare,
              &page_write_task::do_perform)
        , manager_(manager)
        , op_(op)
        , frame_(frame)
        , purpose_(task_purpose)
        , page_id_(frame->page_id_)
    {}

  private:
    static void do_prepare(wf::io::uring_task *base, ::io_uring_sqe *sqe)
    {
        page_write_task *self = static_cast<page_write_task *>(base);
        off_t offset = page_offset(self->page_id_.page_id) +
                       static_cast<off_t>(self->bytes_done_);
        ::io_uring_prep_write(
            sqe,
            self->page_id_.fd,
            self->frame_->data() + self->bytes_done_,
            kPageSize - self->bytes_done_,
            offset);
    }

    static bool do_perform(wf::io::uring_task *, bool after) { return after; }

    static void do_complete(void *owner, wf::io::async_task *base, void *result)
    {
        page_write_task *self = static_cast<page_write_task *>(base);
        if (owner == nullptr) {
            delete self;
            return;
        }

        error_info err = wf::io::ptr_to_info(result);
        if (err != utils::OK) {
            self->finish(err);
            delete self;
            return;
        }

        if (self->bytes_transferred_ == 0) {
            self->finish(utils::system_errors::system_EIO);
            delete self;
            return;
        }

        self->bytes_done_ += self->bytes_transferred_;
        if (self->bytes_done_ >= kPageSize) {
            self->finish(utils::OK);
            delete self;
            return;
        }

        self->manager_->uring_service_->async_request(self);
    }

    void finish(error_info result)
    {
        switch (purpose_) {
        case purpose::victim_then_read:
            manager_->finish_victim_write(
                *static_cast<buffer_fix_page_op *>(op_), *frame_, result);
            break;
        case purpose::flush_page:
            manager_->finish_flush_write(
                *static_cast<buffer_flush_page_op *>(op_), *frame_, result);
            break;
        case purpose::checkpoint:
            manager_->finish_checkpoint_write(
                *static_cast<buffer_checkpoint_op *>(op_), *frame_, result);
            break;
        }
    }
};

buffer_manager::buffer_manager(
    size_t capacity,
    wf::io::io_uring_service *uring_service)
    : uring_service_(uring_service)
{
    frames_.reserve(capacity);
    for (size_t i = 0; i < capacity; ++i) {
        frames_.push_back(std::unique_ptr<buffer_frame>(new buffer_frame(i)));
        if (frames_.back()->init_error() != utils::OK &&
            init_error_ == utils::OK)
            init_error_ = frames_.back()->init_error();
        idle_list_.push_back(frames_.back().get());
    }
}

buffer_manager::~buffer_manager()
{
    if (uring_service_ == nullptr) (void) checkpoint();
}

size_t buffer_manager::capacity() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return frames_.size();
}

size_t buffer_manager::idle_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return idle_list_.size();
}

size_t buffer_manager::lru_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return lru_list_.size();
}

size_t buffer_manager::dirty_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return dirty_list_.size();
}

size_t buffer_manager::fix_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    size_t count = 0;
    for (const std::unique_ptr<buffer_frame> &frame : frames_)
        if (frame->state_ == buffer_frame::queue_state::fix) ++count;
    return count;
}

size_t buffer_manager::cached_count() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return frame_table_.size();
}

error_info
buffer_manager::fix_page(int fd, page_id_t page_id, buffer_page_guard &guard)
{
    guard.reset();
    if (init_error_ != utils::OK) return init_error_;

    std::lock_guard<std::mutex> lock(mutex_);
    buffer_page_id id{fd, page_id};
    // 在frame中寻找绑定了这个页面的frame
    auto found = frame_table_.find(id);
    if (found != frame_table_.end()) {
        // 命中逻辑
        buffer_frame *frame = found->second.frame;
        // 如果正在IO，返回EBUSY
        if (frame->io_pending_) return utils::system_errors::system_EBUSY;
        // 如果位于LRU中，移除LRU
        if (frame->in_lru_) leave_lru(*frame);
        frame->state_ = buffer_frame::queue_state::fix;
        ++frame->pin_count_;
        guard.reset(this, frame);
        return utils::OK;
    }

    buffer_frame *frame = nullptr;
    error_info err = acquire_frame(frame);
    if (err != utils::OK) return err;

    err = read_page(fd, page_id, *frame);
    if (err != utils::OK) {
        make_idle(*frame);
        return err;
    }

    bind_frame(*frame, fd, page_id);
    frame->pin_count_ = 1;
    frame->state_ = buffer_frame::queue_state::fix;
    frame_table_[id] = frame_table_entry{frame};
    guard.reset(this, frame);
    return utils::OK;
}

error_info buffer_manager::new_memory_page(buffer_page_guard &guard)
{
    guard.reset();
    if (init_error_ != utils::OK) return init_error_;

    std::lock_guard<std::mutex> lock(mutex_);
    buffer_frame *frame = nullptr;
    error_info err = acquire_frame(frame);
    if (err != utils::OK) return err;

    frame->reset_page();
    frame->has_page_id_ = false;
    frame->memory_page_ = true;
    frame->dirty_ = false;
    frame->pin_count_ = 1;
    frame->state_ = buffer_frame::queue_state::fix;
    guard.reset(this, frame);
    return utils::OK;
}

error_info buffer_manager::mark_dirty(buffer_frame &frame)
{
    std::lock_guard<std::mutex> lock(mutex_);
    if (!frame.has_page_id_) return utils::system_errors::system_EINVAL;
    if (frame.io_pending_) return utils::system_errors::system_EBUSY;
    mark_frame_dirty(frame);
    return utils::OK;
}

error_info buffer_manager::unfix_page(buffer_frame &frame)
{
    std::lock_guard<std::mutex> lock(mutex_);
    return unfix_guard_frame(frame);
}

error_info buffer_manager::flush_page(int fd, page_id_t page_id)
{
    std::lock_guard<std::mutex> lock(mutex_);
    auto found = frame_table_.find(buffer_page_id{fd, page_id});
    if (found == frame_table_.end()) return utils::system_errors::system_ENOENT;
    if (found->second.frame->io_pending_)
        return utils::system_errors::system_EBUSY;
    return flush_frame(*found->second.frame);
}

// 将数目在 max_pages 以内的脏页写回
error_info buffer_manager::checkpoint(size_t max_pages)
{
    std::lock_guard<std::mutex> lock(mutex_);
    size_t flushed = 0;
    auto it = dirty_list_.begin();
    while (it != dirty_list_.end() && (max_pages == 0 || flushed < max_pages)) {
        buffer_frame *frame = *it;
        ++it;
        if (frame->io_pending_) return utils::system_errors::system_EBUSY;
        error_info err = flush_frame(*frame);
        if (err != utils::OK) return err;
        ++flushed;
    }
    return utils::OK;
}

// 给即将加载的新页面找一个可用的 frame
error_info buffer_manager::acquire_frame(buffer_frame *&frame)
{
    if (!idle_list_.empty()) {
        frame = idle_list_.front();
        idle_list_.pop_front();
        frame->state_ = buffer_frame::queue_state::fix;
        return utils::OK;
    }

    if (lru_list_.empty()) return utils::system_errors::system_ENOSPC;

    // 淘汰最近最少使用的页面
    frame = lru_list_.back();
    // 写回磁盘
    error_info err = flush_frame(*frame);
    if (err != utils::OK) return err;

    leave_lru(*frame);
    if (frame->has_page_id_) frame_table_.erase(frame->page_id_);
    leave_dirty(*frame);
    make_idle(*frame);
    idle_list_.pop_front();
    frame->state_ = buffer_frame::queue_state::fix;
    return utils::OK;
}

// 把磁盘文件里的指定 page 读到某个 buffer frame 的内存里
error_info
buffer_manager::read_page(int fd, page_id_t page_id, buffer_frame &frame)
{
    if (frame.data() == nullptr) return utils::system_errors::system_ENOMEM;
    frame.reset_page(); // 清零 frame
    size_t bytes_read = 0;
    off_t offset = page_offset(page_id); // page_id * kPageSize

    while (bytes_read < kPageSize) {
        // 使用 pread 读指定偏移量
        ssize_t rc = ::pread(
            fd,
            frame.data() + bytes_read,
            kPageSize - bytes_read,
            offset + static_cast<off_t>(bytes_read));
        if (rc < 0) {
            if (errno == EINTR) continue;
            return errno_error();
        }
        if (rc == 0) break; // 遇到 EOF 就停止
        bytes_read += static_cast<size_t>(rc);
    }

    // 没读到的部分补 0 到 kPageSize 大小
    if (bytes_read < kPageSize)
        ::memset(frame.data() + bytes_read, 0, kPageSize - bytes_read);
    return utils::OK;
}

// 把 buffer frame 的内存里的数据写回对应的磁盘文件
error_info buffer_manager::write_page(buffer_frame &frame)
{
    if (!frame.has_page_id_) return utils::system_errors::system_EINVAL;
    if (frame.data() == nullptr) return utils::system_errors::system_ENOMEM;

    size_t bytes_written = 0;
    off_t offset = page_offset(frame.page_id_.page_id);
    while (bytes_written < kPageSize) {
        ssize_t rc = ::pwrite(
            frame.page_id_.fd,
            frame.data() + bytes_written,
            kPageSize - bytes_written,
            offset + static_cast<off_t>(bytes_written));
        if (rc < 0) {
            if (errno == EINTR) continue;
            return errno_error();
        }
        if (rc == 0) return utils::system_errors::system_EIO;
        bytes_written += static_cast<size_t>(rc);
    }
    return utils::OK;
}

// 尝试把内存里的脏页数据写回对应的磁盘文件
error_info buffer_manager::flush_frame(buffer_frame &frame)
{
    if (!frame.dirty_) return utils::OK; // 不是脏页，直接返回
    // 正在IO，直接返回
    if (frame.io_pending_) return utils::system_errors::system_EBUSY;
    error_info err = write_page(frame);
    if (err != utils::OK) return err;
    frame.dirty_ = false;
    leave_dirty(frame);
    return utils::OK;
}

// 将页面绑定到对应的frame中
void buffer_manager::bind_frame(buffer_frame &frame, int fd, page_id_t page_id)
{
    frame.page_id_ = buffer_page_id{fd, page_id};
    frame.has_page_id_ = true;
    frame.memory_page_ = false;
    frame.dirty_ = false;
}

// 将页面设置为可用
void buffer_manager::make_idle(buffer_frame &frame)
{
    leave_lru(frame);
    leave_dirty(frame);
    if (frame.has_page_id_) frame_table_.erase(frame.page_id_);
    frame.has_page_id_ = false;
    frame.memory_page_ = false;
    frame.dirty_ = false;
    frame.io_pending_ = false;
    frame.pin_count_ = 0;
    frame.state_ = buffer_frame::queue_state::idle;
    frame.reset_page();
    idle_list_.push_front(&frame);
}

void buffer_manager::leave_lru(buffer_frame &frame)
{
    if (!frame.in_lru_) return;
    lru_list_.erase(frame.lru_it_);
    frame.in_lru_ = false;
}

void buffer_manager::enter_lru_front(buffer_frame &frame)
{
    if (frame.in_lru_) lru_list_.erase(frame.lru_it_);
    lru_list_.push_front(&frame);
    frame.lru_it_ = lru_list_.begin();
    frame.in_lru_ = true;
    frame.state_ = buffer_frame::queue_state::lru;
}

void buffer_manager::leave_dirty(buffer_frame &frame)
{
    if (!frame.in_dirty_) return;
    dirty_list_.erase(frame.dirty_it_);
    frame.in_dirty_ = false;
}

void buffer_manager::mark_frame_dirty(buffer_frame &frame)
{
    frame.dirty_ = true;
    if (frame.in_dirty_) return;
    dirty_list_.push_back(&frame);
    frame.dirty_it_ = --dirty_list_.end();
    frame.in_dirty_ = true;
}

error_info buffer_manager::unfix_guard_frame(buffer_frame &frame)
{
    if (frame.pin_count_ == 0) return utils::system_errors::system_EINVAL;
    --frame.pin_count_;
    if (frame.pin_count_ != 0) return utils::OK;
    if (frame.io_pending_) {
        frame.state_ = buffer_frame::queue_state::fix;
        return utils::OK;
    }
    if (frame.has_page_id_ && !frame.memory_page_)
        enter_lru_front(frame);
    else
        frame.state_ = buffer_frame::queue_state::fix;
    return utils::OK;
}

void buffer_manager::complete_async(wf::io::async_task &op, error_info result)
{
    op.result_ = result;
    op.complete(this, wf::io::info_to_ptr(result));
}

// 异步固定页面
wf::io::channel_task::status
buffer_manager::async_fix_page(buffer_fix_page_op &op)
{
    op.guard_.reset();
    if (init_error_ != utils::OK) {
        complete_async(op, init_error_);
        return wf::io::channel_task::done;
    }
    if (uring_service_ == nullptr) {
        complete_async(op, utils::system_errors::system_EINVAL);
        return wf::io::channel_task::done;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    buffer_page_id id{op.fd(), op.page_id()};
    auto found = frame_table_.find(id);
    // 在内存中时不需要异步 I/O
    if (found != frame_table_.end()) {
        buffer_frame *frame = found->second.frame;
        // 判断是否正在写，是则返回 EBUSY 退出
        if (frame->io_pending_) {
            lock.unlock();
            complete_async(op, utils::system_errors::system_EBUSY);
            return wf::io::channel_task::done;
        }
        if (frame->in_lru_) leave_lru(*frame);
        frame->state_ = buffer_frame::queue_state::fix;
        ++frame->pin_count_;
        op.guard_.reset(this, frame);
        lock.unlock();
        complete_async(op, utils::OK);
        return wf::io::channel_task::done;
    }

    buffer_frame *frame = nullptr;
    if (!idle_list_.empty()) {
        frame = idle_list_.front();
        idle_list_.pop_front();
        // 先绑定
        bind_frame(*frame, op.fd(), op.page_id());
        frame->pin_count_ = 0;
        frame->state_ = buffer_frame::queue_state::fix;
        // 设置IO标记为true
        frame->io_pending_ = true;
        frame_table_[id] = frame_table_entry{frame};
        frame->reset_page();
        lock.unlock();
        // 最后实际发起异步IO
        return start_page_read(op, *frame);
    }

    if (lru_list_.empty()) {
        lock.unlock();
        complete_async(op, utils::system_errors::system_ENOSPC);
        return wf::io::channel_task::done;
    }

    frame = lru_list_.back();
    leave_lru(*frame);
    frame->state_ = buffer_frame::queue_state::fix;
    frame->io_pending_ = true;

    if (frame->dirty_) {
        frame_table_[id] = frame_table_entry{frame};
        lock.unlock();
        // 把脏页写回磁盘
        return start_victim_write_then_read(op, *frame);
    }

    if (frame->has_page_id_) frame_table_.erase(frame->page_id_);
    bind_frame(*frame, op.fd(), op.page_id());
    frame->pin_count_ = 0;
    frame_table_[id] = frame_table_entry{frame};
    frame->reset_page();
    lock.unlock();
    return start_page_read(op, *frame);
}

wf::io::channel_task::status
buffer_manager::async_flush_page(buffer_flush_page_op &op)
{
    if (init_error_ != utils::OK) {
        complete_async(op, init_error_);
        return wf::io::channel_task::done;
    }
    if (uring_service_ == nullptr) {
        complete_async(op, utils::system_errors::system_EINVAL);
        return wf::io::channel_task::done;
    }

    std::unique_lock<std::mutex> lock(mutex_);
    auto found = frame_table_.find(buffer_page_id{op.fd(), op.page_id()});
    if (found == frame_table_.end()) {
        lock.unlock();
        complete_async(op, utils::system_errors::system_ENOENT);
        return wf::io::channel_task::done;
    }

    buffer_frame *frame = found->second.frame;
    if (frame->io_pending_) {
        lock.unlock();
        complete_async(op, utils::system_errors::system_EBUSY);
        return wf::io::channel_task::done;
    }
    if (!frame->dirty_) {
        lock.unlock();
        complete_async(op, utils::OK);
        return wf::io::channel_task::done;
    }
    if (frame->pin_count_ != 0) {
        lock.unlock();
        complete_async(op, utils::system_errors::system_EBUSY);
        return wf::io::channel_task::done;
    }

    if (frame->in_lru_) leave_lru(*frame);
    frame->state_ = buffer_frame::queue_state::fix;
    frame->io_pending_ = true;
    lock.unlock();
    return start_flush_write(op, *frame);
}

wf::io::channel_task::status
buffer_manager::async_checkpoint(buffer_checkpoint_op &op)
{
    op.flushed_pages_ = 0;
    if (init_error_ != utils::OK) {
        complete_async(op, init_error_);
        return wf::io::channel_task::done;
    }
    if (uring_service_ == nullptr) {
        complete_async(op, utils::system_errors::system_EINVAL);
        return wf::io::channel_task::done;
    }
    return continue_async_checkpoint(op);
}

wf::io::channel_task::status
buffer_manager::start_page_read(buffer_fix_page_op &op, buffer_frame &frame)
{
    page_read_task *task = new page_read_task(this, &op, &frame);
    return uring_service_->async_request(task);
}

wf::io::channel_task::status buffer_manager::start_victim_write_then_read(
    buffer_fix_page_op &op,
    buffer_frame &frame)
{
    page_write_task *task = new page_write_task(
        this, &op, &frame, page_write_task::purpose::victim_then_read);
    return uring_service_->async_request(task);
}

wf::io::channel_task::status
buffer_manager::start_flush_write(buffer_flush_page_op &op, buffer_frame &frame)
{
    page_write_task *task = new page_write_task(
        this, &op, &frame, page_write_task::purpose::flush_page);
    return uring_service_->async_request(task);
}

wf::io::channel_task::status buffer_manager::start_checkpoint_write(
    buffer_checkpoint_op &op,
    buffer_frame &frame)
{
    page_write_task *task = new page_write_task(
        this, &op, &frame, page_write_task::purpose::checkpoint);
    return uring_service_->async_request(task);
}

void buffer_manager::finish_fix_read(
    buffer_fix_page_op &op,
    buffer_frame &frame,
    error_info result)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (result != utils::OK) {
        make_idle(frame);
        lock.unlock();
        complete_async(op, result);
        return;
    }

    frame.io_pending_ = false;
    frame.pin_count_ = 1;
    frame.state_ = buffer_frame::queue_state::fix;
    op.guard_.reset(this, &frame);
    lock.unlock();
    complete_async(op, utils::OK);
}

void buffer_manager::finish_victim_write(
    buffer_fix_page_op &op,
    buffer_frame &frame,
    error_info result)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (result != utils::OK) {
        frame_table_.erase(buffer_page_id{op.fd(), op.page_id()});
        frame.io_pending_ = false;
        if (frame.pin_count_ == 0 && frame.has_page_id_ && !frame.memory_page_)
            enter_lru_front(frame);
        lock.unlock();
        complete_async(op, result);
        return;
    }

    if (frame.has_page_id_) frame_table_.erase(frame.page_id_);
    frame.dirty_ = false;
    leave_dirty(frame);
    bind_frame(frame, op.fd(), op.page_id());
    frame.pin_count_ = 0;
    frame.io_pending_ = true;
    frame_table_[buffer_page_id{op.fd(), op.page_id()}] =
        frame_table_entry{&frame};
    frame.reset_page();
    lock.unlock();
    start_page_read(op, frame);
}

void buffer_manager::finish_flush_write(
    buffer_flush_page_op &op,
    buffer_frame &frame,
    error_info result)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (result == utils::OK) {
        frame.dirty_ = false;
        leave_dirty(frame);
    }
    frame.io_pending_ = false;
    if (frame.pin_count_ == 0 && frame.has_page_id_ && !frame.memory_page_)
        enter_lru_front(frame);
    lock.unlock();
    complete_async(op, result);
}

void buffer_manager::finish_checkpoint_write(
    buffer_checkpoint_op &op,
    buffer_frame &frame,
    error_info result)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (result == utils::OK) {
        frame.dirty_ = false;
        leave_dirty(frame);
        ++op.flushed_pages_;
    }
    frame.io_pending_ = false;
    if (frame.pin_count_ == 0 && frame.has_page_id_ && !frame.memory_page_)
        enter_lru_front(frame);
    lock.unlock();

    if (result != utils::OK) {
        complete_async(op, result);
        return;
    }
    continue_async_checkpoint(op);
}

wf::io::channel_task::status
buffer_manager::continue_async_checkpoint(buffer_checkpoint_op &op)
{
    std::unique_lock<std::mutex> lock(mutex_);
    if (op.max_pages_ != 0 && op.flushed_pages_ >= op.max_pages_) {
        lock.unlock();
        complete_async(op, utils::OK);
        return wf::io::channel_task::done;
    }

    buffer_frame *pending = nullptr;
    for (buffer_frame *frame : dirty_list_) {
        if (frame->io_pending_) {
            pending = frame;
            continue;
        }
        if (frame->pin_count_ != 0) {
            lock.unlock();
            complete_async(op, utils::system_errors::system_EBUSY);
            return wf::io::channel_task::done;
        }
        if (frame->in_lru_) leave_lru(*frame);
        frame->state_ = buffer_frame::queue_state::fix;
        frame->io_pending_ = true;
        lock.unlock();
        return start_checkpoint_write(op, *frame);
    }

    lock.unlock();
    complete_async(
        op,
        pending == nullptr ? utils::OK : utils::system_errors::system_EBUSY);
    return wf::io::channel_task::done;
}

} // namespace wf::storage
