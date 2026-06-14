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
#include "page_common.h"

namespace wf::storage {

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
    enum class queue_state
    {
        idle,
        fix,
        lru,
    };

  private:
    friend class buffer_manager;

    std::unique_ptr<unsigned char[]> page_;
    buffer_page_id page_id_;
    bool has_page_id_ = false;
    bool memory_page_ = false;
    bool dirty_ = false;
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

    unsigned char *data() { return page_.get(); }
    const unsigned char *data() const { return page_.get(); }

    const buffer_page_id &page_id() const { return page_id_; }
    bool has_page_id() const { return has_page_id_; }
    bool is_memory_page() const { return memory_page_; }
    bool is_dirty() const { return dirty_; }
    size_t pin_count() const { return pin_count_; }
    queue_state state() const { return state_; }
    bool is_idle() const { return state_ == queue_state::idle; }
    bool is_fixed() const { return state_ == queue_state::fix; }
    bool is_lru() const { return state_ == queue_state::lru; }
    std::shared_mutex &latch() { return latch_; }
};

class buffer_manager;

class buffer_page_guard
{
  private:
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

class buffer_manager
{
  private:
    friend class buffer_page_guard;

    struct frame_table_entry
    {
        buffer_frame *frame = nullptr;
    };

    mutable std::mutex mutex_;
    std::vector<std::unique_ptr<buffer_frame>> frames_;
    std::list<buffer_frame *> idle_list_;
    std::list<buffer_frame *> lru_list_;
    std::list<buffer_frame *> dirty_list_;
    std::unordered_map<buffer_page_id, frame_table_entry, buffer_page_id_hash>
        frame_table_;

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

  public:
    explicit buffer_manager(size_t capacity);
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
};

} // namespace wf::storage
