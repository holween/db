#!
# @file Makefile
# @brief
# 存储模块
#
# @author niexw
# @email niexiaowen@uestc.edu.cn
#
INCLUDE := $(SOURCE_DIR)

override SUBDIRS :=

STATIC_LIBS := libstorage.a
PROGRAMS := test_tuple test_record test_page_clustered test_page_heap test_segment \
    test_buffer test_storage_integration

libstorage.a_SOURCES := error.cc record.cc page_common.cc page_clustered.cc page_heap.cc \
    segment.cc buffer.cc

test_tuple_SOURCES := test_tuple.cc
test_tuple_LOCAL_LIBS := -lutils

test_record_SOURCES := test_record.cc
test_record_LOCAL_LIBS := -lstorage -lutils

test_page_clustered_SOURCES := test_page_clustered.cc
test_page_clustered_LOCAL_LIBS := -lstorage -lutils
test_page_clustered_SYSTEM_LIBS := -lcrc32c

test_page_heap_SOURCES := test_page_heap.cc
test_page_heap_LOCAL_LIBS := -lstorage -lutils
test_page_heap_SYSTEM_LIBS := -lcrc32c

test_segment_SOURCES := test_segment.cc
test_segment_LOCAL_LIBS := -lstorage -lutils
test_segment_SYSTEM_LIBS := -lroaring

test_buffer_SOURCES := test_buffer.cc
test_buffer_LOCAL_LIBS := -lstorage -lio -lutils
test_buffer_SYSTEM_LIBS := -luring

test_storage_integration_SOURCES := test_storage_integration.cc
test_storage_integration_LOCAL_LIBS := -lstorage -lio -lutils
test_storage_integration_SYSTEM_LIBS := -lroaring -lcrc32c -luring

include $(SOURCE_DIR)/rules/program.mk
