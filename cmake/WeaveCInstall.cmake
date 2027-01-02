# Install rules (RFC 0038, section 6): a toolchain tree that may be moved
# anywhere, since weavec-cc finds everything relative to its own executable.
#
#   bin/weavec-cc
#   bin/weavec-c++                  a link to weavec-cc (RFC 0039 §1)
#   bin/weavec                      a link to weavec-cc (RFC 0059 §1)
#   lib/weavec/                     the runtime (runtime/CMakeLists.txt) and
#                                   include/weavec.h; on Darwin, llvm/ with
#                                   the LLVM libraries weavec-cc loads
#   lib/clang/<llvm-major>/include  Clang's resource headers
#   lib/clang/<llvm-major>/lib/...  the compiler-rt libraries Clang's driver
#                                   links: the builtins, and those of
#                                   --coverage and -fprofile-generate,
#                                   -fsanitize=undefined and -fsanitize=fuzzer
#   lib/libLTO.dylib                LLVM's, for -flto links (Darwin)
#   share/doc/weavec/               LICENSE
#
# `cpack` packs it as weavec-<version>-<os>-<arch>.tar.xz.

include(GNUInstallDirs)

install(TARGETS weavec-cc RUNTIME DESTINATION bin COMPONENT WeaveC_Runtime)
foreach(_weavec_name IN ITEMS weavec-c++ weavec)
  install(
    CODE "file(CREATE_LINK weavec-cc \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/bin/${_weavec_name}\" SYMBOLIC)"
    COMPONENT WeaveC_Runtime)
endforeach()
# Darwin: the LLVM libraries weavec-cc loads, beside it.
if(APPLE AND WEAVEC_SELF_CONTAINED)
  install(
    CODE "set(WEAVEC_BUNDLE_EXECUTABLE \"\${CMAKE_INSTALL_PREFIX}/bin/weavec-cc\")
          set(WEAVEC_BUNDLE_LLVM_LIBRARY_DIR \"${LLVM_LIBRARY_DIR}\")"
    COMPONENT WeaveC_Runtime)
  install(SCRIPT "${PROJECT_SOURCE_DIR}/cmake/WeaveCBundleLLVM.cmake"
          COMPONENT WeaveC_Runtime)
endif()

# The C-facing annotation header consumed by user code.
install(
  DIRECTORY "${WEAVEC_BUILD_RESOURCE_DIR}/include"
  DESTINATION "${WEAVEC_RESOURCE_DIR_RELATIVE}"
  COMPONENT WeaveC_Runtime)

# Clang's resource directory, where Clang's driver looks for it from the
# executable: <prefix>/lib/clang/<major>.
if(WEAVEC_CLANG_RESOURCES)
  set(_weavec_clang_dest "lib/clang/${LLVM_VERSION_MAJOR}")
  install(
    DIRECTORY "${WEAVEC_CLANG_RESOURCES}/include"
    DESTINATION "${_weavec_clang_dest}"
    COMPONENT WeaveC_Runtime)
  # (The sanitizers whose runtimes replace malloc cannot be used with
  # WeaveC's, and are left out.) Darwin's directory has a library for each of
  # Apple's systems: macOS's are taken.
  if(APPLE)
    file(
      GLOB
      _weavec_libraries
      "${WEAVEC_CLANG_RESOURCES}/lib/darwin/libclang_rt.osx.a"
      "${WEAVEC_CLANG_RESOURCES}/lib/darwin/libclang_rt.profile_osx.a"
      "${WEAVEC_CLANG_RESOURCES}/lib/darwin/libclang_rt.ubsan_osx_dynamic.dylib"
      "${WEAVEC_CLANG_RESOURCES}/lib/darwin/libclang_rt.ubsan_minimal_osx*"
      "${WEAVEC_CLANG_RESOURCES}/lib/darwin/libclang_rt.fuzzer*_osx.a")
  else()
    file(
      GLOB
      _weavec_libraries
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.builtins*.a"
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.profile.a"
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.profile-*.a"
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.ubsan_standalone*"
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.ubsan_minimal*"
      "${WEAVEC_CLANG_RESOURCES}/lib/*/libclang_rt.fuzzer*.a")
  endif()
  foreach(_weavec_library IN LISTS _weavec_libraries)
    file(RELATIVE_PATH _weavec_relative "${WEAVEC_CLANG_RESOURCES}"
         "${_weavec_library}")
    get_filename_component(_weavec_relative_dir "${_weavec_relative}" DIRECTORY)
    install(
      FILES "${_weavec_library}"
      DESTINATION "${_weavec_clang_dest}/${_weavec_relative_dir}"
      COMPONENT WeaveC_Runtime)
    # (Homebrew's dylib names itself by where Homebrew has it, which the
    # programs linked with it would look for. Clang links them with an rpath of
    # the directory it is in.)
    if(_weavec_library MATCHES "\\.dylib$")
      get_filename_component(_weavec_name "${_weavec_library}" NAME)
      install(
        CODE "
        set(_library \"\$ENV{DESTDIR}\${CMAKE_INSTALL_PREFIX}/${_weavec_clang_dest}/${_weavec_relative}\")
        execute_process(
          COMMAND install_name_tool -id \"@rpath/${_weavec_name}\" \"\${_library}\"
          COMMAND_ERROR_IS_FATAL ANY)
        execute_process(
          COMMAND codesign --force --sign - \"\${_library}\"
          COMMAND_ERROR_IS_FATAL ANY)
        "
        COMPONENT WeaveC_Runtime)
    endif()
  endforeach()
endif()

install(
  FILES "${PROJECT_SOURCE_DIR}/LICENSE"
  DESTINATION share/doc/weavec
  COMPONENT WeaveC_Runtime)

# Release archives: weavec-<version>-<os>-<arch>.tar.xz.
if(APPLE)
  set(_weavec_os darwin)
else()
  string(TOLOWER "${CMAKE_SYSTEM_NAME}" _weavec_os)
endif()
set(_weavec_arch "${CMAKE_SYSTEM_PROCESSOR}")
if(_weavec_arch MATCHES "^(aarch64|arm64|ARM64)$")
  if(APPLE)
    set(_weavec_arch arm64)
  else()
    set(_weavec_arch aarch64)
  endif()
elseif(_weavec_arch MATCHES "^(x86_64|AMD64|amd64)$")
  set(_weavec_arch x86_64)
endif()
set(CPACK_PACKAGE_NAME "weavec")
set(CPACK_PACKAGE_VENDOR "WeaveFoundry")
set(CPACK_PACKAGE_VERSION "${WEAVEC_VERSION_STRING}")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY "${PROJECT_DESCRIPTION}")
set(CPACK_RESOURCE_FILE_LICENSE "${PROJECT_SOURCE_DIR}/LICENSE")
set(CPACK_GENERATOR "TXZ")
set(CPACK_PACKAGE_FILE_NAME
    "weavec-${WEAVEC_VERSION_STRING}-${_weavec_os}-${_weavec_arch}")
set(CPACK_STRIP_FILES ON)
include(CPack)
