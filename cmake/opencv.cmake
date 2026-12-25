# OpenCV, for the photo digitiser (FR-IMP-03, ADR 0012): only the modules it needs, as static
# libraries. It is built once for each build folder, apart from this project, because its own
# configure step takes minutes and sets flags of its own.
FetchContent_Declare(OpenCV
    URL https://github.com/opencv/opencv/archive/refs/tags/4.14.0.tar.gz
    URL_HASH SHA256=ee8fb9b30eb60850431b4656447080e3737b56e45719c92b67f245950609f86e
    # A folder that is not there: only fetch the source, do not add it to this project.
    SOURCE_SUBDIR not-added
    SYSTEM)
FetchContent_MakeAvailable(OpenCV)

# Everything the digitiser has no use for is off, the third-party binaries first (THIRD_PARTY.md).
set(opencv_options -DBUILD_LIST=core,imgproc,calib3d,objdetect -DCMAKE_BUILD_TYPE=Release
    -DBUILD_WITH_STATIC_CRT=OFF)
foreach(option
    WITH_IPP WITH_FFMPEG WITH_FASTCV WITH_OBSENSOR WITH_TIMVX WITH_ITT WITH_CAROTENE WITH_KLEIDICV
    WITH_OPENCL WITH_OPENCLAMDFFT WITH_OPENCLAMDBLAS WITH_DIRECTX WITH_DIRECTML WITH_VULKAN
    WITH_LAPACK WITH_EIGEN WITH_PROTOBUF WITH_FLATBUFFERS WITH_QUIRC WITH_ADE
    WITH_JPEG WITH_PNG WITH_TIFF WITH_WEBP WITH_AVIF WITH_JASPER WITH_OPENJPEG WITH_OPENEXR
    WITH_MSMF WITH_DSHOW WITH_WIN32UI WITH_GSTREAMER WITH_1394 WITH_VTK
    BUILD_SHARED_LIBS BUILD_TESTS BUILD_PERF_TESTS BUILD_EXAMPLES BUILD_opencv_apps BUILD_JAVA
    BUILD_opencv_python3 BUILD_opencv_js BUILD_opencv_dnn BUILD_ITT CV_TRACE)
    list(APPEND opencv_options -D${option}=OFF)
endforeach()
if(APPLE)
    list(APPEND opencv_options -DCMAKE_OSX_ARCHITECTURES=${CMAKE_OSX_ARCHITECTURES})
endif()

# Built again when the source or the options change.
string(SHA256 opencv_key "${opencv_SOURCE_DIR};${opencv_options};${CMAKE_GENERATOR}")
string(SUBSTRING ${opencv_key} 0 12 opencv_key)
set(opencv_built ${opencv_BINARY_DIR}/built-${opencv_key})
if(NOT EXISTS ${opencv_built}/done)
    message(STATUS "Building OpenCV once for this build folder (about 6 minutes)")
    set(opencv_log ${opencv_BINARY_DIR}/build.log)
    set(opencv_platform)
    if(CMAKE_GENERATOR_PLATFORM)
        set(opencv_platform -A ${CMAKE_GENERATOR_PLATFORM})
    endif()
    execute_process(
        COMMAND ${CMAKE_COMMAND} -G ${CMAKE_GENERATOR} ${opencv_platform} -S ${opencv_SOURCE_DIR}
                -B ${opencv_BINARY_DIR}/tree ${opencv_options}
                -DCMAKE_INSTALL_PREFIX=${opencv_built}
        OUTPUT_FILE ${opencv_log} ERROR_FILE ${opencv_log} RESULT_VARIABLE opencv_failed)
    if(NOT opencv_failed)
        execute_process(
            COMMAND ${CMAKE_COMMAND} --build ${opencv_BINARY_DIR}/tree --config Release
                    --target install --parallel 6
            OUTPUT_FILE ${opencv_log} ERROR_FILE ${opencv_log} RESULT_VARIABLE opencv_failed)
    endif()
    if(opencv_failed)
        message(FATAL_ERROR "OpenCV did not build; see ${opencv_log}")
    endif()
    # The objects are a gigabyte and are not needed again.
    file(REMOVE_RECURSE ${opencv_BINARY_DIR}/tree)
    file(TOUCH ${opencv_built}/done)
endif()

set(OpenCV_STATIC ON)
find_package(OpenCV CONFIG REQUIRED COMPONENTS core imgproc calib3d objdetect
    PATHS ${opencv_built} NO_DEFAULT_PATH)
