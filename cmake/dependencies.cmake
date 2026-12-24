# Every third-party dependency is declared here and listed in third_party/dependencies.json.
# SYSTEM keeps their headers out of first-party warnings-as-errors.
include(FetchContent)

FetchContent_Declare(nlohmann_json
    URL https://github.com/nlohmann/json/releases/download/v3.12.0/json.tar.xz
    URL_HASH SHA256=42f6e95cad6ec532fd372391373363b62a14af6d771056dbfc86160e6dfff7aa
    SYSTEM)

# miniz: zip reading and writing for the .fuail container (D13). The release archive holds the
# amalgamated miniz.c/miniz.h, built by fuail-core.
FetchContent_Declare(miniz
    URL https://github.com/richgel999/miniz/releases/download/3.1.2/miniz-3.1.2.zip
    URL_HASH SHA256=f0446d863f9c19926ad9483c523fdc42e42b8d4a6a431d27e09d49c79a140d9a
    SYSTEM)

# pugixml: XML reader for SVG import (FR-IMP-01). XPath is not needed.
FetchContent_Declare(pugixml
    URL https://github.com/zeux/pugixml/releases/download/v1.16/pugixml-1.16.tar.gz
    URL_HASH SHA256=4cee1ca4aad395170f4c7a07824f3bdd41f28316c6e1e1090a1425b278ec0b4b
    SYSTEM)

# fast_float: locale-independent from_chars for doubles (SVG and DXF numbers). Apple's libc++
# has no floating-point std::from_chars. Header-only; used under its MIT licence.
set(FASTFLOAT_INSTALL OFF CACHE BOOL "" FORCE)
FetchContent_Declare(fast_float
    URL https://github.com/fastfloat/fast_float/archive/refs/tags/v8.4.0.tar.gz
    URL_HASH SHA256=0bf4277827259720028bbef6c11d400f07482608bea5952b289baaef6af141a4
    SYSTEM)

FetchContent_Declare(doctest
    URL https://github.com/doctest/doctest/archive/refs/tags/v2.4.12.tar.gz
    URL_HASH SHA256=73381c7aa4dee704bd935609668cf41880ea7f19fa0504a200e13b74999c2d70
    SYSTEM)

# Dawn (WebGPU, D3): Google's prebuilt Release archives, consumed through their CMake package.
# Static libraries only; link dawn::webgpu_dawn and nothing else from the package.
if(WIN32)
    # LESSON-BUILD-004: a prebuilt MSVC library sets the minimum toolset.
    # The archive is built with Visual Studio 2026; an older MSVC STL lacks symbols it needs
    # (docs/adr/0001-windows-toolchain-vs2026.md). Fail here rather than at link time.
    if(MSVC AND MSVC_VERSION LESS 1950)
        message(FATAL_ERROR "The pinned Dawn release needs MSVC 14.50 or later (Visual Studio "
            "2026), but this compiler is MSVC_VERSION ${MSVC_VERSION}. Install Visual Studio 2026 "
            "with the C++ workload and use the 'windows' preset.")
    endif()
    FetchContent_Declare(Dawn
        URL https://github.com/google/dawn/releases/download/v20261204.172925/Dawn-46a766f6195ba35f28cf7aa1baa7e344cdfa1375-windows-latest-Release.tar.gz
        URL_HASH SHA256=74bf57e2b792dd3dad7cbd56b90d8754606b4fcff47f79a6e1ef9be0a3ca7412)
elseif(APPLE)
    FetchContent_Declare(Dawn
        URL https://github.com/google/dawn/releases/download/v20261204.172925/Dawn-46a766f6195ba35f28cf7aa1baa7e344cdfa1375-macos-latest-Release.tar.gz
        URL_HASH SHA256=0d7415e531b8c145037a49076dd898097214f41765ff2036f97a47cfe0ec76a3)
else()
    FetchContent_Declare(Dawn
        URL https://github.com/google/dawn/releases/download/v20261204.172925/Dawn-46a766f6195ba35f28cf7aa1baa7e344cdfa1375-ubuntu-latest-Release.tar.gz
        URL_HASH SHA256=15da21ebd677d742c5187a17ec4ce46be0f87d5d8d15337d9ecf4c29e29ee1e1)
