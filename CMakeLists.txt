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

# Install the preset tables as <shared_data_dir>/rewriter, where the compiler
# and preset catalog look for presets.yaml and the .txt rewrite tables.
if(DEFINED RIME_DATA_DIR)
  file(GLOB rewrite_preset_files CONFIGURE_DEPENDS LIST_DIRECTORIES false
    "${CMAKE_CURRENT_SOURCE_DIR}/examples/rewrite/*")
  install(FILES ${rewrite_preset_files}
    DESTINATION "${CMAKE_INSTALL_FULL_DATADIR}/${RIME_DATA_DIR}/rewriter")
endif()
