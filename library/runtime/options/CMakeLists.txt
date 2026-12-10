# The video files of the demo: plain C++, builds on the PC.
add_library(input_videos_lib STATIC input_videos.cpp)
target_include_directories(input_videos_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
target_link_libraries(input_videos_lib PUBLIC logger_lib)

# Command line of the application. It reads the constants of the board libraries, so it is
# cross-compile only.
if(CMAKE_CROSSCOMPILING)
    add_library(options_lib STATIC app_options.cpp)
    target_include_directories(options_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(
        options_lib
        PUBLIC logger_lib
               input_videos_lib
               config_lib
               geometry_lib
               jpeg_lib
               video_lib
               rule_lib
               store_lib
               record_lib
               clip_lib
               stream_lib
    )
endif()
