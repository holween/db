////
// @file test_buffer.cc
// @brief
// 测试buffer管理层
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include <array>
#include <cstdlib>
#include <cstring>
#include <sys/resource.h>
#include <string>
#include <unistd.h>

#include <gtest/gtest.h>
#include <liburing.h>
#include <waterfall/io/error.h>
#include <waterfall/io/reactor.h>
#include <waterfall/io/scheduler.h>
#include <waterfall/io/service.h>
#include <waterfall/io/thread_pool.h>
#include <waterfall/io/timer.h>
#include <waterfall/io/uring.h>
#include <waterfall/utils/system_errors.h>

#include "buffer.h"

namespace wf::storage {

namespace {

class temp_file
{
  private:
    int fd_ = -1;
    std::string path_;

  public:
    temp_file()
    {
        std::array<char, 64> path{"/tmp/wf-buffer-test-XXXXXX"};
        fd_ = ::mkstemp(path.data());
        path_ = path.data();
    }

    ~temp_file()
    {
        if (fd_ >= 0) (void) ::close(fd_);
        if (!path_.empty()) (void) ::unlink(path_.c_str());
    }

    int fd() const { return fd_; }
};

void fill_page(unsigned char *page, unsigned char value)
{
    ::memset(page, value, kPageSize);
}

void expect_disk_page_byte(int fd, page_id_t page_id, unsigned char value)
{
    unsigned char byte = 0;
    ASSERT_EQ(
        ::pread(
            fd,
            &byte,
            sizeof(byte),
            static_cast<off_t>(page_id) * static_cast<off_t>(kPageSize)),
        static_cast<ssize_t>(sizeof(byte)));
    EXPECT_EQ(byte, value);
}

bool io_uring_available()
{
    ::io_uring ring;
    int ret =
        ::io_uring_queue_init(wf::io::io_uring_service::ring_size, &ring, 0);
    if (ret != 0) return false;
    ::io_uring_queue_exit(&ring);
    return true;
}

class memlock_limit_guard
{
  private:
    ::rlimit old_limit_{};
    bool active_ = false;

  public:
    ~memlock_limit_guard()
    {
        if (active_) (void) ::setrlimit(RLIMIT_MEMLOCK, &old_limit_);
    }

    bool set_soft_limit(::rlim_t soft_limit)
    {
        if (::getrlimit(RLIMIT_MEMLOCK, &old_limit_) != 0) return false;
        ::rlimit new_limit = old_limit_;
        new_limit.rlim_cur = soft_limit;
        if (::setrlimit(RLIMIT_MEMLOCK, &new_limit) != 0) return false;
        active_ = true;
        return true;
    }
};

} // namespace

TEST(BufferManagerTest, StartsWithAllFramesIdle)
{
    buffer_manager manager(3);

    EXPECT_EQ(manager.capacity(), 3);
    EXPECT_EQ(manager.idle_count(), 3);
    EXPECT_EQ(manager.lru_count(), 0);
    EXPECT_EQ(manager.dirty_count(), 0);
    EXPECT_EQ(manager.fix_count(), 0);
    EXPECT_EQ(manager.cached_count(), 0);
}

TEST(BufferManagerTest, MlockFailureDoesNotFailFrameAllocation)
{
    memlock_limit_guard limit_guard;
    if (!limit_guard.set_soft_limit(0))
        GTEST_SKIP() << "unable to lower RLIMIT_MEMLOCK";

    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(3);

    buffer_page_guard page;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page), utils::OK);
    ASSERT_TRUE(page.valid());
    fill_page(page.data(), 0x7b);
    ASSERT_EQ(manager.mark_dirty(*page), utils::OK);
    page.reset();
    ASSERT_EQ(manager.checkpoint(), utils::OK);
    expect_disk_page_byte(file.fd(), 1, 0x7b);
}

