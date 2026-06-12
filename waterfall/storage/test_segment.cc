////
// @file test_segment.cc
// @brief
// 测试段
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include <gtest/gtest.h>
#include <utility>
#include "segment.h"

namespace wf::storage {

class SegmentBitmapTest : public ::testing::Test
{
  protected:
    void SetUp() override { arena = new wf::utils::object_arena(); }

    void TearDown() override { delete arena; }

    wf::utils::object_arena *arena;
};

TEST_F(SegmentBitmapTest, DefaultConstructedBitmapIsEmpty)
{
    segment_bitmap bitmap;

    EXPECT_TRUE(bitmap.empty());
    EXPECT_EQ(bitmap.count(), 0);
    EXPECT_FALSE(bitmap.contains(1));
    EXPECT_TRUE(bitmap.pages().empty());
}

TEST_F(SegmentBitmapTest, AddDeleteAndMembership)
{
    segment_bitmap bitmap;

    bitmap.add_page(3);
    bitmap.add_page(1);
    bitmap.add_page(3);
    bitmap.add_page(100);

    EXPECT_FALSE(bitmap.empty());
    EXPECT_EQ(bitmap.count(), 3);
    EXPECT_TRUE(bitmap.contains(1));
    EXPECT_TRUE(bitmap.contains(3));
    EXPECT_TRUE(bitmap.contains(100));
    EXPECT_FALSE(bitmap.contains(2));

    std::vector<page_id_t> expected{1, 3, 100};
    EXPECT_EQ(bitmap.pages(), expected);

    bitmap.del_page(3);
    bitmap.del_page(99);

    EXPECT_EQ(bitmap.count(), 2);
    EXPECT_FALSE(bitmap.contains(3));
    EXPECT_TRUE(bitmap.contains(1));
    EXPECT_TRUE(bitmap.contains(100));
}

TEST_F(SegmentBitmapTest, CopyIsIndependent)
{
    segment_bitmap original;
    original.add_page(1);
    original.add_page(2);

    segment_bitmap copy(original);
    copy.add_page(3);
    copy.del_page(1);

    EXPECT_TRUE(original.contains(1));
    EXPECT_TRUE(original.contains(2));
    EXPECT_FALSE(original.contains(3));

    EXPECT_FALSE(copy.contains(1));
    EXPECT_TRUE(copy.contains(2));
    EXPECT_TRUE(copy.contains(3));

    segment_bitmap assigned;
    assigned = original;
    assigned.del_page(2);

    EXPECT_TRUE(original.contains(2));
    EXPECT_FALSE(assigned.contains(2));
}

TEST_F(SegmentBitmapTest, MoveTransfersDataAndLeavesSourceSafe)
{
    segment_bitmap original;
    original.add_page(7);
    original.add_page(8);

    segment_bitmap moved(std::move(original));
    EXPECT_TRUE(moved.contains(7));
    EXPECT_TRUE(moved.contains(8));
    EXPECT_EQ(moved.count(), 2);

    original.add_page(9);
    EXPECT_TRUE(original.contains(9));
    EXPECT_EQ(original.count(), 1);

    segment_bitmap assigned;
    assigned = std::move(moved);
    EXPECT_TRUE(assigned.contains(7));
    EXPECT_TRUE(assigned.contains(8));
    EXPECT_EQ(assigned.count(), 2);

    moved.add_page(10);
    EXPECT_TRUE(moved.contains(10));
    EXPECT_EQ(moved.count(), 1);
}

TEST_F(SegmentBitmapTest, SerializeDeserializeRoundTrip)
{
    segment_bitmap original;
    original.add_page(1);
    original.add_page(1000);
    original.add_page(65536);

    error_info error = kErrorNullBitmap;
    wf::utils::char_slice slice =
        original.serialize_to_slice(error, *arena);
    ASSERT_EQ(error, wf::utils::OK);
    ASSERT_FALSE(slice.empty());

    segment_bitmap restored;
    ASSERT_EQ(restored.deserialize_from_slice(slice), wf::utils::OK);

    EXPECT_EQ(restored.count(), 3);
    EXPECT_TRUE(restored.contains(1));
    EXPECT_TRUE(restored.contains(1000));
    EXPECT_TRUE(restored.contains(65536));
    EXPECT_EQ(restored.pages(), original.pages());
}

TEST_F(SegmentBitmapTest, EmptySegmentRoundTrips)
{
    segment_bitmap original;

    error_info error = kErrorNullBitmap;
    wf::utils::char_slice slice =
        original.serialize_to_slice(error, *arena);
    ASSERT_EQ(error, wf::utils::OK);

    segment_bitmap restored;
    restored.add_page(1);
    ASSERT_EQ(restored.deserialize_from_slice(slice), wf::utils::OK);

    EXPECT_TRUE(restored.empty());
    EXPECT_EQ(restored.count(), 0);

    restored.add_page(2);
    ASSERT_EQ(restored.deserialize_from_slice(wf::utils::char_slice()),
              wf::utils::OK);
    EXPECT_TRUE(restored.empty());
}

TEST_F(SegmentBitmapTest, InvalidDeserializationKeepsOriginalBitmap)
{
    segment_bitmap bitmap;
    bitmap.add_page(42);

    const char invalid[] = "not a roaring bitmap";
    wf::utils::char_slice invalid_slice(invalid, sizeof(invalid));

    EXPECT_EQ(
        bitmap.deserialize_from_slice(invalid_slice),
        kErrorDeserializationFailed);
    EXPECT_EQ(bitmap.count(), 1);
    EXPECT_TRUE(bitmap.contains(42));
}

class SuperblockTest : public ::testing::Test
{
  protected:
    void SetUp() override { arena = new wf::utils::object_arena(); }

