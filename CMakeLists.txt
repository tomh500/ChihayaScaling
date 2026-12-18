cmake_minimum_required(VERSION 3.22)
project(ChihayaScaling VERSION 0.0.0 LANGUAGES CXX)
set(NINA_SOURCE "" CACHE PATH "Local NinaUI source tree")
if(NINA_SOURCE)
  add_subdirectory("${NINA_SOURCE}" nina EXCLUDE_FROM_ALL)
else()
  message(FATAL_ERROR "Set NINA_SOURCE to your NinaUI source directory")
endif()
find_package(X11 REQUIRED COMPONENTS Xcomposite Xext)
find_package(Threads REQUIRED)
find_package(Vulkan REQUIRED)
add_executable(ChihayaScaling LinuxMain.cpp VulkanOutput.cpp)
target_compile_features(ChihayaScaling PRIVATE cxx_std_20)
target_link_libraries(ChihayaScaling PRIVATE NinaUI::NinaUI X11::X11 X11::Xcomposite X11::Xext Threads::Threads Vulkan::Vulkan)
configure_file(linux/strings.tsv strings.tsv COPYONLY)
install(TARGETS ChihayaScaling DESTINATION bin)
install(FILES linux/strings.tsv DESTINATION share/chihayascaling)
install(FILES NOTICE.txt ChihayaScaling-LICENSE.txt LICENSE DESTINATION share/doc/chihayascaling)
install(FILES "${NINA_SOURCE}/LICENSE" DESTINATION share/doc/chihayascaling RENAME NinaUI-LICENSE)
set(CPACK_PACKAGE_CONTACT "ChihayaScaling contributors")
set(CPACK_DEBIAN_PACKAGE_SHLIBDEPS ON)
set(CPACK_DEBIAN_PACKAGE_NAME chihayascaling)
set(CPACK_DEBIAN_FILE_NAME DEB-DEFAULT)
set(CPACK_GENERATOR DEB)
include(CPack)
add_custom_target(portable
  COMMAND ${CMAKE_COMMAND} -E make_directory portable
  COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:ChihayaScaling> strings.tsv
    "${CMAKE_CURRENT_SOURCE_DIR}/NOTICE.txt" "${CMAKE_CURRENT_SOURCE_DIR}/ChihayaScaling-LICENSE.txt"
    "${CMAKE_CURRENT_SOURCE_DIR}/LICENSE" portable
  COMMAND ${CMAKE_COMMAND} -E copy "${NINA_SOURCE}/LICENSE" portable/NinaUI-LICENSE
  COMMAND ${CMAKE_COMMAND} -E chdir portable ${CMAKE_COMMAND} -E tar czf
    ../ChihayaScaling-linux-x86_64.tar.gz ChihayaScaling strings.tsv NOTICE.txt ChihayaScaling-LICENSE.txt LICENSE NinaUI-LICENSE
  DEPENDS ChihayaScaling)
