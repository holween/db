#include <string.h>
#include <stdio.h>
#include <gtest/gtest.h>
#include <waterfall/utils/system_errors.h>
#include "page_clustered.h"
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

logical_tuple make_empty_tuple(wf::utils::object_arena &arena)
{
    return logical_tuple{
        wf::utils::arena_allocator<wf::utils::char_slice>(&arena)};
}

logical_tuple decode_tuple_at(
    unsigned char *page_buffer,
    page_offset_t record_offset,
    wf::utils::object_arena &arena)
{
    logical_tuple tuple{
        wf::utils::arena_allocator<wf::utils::char_slice>(&arena)};

    physical_record record;
    EXPECT_EQ(record.attach_record(page_buffer + record_offset), utils::OK);

    record_payload payload;
    payload.attatch_payload(record.get_payload());
    payload.set_length(kPageSize - record_offset);
    EXPECT_EQ(payload.decode_record(tuple), utils::OK);
    return tuple;
}

void expect_record_tuple(
    unsigned char *page_buffer,
    page_offset_t record_offset,
    const char *key,
    const char *value)
{
    wf::utils::object_arena decode_arena;
    logical_tuple tuple =
        decode_tuple_at(page_buffer, record_offset, decode_arena);
    ASSERT_EQ(tuple.size(), 2);
    EXPECT_EQ(tuple[0], wf::utils::char_slice(key));
    EXPECT_EQ(tuple[1], wf::utils::char_slice(value));
}

void expect_record_tombstone(unsigned char *page_buffer, page_offset_t offset)
{
    physical_record record;
    ASSERT_EQ(record.attach_record(page_buffer + offset), utils::OK);
    EXPECT_TRUE(record.is_tomstone());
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
    EXPECT_EQ(header->get_crc32(), page.compute_checksum());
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
    expect_record_tuple(page_buffer_, slots.get_slot(0), "k1", "v1");
    expect_record_tuple(page_buffer_, slots.get_slot(1), "k2", "v2");
    expect_record_tuple(page_buffer_, slots.get_slot(2), "k3", "v3");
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

TEST_F(ClusteredPageTest, RejectsEmptyTuple)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(
        page.insert_record(0, make_empty_tuple(arena)),
        utils::system_errors::system_EINVAL);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 0);
}

TEST_F(ClusteredPageTest, RejectsEmptyFirstField)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_NE(
        page.insert_record(0, make_tuple(arena, "", "value")),
        utils::OK);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 0);
}

TEST_F(ClusteredPageTest, FindMissingRecordReturnsZero)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.find_record(wf::utils::char_slice("missing")), 0);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k3", "v3")), utils::OK);

    EXPECT_EQ(page.find_record(wf::utils::char_slice("k0")), 0);
    EXPECT_EQ(page.find_record(wf::utils::char_slice("k2")), 0);
    EXPECT_EQ(page.find_record(wf::utils::char_slice("k4")), 0);
}

TEST_F(ClusteredPageTest, RemoveMarksRecordTombstone)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k2", "v2")), utils::OK);

    page_offset_t removed_offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(removed_offset, 0);
    page.remove_record(wf::utils::char_slice("k1"));

    EXPECT_EQ(page.find_record(wf::utils::char_slice("k1")), 0);
    EXPECT_NE(page.find_record(wf::utils::char_slice("k2")), 0);
    expect_record_tombstone(page_buffer_, removed_offset);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 2);
    EXPECT_EQ(header->get_crc32(), page.compute_checksum());
}

TEST_F(ClusteredPageTest, RemoveMissingRecordIsNoop)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    unsigned short num_records = header->get_num_records();
    page_offset_t free_space = header->get_free_space();
    unsigned int crc32 = header->get_crc32();

    page.remove_record(wf::utils::char_slice("missing"));

    EXPECT_EQ(header->get_num_records(), num_records);
    EXPECT_EQ(header->get_free_space(), free_space);
    EXPECT_EQ(header->get_crc32(), crc32);
}

TEST_F(ClusteredPageTest, InsertSameKeyAfterRemoveUsesNewLiveRecord)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "old")), utils::OK);
    page_offset_t old_offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(old_offset, 0);

    page.remove_record(wf::utils::char_slice("k1"));
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "new")), utils::OK);

    page_offset_t new_offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(new_offset, 0);
    EXPECT_NE(new_offset, old_offset);
    expect_record_tombstone(page_buffer_, old_offset);
    expect_record_tuple(page_buffer_, new_offset, "k1", "new");

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 2);
}

TEST_F(ClusteredPageTest, UpdateRecordWritesNewLiveVersionAndTombstonesOld)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "old")), utils::OK);
    page_offset_t old_offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(old_offset, 0);

    EXPECT_EQ(page.update_record(make_tuple(arena, "k1", "new")), utils::OK);

    page_offset_t new_offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(new_offset, 0);
    EXPECT_NE(new_offset, old_offset);
    expect_record_tombstone(page_buffer_, old_offset);
    expect_record_tuple(page_buffer_, new_offset, "k1", "new");

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), 2);
    EXPECT_EQ(header->get_crc32(), page.compute_checksum());
}

TEST_F(ClusteredPageTest, UpdateRecordPreservesRecordHeaderFlags)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(
        page.insert_record(
            kRecordHeaderBtree, make_tuple(arena, "k1", "old")),
        utils::OK);

    EXPECT_EQ(page.update_record(make_tuple(arena, "k1", "new")), utils::OK);

    page_offset_t offset = page.find_record(wf::utils::char_slice("k1"));
    ASSERT_NE(offset, 0);

    physical_record record;
    ASSERT_EQ(record.attach_record(page_buffer_ + offset), utils::OK);
    EXPECT_TRUE(record.is_btree());
    EXPECT_FALSE(record.is_tomstone());
    expect_record_tuple(page_buffer_, offset, "k1", "new");
}

TEST_F(ClusteredPageTest, UpdateMissingRecordReturnsNoEntry)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(
        page.update_record(make_tuple(arena, "missing", "value")),
        utils::system_errors::system_ENOENT);
}

TEST_F(ClusteredPageTest, UpdateRejectsEmptyTuple)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    EXPECT_EQ(
        page.update_record(make_empty_tuple(arena)),
        utils::system_errors::system_EINVAL);
}

TEST_F(ClusteredPageTest, FreeSpaceConsistency)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    size_t initial_free_size = header->get_free_size();
    page_offset_t initial_free_space = header->get_free_space();

    wf::utils::object_arena arena;
    EXPECT_EQ(page.insert_record(0, make_tuple(arena, "k1", "v1")), utils::OK);

    EXPECT_LT(header->get_free_size(), initial_free_size);
    EXPECT_GT(header->get_free_space(), initial_free_space);
    EXPECT_EQ(header->get_num_records(), 1);
}

TEST_F(ClusteredPageTest, InsertUntilPageFull)
{
    clustered_page page(page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;

    char large_value[1000];
    ::memset(large_value, 'x', sizeof(large_value) - 1);
    large_value[sizeof(large_value) - 1] = '\0';

    int insert_count = 0;
    error_info err = utils::OK;
    while (err == utils::OK) {
        char key[32];
        ::snprintf(key, sizeof(key), "key-%04d", insert_count);
        err = page.insert_record(0, make_tuple(arena, key, large_value));
        if (err == utils::OK) { ++insert_count; }
    }

    EXPECT_GT(insert_count, 0);
    EXPECT_EQ(err, utils::system_errors::system_ENOSPC);

    page_header_t *header = reinterpret_cast<page_header_t *>(page_buffer_);
    EXPECT_EQ(header->get_num_records(), insert_count);
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
