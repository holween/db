////
// @file segment.cc
// @brief
// 实现段
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include "segment.h"

#include <cstring>

namespace wf::storage {

namespace {

roaring_bitmap_t *create_bitmap() { return ::roaring_bitmap_create(); }

} // namespace

segment_bitmap::segment_bitmap()
    : bitmap_(create_bitmap())
{}

segment_bitmap::~segment_bitmap()
{
    if (bitmap_ != nullptr) { ::roaring_bitmap_free(bitmap_); }
}

segment_bitmap::segment_bitmap(const segment_bitmap &other)
    : bitmap_(
          other.bitmap_ != nullptr ? ::roaring_bitmap_copy(other.bitmap_)
                                   : create_bitmap())
{}

segment_bitmap &segment_bitmap::operator=(const segment_bitmap &other)
{
    if (this == &other) { return *this; }

    roaring_bitmap_t *copy = other.bitmap_ != nullptr
                                 ? ::roaring_bitmap_copy(other.bitmap_)
                                 : create_bitmap();
    if (copy == nullptr) { return *this; }

    reset(copy);
    return *this;
}

segment_bitmap::segment_bitmap(segment_bitmap &&other) noexcept
    : bitmap_(other.bitmap_)
{
    other.bitmap_ = create_bitmap();
}

segment_bitmap &segment_bitmap::operator=(segment_bitmap &&other) noexcept
{
    if (this == &other) { return *this; }

    reset(other.bitmap_);
    other.bitmap_ = create_bitmap();
    return *this;
}

void segment_bitmap::reset(roaring_bitmap_t *bitmap)
{
    if (bitmap_ != nullptr) { ::roaring_bitmap_free(bitmap_); }
    bitmap_ = bitmap;
}

void segment_bitmap::add_page(page_id_t page_id)
{
    if (bitmap_ == nullptr) { bitmap_ = create_bitmap(); }
    if (bitmap_ != nullptr) { ::roaring_bitmap_add(bitmap_, page_id); }
}

void segment_bitmap::del_page(page_id_t page_id)
{
    if (bitmap_ != nullptr) { ::roaring_bitmap_remove(bitmap_, page_id); }
}

bool segment_bitmap::contains(page_id_t page_id) const
{
    if (bitmap_ == nullptr) { return false; }
    return ::roaring_bitmap_contains(bitmap_, page_id);
}

size_t segment_bitmap::count() const
{
    if (bitmap_ == nullptr) { return 0; }
    return ::roaring_bitmap_get_cardinality(bitmap_);
}

bool segment_bitmap::empty() const
{
    if (bitmap_ == nullptr) { return true; }
    return ::roaring_bitmap_is_empty(bitmap_);
}

std::vector<page_id_t> segment_bitmap::pages() const
{
    std::vector<page_id_t> result;
    if (bitmap_ == nullptr) { return result; }

    size_t cardinality = ::roaring_bitmap_get_cardinality(bitmap_);
    if (cardinality == 0) { return result; }

    // vector初始化，长度为cardinality
    std::vector<uint32_t> values(cardinality);
    // values.data() 返回 vector 底层连续内存的首地址，类型是 uint32_t*
    ::roaring_bitmap_to_uint32_array(bitmap_, values.data());

    result.reserve(cardinality);
    for (uint32_t value : values) {
        result.push_back(static_cast<page_id_t>(value));
    }
    return result;
}

utils::char_slice segment_bitmap::serialize_to_slice(
    error_info &error,
    utils::object_arena &arena)
{
    if (bitmap_ == nullptr) {
        error = kErrorNullBitmap;
        return {};
    }

    size_t size = ::roaring_bitmap_portable_size_in_bytes(bitmap_);
    if (size == 0) {
        error = utils::OK;
        return {};
    }

    char *buffer = arena.allocate(size);
    ::roaring_bitmap_portable_serialize(bitmap_, buffer);
    error = utils::OK;
    return {buffer, size};
}

error_info
segment_bitmap::deserialize_from_slice(const utils::char_slice &slice)
{
    roaring_bitmap_t *deserialized = nullptr;

    if (slice.empty()) {
        deserialized = create_bitmap();
    } else if (slice.data() == nullptr) {
        return kErrorDeserializationFailed;
    } else {
        size_t size = ::roaring_bitmap_portable_deserialize_size(
            slice.data(), slice.size());
        if (size != slice.size()) { return kErrorDeserializationFailed; }

        deserialized = ::roaring_bitmap_portable_deserialize_safe(
            slice.data(), slice.size());
    }

    if (deserialized == nullptr) { return kErrorDeserializationFailed; }

    reset(deserialized);
    return utils::OK;
}

size_t superblock::current_index() const
{
    // 该函数返回最新的可用版本索引
    const bool first_valid = entries_[0].valid;
    const bool second_valid = entries_[1].valid;

    if (first_valid && second_valid) {
        return entries_[0].version >= entries_[1].version ? 0 : 1;
    }
    if (first_valid) { return 0; }
    if (second_valid) { return 1; }
    return 2;
}

const superblock_entry *superblock::current() const
{
    size_t index = current_index();
    if (index >= 2) { return nullptr; }
    return &entries_[index];
}

const superblock_entry *superblock::standby() const
{
    size_t index = current_index();
    if (index == 0) { return &entries_[1]; }
    return &entries_[0];
}

error_info superblock::update(
    const utils::char_slice &new_payload,
    utils::object_arena &arena)
{
    if (new_payload.size() != 0 && new_payload.data() == nullptr) {
        return kErrorNullPayload;
    }

    size_t active_index = current_index();
    uint64_t current_version =
        active_index < 2 ? entries_[active_index].version : 0;
    uint64_t next_version = current_version + 1;

    size_t target_index = active_index == 0 ? 1 : 0;
    superblock_entry *target = &entries_[target_index];
    target->valid = false; // 先置为 false
    target->version = next_version;

    if (new_payload.empty()) {
        target->payload.clear();
    } else {
        char *buffer = arena.allocate(new_payload.size());
        // memcpy函数需要保证传入的两个地址段复制时无重叠
        ::memcpy(buffer, new_payload.data(), new_payload.size());
        target->payload = utils::char_slice(buffer, new_payload.size());
    }

    target->valid = true; // 完成更新，置为 true
    return utils::OK;
}

const utils::char_slice &superblock::payload() const
{
    static const utils::char_slice empty_payload;
    const superblock_entry *active = current();
    if (active == nullptr) { return empty_payload; }
    // 返回当前激活的序列化数据
    return active->payload;
}

} // namespace wf::storage
