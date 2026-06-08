////
// @file test_page_heap.cc
// @brief
// 测试heap页面
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include <string.h>
#include <gtest/gtest.h>
#include "page_heap.h"
#include "record.h"

namespace wf::storage {

namespace {

logical_tuple make_tuple(
    wf::utils::object_arena &arena,
    const char *key,
    const char *value)
{
    logical_tuple tuple{
        wf::utils::arena_allocator<wf::utils::char_slice>(&arena)};
    tuple.emplace_back(key);
    tuple.emplace_back(value);
    return tuple;
}

} // namespace

class HeapPageTest : public ::testing::Test
{
  protected:
    void SetUp() override { ::memset(page_buffer_, 0, sizeof(page_buffer_)); }

    unsigned char page_buffer_[kPageSize];
};

TEST_F(HeapPageTest, Initialize)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_TRUE(header->is_heap_page());
    EXPECT_FALSE(header->is_clustered_page());
    EXPECT_EQ(header->get_num_records(), 0);
    EXPECT_EQ(header->get_free_space(), sizeof(page_header_t));
}

TEST_F(HeapPageTest, KeepsSlotsInInsertionOrder)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k2", "v2")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k3", "v3")), utils::OK);

    page_slots slots(page_buffer_);
    EXPECT_EQ(page.get_record(0), slots.get_slot(0));
    EXPECT_EQ(page.get_record(1), slots.get_slot(1));
    EXPECT_EQ(page.get_record(2), slots.get_slot(2));
    EXPECT_LT(page.get_record(0), page.get_record(1));
    EXPECT_LT(page.get_record(1), page.get_record(2));
}

TEST_F(HeapPageTest, RemoveMarksRecordTombstone)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    page_offset_t record_offset = page.get_record(0);
    ASSERT_NE(record_offset, 0);
    EXPECT_EQ(page.remove_record(0), utils::OK);

    // Slot is removed, so get_record(0) now returns 0
    EXPECT_EQ(page.get_record(0), 0);

    // The record data is still tombstoned in the page
    physical_record record;
    EXPECT_EQ(record.attach_record(page_buffer_ + record_offset), utils::OK);
    EXPECT_TRUE(record.is_tomstone());

    // num_records should decrease
    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 0);
}

TEST_F(HeapPageTest, InvalidSlotIndex)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 1);

    EXPECT_EQ(page.get_record(1), 0);
    EXPECT_EQ(page.get_record(100), 0);
}

TEST_F(HeapPageTest, RemoveInvalidSlot)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    EXPECT_NE(page.remove_record(0), utils::OK);
    EXPECT_NE(page.remove_record(100), utils::OK);
}

TEST_F(HeapPageTest, RemoveAlreadyRemovedRecord)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    EXPECT_EQ(page.remove_record(0), utils::OK);
    // Slot is removed, num_records is 0, so slot index 0 is now invalid
    EXPECT_NE(page.remove_record(0), utils::OK);
}

TEST_F(HeapPageTest, FreeSpaceConsistency)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    size_t initial_free_size = header->get_free_size();
    page_offset_t initial_free_space = header->get_free_space();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    size_t after_insert_free_size = header->get_free_size();
    page_offset_t after_insert_free_space = header->get_free_space();

    EXPECT_LT(after_insert_free_size, initial_free_size);
    EXPECT_GT(after_insert_free_space, initial_free_space);

    EXPECT_EQ(header->get_num_records(), 1);
}

TEST_F(HeapPageTest, MultipleInsertAndRemove)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k2", "v2")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k3", "v3")), utils::OK);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 3);

    // Save offset of slot 1 before removal
    page_offset_t offset1 = page.get_record(1);
    EXPECT_EQ(page.remove_record(1), utils::OK);
    EXPECT_EQ(header->get_num_records(), 2);

    // The removed record is tombstoned
    physical_record record;
    EXPECT_EQ(record.attach_record(page_buffer_ + offset1), utils::OK);
    EXPECT_TRUE(record.is_tomstone());

    // Remaining records shift: slot 0 is k1, slot 1 is now k3
    EXPECT_NE(page.get_record(0), 0);
    EXPECT_NE(page.get_record(1), 0);
    EXPECT_EQ(page.get_record(2), 0); // No slot at index 2
}

TEST_F(HeapPageTest, InsertUntilPageFull)
{
    heap_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;

    char large_value[1000];
    ::memset(large_value, 'x', sizeof(large_value) - 1);
    large_value[sizeof(large_value) - 1] = '\0';

    int insert_count = 0;
    error_info err = utils::OK;
    while (err == utils::OK) {
        err = page.insert_record(0, make_tuple(arena, "key", large_value));
        if (err == utils::OK) {
            insert_count++;
        }
    }

    EXPECT_GT(insert_count, 0);
    EXPECT_NE(err, utils::OK);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), insert_count);
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
