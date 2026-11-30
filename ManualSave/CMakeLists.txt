find_path(CR_INCLUDE_DIRS "cr.h")

file(GLOB_RECURSE SRC_FILES
        CONFIGURE_DEPENDS
        Src/*.cpp
        Src/*.c
        Src/*.hpp
        Src/*.h
)

add_library(ManualSave SHARED ${SRC_FILES})

set_target_properties(ManualSave PROPERTIES PREFIX "" OUTPUT_NAME ManualSave)

target_include_directories(ManualSave PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/Src
        ${CR_INCLUDE_DIRS}
)

target_link_libraries(ManualSave PRIVATE ZKntSdkInterface imgui::imgui minhook::minhook)
