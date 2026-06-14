////
// @file test_storage_integration.cc
// @brief
// storage模块轻量集成测试
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include <cstring>
#include <cstdlib>
#include <vector>
#include <unistd.h>

#include <gtest/gtest.h>

#include "buffer.h"
#include "page_clustered.h"
#include "page_heap.h"
#include "record.h"
#include "segment.h"

namespace wf::storage {

namespace {

class temp_file
{
  private:
    int fd_ = -1;
    char path_[64] = "/tmp/wf-storage-integration-XXXXXX";

  public:
    temp_file() { fd_ = ::mkstemp(path_); }
    ~temp_file()
    {
        if (fd_ >= 0) (void) ::close(fd_);
        (void) ::unlink(path_);
    }

    int fd() const { return fd_; }
};

logical_tuple
make_tuple(wf::utils::object_arena &arena, const char *key, const char *value)
{
    logical_tuple tuple{
        wf::utils::arena_allocator<wf::utils::char_slice>(&arena)};
    tuple.emplace_back(key);
    tuple.emplace_back(value);
    return tuple;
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

void expect_tuple_at(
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

void expect_tombstone(unsigned char *page_buffer, page_offset_t record_offset)
{
    physical_record record;
    ASSERT_EQ(record.attach_record(page_buffer + record_offset), utils::OK);
    EXPECT_TRUE(record.is_tomstone());
}

} // namespace

class StorageIntegrationTest : public ::testing::Test
{
  protected:
    void SetUp() override
    {
        ::memset(clustered_page_buffer_, 0, sizeof(clustered_page_buffer_));
        ::memset(heap_page_buffer_, 0, sizeof(heap_page_buffer_));
    }

    unsigned char clustered_page_buffer_[kPageSize];
    unsigned char heap_page_buffer_[kPageSize];
};

TEST_F(StorageIntegrationTest, SegmentBitmapTracksClusteredPageWithLookup)
{
    constexpr page_id_t page_id = 17;

    clustered_page page(clustered_page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    ASSERT_EQ(
        page.insert_record(0, make_tuple(arena, "account:001", "alice")),
        utils::OK);
    ASSERT_EQ(
        page.insert_record(0, make_tuple(arena, "account:002", "bob")),
        utils::OK);

    segment_bitmap segment;
    segment.add_page(page_id);

    EXPECT_TRUE(segment.contains(page_id));
    EXPECT_EQ(segment.pages(), std::vector<page_id_t>{page_id});

    page_offset_t record_offset =
        page.find_record(wf::utils::char_slice("account:001"));
    ASSERT_NE(record_offset, 0);
    expect_tuple_at(
        clustered_page_buffer_, record_offset, "account:001", "alice");
    EXPECT_EQ(page.find_record(wf::utils::char_slice("missing")), 0);
}

TEST_F(StorageIntegrationTest, SegmentBitmapDoesNotChangeHeapSlotTombstoneFlow)
{
    constexpr page_id_t page_id = 23;

    heap_page page(heap_page_buffer_);
    page.initialize_page();

    wf::utils::object_arena arena;
    ASSERT_EQ(
        page.insert_record(0, make_tuple(arena, "row:001", "first")),
        utils::OK);
    ASSERT_EQ(
        page.insert_record(0, make_tuple(arena, "row:002", "second")),
        utils::OK);

    page_offset_t removed_offset = page.get_record(0);
    page_offset_t retained_offset = page.get_record(1);
    ASSERT_NE(removed_offset, 0);
    ASSERT_NE(retained_offset, 0);

    segment_bitmap segment;
    segment.add_page(page_id);
    EXPECT_TRUE(segment.contains(page_id));

    ASSERT_EQ(page.remove_record(0), utils::OK);
    segment.del_page(page_id);

    EXPECT_FALSE(segment.contains(page_id));
    EXPECT_EQ(segment.count(), 0);
    expect_tombstone(heap_page_buffer_, removed_offset);
    EXPECT_EQ(page.get_record(0), retained_offset);
    EXPECT_EQ(page.get_record(1), 0);

    page_header_t *header =
        reinterpret_cast<page_header_t *>(heap_page_buffer_);
    EXPECT_EQ(header->get_num_records(), 1);
}

TEST_F(StorageIntegrationTest, SegmentSerializationStoredInSuperblockPayload)
{
    wf::utils::object_arena arena;
    superblock block;

    segment_bitmap first_segment;
    first_segment.add_page(3);
    first_segment.add_page(8);
    first_segment.add_page(21);

    error_info error = kErrorNullBitmap;
    wf::utils::char_slice first_payload =
        first_segment.serialize_to_slice(error, arena);
    ASSERT_EQ(error, utils::OK);
    ASSERT_EQ(block.update(first_payload, arena), utils::OK);

    segment_bitmap restored_first;
    ASSERT_EQ(
        restored_first.deserialize_from_slice(block.payload()), utils::OK);
    EXPECT_EQ(restored_first.pages(), first_segment.pages());

    segment_bitmap latest_segment;
    latest_segment.add_page(34);
    latest_segment.add_page(55);

    wf::utils::char_slice latest_payload =
        latest_segment.serialize_to_slice(error, arena);
    ASSERT_EQ(error, utils::OK);
    ASSERT_EQ(block.update(latest_payload, arena), utils::OK);

    segment_bitmap restored_latest;
    ASSERT_EQ(
        restored_latest.deserialize_from_slice(block.payload()), utils::OK);
    EXPECT_EQ(restored_latest.pages(), latest_segment.pages());
    EXPECT_FALSE(restored_latest.contains(3));
    EXPECT_TRUE(restored_latest.contains(34));
    ASSERT_NE(block.current(), nullptr);
    EXPECT_EQ(block.current()->version, 2);
}

TEST_F(StorageIntegrationTest, BufferBacksSegmentPageAndPersistsHeapRecord)
{
    temp_file file;
    ASSERT_GE(file.fd(), 0);
    constexpr page_id_t page_id = 31;

    segment_bitmap segment;
    segment.add_page(page_id);

    {
        buffer_manager manager(2);
        buffer_page_guard guard;
        ASSERT_EQ(manager.fix_page(file.fd(), page_id, guard), utils::OK);

        heap_page page(guard.data());
        page.initialize_page();

        wf::utils::object_arena arena;
        ASSERT_EQ(
            page.insert_record(0, make_tuple(arena, "row:031", "buffered")),
            utils::OK);
        ASSERT_EQ(manager.mark_dirty(*guard), utils::OK);
        guard.reset();
        ASSERT_EQ(manager.checkpoint(), utils::OK);
    }

    buffer_manager reloaded_manager(1);
    buffer_page_guard reloaded;
    ASSERT_EQ(
        reloaded_manager.fix_page(file.fd(), page_id, reloaded), utils::OK);
    ASSERT_TRUE(segment.contains(page_id));

    heap_page restored(reloaded.data());
    page_offset_t record_offset = restored.get_record(0);
    ASSERT_NE(record_offset, 0);
    expect_tuple_at(reloaded.data(), record_offset, "row:031", "buffered");
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