TEST(BufferManagerTest, RepeatedFixHitsSameFrameAndMaintainsPinCount)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2);

    buffer_page_guard first;
    ASSERT_EQ(manager.fix_page(file.fd(), 7, first), utils::OK);
    buffer_frame *frame = first.get();
    ASSERT_NE(frame, nullptr);
    EXPECT_EQ(frame->pin_count(), 1);

    buffer_page_guard second;
    ASSERT_EQ(manager.fix_page(file.fd(), 7, second), utils::OK);
    EXPECT_EQ(second.get(), frame);
    EXPECT_EQ(frame->pin_count(), 2);
    EXPECT_EQ(manager.cached_count(), 1);

    first.reset();
    EXPECT_EQ(frame->pin_count(), 1);
    EXPECT_EQ(manager.lru_count(), 0);

    second.reset();
    EXPECT_EQ(frame->pin_count(), 0);
    EXPECT_TRUE(frame->is_lru());
    EXPECT_EQ(manager.lru_count(), 1);
}

TEST(BufferManagerTest, UnfixedPageReentersLruAndHitUsesHashLookup)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1);

    buffer_page_guard first;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, first), utils::OK);
    buffer_frame *frame = first.get();
    first.reset();
    ASSERT_EQ(manager.lru_count(), 1);

    buffer_page_guard second;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, second), utils::OK);
    EXPECT_EQ(second.get(), frame);
    EXPECT_EQ(manager.lru_count(), 0);
    EXPECT_EQ(second->pin_count(), 1);
}

TEST(BufferManagerTest, EvictsLeastRecentlyUsedTailFrame)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2);

    buffer_page_guard page1;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1), utils::OK);
    buffer_frame *page1_frame = page1.get();
    page1.reset();

    buffer_page_guard page2;
    ASSERT_EQ(manager.fix_page(file.fd(), 2, page2), utils::OK);
    buffer_frame *page2_frame = page2.get();
    page2.reset();

    buffer_page_guard page1_again;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1_again), utils::OK);
    EXPECT_EQ(page1_again.get(), page1_frame);
    page1_again.reset();

    buffer_page_guard page3;
    ASSERT_EQ(manager.fix_page(file.fd(), 3, page3), utils::OK);
    EXPECT_EQ(page3.get(), page2_frame);
    EXPECT_EQ(page3->page_id().page_id, 3);
}

TEST(BufferManagerTest, DirtyVictimIsWrittenBeforeEviction)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1);

    buffer_page_guard page1;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1), utils::OK);
    fill_page(page1.data(), 0x5a);
    ASSERT_EQ(manager.mark_dirty(*page1), utils::OK);
    page1.reset();

    buffer_page_guard page2;
    ASSERT_EQ(manager.fix_page(file.fd(), 2, page2), utils::OK);
    expect_disk_page_byte(file.fd(), 1, 0x5a);
}

TEST(BufferManagerTest, CleanVictimDoesNotWriteModifiedMemory)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1);

    buffer_page_guard page1;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1), utils::OK);
    fill_page(page1.data(), 0xa5);
    page1.reset();

    buffer_page_guard page2;
    ASSERT_EQ(manager.fix_page(file.fd(), 2, page2), utils::OK);
    page2.reset();

    buffer_page_guard page1_again;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1_again), utils::OK);
    EXPECT_EQ(page1_again.data()[0], 0);
}

TEST(BufferManagerTest, ReturnsNoSpaceWhenEveryFrameIsPinned)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1);

    buffer_page_guard page1;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1), utils::OK);

    buffer_page_guard page2;
    EXPECT_EQ(
        manager.fix_page(file.fd(), 2, page2),
        utils::system_errors::system_ENOSPC);
    EXPECT_FALSE(page2.valid());
}

