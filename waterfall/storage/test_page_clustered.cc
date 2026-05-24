#include <string.h>
#include <gtest/gtest.h>
#include <waterfall/utils/system_errors.h>
#include "page_clustered.h"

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

class ClusteredPageTest : public ::testing::Test
{
  protected:
    void SetUp() override { ::memset(page_buffer_, 0, sizeof(page_buffer_)); }

    unsigned char page_buffer_[kPageSize];
};

TEST_F(ClusteredPageTest, Initialize)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_TRUE(header->is_clustered_page());
    EXPECT_FALSE(header->is_heap_page());
    EXPECT_EQ(header->get_num_records(), 0);
    EXPECT_EQ(header->get_free_space(), sizeof(page_header_t));
}

TEST_F(ClusteredPageTest, InsertKeepsSlotsOrderedByKey)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k2", "v2")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k3", "v3")), utils::OK);

    page_slots slots(page_buffer_);
    EXPECT_EQ(page.find_record(wf::utils::char_slice("k1")), slots.get_slot(0));
    EXPECT_EQ(page.find_record(wf::utils::char_slice("k2")), slots.get_slot(1));
    EXPECT_EQ(page.find_record(wf::utils::char_slice("k3")), slots.get_slot(2));
}

TEST_F(ClusteredPageTest, RejectsDuplicateKey)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(
        page.insert_record(0, make_tuple(arena, "k1", "v2")),
        utils::system_errors::system_EEXIST);
}

TEST_F(ClusteredPageTest, RemoveRecord)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k2", "v2")), utils::OK);

    page.remove_record(wf::utils::char_slice("k1"));

    EXPECT_EQ(page.find_record(wf::utils::char_slice("k1")), 0);
    EXPECT_NE(page.find_record(wf::utils::char_slice("k2")), 0);
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
