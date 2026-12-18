# Reads the link maps of three examples and checks which optional render
# service objects each one kept. Run with -DMAP_DIR=<dir holding <target>.map>.

if(NOT MAP_DIR)
    message(FATAL_ERROR "check_render_service_links.cmake requires -DMAP_DIR")
endif()

set(service_objects
    runtime_all_services.cpp.o
    runtime_lighting.cpp.o
    runtime_meshes.cpp.o
    runtime_models.cpp.o
    runtime_text_3d.cpp.o
    runtime_voxels.cpp.o
    voxel_surfaces.cpp.o
    rmodels.c.o
)

function(expect_objects target)
    cmake_parse_arguments(EXPECT "" "" "KEPT;LEFT_OUT" ${ARGN})
    set(map "${MAP_DIR}/${target}.map")
    if(NOT EXISTS "${map}")
        message(SEND_ERROR "${target}: no link map at ${map}")
        return()
    endif()
    file(READ "${map}" text)
    foreach(object IN LISTS EXPECT_KEPT)
        string(FIND "${text}" "${object}" at)
        if(at EQUAL -1)
            message(SEND_ERROR "${target} does not link ${object}")
        endif()
    endforeach()
    foreach(object IN LISTS EXPECT_LEFT_OUT)
        string(FIND "${text}" "${object}" at)
        if(NOT at EQUAL -1)
            message(SEND_ERROR "${target} links ${object}, which it never uses")
        endif()
    endforeach()
endfunction()

expect_objects(example_blue_square_generated
    KEPT runtime.cpp.o
    LEFT_OUT ${service_objects}
)
expect_objects(example_model_renderer_generated
    KEPT runtime_models.cpp.o runtime_lighting.cpp.o rmodels.c.o
    LEFT_OUT runtime_all_services.cpp.o runtime_voxels.cpp.o voxel_surfaces.cpp.o
)
expect_objects(example_robot_sandbox_generated
    KEPT runtime_voxels.cpp.o voxel_surfaces.cpp.o runtime_lighting.cpp.o
    LEFT_OUT runtime_all_services.cpp.o
)
