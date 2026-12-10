# The writers of the video to the disk: the archive in segments, the demo video in one file and the
# clips of the violations. (The live stream is in ../stream.) It links the board libraries, so it is
# cross-compile only.
if(CMAKE_CROSSCOMPILING)
    add_library(sinks_lib STATIC record_worker.cpp demo_video_worker.cpp clip_worker.cpp)
    target_include_directories(sinks_lib PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
    target_link_libraries(
        sinks_lib
        PUBLIC logger_lib options_lib record_lib clip_lib
        PRIVATE mux_lib video_lib store_lib
    )
endif()
