cmake_minimum_required(VERSION 3.16)

project(stackchan_firmware_tests LANGUAGES CXX)

enable_testing()

add_executable(motion_math_test
    motion_math_test.cpp
    ../main/stackchan/motion/motion_math.cpp
)

target_include_directories(motion_math_test PRIVATE
    ../main
)

target_compile_features(motion_math_test PRIVATE cxx_std_17)

add_test(NAME motion_math_test COMMAND $<TARGET_FILE:motion_math_test>)

add_executable(pomodoro_test
    pomodoro_test.cpp
    ../main/apps/app_pomodoro/pomodoro_session.cpp
    ../main/apps/app_pomodoro/pomodoro_gesture.cpp
    ../main/apps/app_pomodoro/pomodoro_chime.cpp
)

target_include_directories(pomodoro_test PRIVATE
    ../main
)

target_compile_features(pomodoro_test PRIVATE cxx_std_17)
target_compile_options(pomodoro_test PRIVATE -Wall -Wextra -Werror)

add_test(NAME pomodoro_test COMMAND $<TARGET_FILE:pomodoro_test>)

add_executable(reply_audio_metrics_test reply_audio_metrics_test.cpp)
target_include_directories(reply_audio_metrics_test PRIVATE ../main)
target_compile_features(reply_audio_metrics_test PRIVATE cxx_std_17)
add_test(NAME reply_audio_metrics_test COMMAND $<TARGET_FILE:reply_audio_metrics_test>)
