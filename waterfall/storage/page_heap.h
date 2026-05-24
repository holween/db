////
// @file page_heap.h
// @brief
// heap页面实现
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#pragma once

#include "page_common.h"

namespace wf::storage {

// Heap page keeps slot order the same as insertion order.
class heap_page : public page_base
{
  public:
    heap_page(unsigned char *page)
        : page_base(page)
    {}

    void initialize_page();
    error_info insert_record(unsigned short record_header, const logical_tuple &tuple);
    error_info remove_record(unsigned short slot_index);
    page_offset_t get_record(unsigned short slot_index) const;
};

} // namespace wf::storage
