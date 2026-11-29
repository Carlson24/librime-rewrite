project(rime-rewrite)
cmake_minimum_required(VERSION 3.10)

aux_source_directory(src rewrite_src)

add_library(rime-rewrite-objs OBJECT ${rewrite_src})
if(BUILD_SHARED_LIBS)
  set_target_properties(rime-rewrite-objs
    PROPERTIES
    POSITION_INDEPENDENT_CODE ON)
endif()

set(plugin_name rime-rewrite PARENT_SCOPE)
set(plugin_objs $<TARGET_OBJECTS:rime-rewrite-objs> PARENT_SCOPE)
set(plugin_deps ${rime_library} PARENT_SCOPE)
set(plugin_modules "rewrite" PARENT_SCOPE)
