file(GLOB_RECURSE UtilsSources CONFIGURE_DEPENDS "*.h" "*.hpp" "*.cpp")

add_library(Utils STATIC ${UtilsSources})

if(CCINO_UNITY_BUILD)
    set_target_properties(Utils PROPERTIES
        UNITY_BUILD ON
        UNITY_BUILD_BATCH_SIZE 0
    )
endif()

target_include_directories(Utils PUBLIC ${CMAKE_SOURCE_DIR})
target_link_libraries(Utils PUBLIC
    glm::glm
    nlohmann_json::nlohmann_json
)
