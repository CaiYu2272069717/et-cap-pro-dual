cmake_minimum_required(VERSION 3.23)

if(NOT DEFINED CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE "Release" CACHE STRING "Build type" FORCE)
endif()

project(et_qt_uvc_smoke LANGUAGES C CXX)

if(MSVC AND CMAKE_GENERATOR MATCHES "Ninja")
  if(CMAKE_CL_SHOWINCLUDES_PREFIX MATCHES "^娉")
    set(CMAKE_CL_SHOWINCLUDES_PREFIX "注意: 包含文件: ")
  endif()
endif()

set(CMAKE_C_STANDARD 99)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

if(WIN32)
  enable_language(RC)
endif()

option(ETCAP_ENABLE_DIRECTML "Use ONNX Runtime DirectML for GPU inference on Windows" ON)
set(ETCAP_DIRECTML_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.deps/onnxruntime-directml/1.24.4" CACHE PATH
    "Extracted ONNX Runtime DirectML dependency root")

set(LOCAL_QT_PREFIX "${CMAKE_CURRENT_SOURCE_DIR}/.conda-etcap-pro/Library")
if(EXISTS "${LOCAL_QT_PREFIX}/lib/cmake/Qt6/Qt6Config.cmake")
  list(PREPEND CMAKE_PREFIX_PATH "${LOCAL_QT_PREFIX}")
  set(ETCAP_RUNTIME_PREFIX "${LOCAL_QT_PREFIX}")
elseif(CMAKE_PREFIX_PATH AND EXISTS "${CMAKE_PREFIX_PATH}/lib/cmake/Qt6/Qt6Config.cmake")
  set(ETCAP_RUNTIME_PREFIX "${CMAKE_PREFIX_PATH}")
elseif(EXISTS "D:/xdclab-env/env/Library/lib/cmake/Qt6/Qt6Config.cmake")
  list(PREPEND CMAKE_PREFIX_PATH "D:/xdclab-env/env/Library")
  set(ETCAP_RUNTIME_PREFIX "D:/xdclab-env/env/Library")
elseif(DEFINED ENV{CONDA_PREFIX} AND EXISTS "$ENV{CONDA_PREFIX}/Library/lib/cmake/Qt6/Qt6Config.cmake")
  list(PREPEND CMAKE_PREFIX_PATH "$ENV{CONDA_PREFIX}/Library")
  set(ETCAP_RUNTIME_PREFIX "$ENV{CONDA_PREFIX}/Library")
else()
  set(ETCAP_RUNTIME_PREFIX "")
endif()

set(THIRD_PARTY_DIR "${CMAKE_CURRENT_SOURCE_DIR}/third_party")
set(LIBUSB_DIR "${THIRD_PARTY_DIR}/libusb")
set(LIBUVC_DIR "${THIRD_PARTY_DIR}/libuvc")

if(NOT EXISTS "${LIBUSB_DIR}/libusb/core.c")
  message(FATAL_ERROR "libusb source is missing. Expected ${LIBUSB_DIR}/libusb/core.c")
endif()
if(NOT EXISTS "${LIBUVC_DIR}/src/stream.c")
  message(FATAL_ERROR "libuvc source is missing. Expected ${LIBUVC_DIR}/src/stream.c")
endif()

set(ETCAP_APP_ICON_ICO "${CMAKE_CURRENT_SOURCE_DIR}/resources/icons/app_icon.ico")
set(ETCAP_APP_ICON_RC "")
if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/resources/windows/et_cap_qt.rc.in" AND EXISTS "${ETCAP_APP_ICON_ICO}")
  set(ETCAP_APP_ICON_RC "${CMAKE_CURRENT_BINARY_DIR}/et_cap_app_icon.rc")
  configure_file(resources/windows/et_cap_qt.rc.in "${ETCAP_APP_ICON_RC}" @ONLY)
  set_source_files_properties("${ETCAP_APP_ICON_RC}" PROPERTIES
    OBJECT_DEPENDS "${ETCAP_APP_ICON_ICO}"
  )
endif()

function(etcap_apply_app_icon target_name)
  if(WIN32 AND ETCAP_APP_ICON_RC)
    target_sources(${target_name} PRIVATE "${ETCAP_APP_ICON_RC}")
  endif()
endfunction()

