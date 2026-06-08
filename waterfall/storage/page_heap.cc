////
// @file page_heap.cc
// @brief
// heap页面实现
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#include "page_heap.h"
#include "record.h"

namespace wf::storage {

void heap_page::initialize_page()
{
    page_base::initialize_page();
    header()->set_heap_page();
    header()->set_crc32(compute_checksum());
}

error_info heap_page::insert_record(
    unsigned short record_header,
    const logical_tuple &tuple)
{
    page_offset_t record_offset = 0;
    error_info err = write_record(record_header, tuple, record_offset);
    if (err != utils::OK) return err;

    page_slots slots(page_);
    err = slots.append_slot(record_offset);
    if (err != utils::OK) return err;

    header()->set_crc32(compute_checksum());
    return utils::OK;
}

error_info heap_page::remove_record(unsigned short slot_index)
{
    page_slots slots(page_);
    page_offset_t record_offset = slots.get_slot(slot_index);
    if (record_offset == 0) return utils::system_errors::system_EINVAL;

    physical_record record;
    error_info err = record.attach_record(page_ + record_offset);
    if (err != utils::OK) return err;
    if (record.is_tomstone()) return utils::system_errors::system_EINVAL;

    err = mark_record_tomstone(record_offset);
    if (err != utils::OK) return err;

    err = slots.remove_slot(slot_index);
    if (err != utils::OK) return err;

    header()->set_crc32(compute_checksum());
    return utils::OK;
}

page_offset_t heap_page::get_record(unsigned short slot_index) const
{
    page_slots slots(page_);
    return slots.get_slot(slot_index);
}

} // namespace wf::storage
