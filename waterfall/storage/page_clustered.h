////
// @file page_clustered.h
// @brief
// clustered页面实现
//
// @author ApprenTice-Geo
// @github https://github.com/Apprentice-Geo
//
#pragma once

#include "page_common.h"

namespace wf::storage {

class clustered_page : public page_base
{
  public:
    clustered_page(unsigned char *page)
        : page_base(page)
    {}

    void initialize_page();
    error_info insert_record(unsigned short record_header, const logical_tuple &tuple);
    void remove_record(const utils::char_slice &key);
    error_info update_record(const logical_tuple &tuple);
    page_offset_t find_record(const utils::char_slice &key);
};

} // namespace wf::storage
