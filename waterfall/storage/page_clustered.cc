////
// @file page_clustered.cc
// @brief
// clustered页面实现
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include <waterfall/utils/leb128.h>
#include <waterfall/utils/system_errors.h>
#include "page_clustered.h"
#include "record.h"

namespace wf::storage {

namespace {

error_info parse_record_key(
    unsigned char *payload,
    size_t payload_length,
    utils::char_slice &key)
{
    if (payload == nullptr || payload_length == 0) return kErrorNullPayload;

    unsigned int n = 0;
    error_info err = utils::OK;
    size_t total_fields_size = utils::decode_uleb128(payload, &n, nullptr, &err);
    if (err != utils::OK) return err;
    if (n > payload_length) return kErrorPayloadLengthNotEnough;

    unsigned char *p = payload + n;
    size_t meta_length = n;
    size_t first_field_size = total_fields_size;
    while (meta_length < payload_length) {
        size_t offset = utils::decode_uleb128(p, &n, nullptr, &err);
        if (err != utils::OK) return err;
        p += n;
        meta_length += n;
        if (offset == 0) break;
        first_field_size = offset;
    }

    if (meta_length + total_fields_size > payload_length)
        return kErrorPayloadLengthNotEnough;
    if (first_field_size > total_fields_size)
        return utils::system_errors::system_EINVAL;

    key = utils::char_slice(reinterpret_cast<const char *>(p), first_field_size);
    return utils::OK;
}

error_info parse_record_key(
    unsigned char *page,
    page_offset_t record_offset,
    utils::char_slice &key)
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page);
    if (record_offset < sizeof(page_header_t) ||
        record_offset >= header->get_free_space())
        return utils::system_errors::system_EINVAL;

    physical_record record;
    error_info err = record.attach_record(page + record_offset);
    if (err != utils::OK) return err;

    unsigned char *payload = record.get_payload();
    size_t payload_length = header->get_free_space() - record_offset;
    payload_length -= payload - (page + record_offset);
    return parse_record_key(payload, payload_length, key);
}

bool is_tomstone(unsigned char *page, page_offset_t record_offset)
{
    physical_record record;
    if (record.attach_record(page + record_offset) != utils::OK) return false;
    return record.is_tomstone();
}

int compare_record_key(
    unsigned char *page,
    page_offset_t record_offset,
    const utils::char_slice &key)
{
    utils::char_slice record_key;
    error_info err = parse_record_key(page, record_offset, record_key);
    if (err != utils::OK) return 1;
    return record_key.compare(key);
}

unsigned short lower_bound_slot(unsigned char *page, const utils::char_slice &key)
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page);
    page_slots slots(page);
    page_offset_t *begin = slots.slots_begin();
    size_t left = 0;
    size_t right = header->get_num_records();
    while (left < right) {
        size_t mid = left + (right - left) / 2;
        if (compare_record_key(page, begin[mid], key) < 0)
            left = mid + 1;
        else
            right = mid;
    }
    return static_cast<unsigned short>(left);
}

page_offset_t find_record_by_key(unsigned char *page, const utils::char_slice &key)
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page);
    page_slots slots(page);
    page_offset_t *begin = slots.slots_begin();
    unsigned short start = lower_bound_slot(page, key);

    for (unsigned short i = start; i < header->get_num_records(); ++i) {
        int cmp = compare_record_key(page, begin[i], key);
        if (cmp != 0) break;
        if (!is_tomstone(page, begin[i])) return begin[i];
    }
    return 0;
}

} // namespace

void clustered_page::initialize_page()
{
    page_base::initialize_page();
    header()->set_clustered_page();
    header()->set_crc32(compute_checksum());
}

error_info clustered_page::insert_record(
    unsigned short record_header,
    const logical_tuple &tuple)
{
    if (tuple.empty()) return utils::system_errors::system_EINVAL;
    if (find_record(tuple[0]) != 0) return utils::system_errors::system_EEXIST;

    page_offset_t record_offset = 0;
    error_info err = write_record(record_header, tuple, record_offset);
    if (err != utils::OK) return err;

    utils::char_slice key;
    err = parse_record_key(page_, record_offset, key);
    if (err != utils::OK) return err;

    page_slots slots(page_);
    err = slots.insert_slot(lower_bound_slot(page_, key), record_offset);
    if (err != utils::OK) return err;

    header()->set_crc32(compute_checksum());
    return utils::OK;
}

void clustered_page::remove_record(const utils::char_slice &key)
{
    page_offset_t record_offset = find_record(key);
    if (!record_offset) return;
    mark_record_tomstone(record_offset);
}

error_info clustered_page::update_record(const logical_tuple &tuple)
{
    if (tuple.empty()) return utils::system_errors::system_EINVAL;

    page_offset_t record_offset = find_record(tuple[0]);
    if (!record_offset) return utils::system_errors::system_ENOENT;

    physical_record record;
    error_info err = record.attach_record(page_ + record_offset);
    if (err != utils::OK) return err;

    unsigned short record_header = record.get_header() & ~kRecordHeaderTomstone;

    page_offset_t new_record_offset = 0;
    err = write_record(record_header, tuple, new_record_offset);
    if (err != utils::OK) return err;

    utils::char_slice key;
    err = parse_record_key(page_, new_record_offset, key);
    if (err != utils::OK) return err;

    page_slots slots(page_);
    err = slots.insert_slot(lower_bound_slot(page_, key), new_record_offset);
    if (err != utils::OK) return err;

    err = mark_record_tomstone(record_offset);
    if (err != utils::OK) return err;

    header()->set_crc32(compute_checksum());
    return utils::OK;
}

page_offset_t clustered_page::find_record(const utils::char_slice &key)
{
    return find_record_by_key(page_, key);
}

} // namespace wf::storage