endif()

FetchContent_Declare(glfw
    URL https://github.com/glfw/glfw/releases/download/3.5.1/glfw-3.5.1.zip
    URL_HASH SHA256=ea79bc5feffc254c87291980c2d0bce9acebb68c4983b79f961dcd2cb8a611a0
    SYSTEM)

FetchContent_Declare(imgui
    URL https://github.com/ocornut/imgui/archive/refs/tags/v1.93.1-docking.tar.gz
    URL_HASH SHA256=055a0b9023905e7ad9c0852706a7b19ca4cc8a34e56f4b25732edb9d8efda961
    SYSTEM)

FetchContent_Declare(stb
    URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
    URL_HASH SHA256=87e9ecd2d2e0cb8fa35bf5a93ea6ca3999595ea4f0a4738ed1aac0a34cbd4da9
    SYSTEM)

# CDT, constrained Delaunay triangulation for the mesher (FR-SIM-01). Header-only and unmodified:
# D14 allows MPL-2.0 for unmodified files only. Its CMake project is in the archive's CDT folder.
FetchContent_Declare(CDT
    URL https://github.com/artem-ogre/CDT/archive/refs/tags/2.1.0.tar.gz
    URL_HASH SHA256=4b17289c589fbaf3a961f250809f55a9e6ceccc627fbc36ded3a151c81fa7d43
    SOURCE_SUBDIR CDT
    SYSTEM)

# cgltf: glTF 2.0 reader for imported avatars (FR-AVA-07). A single header; its implementation
# is built by fuail-core from that header, unmodified.
FetchContent_Declare(cgltf
    URL https://github.com/jkuhlmann/cgltf/archive/refs/tags/v1.15.tar.gz
    URL_HASH SHA256=84e352092e5cd6aab7f66de62ddb66beb5e6f18d412ca9d12950d7a55bfef25a
    SYSTEM)

# ufbx: FBX reader for imported avatars (FR-AVA-07). The archive's ufbx.c and ufbx.h are built
# unmodified by fuail-core; nothing else in the archive is used.
FetchContent_Declare(ufbx
    URL https://github.com/ufbx/ufbx/archive/refs/tags/v0.24.0.tar.gz
    URL_HASH SHA256=88905580adc06bac03540c5b9bb0320227983ae8314278578d27651cd83999f6
    SYSTEM)

# Noto Sans Regular (NotoSans-v2.015) from the notofonts release site; covers Irish orthography
# (NFR-UX-04). A single file, so it is not extracted.
FetchContent_Declare(noto_sans
    URL https://github.com/notofonts/notofonts.github.io/raw/28b15b4b43b7bed62b5cf6e6b0b5ff5846270535/fonts/NotoSans/unhinted/ttf/NotoSans-Regular.ttf
    URL_HASH SHA256=f3961a9cde016d41a4879aecda1474d3a36d6bf54fa0e4643de029cc2248b0e8
    DOWNLOAD_NO_EXTRACT TRUE)

set(PUGIXML_NO_XPATH ON CACHE BOOL "" FORCE)
set(PUGIXML_INSTALL OFF CACHE BOOL "" FORCE)

set(GLFW_BUILD_DOCS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(GLFW_BUILD_EXAMPLES OFF CACHE BOOL "" FORCE)
set(GLFW_INSTALL OFF CACHE BOOL "" FORCE)
# Linux builds only for the lint job (D19 targets Windows and macOS); X11 alone is enough there.
set(GLFW_BUILD_WAYLAND OFF CACHE BOOL "" FORCE)

FetchContent_MakeAvailable(nlohmann_json miniz pugixml fast_float doctest Dawn glfw imgui stb noto_sans CDT cgltf ufbx)

# The Dawn package links Threads::Threads but does not look it up itself.
find_package(Threads REQUIRED)
# The Linux archive keeps its package config in lib64/, which CMake does not search on Debian-based
# systems, so that directory is named explicitly.
find_package(Dawn CONFIG REQUIRED
    PATHS ${dawn_SOURCE_DIR} ${dawn_SOURCE_DIR}/lib64/cmake/Dawn
    NO_DEFAULT_PATH)
