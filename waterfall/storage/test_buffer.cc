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
#include <string>
#include <unistd.h>

#include <gtest/gtest.h>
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

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
