# fuail-cli: headless command-line runner (FR-APP-09).
add_executable(fuail-cli src/main.cpp)
target_link_libraries(fuail-cli PRIVATE fuail::core fuail::sim_gpu fuail::render
    nlohmann_json::nlohmann_json)
if(WIN32)
    target_compile_definitions(fuail-cli PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()
fuail_first_party_options(fuail-cli)
