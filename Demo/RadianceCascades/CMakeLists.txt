add_library(RadianceCascadesScene STATIC RC.cpp)
target_link_libraries(RadianceCascadesScene PUBLIC Context)

add_executable(RadianceCascades main.cpp)
target_link_libraries(RadianceCascades PRIVATE RadianceCascadesScene SDL3::SDL3-static)

# 着色器由 GeneratorMain 扫描本文件中的 AddCS / AddVSAndFS 生成, 运行前必须先生成
add_dependencies(RadianceCascades GenerateShaderIR)
