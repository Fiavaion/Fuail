# Every third-party dependency is declared here and listed in third_party/dependencies.json.
# SYSTEM keeps their headers out of first-party warnings-as-errors.
include(FetchContent)

FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    SYSTEM)

FetchContent_Declare(doctest
    URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
    URL_HASH SHA256=73381c7aa4dee704bd935609668cf41880ea7f19fa0504a200e13b74999c2d70
    SYSTEM)

FetchContent_Declare(gsl
    URL https://ftp.gnu.org/gnu/gsl/gsl-2.8.tar.gz
    SYSTEM)

FetchContent_MakeAvailable(nlohmann_json doctest)
