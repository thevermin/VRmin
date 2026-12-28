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

# Los sonidos de los paisajes vienen en Ogg Vorbis (stb_vorbis, dominio público)
add_library(vorbis STATIC stb/stb_vorbis.c)
target_compile_options(vorbis PRIVATE -O2 -w)

# VRmin OS: el detector de teclados y notebooks (NanoDet con ncnn, BSD 3-Clause; compilado sin RTTI ni excepciones: va en
# su propia biblioteca para que eso no toque al resto)
set(ncnn_DIR ${CMAKE_CURRENT_SOURCE_DIR}/ncnn/lib/cmake/ncnn)
find_package(ncnn REQUIRED)
add_library(kbdetect STATIC kbdetect.cpp)
target_link_libraries(kbdetect PRIVATE ncnn android)

# La conexión cifrada con la Mac (TLS 1.3 con Mbed TLS), el mismo código que usa VRmin Host
set(COMUN ${CMAKE_CURRENT_SOURCE_DIR}/../../../../../comun)
file(GLOB MBEDTLS_C ${COMUN}/mbedtls/library/*.c)
add_library(red STATIC ${COMUN}/red.c ${MBEDTLS_C})
target_include_directories(red PUBLIC ${COMUN} PRIVATE ${COMUN}/mbedtls/include ${COMUN}/mbedtls/library)
target_compile_definitions(red PRIVATE "MBEDTLS_CONFIG_FILE=\"red_mbedtls.h\"")
target_compile_options(red PRIVATE -O2)

add_library(qvbclient SHARED main.cpp widgets.cpp widgets_jni.cpp)
set(CMAKE_SHARED_LINKER_FLAGS "${CMAKE_SHARED_LINKER_FLAGS} -u ANativeActivity_onCreate")
target_link_libraries(qvbclient red kbdetect quickjs vorbis native_app_glue OpenXR::openxr_loader android log EGL GLESv3 mediandk camera2ndk aaudio nativewindow z)
