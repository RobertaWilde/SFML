# Standalone build for the scene-isolated texture upload pipeline tests.
#
# This project deliberately does not depend on SFML's graphics/window stack or
# on FetchContent: the pipeline is pure C++17 + threads and the Catch2 v2
# single header is vendored under third_party/. Configure and run:
#
#   cmake -S test/TextureUpload -B /tmp/texture-upload-tests
#   cmake --build /tmp/texture-upload-tests -j
#   ctest --test-dir /tmp/texture-upload-tests --output-on-failure
#
# Sanitizer builds:
#   cmake -S test/TextureUpload -B /tmp/tu-tsan -DTEXTURE_UPLOAD_SANITIZE_THREAD=ON
#   cmake --build /tmp/tu-tsan -j && ctest --test-dir /tmp/tu-tsan --output-on-failure

cmake_minimum_required(VERSION 3.16)
project(TextureUploadTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(TEXTURE_UPLOAD_SANITIZE_THREAD "Build the tests with ThreadSanitizer" OFF)
option(TEXTURE_UPLOAD_SANITIZE_ADDRESS "Build the tests with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

find_package(Threads REQUIRED)

set(TEXTURE_UPLOAD_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../..")

add_library(texture_upload STATIC
    "${TEXTURE_UPLOAD_ROOT}/src/SFML/TextureUpload/TextureDescriptor.cpp"
    "${TEXTURE_UPLOAD_ROOT}/src/SFML/TextureUpload/BandwidthLimiter.cpp"
    "${TEXTURE_UPLOAD_ROOT}/src/SFML/TextureUpload/SceneTextureStore.cpp"
    "${TEXTURE_UPLOAD_ROOT}/src/SFML/TextureUpload/TextureUploadService.cpp"
)
target_include_directories(texture_upload PUBLIC
    "${TEXTURE_UPLOAD_ROOT}/include"
)
target_link_libraries(texture_upload PUBLIC Threads::Threads)

if(MSVC)
    target_compile_options(texture_upload PRIVATE /W4 /permissive-)
else()
    target_compile_options(texture_upload PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
endif()

add_executable(texture_upload_tests TextureUpload.test.cpp)
target_include_directories(texture_upload_tests PRIVATE
    SYSTEM "${CMAKE_CURRENT_SOURCE_DIR}/third_party"
)
target_link_libraries(texture_upload_tests PRIVATE texture_upload)

if(MSVC)
    target_compile_options(texture_upload_tests PRIVATE /W4 /permissive-)
else()
    target_compile_options(texture_upload_tests PRIVATE -Wall -Wextra -Wpedantic -Wshadow)
endif()

if(TEXTURE_UPLOAD_SANITIZE_THREAD)
    target_compile_options(texture_upload PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
    target_compile_options(texture_upload_tests PRIVATE -fsanitize=thread -fno-omit-frame-pointer)
    target_link_options(texture_upload PRIVATE -fsanitize=thread)
    target_link_options(texture_upload_tests PRIVATE -fsanitize=thread)
endif()

if(TEXTURE_UPLOAD_SANITIZE_ADDRESS)
    target_compile_options(texture_upload PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_compile_options(texture_upload_tests PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(texture_upload PRIVATE -fsanitize=address,undefined)
    target_link_options(texture_upload_tests PRIVATE -fsanitize=address,undefined)
endif()

enable_testing()
add_test(
    NAME texture_upload_tests
    COMMAND texture_upload_tests --reporter console
)

# The timing case sleeps for roughly one second by design; keep ctest's default
# timeout far above that while still catching a deadlock.
set_tests_properties(texture_upload_tests PROPERTIES TIMEOUT 120)