TEST(BufferManagerTest, MemoryPageIsUnboundFixedAndNotEvictable)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1);

    buffer_page_guard memory;
    ASSERT_EQ(manager.new_memory_page(memory), utils::OK);
    ASSERT_TRUE(memory.valid());
    EXPECT_FALSE(memory->has_page_id());
    EXPECT_TRUE(memory->is_memory_page());
    EXPECT_EQ(manager.cached_count(), 0);
    EXPECT_EQ(manager.lru_count(), 0);
    EXPECT_EQ(manager.mark_dirty(*memory), utils::system_errors::system_EINVAL);
    memory.reset();

    EXPECT_EQ(manager.fix_count(), 1);
    buffer_page_guard page;
    EXPECT_EQ(
        manager.fix_page(file.fd(), 1, page),
        utils::system_errors::system_ENOSPC);
}

TEST(BufferManagerTest, CheckpointFlushesAllOrLimitedDirtyPages)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2);

    buffer_page_guard page1;
    ASSERT_EQ(manager.fix_page(file.fd(), 1, page1), utils::OK);
    fill_page(page1.data(), 0x11);
    ASSERT_EQ(manager.mark_dirty(*page1), utils::OK);
    page1.reset();

    buffer_page_guard page2;
    ASSERT_EQ(manager.fix_page(file.fd(), 2, page2), utils::OK);
    fill_page(page2.data(), 0x22);
    ASSERT_EQ(manager.mark_dirty(*page2), utils::OK);
    page2.reset();

    ASSERT_EQ(manager.checkpoint(1), utils::OK);
    EXPECT_EQ(manager.dirty_count(), 1);
    expect_disk_page_byte(file.fd(), 1, 0x11);

    ASSERT_EQ(manager.checkpoint(), utils::OK);
    EXPECT_EQ(manager.dirty_count(), 0);
    expect_disk_page_byte(file.fd(), 2, 0x22);
}

class BufferAsyncTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        if (!io_uring_available())
            GTEST_SKIP() << "io_uring is unavailable in this environment";

        registry_ = std::make_unique<wf::io::service_registry>();
        thread_pool_ = registry_->use_service<wf::io::thread_pool>();
        ASSERT_NE(thread_pool_, nullptr);
        scheduler_ =
            registry_->use_service<wf::io::scheduler_service>(registry_.get());
        ASSERT_NE(scheduler_, nullptr);
        ASSERT_NE(registry_->has_service<wf::io::reactor_service>(), nullptr);
        ASSERT_NE(
            registry_->has_service<wf::io::system_timer_service>(),
            nullptr);
        uring_service_ =
            registry_->use_service<wf::io::io_uring_service>(registry_.get());
        ASSERT_NE(uring_service_, nullptr);
    }

    void TearDown() override
    {
        if (registry_) {
            registry_->shutdown_services();
            registry_.reset();
        }
    }

    void run_until_stop()
    {
        scheduler_->restart();
        for (unsigned short i = 0; i < 2; ++i)
            ASSERT_EQ(
                thread_pool_->execute([this, i]() { scheduler_->run(i); }),
                utils::OK);
        thread_pool_->join_all();
    }

    struct async_fix : buffer_fix_page_op
    {
        wf::io::scheduler_service *scheduler;
        bool done = false;

        async_fix(
            wf::io::scheduler_service *s,
            int fd,
            page_id_t page_id)
            : buffer_fix_page_op(fd, page_id, &async_fix::complete)
            , scheduler(s)
        {}

        static void complete(void *, wf::io::async_task *base, void *result)
        {
            async_fix *self = static_cast<async_fix *>(base);
            self->result_ = wf::io::ptr_to_info(result);
            self->done = true;
            if (self->scheduler != nullptr) self->scheduler->stop();
        }
    };

    struct async_flush : buffer_flush_page_op
    {
        wf::io::scheduler_service *scheduler;
        bool done = false;

        async_flush(
            wf::io::scheduler_service *s,
            int fd,
            page_id_t page_id)
            : buffer_flush_page_op(fd, page_id, &async_flush::complete)
            , scheduler(s)
        {}

        static void complete(void *, wf::io::async_task *base, void *result)
        {
            async_flush *self = static_cast<async_flush *>(base);
            self->result_ = wf::io::ptr_to_info(result);
            self->done = true;
            if (self->scheduler != nullptr) self->scheduler->stop();
        }
    };

    struct async_checkpoint : buffer_checkpoint_op
    {
        wf::io::scheduler_service *scheduler;
        bool done = false;

        async_checkpoint(wf::io::scheduler_service *s, size_t max_pages = 0)
            : buffer_checkpoint_op(&async_checkpoint::complete, max_pages)
            , scheduler(s)
        {}

        static void complete(void *, wf::io::async_task *base, void *result)
        {
            async_checkpoint *self = static_cast<async_checkpoint *>(base);
            self->result_ = wf::io::ptr_to_info(result);
            self->done = true;
            if (self->scheduler != nullptr) self->scheduler->stop();
        }
    };

    std::unique_ptr<wf::io::service_registry> registry_;
    wf::io::scheduler_service *scheduler_ = nullptr;
    wf::io::thread_pool *thread_pool_ = nullptr;
    wf::io::io_uring_service *uring_service_ = nullptr;
};

