# Dev-only tools built with the tests, never installed or shipped.

# Writes avatar OBJs for visual checks and times shape and pose evaluation (M0 Spike C).
add_executable(fuail-avatar-dump avatar_dump.cpp)
target_link_libraries(fuail-avatar-dump PRIVATE fuail::core)
fuail_first_party_options(fuail-avatar-dump)
