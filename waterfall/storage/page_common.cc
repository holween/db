////
// @file page_common.cc
// @brief
// 页面公共结构实现
//
// @author niexw
// @email niexiaowen@uestc.edu.cn
//
#include <new>
#include <string.h>
#include <crc32c/crc32c.h>
#include <waterfall/utils/system_errors.h>
#include "page_common.h"
#include "record.h"

namespace wf::storage {

namespace {

page_offset_t *slots_end(unsigned char *page)
{
    return reinterpret_cast<page_offset_t *>(page + kPageSize);
}

page_offset_t align_record(page_offset_t offset)
{
    return (offset + kRecordAlignment - 1) & ~(kRecordAlignment - 1);
}

} // namespace

// lsn，无法初始化填写，lsn是日志序列号
// crc32，无法初始化填写，crc32是校验值
// next_page，无法初始化填写，next_page是下一页偏移量
page_header_t::page_header_t()
    : magic(kPageMagic)
    , lsn(0)
    , crc32(0)
    , next_page(0)
    , free_space(sizeof(page_header_t))
    , num_records(0)
    , free_size(kPageSize - sizeof(page_header_t))
    , type(0)
{}

page_offset_t *page_slots::slots_begin()
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page_);
    // slots[0],slots[1],...,slots[n],页尾
    return slots_end(page_) - header->get_num_records();
}

const page_offset_t *page_slots::slots_begin() const
{
    const page_header_t *header =
        reinterpret_cast<const page_header_t *>(page_);
    return reinterpret_cast<const page_offset_t *>(page_ + kPageSize) -
           header->get_num_records();
}

page_offset_t page_slots::get_slot(unsigned short index) const
{
    const page_header_t *header =
        reinterpret_cast<const page_header_t *>(page_);
    if (index >= header->get_num_records()) return 0;
    // ptr[index] 等价于 *(ptr + index)，会按指针元素类型自动缩放
    return slots_begin()[index];
}

error_info page_slots::append_slot(page_offset_t record)
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page_);
    // 在slots[n] 后面追加，已有slots的物理地址向页头移动2Byte，但是逻辑索引不变
    return insert_slot(header->get_num_records(), record);
}

error_info page_slots::insert_slot(unsigned short index, page_offset_t record)
{
    // 把 page_ 指向的原始字节内存，当作 page_header_t 来解释
    // reinterpret_cast：C++的“底层类型重新解释”
    page_header_t *header = reinterpret_cast<page_header_t *>(page_);
    unsigned short num_records = header->get_num_records();
    if (index > num_records) return utils::system_errors::system_EINVAL;

    page_offset_t *begin = slots_begin();
    // static_cast：较安全、明确的类型转换
    size_t slot_begin_offset =
        static_cast<size_t>(reinterpret_cast<unsigned char *>(begin) - page_);
    size_t required_offset =
        static_cast<size_t>(header->get_free_space()) + sizeof(page_offset_t);
    // 确认 record 区和 slot 区不会撞上
    if (slot_begin_offset < required_offset)
        return utils::system_errors::system_ENOSPC;
    page_offset_t *new_begin = begin - 1;
    // memmove(目标地址, 源地址, 字节数)，将源地址的对应大小内存移动到新地址
    // 这里是把index之前的都向页头移动2B
    ::memmove(
        new_begin, begin, static_cast<size_t>(index) * sizeof(page_offset_t));
    ::memmove(
        new_begin + index + 1,
        begin + index,
        static_cast<size_t>(num_records - index) * sizeof(page_offset_t));
    new_begin[index] = record;
    header->set_num_records(num_records + 1);
    return utils::OK;
}

error_info page_slots::remove_slot(unsigned short index)
{
    page_header_t *header = reinterpret_cast<page_header_t *>(page_);
    unsigned short num_records = header->get_num_records();
    if (index >= num_records) return utils::system_errors::system_EINVAL;

    page_offset_t *begin = slots_begin();
    // 将移除的槽位之前的位置向页面末尾移动一个位置，这样会直接覆写需要移除的位置
    ::memmove(
        begin + 1, begin, static_cast<size_t>(index) * sizeof(page_offset_t));

    header->set_num_records(num_records - 1);
    header->set_free_size(header->get_free_size() + sizeof(page_offset_t));
    return utils::OK;
}

page_header_t *page_base::header() const
{
    return reinterpret_cast<page_header_t *>(page_);
}

void page_base::initialize_page()
{
    ::memset(page_, 0, kPageSize);
    new (page_) page_header_t();
}

unsigned int page_base::compute_checksum() const
{
    unsigned int checksum = crc32c::Extend(0, page_, kPageChecksumOffset);
    page_offset_t start = kPageChecksumOffset + sizeof(unsigned int);
    return crc32c::Extend(checksum, page_ + start, kPageSize - start);
}

error_info page_base::write_record(
    unsigned short record_header,
    const logical_tuple &tuple,
    page_offset_t &record_offset)
{
    page_header_t *page_header = header();
    // 初始化为 0，接下来传引用进去会赋值
    size_t record_size = 0;
    error_info err =
        physical_record::required_size(record_header, tuple, record_size);
    if (err != utils::OK) return err;

    record_offset = align_record(page_header->get_free_space());
    size_t padding = record_offset - page_header->get_free_space();
    if (page_header->get_free_size() <
        padding + record_size + sizeof(page_offset_t))
        return utils::system_errors::system_ENOSPC;

    unsigned char *record_ptr = page_ + record_offset;
    ::memset(record_ptr, 0, record_size);

    physical_record record;
    err = record.attach_record(record_ptr);
    if (err != utils::OK) return err;
    record.set_size(record_size);
    record.set_header(record_header & ~kRecordHeaderTomstone);

    record_payload payload;
    payload.attatch_payload(record.get_payload());
    payload.set_length(record_size - (record.get_payload() - record_ptr));
    err = payload.encode_tuple(tuple);
    if (err != utils::OK) return err;

    page_header->set_free_space(record_offset + record_size);
    page_header->set_free_size(
        page_header->get_free_size() -
        (padding + record_size + sizeof(page_offset_t)));
    return utils::OK;
}

error_info page_base::validate_record_offset(page_offset_t record_offset) const
{
    if (record_offset < sizeof(page_header_t) ||
        record_offset >= header()->get_free_space())
        return utils::system_errors::system_EINVAL;
    return utils::OK;
}

error_info page_base::mark_record_tomstone(page_offset_t record_offset)
{
    error_info err = validate_record_offset(record_offset);
    if (err != utils::OK) return err;

    physical_record record;
    err = record.attach_record(page_ + record_offset);
    if (err != utils::OK) return err;
    record.set_tomstone();
    header()->set_crc32(compute_checksum());
    return utils::OK;
}

} // namespace wf::storage
