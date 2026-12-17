# Copyright 2026 The IREE Authors
#
# Licensed under the Apache License v2.0 with LLVM Exceptions.
# See https://llvm.org/LICENSE.txt for license information.
# SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception

include(iree_third_party_helpers)

function(iree_configure_edge264)
  if(TARGET iree::third_party::edge264)
    return()
  endif()
  # src/edge264.c is the single translation unit and includes the other
  # sources. One build of it serves every CPU; the per-microarchitecture
  # variants of the upstream Makefile are not built.
  iree_dependency_require_pinned_source_allowed("edge264")
  iree_populate_locked_fetch_content(edge264 _edge264_source_dir)
  add_library(iree_edge264_decoder STATIC
    "${_edge264_source_dir}/src/edge264.c")
  target_include_directories(iree_edge264_decoder SYSTEM PUBLIC
    "${_edge264_source_dir}")
  # The pinned decoder owns its implementation warning policy.
  target_compile_options(iree_edge264_decoder PRIVATE
    -flax-vector-conversions -w)
  set_target_properties(iree_edge264_decoder PROPERTIES
    C_STANDARD 11
    C_EXTENSIONS ON
    POSITION_INDEPENDENT_CODE ON)
  find_package(Threads REQUIRED)
  target_link_libraries(iree_edge264_decoder PUBLIC Threads::Threads)
  iree_add_alias_interface(iree::third_party::edge264 iree_edge264_decoder)
endfunction()
