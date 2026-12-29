add_executable(HeadlessRender HeadlessRender/main.cpp)
target_link_libraries(HeadlessRender PRIVATE RenderSys3D)
add_test(NAME HeadlessRender COMMAND HeadlessRender)

add_executable(InstanceTransforms InstanceTransforms/main.cpp)
target_link_libraries(InstanceTransforms PRIVATE RenderSys3D)
add_test(NAME InstanceTransforms COMMAND InstanceTransforms)

add_executable(NormalTransform NormalTransform/main.cpp)
target_link_libraries(NormalTransform PRIVATE RenderSys3D)
target_compile_definitions(NormalTransform PRIVATE RESOURCE_DIR="${CMAKE_SOURCE_DIR}/src/resources")
add_test(NAME NormalTransform COMMAND NormalTransform)

add_executable(TangentGeneration TangentGeneration/main.cpp)
target_link_libraries(TangentGeneration PRIVATE RenderSys3D)
target_compile_definitions(TangentGeneration PRIVATE RESOURCE_DIR="${CMAKE_SOURCE_DIR}/src/resources")
add_test(NAME TangentGeneration.mirrored COMMAND TangentGeneration mirrored)
add_test(NAME TangentGeneration.sponza COMMAND TangentGeneration sponza)