TEST_F(BufferAsyncTest, AsyncFixMissShortReadZeroFillAndHit)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2, uring_service_);

    async_fix miss(scheduler_, file.fd(), 7);
    ASSERT_EQ(
        manager.async_fix_page(miss),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_TRUE(miss.done);
    ASSERT_EQ(miss.result_, utils::OK);
    ASSERT_TRUE(miss.guard().valid());
    EXPECT_EQ(miss.data()[0], 0);
    EXPECT_EQ(miss.data()[kPageSize - 1], 0);

    async_fix hit(scheduler_, file.fd(), 7);
    ASSERT_EQ(manager.async_fix_page(hit), wf::io::channel_task::done);
    ASSERT_TRUE(hit.done);
    ASSERT_EQ(hit.result_, utils::OK);
    EXPECT_EQ(hit.frame(), miss.frame());
    EXPECT_EQ(hit.frame()->pin_count(), 2);
}

TEST_F(BufferAsyncTest, DuplicateAsyncFixWhileLoadingReturnsBusy)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1, uring_service_);

    async_fix loading(scheduler_, file.fd(), 3);
    ASSERT_EQ(
        manager.async_fix_page(loading),
        wf::io::channel_task::not_done);

    async_fix duplicate(nullptr, file.fd(), 3);
    ASSERT_EQ(
        manager.async_fix_page(duplicate),
        wf::io::channel_task::done);
    ASSERT_TRUE(duplicate.done);
    EXPECT_EQ(duplicate.result_, utils::system_errors::system_EBUSY);

    run_until_stop();
    ASSERT_TRUE(loading.done);
    EXPECT_EQ(loading.result_, utils::OK);
}

TEST_F(BufferAsyncTest, DuplicateAsyncFixDuringDirtyVictimWriteReturnsBusy)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2, uring_service_);

    async_fix page1(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_fix_page(page1),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page1.result_, utils::OK);
    fill_page(page1.data(), 0x31);
    ASSERT_EQ(manager.mark_dirty(*page1.frame()), utils::OK);
    page1.guard().reset();

    async_fix page2(scheduler_, file.fd(), 2);
    ASSERT_EQ(
        manager.async_fix_page(page2),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page2.result_, utils::OK);
    page2.guard().reset();

    async_fix first_target(scheduler_, file.fd(), 3);
    ASSERT_EQ(
        manager.async_fix_page(first_target),
        wf::io::channel_task::not_done);

    async_fix duplicate_target(nullptr, file.fd(), 3);
    ASSERT_EQ(
        manager.async_fix_page(duplicate_target),
        wf::io::channel_task::done);
    ASSERT_TRUE(duplicate_target.done);
    EXPECT_EQ(duplicate_target.result_, utils::system_errors::system_EBUSY);
    EXPECT_EQ(manager.cached_count(), 3);

    run_until_stop();
    ASSERT_TRUE(first_target.done);
    ASSERT_EQ(first_target.result_, utils::OK);
    EXPECT_EQ(manager.cached_count(), 2);
    expect_disk_page_byte(file.fd(), 1, 0x31);
}

