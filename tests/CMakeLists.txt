find_package(GTest CONFIG REQUIRED)
include(GoogleTest)
add_executable(LighthouseExtendedAssetTests
    SceneEntityTests.cpp SceneInspectorTests.cpp ResourceImageTests.cpp
    ResourceSceneTests.cpp RenderFeatureTests.cpp ImageMipTests.cpp)
target_compile_definitions(LighthouseExtendedAssetTests PRIVATE
    LIGHTHOUSE_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
target_link_libraries(LighthouseExtendedAssetTests PRIVATE
    Lighthouse::Extended GTest::gtest_main GTest::gmock)
gtest_discover_tests(LighthouseExtendedAssetTests)

if(LIGHTHOUSE_IMGUI AND TARGET Lighthouse::OpenGLBackend)
 add_executable(LighthouseExtendedRendererToolTests RendererToolTests.cpp)
 target_link_libraries(LighthouseExtendedRendererToolTests PRIVATE Lighthouse::Extended Lighthouse::OpenGLBackend GTest::gtest_main)
 gtest_discover_tests(LighthouseExtendedRendererToolTests)
endif()

if(TARGET Lighthouse::OpenGLBackend OR TARGET Lighthouse::VulkanBackend)
    add_executable(LighthouseExtendedGraphMaterialDrawTests GraphMaterialDrawTests.cpp)
    target_link_libraries(LighthouseExtendedGraphMaterialDrawTests PRIVATE Lighthouse::Extended)
    if(TARGET Lighthouse::GLFWBackend)
        find_package(glfw3 CONFIG REQUIRED)
        target_link_libraries(LighthouseExtendedGraphMaterialDrawTests PRIVATE glfw)
        target_compile_definitions(LighthouseExtendedGraphMaterialDrawTests PRIVATE LIGHTHOUSE_TEST_GLFW)
    endif()
    target_compile_definitions(LighthouseExtendedGraphMaterialDrawTests PRIVATE
        LIGHTHOUSE_MATERIALS_ASSETS="${PROJECT_SOURCE_DIR}/Examples/Materials/Assets"
        LIGHTHOUSE_FILE_TEXTURE_FIXTURE="${PROJECT_SOURCE_DIR}/tests/Fixtures/Decoder.png")
    foreach(backend IN ITEMS OpenGL Vulkan)
        if(TARGET Lighthouse::${backend}Backend)
            string(TOUPPER "${backend}" backend_upper)
            target_link_libraries(LighthouseExtendedGraphMaterialDrawTests PRIVATE Lighthouse::${backend}Backend)
            target_compile_definitions(LighthouseExtendedGraphMaterialDrawTests PRIVATE
                LIGHTHOUSE_TEST_${backend_upper})
            add_test(NAME LighthouseExtendedResourcePrimitives${backend}
                COMMAND LighthouseExtendedGraphMaterialDrawTests ${backend} ResourcePrimitives)
            if(backend STREQUAL "Vulkan")
                add_test(NAME LighthouseExtendedGraphMaterialDrawVulkan
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan)
                add_test(NAME LighthouseExtendedForwardDrawVulkan
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan Forward)
                add_test(NAME LighthouseExtendedDeferredDrawVulkan
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan Deferred)
                add_test(NAME LighthouseExtendedTrackingSystems
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan TrackingSystems)
                add_test(NAME LighthouseExtendedCameraBindings
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan CameraBindings)
                add_test(NAME LighthouseExtendedProviderUploads
                    COMMAND LighthouseExtendedGraphMaterialDrawTests Vulkan ProviderUploads)
            else()
                add_test(NAME LighthouseExtendedRejectsNonBindlessOpenGL
                    COMMAND LighthouseExtendedGraphMaterialDrawTests OpenGL RejectExtended)
            endif()
        endif()
    endforeach()
endif()
