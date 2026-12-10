add_executable(LighthouseExtendedMaterialsExample Main.cpp)
target_compile_definitions(LighthouseExtendedMaterialsExample PRIVATE
    LIGHTHOUSE_MATERIALS_ASSETS="${CMAKE_CURRENT_SOURCE_DIR}/Assets")
target_link_libraries(LighthouseExtendedMaterialsExample PRIVATE Lighthouse::Extended slang::slang)
if(LIGHTHOUSE_EXTENDED_BUILD_TESTING)
    add_test(NAME LighthouseExtendedMaterialsExample COMMAND LighthouseExtendedMaterialsExample)
endif()
