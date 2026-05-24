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

    physical_record record;
    EXPECT_EQ(record.attach_record(page_buffer_ + record_offset), utils::OK);
    EXPECT_TRUE(record.is_tomstone());
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
