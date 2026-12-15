add_executable(InstanceParts
            main.cpp
)

target_link_libraries(InstanceParts PRIVATE RenderSys3D RenderSysEditor RenderSysWalnut ExampleCommon)

target_compile_definitions(InstanceParts PRIVATE
    RESOURCE_DIR="${CMAKE_SOURCE_DIR}/src/resources"
)
