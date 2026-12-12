cmake_minimum_required(VERSION 3.22.1)
project(faraway C)

add_library(native_app_glue STATIC ${ANDROID_NDK}/sources/android/native_app_glue/android_native_app_glue.c)
target_include_directories(native_app_glue PUBLIC ${ANDROID_NDK}/sources/android/native_app_glue)

add_library(faraway SHARED android_main.c game.c world.c character.c)
set_target_properties(faraway PROPERTIES C_STANDARD 11)
# -O3 + fast-math for the start-up light baking; hidden visibility + gc-sections keep the .so tiny
target_compile_options(faraway PRIVATE -O3 -ffast-math -fvisibility=hidden -ffunction-sections -fdata-sections -Wall -Wno-unused-function)
target_link_options(faraway PRIVATE -u ANativeActivity_onCreate -Wl,--gc-sections -Wl,--strip-all)
target_link_libraries(faraway native_app_glue android EGL GLESv3 log m)
