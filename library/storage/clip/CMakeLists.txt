# Video around the violations: plain C++ and POSIX file calls, builds on the PC.
add_library(clip_lib STATIC clip_inbox.cpp clip_writer.cpp)

target_include_directories(clip_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

target_link_libraries(clip_lib PUBLIC logger_lib store_lib record_lib Threads::Threads)