TEST_F(BufferAsyncTest, AsyncDirtyVictimIsWrittenBeforeEviction)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1, uring_service_);

    async_fix page1(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_fix_page(page1),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page1.result_, utils::OK);
    fill_page(page1.data(), 0x5a);
    ASSERT_EQ(manager.mark_dirty(*page1.frame()), utils::OK);
    page1.guard().reset();

    async_fix page2(scheduler_, file.fd(), 2);
    ASSERT_EQ(
        manager.async_fix_page(page2),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_TRUE(page2.done);
    ASSERT_EQ(page2.result_, utils::OK);
    expect_disk_page_byte(file.fd(), 1, 0x5a);
}

TEST_F(BufferAsyncTest, AsyncFlushRejectsPinnedDirtyFrame)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1, uring_service_);

    async_fix page(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_fix_page(page),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page.result_, utils::OK);

    fill_page(page.data(), 0x44);
    ASSERT_EQ(manager.mark_dirty(*page.frame()), utils::OK);

    async_flush flush(nullptr, file.fd(), 1);
    ASSERT_EQ(
        manager.async_flush_page(flush),
        wf::io::channel_task::done);
    ASSERT_TRUE(flush.done);
    EXPECT_EQ(flush.result_, utils::system_errors::system_EBUSY);
    EXPECT_TRUE(page.frame()->is_dirty());
    EXPECT_EQ(page.frame()->pin_count(), 1);
}

TEST_F(BufferAsyncTest, AsyncCheckpointRejectsPinnedDirtyFrame)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(1, uring_service_);

    async_fix page(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_fix_page(page),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page.result_, utils::OK);

    fill_page(page.data(), 0x55);
    ASSERT_EQ(manager.mark_dirty(*page.frame()), utils::OK);

    async_checkpoint checkpoint(nullptr);
    ASSERT_EQ(
        manager.async_checkpoint(checkpoint),
        wf::io::channel_task::done);
    ASSERT_TRUE(checkpoint.done);
    EXPECT_EQ(checkpoint.result_, utils::system_errors::system_EBUSY);
    EXPECT_EQ(checkpoint.flushed_pages(), 0);
    EXPECT_TRUE(page.frame()->is_dirty());
    EXPECT_EQ(page.frame()->pin_count(), 1);
}

TEST_F(BufferAsyncTest, AsyncFlushAndCheckpointWriteDirtyPages)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    buffer_manager manager(2, uring_service_);

    async_fix page1(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_fix_page(page1),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page1.result_, utils::OK);
    fill_page(page1.data(), 0x11);
    ASSERT_EQ(manager.mark_dirty(*page1.frame()), utils::OK);
    page1.guard().reset();

    async_flush flush(scheduler_, file.fd(), 1);
    ASSERT_EQ(
        manager.async_flush_page(flush),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_TRUE(flush.done);
    ASSERT_EQ(flush.result_, utils::OK);
    EXPECT_EQ(manager.dirty_count(), 0);
    expect_disk_page_byte(file.fd(), 1, 0x11);

    async_fix page2(scheduler_, file.fd(), 2);
    ASSERT_EQ(
        manager.async_fix_page(page2),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_EQ(page2.result_, utils::OK);
    fill_page(page2.data(), 0x22);
    ASSERT_EQ(manager.mark_dirty(*page2.frame()), utils::OK);
    page2.guard().reset();

    async_checkpoint checkpoint(scheduler_, 1);
    ASSERT_EQ(
        manager.async_checkpoint(checkpoint),
        wf::io::channel_task::not_done);
    run_until_stop();
    ASSERT_TRUE(checkpoint.done);
    ASSERT_EQ(checkpoint.result_, utils::OK);
    EXPECT_EQ(checkpoint.flushed_pages(), 1);
    EXPECT_EQ(manager.dirty_count(), 0);
    expect_disk_page_byte(file.fd(), 2, 0x22);
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