add_library(pthread_shim STATIC
  cmake/pthread_shim.c
)
target_include_directories(pthread_shim PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake"
)
if(MSVC)
  target_compile_definitions(pthread_shim PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
endif()

add_library(libusb_static STATIC
  "${LIBUSB_DIR}/libusb/core.c"
  "${LIBUSB_DIR}/libusb/descriptor.c"
  "${LIBUSB_DIR}/libusb/hotplug.c"
  "${LIBUSB_DIR}/libusb/io.c"
  "${LIBUSB_DIR}/libusb/strerror.c"
  "${LIBUSB_DIR}/libusb/sync.c"
  "${LIBUSB_DIR}/libusb/os/events_windows.c"
  "${LIBUSB_DIR}/libusb/os/threads_windows.c"
  "${LIBUSB_DIR}/libusb/os/windows_common.c"
  "${LIBUSB_DIR}/libusb/os/windows_usbdk.c"
  "${LIBUSB_DIR}/libusb/os/windows_winusb.c"
)
target_include_directories(libusb_static PUBLIC
  "${LIBUSB_DIR}/libusb"
  "${LIBUSB_DIR}/msvc"
)
target_compile_definitions(libusb_static PUBLIC
  _WIN32_WINNT=_WIN32_WINNT_VISTA
  _CRT_SECURE_NO_WARNINGS
)
if(MSVC)
  target_compile_options(libusb_static PRIVATE /W3 /wd4018 /wd4100 /wd4127 /wd4200 /wd4201 /wd4324 /wd4996)
endif()
target_link_libraries(libusb_static PUBLIC setupapi cfgmgr32 ole32 advapi32)

add_library(uvc_static STATIC
  "${LIBUVC_DIR}/src/ctrl.c"
  "${LIBUVC_DIR}/src/ctrl-gen.c"
  "${LIBUVC_DIR}/src/device.c"
  "${LIBUVC_DIR}/src/diag.c"
  "${LIBUVC_DIR}/src/frame.c"
  "${LIBUVC_DIR}/src/init.c"
  "${LIBUVC_DIR}/src/misc.c"
  "${LIBUVC_DIR}/src/stream.c"
)
target_include_directories(uvc_static PUBLIC
  "${LIBUVC_DIR}/include"
  "${LIBUVC_DIR}/src"
  "${LIBUSB_DIR}/libusb"
  "${CMAKE_CURRENT_SOURCE_DIR}/cmake"
)
target_compile_definitions(uvc_static PUBLIC
  WIN32_LEAN_AND_MEAN
  NOMINMAX
  _CRT_SECURE_NO_WARNINGS
  _TIMESPEC_DEFINED
)
if(MSVC)
  target_compile_options(uvc_static PRIVATE /W3 /wd4018 /wd4090 /wd4100 /wd4113 /wd4133 /wd4146 /wd4244 /wd4267 /wd4996)
endif()
target_link_libraries(uvc_static PUBLIC libusb_static pthread_shim winmm ws2_32)

add_library(uvc_camera_profiles STATIC
  src/uvc_camera_profiles.cpp
)
target_include_directories(uvc_camera_profiles PUBLIC
  "${CMAKE_CURRENT_SOURCE_DIR}/src"
)
target_link_libraries(uvc_camera_profiles PUBLIC uvc_static)

add_executable(uvc_smoke src/uvc_smoke.cpp)
target_link_libraries(uvc_smoke PRIVATE uvc_camera_profiles)
if(MSVC)
  target_compile_options(uvc_smoke PRIVATE /W4 /permissive- /utf-8)
endif()

add_executable(uvc_descriptor_dump src/uvc_descriptor_dump.cpp)
target_link_libraries(uvc_descriptor_dump PRIVATE libusb_static)
if(MSVC)
  target_compile_options(uvc_descriptor_dump PRIVATE /W4 /permissive- /utf-8)
endif()

include(CTest)
if(WIN32)
  if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(FATAL_ERROR "Native camera recovery requires an x64 Windows build")
  endif()
  if(MSVC AND NOT CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
    message(FATAL_ERROR "Native camera recovery requires the x64 MSVC toolchain")
  endif()
  # Same read-only implementation, separate CRT variants for the Qt client and /MT helper.
  add_library(native_camera_recovery_read STATIC src/native_camera_recovery_windows.cpp)
  add_library(native_camera_recovery_read_helper STATIC src/native_camera_recovery_windows.cpp)
  foreach(target native_camera_recovery_read native_camera_recovery_read_helper)
    target_include_directories(${target} PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_definitions(${target} PUBLIC UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(${target} PUBLIC setupapi cfgmgr32)
    if(MSVC)
      target_compile_options(${target} PRIVATE /W4 /permissive- /utf-8)
    endif()
  endforeach()
  add_executable(camera_driver_restore src/native_camera_recovery_helper.cpp)
  target_link_libraries(camera_driver_restore PRIVATE native_camera_recovery_read_helper newdev advapi32)
  if(MSVC)
    set_property(TARGET native_camera_recovery_read_helper camera_driver_restore PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
    target_compile_options(camera_driver_restore PRIVATE /W4 /permissive- /utf-8)
    target_link_options(camera_driver_restore PRIVATE /DEPENDENTLOADFLAG:0x800 "/MANIFESTUAC:level='asInvoker' uiAccess='false'")
  endif()
  set(ETCAP_NATIVE_RECOVERY_HASH "${CMAKE_CURRENT_BINARY_DIR}/generated/native_camera_recovery_hash.h")
  add_custom_command(OUTPUT "${ETCAP_NATIVE_RECOVERY_HASH}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_CURRENT_BINARY_DIR}/generated"
    COMMAND ${CMAKE_COMMAND} "-DHELPER=$<TARGET_FILE:camera_driver_restore>" "-DOUTPUT=${ETCAP_NATIVE_RECOVERY_HASH}"
            -P "${CMAKE_CURRENT_SOURCE_DIR}/cmake/hash_native_camera_recovery.cmake"
    DEPENDS camera_driver_restore "${CMAKE_CURRENT_SOURCE_DIR}/cmake/hash_native_camera_recovery.cmake"
    VERBATIM)
endif()
if(BUILD_TESTING)
  add_executable(native_camera_recovery_policy_tests src/native_camera_recovery_policy_tests.cpp)
  target_include_directories(native_camera_recovery_policy_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(native_camera_recovery_policy_tests PRIVATE /W4 /permissive- /utf-8)
  endif()
  add_test(NAME native_camera_recovery_policy_tests COMMAND native_camera_recovery_policy_tests)

  add_executable(uvc_camera_profiles_test src/uvc_camera_profiles_test.cpp)
  target_link_libraries(uvc_camera_profiles_test PRIVATE uvc_camera_profiles)
  if(MSVC)
    target_compile_options(uvc_camera_profiles_test PRIVATE /W4 /permissive- /utf-8)
  endif()
  add_test(NAME uvc_camera_profiles COMMAND uvc_camera_profiles_test)

  add_executable(camera_driver_policy_tests src/camera_driver_policy_tests.cpp)
  target_include_directories(camera_driver_policy_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  if(MSVC)
    target_compile_options(camera_driver_policy_tests PRIVATE /W4 /permissive- /utf-8)
  endif()
  add_test(NAME camera_driver_policy_tests COMMAND camera_driver_policy_tests)
endif()

if(WIN32)
  add_executable(dshow_native_smoke
    src/dshow_native_smoke.cpp
    src/dshow_native_backend.cpp
    src/async_recorder.cpp
  )
  target_include_directories(dshow_native_smoke PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(dshow_native_smoke PRIVATE uvc_camera_profiles strmiids ole32 oleaut32)
  if(MSVC)
    target_compile_options(dshow_native_smoke PRIVATE /W4 /permissive- /utf-8)
  endif()
endif()

find_package(OpenCV QUIET COMPONENTS core imgproc imgcodecs dnn videoio calib3d)
if(NOT OpenCV_FOUND)
  unset(OpenCV_LIBS)
  unset(OpenCV_LIBRARIES)
  find_package(OpenCV QUIET COMPONENTS core imgproc imgcodecs dnn videoio calib)
endif()

find_package(Qt6 QUIET COMPONENTS Widgets Svg Qml Quick QuickControls2 QuickWidgets Network)
if(Qt6_FOUND)
  add_library(native_camera_recovery_client STATIC src/native_camera_recovery_client.cpp)
  target_include_directories(native_camera_recovery_client PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(native_camera_recovery_client PUBLIC Qt6::Core)
  if(WIN32)
    target_sources(native_camera_recovery_client PRIVATE "${ETCAP_NATIVE_RECOVERY_HASH}")
    target_include_directories(native_camera_recovery_client PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")
    target_link_libraries(native_camera_recovery_client PRIVATE native_camera_recovery_read shell32 ole32)
  endif()
  if(MSVC)
    target_compile_options(native_camera_recovery_client PRIVATE /W4 /permissive- /utf-8)
  endif()
  if(BUILD_TESTING AND WIN32)
    add_executable(native_camera_recovery_safety_tests src/native_camera_recovery_safety_tests.cpp)
    target_link_libraries(native_camera_recovery_safety_tests PRIVATE native_camera_recovery_client advapi32)
    target_compile_options(native_camera_recovery_safety_tests PRIVATE /W4 /permissive- /utf-8)
    add_test(NAME native_camera_recovery_safety_tests COMMAND native_camera_recovery_safety_tests)
    if(ETCAP_RUNTIME_PREFIX)
      set_tests_properties(native_camera_recovery_safety_tests PROPERTIES
        ENVIRONMENT "PATH=${ETCAP_RUNTIME_PREFIX}/bin")
    endif()
  endif()
endif()

if(OpenCV_FOUND)
  add_library(pye3d_core STATIC src/pye3d_core.cpp)
  target_include_directories(pye3d_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(pye3d_core PUBLIC ${OpenCV_LIBS})
  if(MSVC)
    target_compile_options(pye3d_core PRIVATE /W4 /permissive- /utf-8)
  endif()

  add_library(binocular_gaze STATIC
    src/binocular_gaze.cpp
    src/pupil_labs_binocular_pipeline.cpp
  )
  target_include_directories(binocular_gaze PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(binocular_gaze PUBLIC ${OpenCV_LIBS})
  if(MSVC)
    target_compile_options(binocular_gaze PRIVATE /W4 /permissive- /utf-8)
  endif()

  if(BUILD_TESTING)
    add_executable(pye3d_core_tests src/pye3d_core_tests.cpp)
    target_link_libraries(pye3d_core_tests PRIVATE pye3d_core)
    if(MSVC)
      target_compile_options(pye3d_core_tests PRIVATE /W4 /permissive- /utf-8)
    endif()

    add_executable(binocular_gaze_tests src/binocular_gaze_tests.cpp)
    target_link_libraries(binocular_gaze_tests PRIVATE binocular_gaze)
    target_compile_definitions(binocular_gaze_tests PRIVATE ETCAP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC)
      target_compile_options(binocular_gaze_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME binocular_gaze_tests COMMAND binocular_gaze_tests)

    add_executable(pupil_labs_binocular_pipeline_tests src/pupil_labs_binocular_pipeline_tests.cpp)
    target_link_libraries(pupil_labs_binocular_pipeline_tests PRIVATE binocular_gaze)
    if(MSVC)
      target_compile_options(pupil_labs_binocular_pipeline_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME pupil_labs_binocular_pipeline_tests COMMAND pupil_labs_binocular_pipeline_tests)

    add_executable(pupil_quality_tests src/pupil_quality_tests.cpp)
    target_include_directories(pupil_quality_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
    target_link_libraries(pupil_quality_tests PRIVATE ${OpenCV_LIBS})
    if(MSVC)
      target_compile_options(pupil_quality_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME pupil_quality_tests COMMAND pupil_quality_tests)
  endif()
endif()

if(Qt6_FOUND AND OpenCV_FOUND)
  set(ETCAP_ONNX_INFERENCE_SOURCES src/onnx_inference.cpp)
  set(ETCAP_DIRECTML_RUNTIME_FILES "")
  set(ETCAP_HAVE_DIRECTML 0)
  if(WIN32 AND ETCAP_ENABLE_DIRECTML)
    set(ETCAP_ORT_INCLUDE_DIR "${ETCAP_DIRECTML_ROOT}/include")
    set(ETCAP_ORT_LIBRARY "${ETCAP_DIRECTML_ROOT}/lib/onnxruntime.lib")
    foreach(ETCAP_DIRECTML_REQUIRED_FILE
        "${ETCAP_ORT_INCLUDE_DIR}/onnxruntime_cxx_api.h"
        "${ETCAP_ORT_INCLUDE_DIR}/dml_provider_factory.h"
        "${ETCAP_ORT_INCLUDE_DIR}/DirectML.h"
        "${ETCAP_ORT_LIBRARY}"
        "${ETCAP_DIRECTML_ROOT}/bin/onnxruntime.dll"
        "${ETCAP_DIRECTML_ROOT}/bin/onnxruntime_providers_shared.dll"
        "${ETCAP_DIRECTML_ROOT}/bin/DirectML.dll")
      if(NOT EXISTS "${ETCAP_DIRECTML_REQUIRED_FILE}")
        message(FATAL_ERROR
          "DirectML dependency is missing: ${ETCAP_DIRECTML_REQUIRED_FILE}\n"
          "Run powershell -ExecutionPolicy Bypass -File scripts/setup_gpu_inference.ps1")
      endif()
    endforeach()
    set(ETCAP_HAVE_DIRECTML 1)
    list(APPEND ETCAP_DIRECTML_RUNTIME_FILES
      "${ETCAP_DIRECTML_ROOT}/bin/onnxruntime.dll"
      "${ETCAP_DIRECTML_ROOT}/bin/onnxruntime_providers_shared.dll"
      "${ETCAP_DIRECTML_ROOT}/bin/DirectML.dll")
  endif()

  foreach(ETCAP_REQUIRED_ASSET
      assets/xdc_pro_lraspp.onnx
      config/eye_fisheye_calibration.yaml
      config/scene_camera_intrinsics.json)
    if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/${ETCAP_REQUIRED_ASSET}")
      message(FATAL_ERROR "Required runtime asset is missing: ${ETCAP_REQUIRED_ASSET}")
    endif()
  endforeach()

  add_library(application_license STATIC src/application_license.cpp)
  target_include_directories(application_license PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
  target_link_libraries(application_license PUBLIC Qt6::Core)
  if(WIN32)
    target_link_libraries(application_license PRIVATE bcrypt crypt32)
  endif()
  if(MSVC)
    target_compile_options(application_license PRIVATE /W4 /permissive- /utf-8)
  endif()

  add_library(eye_channel_auto_assignment STATIC src/eye_channel_auto_assignment.cpp)
  target_include_directories(eye_channel_auto_assignment PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(eye_channel_auto_assignment PUBLIC Qt6::Core Qt6::Gui ${OpenCV_LIBS})
  if(MSVC)
    target_compile_options(eye_channel_auto_assignment PRIVATE /W4 /permissive- /utf-8)
  endif()

  add_library(calibration_core STATIC
    src/calibration_targets.cpp
    src/calibration_models.cpp
    src/calibration_report.cpp
  )
  target_include_directories(calibration_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
  target_link_libraries(calibration_core PUBLIC Qt6::Widgets binocular_gaze ${OpenCV_LIBS})
  if(MSVC)
    target_compile_options(calibration_core PRIVATE /W4 /permissive- /utf-8)
  endif()

  set(ETCAP_COMMON_APP_SOURCES
    src/app_logger.cpp
    src/dialog_theme.cpp
    src/near_eye_preview_processor.cpp
    src/eye_frame_transform.cpp
    src/camera_capture.cpp
    src/dshow_native_backend.cpp
    src/async_recorder.cpp
    src/camera_driver_manager.cpp
    src/experience_window.cpp
    src/recording_analysis_writer.cpp
    src/recording_packager.cpp
    src/scene_gaze_export.cpp
    src/recording_playback_data.cpp
    src/recording_playback_window.cpp
    src/xdc_app_entry.cpp
    src/xdc_container.cpp
    src/calibration_preparation_dialog.cpp
    src/calibration_target_window.cpp
    src/window_chrome.cpp
    ${ETCAP_ONNX_INFERENCE_SOURCES}
  )

  add_executable(et_cap_qt
    src/et_qt_main.cpp
    ${ETCAP_COMMON_APP_SOURCES}
    resources/app_icon.qrc
    resources/prototype_icons.qrc
    resources/calibration_guidance.qrc
  )
  etcap_apply_app_icon(et_cap_qt)

  target_link_libraries(et_cap_qt PRIVATE
    native_camera_recovery_client
    application_license
    Qt6::Widgets
    Qt6::Svg
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
    Qt6::QuickWidgets
    Qt6::Network
    uvc_camera_profiles
    pye3d_core
    binocular_gaze
    calibration_core
    eye_channel_auto_assignment
    ${OpenCV_LIBS}
  )
  if(WIN32)
    target_link_libraries(et_cap_qt PRIVATE strmiids ole32 oleaut32 dwmapi setupapi shell32 dxgi)
  endif()
  if(OpenCV_INCLUDE_DIRS)
    target_include_directories(et_cap_qt PRIVATE ${OpenCV_INCLUDE_DIRS})
  endif()
  if(ETCAP_HAVE_DIRECTML)
    target_compile_definitions(et_cap_qt PRIVATE ETCAP_HAS_DIRECTML=1)
    target_include_directories(et_cap_qt PRIVATE "${ETCAP_ORT_INCLUDE_DIR}")
    target_link_libraries(et_cap_qt PRIVATE "${ETCAP_ORT_LIBRARY}")
  endif()
  set_target_properties(et_cap_qt PROPERTIES WIN32_EXECUTABLE TRUE)
  if(MSVC)
    target_compile_options(et_cap_qt PRIVATE /W4 /permissive- /utf-8)
  endif()

  # Copy runtime assets & DirectML DLLs into build/bin
  add_custom_target(etcap_runtime_assets
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xdc_pro_lraspp.onnx"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets/xdc_pro_lraspp.onnx"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xdc_lite_lraspp.onnx"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets/xdc_lite_lraspp.onnx"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/xdc_lite_eye_fisheye_calibration.yaml"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/assets/xdc_lite_eye_fisheye_calibration.yaml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/assets/JetBrainsMono-Regular.ttf"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/JetBrainsMono-Regular.ttf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/resources/fonts/NotoSansCJKsc-Regular.otf"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/NotoSansCJKsc-Regular.otf"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/config/eye_fisheye_calibration.yaml"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config/eye_fisheye_calibration.yaml"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/config/scene_camera_intrinsics.json"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config/scene_camera_intrinsics.json"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/config/lite_eye_channel_svm.bin"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config/lite_eye_channel_svm.bin"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/config/lite_eye_channel_svm.report.json"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config/lite_eye_channel_svm.report.json"
    COMMENT "Syncing LR-ASPP ONNX models, configs, and fonts to runtime output directory"
  )
  add_dependencies(et_cap_qt etcap_runtime_assets)

  if(WIN32 AND EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/keys/license_private_key_blob.h")
    add_executable(license_issuer_gui WIN32
      src/license_issuer_gui.cpp
      src/dialog_theme.cpp
      src/window_chrome.cpp
    )
    etcap_apply_app_icon(license_issuer_gui)
    target_include_directories(license_issuer_gui PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_link_libraries(license_issuer_gui PRIVATE
      application_license
      Qt6::Widgets
      bcrypt
      dwmapi
    )
    if(MSVC)
      target_compile_options(license_issuer_gui PRIVATE /W4 /permissive- /utf-8)
    endif()
  endif()

  if(ETCAP_HAVE_DIRECTML)
    foreach(ETCAP_DIRECTML_RUNTIME_FILE ${ETCAP_DIRECTML_RUNTIME_FILES})
      add_custom_command(TARGET et_cap_qt POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ETCAP_DIRECTML_RUNTIME_FILE}"
                "$<TARGET_FILE_DIR:et_cap_qt>")
    endforeach()

    add_executable(onnx_gpu_smoke
      src/onnx_gpu_smoke.cpp
      ${ETCAP_ONNX_INFERENCE_SOURCES}
    )
    target_compile_definitions(onnx_gpu_smoke PRIVATE ETCAP_HAS_DIRECTML=1)
    target_include_directories(onnx_gpu_smoke PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${ETCAP_ORT_INCLUDE_DIR}"
      ${OpenCV_INCLUDE_DIRS}
    )
    target_link_libraries(onnx_gpu_smoke PRIVATE ${OpenCV_LIBS} "${ETCAP_ORT_LIBRARY}")
    add_dependencies(onnx_gpu_smoke etcap_runtime_assets)
    foreach(ETCAP_DIRECTML_RUNTIME_FILE ${ETCAP_DIRECTML_RUNTIME_FILES})
      add_custom_command(TARGET onnx_gpu_smoke POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ETCAP_DIRECTML_RUNTIME_FILE}"
                "$<TARGET_FILE_DIR:onnx_gpu_smoke>")
    endforeach()
    if(MSVC)
      target_compile_options(onnx_gpu_smoke PRIVATE /W4 /permissive- /utf-8)
    endif()

    add_executable(onnx_gpu_video_benchmark
      src/onnx_gpu_video_benchmark.cpp
      ${ETCAP_ONNX_INFERENCE_SOURCES}
    )
    target_compile_definitions(onnx_gpu_video_benchmark PRIVATE ETCAP_HAS_DIRECTML=1)
    target_include_directories(onnx_gpu_video_benchmark PRIVATE
      "${CMAKE_CURRENT_SOURCE_DIR}/src"
      "${ETCAP_ORT_INCLUDE_DIR}"
      ${OpenCV_INCLUDE_DIRS}
    )
    target_link_libraries(onnx_gpu_video_benchmark PRIVATE ${OpenCV_LIBS} "${ETCAP_ORT_LIBRARY}")
    foreach(ETCAP_DIRECTML_RUNTIME_FILE ${ETCAP_DIRECTML_RUNTIME_FILES})
      add_custom_command(TARGET onnx_gpu_video_benchmark POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "${ETCAP_DIRECTML_RUNTIME_FILE}"
                "$<TARGET_FILE_DIR:onnx_gpu_video_benchmark>")
    endforeach()
    if(MSVC)
      target_compile_options(onnx_gpu_video_benchmark PRIVATE /W4 /permissive- /utf-8)
    endif()
  endif()

  if(BUILD_TESTING)
    set(ETCAP_TEST_ENV_PATH "")
    if(ETCAP_RUNTIME_PREFIX)
      set(ETCAP_TEST_ENV_PATH "PATH=${ETCAP_RUNTIME_PREFIX}/bin;${CMAKE_RUNTIME_OUTPUT_DIRECTORY}")
      set(ETCAP_TEST_QT_ENV "PATH=${ETCAP_RUNTIME_PREFIX}/bin;${CMAKE_RUNTIME_OUTPUT_DIRECTORY};QT_PLUGIN_PATH=${ETCAP_RUNTIME_PREFIX}/lib/qt6/plugins;QML2_IMPORT_PATH=${ETCAP_RUNTIME_PREFIX}/lib/qt6/qml;QT_QUICK_BACKEND=software")
    else()
      set(ETCAP_TEST_QT_ENV "QT_QUICK_BACKEND=software")
    endif()

    add_executable(application_license_tests src/application_license_tests.cpp)
    target_link_libraries(application_license_tests PRIVATE application_license)
    if(MSVC)
      target_compile_options(application_license_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME application_license_tests COMMAND application_license_tests)

    add_executable(app_logger_tests
      src/app_logger_tests.cpp
      src/app_logger.cpp
      src/xdc_container.cpp
    )
    target_link_libraries(app_logger_tests PRIVATE Qt6::Core Qt6::Gui)
    if(WIN32)
      target_link_libraries(app_logger_tests PRIVATE dxgi)
    endif()
    if(MSVC)
      target_compile_options(app_logger_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME app_logger_tests COMMAND app_logger_tests)

    add_executable(eye_channel_auto_assignment_tests src/eye_channel_auto_assignment_tests.cpp)
    target_compile_definitions(eye_channel_auto_assignment_tests PRIVATE ETCAP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(eye_channel_auto_assignment_tests PRIVATE eye_channel_auto_assignment)
    if(MSVC)
      target_compile_options(eye_channel_auto_assignment_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME eye_channel_auto_assignment_tests COMMAND eye_channel_auto_assignment_tests)

    add_executable(eye_frame_transform_tests
      src/eye_frame_transform_tests.cpp
      src/eye_frame_transform.cpp
    )
    target_compile_definitions(eye_frame_transform_tests PRIVATE ETCAP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(eye_frame_transform_tests PRIVATE Qt6::Gui ${OpenCV_LIBS})
    target_include_directories(eye_frame_transform_tests PRIVATE ${OpenCV_INCLUDE_DIRS})
    if(MSVC)
      target_compile_options(eye_frame_transform_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME eye_frame_transform_tests COMMAND eye_frame_transform_tests)

    add_executable(near_eye_cpu_fallback_tests
      src/near_eye_cpu_fallback_tests.cpp
      src/near_eye_preview_processor.cpp
      src/eye_frame_transform.cpp
      ${ETCAP_ONNX_INFERENCE_SOURCES}
    )
    target_link_libraries(near_eye_cpu_fallback_tests PRIVATE Qt6::Core Qt6::Gui pye3d_core ${OpenCV_LIBS})
    target_include_directories(near_eye_cpu_fallback_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
    if(ETCAP_HAVE_DIRECTML)
      target_compile_definitions(near_eye_cpu_fallback_tests PRIVATE ETCAP_HAS_DIRECTML=1)
      target_include_directories(near_eye_cpu_fallback_tests PRIVATE "${ETCAP_ORT_INCLUDE_DIR}")
      target_link_libraries(near_eye_cpu_fallback_tests PRIVATE "${ETCAP_ORT_LIBRARY}")
    endif()
    add_dependencies(near_eye_cpu_fallback_tests etcap_runtime_assets)
    if(MSVC)
      target_compile_options(near_eye_cpu_fallback_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME near_eye_cpu_fallback_tests COMMAND near_eye_cpu_fallback_tests)
    set_tests_properties(near_eye_cpu_fallback_tests PROPERTIES
      ENVIRONMENT "ETCAP_ONNX_BACKEND=cpu")

    add_executable(lraspp_pupil_detector_tests
      src/lraspp_pupil_detector_tests.cpp
      src/near_eye_preview_processor.cpp
      src/eye_frame_transform.cpp
      ${ETCAP_ONNX_INFERENCE_SOURCES}
    )
    target_compile_definitions(lraspp_pupil_detector_tests PRIVATE ETCAP_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(lraspp_pupil_detector_tests PRIVATE Qt6::Core Qt6::Gui pye3d_core ${OpenCV_LIBS})
    target_include_directories(lraspp_pupil_detector_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src" ${OpenCV_INCLUDE_DIRS})
    if(ETCAP_HAVE_DIRECTML)
      target_compile_definitions(lraspp_pupil_detector_tests PRIVATE ETCAP_HAS_DIRECTML=1)
      target_include_directories(lraspp_pupil_detector_tests PRIVATE "${ETCAP_ORT_INCLUDE_DIR}")
      target_link_libraries(lraspp_pupil_detector_tests PRIVATE "${ETCAP_ORT_LIBRARY}")
    endif()
    add_dependencies(lraspp_pupil_detector_tests etcap_runtime_assets)
    if(MSVC)
      target_compile_options(lraspp_pupil_detector_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME lraspp_pupil_detector_tests COMMAND lraspp_pupil_detector_tests)

    add_executable(camera_driver_manager_tests
      src/camera_driver_manager_tests.cpp
      src/camera_driver_manager.cpp
    )
    target_link_libraries(camera_driver_manager_tests PRIVATE Qt6::Core)
    if(WIN32)
      target_link_libraries(camera_driver_manager_tests PRIVATE setupapi)
    endif()
    if(MSVC)
      target_compile_options(camera_driver_manager_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME camera_driver_manager_tests COMMAND camera_driver_manager_tests)

    add_executable(et_qt_overlay_tests src/et_qt_overlay_tests.cpp)
    target_link_libraries(et_qt_overlay_tests PRIVATE Qt6::Widgets ${OpenCV_LIBS})
    target_include_directories(et_qt_overlay_tests PRIVATE ${OpenCV_INCLUDE_DIRS})
    if(MSVC)
      target_compile_options(et_qt_overlay_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME et_qt_overlay_tests COMMAND et_qt_overlay_tests)
    add_test(NAME hardware_kit_selection_tests COMMAND et_qt_overlay_tests --hardware-kit-selection)

    add_executable(dialog_theme_tests
      src/dialog_theme_tests.cpp
      src/dialog_theme.cpp
      src/window_chrome.cpp
    )
    target_link_libraries(dialog_theme_tests PRIVATE Qt6::Widgets)
    if(WIN32)
      target_link_libraries(dialog_theme_tests PRIVATE dwmapi)
    endif()
    if(MSVC)
      target_compile_options(dialog_theme_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME dialog_theme_tests COMMAND dialog_theme_tests -platform offscreen)

    add_executable(et_capture_ui_smoke
      src/experience_window_tests.cpp
      ${ETCAP_COMMON_APP_SOURCES}
      resources/prototype_icons.qrc
      resources/calibration_guidance.qrc
    )
    target_link_libraries(et_capture_ui_smoke PRIVATE
      native_camera_recovery_client
      application_license
      Qt6::Widgets
      Qt6::Svg
      Qt6::Qml
      Qt6::Quick
      Qt6::QuickControls2
      Qt6::QuickWidgets
      Qt6::Network
      uvc_camera_profiles
      pye3d_core
      binocular_gaze
      calibration_core
      eye_channel_auto_assignment
      ${OpenCV_LIBS}
    )
    if(WIN32)
      target_link_libraries(et_capture_ui_smoke PRIVATE strmiids ole32 oleaut32 dwmapi setupapi shell32 dxgi)
    endif()
    if(OpenCV_INCLUDE_DIRS)
      target_include_directories(et_capture_ui_smoke PRIVATE ${OpenCV_INCLUDE_DIRS})
    endif()
    if(ETCAP_HAVE_DIRECTML)
      target_compile_definitions(et_capture_ui_smoke PRIVATE ETCAP_HAS_DIRECTML=1)
      target_include_directories(et_capture_ui_smoke PRIVATE "${ETCAP_ORT_INCLUDE_DIR}")
      target_link_libraries(et_capture_ui_smoke PRIVATE "${ETCAP_ORT_LIBRARY}")
    endif()
    add_dependencies(et_capture_ui_smoke etcap_runtime_assets)
    if(MSVC)
      target_compile_options(et_capture_ui_smoke PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME et_capture_ui_smoke COMMAND et_capture_ui_smoke -platform offscreen)
    set_tests_properties(et_capture_ui_smoke PROPERTIES ENVIRONMENT "${ETCAP_TEST_QT_ENV}")

    add_executable(calibration_targets_tests src/calibration_targets_tests.cpp)
    target_link_libraries(calibration_targets_tests PRIVATE calibration_core)
    if(MSVC)
      target_compile_options(calibration_targets_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME calibration_targets_tests COMMAND calibration_targets_tests)

    add_executable(calibration_models_tests src/calibration_models_tests.cpp)
    target_link_libraries(calibration_models_tests PRIVATE calibration_core)
    if(MSVC)
      target_compile_options(calibration_models_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME calibration_models_tests COMMAND calibration_models_tests)

    add_executable(recording_analysis_writer_tests
      src/recording_analysis_writer_tests.cpp
      src/recording_analysis_writer.cpp
    )
    target_link_libraries(recording_analysis_writer_tests PRIVATE Qt6::Widgets calibration_core ${OpenCV_LIBS})
    if(MSVC)
      target_compile_options(recording_analysis_writer_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME recording_analysis_writer_tests COMMAND recording_analysis_writer_tests)

    add_executable(scene_gaze_export_tests
      src/scene_gaze_export_tests.cpp
      src/scene_gaze_export.cpp
    )
    target_link_libraries(scene_gaze_export_tests PRIVATE Qt6::Core)
    if(MSVC)
      target_compile_options(scene_gaze_export_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME scene_gaze_export_tests COMMAND scene_gaze_export_tests)

    add_executable(xdc_app_entry_tests
      src/xdc_app_entry_tests.cpp
      src/xdc_app_entry.cpp
    )
    target_link_libraries(xdc_app_entry_tests PRIVATE Qt6::Core Qt6::Network)
    if(WIN32)
      target_link_libraries(xdc_app_entry_tests PRIVATE shell32)
    endif()
    if(MSVC)
      target_compile_options(xdc_app_entry_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME xdc_app_entry_tests COMMAND xdc_app_entry_tests)

    add_executable(xdc_container_tests
      src/xdc_container_tests.cpp
      src/xdc_container.cpp
    )
    target_link_libraries(xdc_container_tests PRIVATE Qt6::Core)
    if(MSVC)
      target_compile_options(xdc_container_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME xdc_container_tests COMMAND xdc_container_tests)

    add_executable(recording_packager_tests
      src/recording_packager_tests.cpp
      src/recording_packager.cpp
      src/scene_gaze_export.cpp
      src/xdc_container.cpp
    )
    target_link_libraries(recording_packager_tests PRIVATE Qt6::Core Qt6::Gui)
    if(MSVC)
      target_compile_options(recording_packager_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME recording_packager_tests COMMAND recording_packager_tests)

    add_executable(recording_playback_data_tests
      src/recording_playback_data_tests.cpp
      src/recording_playback_data.cpp
      src/xdc_container.cpp
    )
    target_link_libraries(recording_playback_data_tests PRIVATE Qt6::Core Qt6::Gui pye3d_core ${OpenCV_LIBS})
    if(MSVC)
      target_compile_options(recording_playback_data_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME recording_playback_data_tests COMMAND recording_playback_data_tests)

    add_executable(recording_playback_window_tests
      src/recording_playback_window_tests.cpp
      src/recording_playback_window.cpp
      src/eye_frame_transform.cpp
      src/recording_playback_data.cpp
      src/xdc_container.cpp
      src/window_chrome.cpp
    )
    target_link_libraries(recording_playback_window_tests PRIVATE Qt6::Widgets pye3d_core ${OpenCV_LIBS})
    if(WIN32)
      target_link_libraries(recording_playback_window_tests PRIVATE dwmapi)
    endif()
    if(MSVC)
      target_compile_options(recording_playback_window_tests PRIVATE /W4 /permissive- /utf-8)
    endif()
    add_test(NAME recording_playback_window_tests COMMAND recording_playback_window_tests -platform offscreen)
  endif()
else()
  message(STATUS "Qt6 or OpenCV not found; et_cap_qt target will not be built.")
endif()
