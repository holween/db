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
#include <unistd.h>
#include <waterfall/utils/system_errors.h>

namespace wf::storage {

namespace {

off_t page_offset(page_id_t page_id)
{
    return static_cast<off_t>(page_id) * static_cast<off_t>(kPageSize);
}

error_info errno_error()
{
    return utils::system_error(errno);
}

} // namespace

size_t buffer_page_id_hash::operator()(const buffer_page_id &id) const
{
    size_t fd_hash = std::hash<int>{}(id.fd);
    size_t page_hash = std::hash<page_id_t>{}(id.page_id);
    return fd_hash ^ (page_hash + 0x9e3779b97f4a7c15ULL + (fd_hash << 6) +
                      (fd_hash >> 2));
}

buffer_frame::buffer_frame(size_t id)
    : page_(new unsigned char[kPageSize])
    , frame_id(id)
{
    reset_page();
}

void buffer_frame::reset_page()
{
    ::memset(page_.get(), 0, kPageSize);
}

buffer_page_guard::~buffer_page_guard()
{
    reset();
}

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
        (void)manager_->unfix_page(*frame_);
    manager_ = nullptr;
    frame_ = nullptr;
}

buffer_manager::buffer_manager(size_t capacity)
{
    frames_.reserve(capacity);
    for (size_t i = 0; i < capacity; ++i)
    {
        frames_.push_back(std::unique_ptr<buffer_frame>(new buffer_frame(i)));
        idle_list_.push_back(frames_.back().get());
    }
}

buffer_manager::~buffer_manager()
{
    (void)checkpoint();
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

error_info buffer_manager::fix_page(
    int fd, page_id_t page_id, buffer_page_guard &guard)
{
    guard.reset();

    std::lock_guard<std::mutex> lock(mutex_);
    buffer_page_id id{fd, page_id};
    auto found = frame_table_.find(id);
    if (found != frame_table_.end())
    {
        buffer_frame *frame = found->second.frame;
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
    if (err != utils::OK)
    {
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
    return flush_frame(*found->second.frame);
}

error_info buffer_manager::checkpoint(size_t max_pages)
{
    std::lock_guard<std::mutex> lock(mutex_);
    size_t flushed = 0;
    auto it = dirty_list_.begin();
    while (it != dirty_list_.end() && (max_pages == 0 || flushed < max_pages))
    {
        buffer_frame *frame = *it;
        ++it;
        error_info err = flush_frame(*frame);
        if (err != utils::OK) return err;
        ++flushed;
    }
    return utils::OK;
}

error_info buffer_manager::acquire_frame(buffer_frame *&frame)
{
    if (!idle_list_.empty())
    {
        frame = idle_list_.front();
        idle_list_.pop_front();
        frame->state_ = buffer_frame::queue_state::fix;
        return utils::OK;
    }

    if (lru_list_.empty()) return utils::system_errors::system_ENOSPC;

    frame = lru_list_.back();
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

error_info
buffer_manager::read_page(int fd, page_id_t page_id, buffer_frame &frame)
{
    frame.reset_page();
    size_t bytes_read = 0;
    off_t offset = page_offset(page_id);

    while (bytes_read < kPageSize)
    {
        ssize_t rc = ::pread(
            fd,
            frame.data() + bytes_read,
            kPageSize - bytes_read,
            offset + static_cast<off_t>(bytes_read));
        if (rc < 0)
        {
            if (errno == EINTR) continue;
            return errno_error();
        }
        if (rc == 0) break;
        bytes_read += static_cast<size_t>(rc);
    }

    if (bytes_read < kPageSize)
        ::memset(frame.data() + bytes_read, 0, kPageSize - bytes_read);
    return utils::OK;
}

error_info buffer_manager::write_page(buffer_frame &frame)
{
    if (!frame.has_page_id_) return utils::system_errors::system_EINVAL;

    size_t bytes_written = 0;
    off_t offset = page_offset(frame.page_id_.page_id);
    while (bytes_written < kPageSize)
    {
        ssize_t rc = ::pwrite(
            frame.page_id_.fd,
            frame.data() + bytes_written,
            kPageSize - bytes_written,
            offset + static_cast<off_t>(bytes_written));
        if (rc < 0)
        {
            if (errno == EINTR) continue;
            return errno_error();
        }
        if (rc == 0) return utils::system_errors::system_EIO;
        bytes_written += static_cast<size_t>(rc);
    }
    return utils::OK;
}

error_info buffer_manager::flush_frame(buffer_frame &frame)
{
    if (!frame.dirty_) return utils::OK;
    error_info err = write_page(frame);
    if (err != utils::OK) return err;
    frame.dirty_ = false;
    leave_dirty(frame);
    return utils::OK;
}

void buffer_manager::bind_frame(
    buffer_frame &frame, int fd, page_id_t page_id)
{
    frame.page_id_ = buffer_page_id{fd, page_id};
    frame.has_page_id_ = true;
    frame.memory_page_ = false;
    frame.dirty_ = false;
}

void buffer_manager::make_idle(buffer_frame &frame)
{
    leave_lru(frame);
    leave_dirty(frame);
    frame.has_page_id_ = false;
    frame.memory_page_ = false;
    frame.dirty_ = false;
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
    if (frame.has_page_id_ && !frame.memory_page_)
        enter_lru_front(frame);
    else
        frame.state_ = buffer_frame::queue_state::fix;
    return utils::OK;
}

} // namespace wf::storage