    void TearDown() override { delete arena; }

    wf::utils::object_arena *arena;
};

TEST_F(SuperblockTest, StartsWithEmptyMetadata)
{
    superblock block;

    EXPECT_EQ(block.current(), nullptr);
    EXPECT_TRUE(block.payload().empty());
    EXPECT_NE(block.standby(), nullptr);
}

TEST_F(SuperblockTest, UpdateCreatesCurrentVersion)
{
    superblock block;
    wf::utils::char_slice payload("metadata", 8);

    ASSERT_EQ(block.update(payload, *arena), wf::utils::OK);

    ASSERT_NE(block.current(), nullptr);
    EXPECT_TRUE(block.current()->valid);
    EXPECT_EQ(block.current()->version, 1);
    EXPECT_EQ(block.payload(), payload);
    EXPECT_EQ(block.current()->payload.data(), block.payload().data());
    EXPECT_NE(block.current()->payload.data(), payload.data());
}

TEST_F(SuperblockTest, UpdatesAlternateEntriesAndIncreaseVersion)
{
    superblock block;

    ASSERT_EQ(block.update(wf::utils::char_slice("one", 3), *arena),
              wf::utils::OK);
    const superblock_entry *first = block.current();

    ASSERT_EQ(block.update(wf::utils::char_slice("two", 3), *arena),
              wf::utils::OK);
    const superblock_entry *second = block.current();

    ASSERT_EQ(block.update(wf::utils::char_slice("three", 5), *arena),
              wf::utils::OK);
    const superblock_entry *third = block.current();

    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(third, nullptr);
    EXPECT_NE(first, second);
    EXPECT_EQ(first, third);
    EXPECT_EQ(first->version, 3);
    EXPECT_EQ(second->version, 2);
    EXPECT_EQ(block.payload(), wf::utils::char_slice("three", 5));
}

TEST_F(SuperblockTest, SelectsNewestValidEntry)
{
    superblock block;
    block.entries_[0].valid = true;
    block.entries_[0].version = 1;
    block.entries_[0].payload = wf::utils::char_slice("old", 3);
    block.entries_[1].valid = true;
    block.entries_[1].version = 9;
    block.entries_[1].payload = wf::utils::char_slice("new", 3);

    ASSERT_EQ(block.current(), &block.entries_[1]);
    EXPECT_EQ(block.payload(), wf::utils::char_slice("new", 3));
    EXPECT_EQ(block.standby(), &block.entries_[0]);
}

TEST_F(SuperblockTest, InvalidEntryIsNotSelected)
{
    superblock block;
    block.entries_[0].valid = true;
    block.entries_[0].version = 2;
    block.entries_[0].payload = wf::utils::char_slice("valid", 5);
    block.entries_[1].valid = false;
    block.entries_[1].version = 10;
    block.entries_[1].payload = wf::utils::char_slice("bad", 3);

    ASSERT_EQ(block.current(), &block.entries_[0]);
    EXPECT_EQ(block.payload(), wf::utils::char_slice("valid", 5));
    EXPECT_EQ(block.standby(), &block.entries_[1]);
}

} // namespace wf::storage

int main(int argc, char **argv)
{
    ::testing::InitGoogleTest(&argc, argv);
    return RUN_ALL_TESTS();
}
