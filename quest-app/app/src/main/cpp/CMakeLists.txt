cmake_minimum_required(VERSION 3.22.1)
project(qvbclient CXX C)
set(CMAKE_CXX_STANDARD 17)

add_library(native_app_glue STATIC ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
target_include_directories(native_app_glue PUBLIC ${ANDROID_NDK}/sources/android/native_app_glue)

find_package(OpenXR REQUIRED CONFIG)

# Motor de JavaScript de los widgets (quickjs-ng, MIT): solo el motor, sin acceso a archivos ni a la red
add_library(quickjs STATIC quickjs/quickjs.c quickjs/libregexp.c quickjs/libunicode.c quickjs/dtoa.c)
target_compile_definitions(quickjs PRIVATE _GNU_SOURCE)
target_compile_options(quickjs PRIVATE -O2 -w)

add_library(qvbclient SHARED main.cpp widgets.cpp widgets_jni.cpp)
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")
target_link_libraries(qvbclient quickjs native_app_glue OpenXR::openxr_loader android log EGL GLESv3 mediandk camera2ndk aaudio nativewindow z)
