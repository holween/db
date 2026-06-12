////
// @file segment.h
// @brief
// 段
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>
#include <roaring/roaring.h>
#include <waterfall/utils/arena.h>
#include <waterfall/utils/slice.h>
#include "error.h"
#include "page.h"

namespace wf::storage {

// 段位图
class segment_bitmap
{
  private:
    roaring_bitmap_t *bitmap_; // 页面位图
    void reset(roaring_bitmap_t *bitmap);

  public:
    segment_bitmap();
    ~segment_bitmap();

    segment_bitmap(const segment_bitmap &other);
    segment_bitmap &operator=(const segment_bitmap &other);
    segment_bitmap(segment_bitmap &&other) noexcept;
    segment_bitmap &operator=(segment_bitmap &&other) noexcept;

    void add_page(page_id_t page_id);
    void del_page(page_id_t page_id);
    bool contains(page_id_t page_id) const;
    size_t count() const;
    bool empty() const;
    std::vector<page_id_t> pages() const;

    utils::char_slice
    serialize_to_slice(error_info &error, utils::object_arena &arena);
    error_info deserialize_from_slice(const utils::char_slice &slice);
};

struct superblock_entry
{
    bool valid = false;
    uint64_t version = 0;
    utils::char_slice payload;
};

class superblock
{
  private:
    superblock_entry entries_[2];

    size_t current_index() const;

  public:
    const superblock_entry *current() const;
    const superblock_entry *standby() const;
    error_info update(
        const utils::char_slice &payload,
        utils::object_arena &arena);
    const utils::char_slice &payload() const;
};

} // namespace wf::storage
