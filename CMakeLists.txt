cmake_minimum_required(VERSION 3.25)
project(DynamicBottleLiquidsSE VERSION 1.3.0 LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
include(FetchContent)
set(BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_SE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_AE ON CACHE BOOL "" FORCE)
set(ENABLE_SKYRIM_VR OFF CACHE BOOL "" FORCE)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(minhook CONFIG REQUIRED)
FetchContent_Declare(dbl_commonlib URL https://codeload.github.com/Zzyxz/CommonLibSSE-NG/zip/d4ee41104c391ac4e19093c97c3a76138bf6b55a SOURCE_SUBDIR extern/CommonLibSSE)
FetchContent_MakeAvailable(dbl_commonlib)
add_library(DynamicBottleLiquidsSE SHARED Plugin.cpp PerformanceUI.cpp ShaderCompatibility.cpp ReplayLightBuffers.cpp core/Simulation.cpp)
target_include_directories(DynamicBottleLiquidsSE PRIVATE core)
target_compile_definitions(DynamicBottleLiquidsSE PRIVATE
    NOMINMAX WIN32_LEAN_AND_MEAN
    DBL_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
    DBL_VERSION_MINOR=${PROJECT_VERSION_MINOR}
    DBL_VERSION_PATCH=${PROJECT_VERSION_PATCH})
target_precompile_headers(DynamicBottleLiquidsSE PRIVATE <SKSE/Impl/PCH.h>)
target_link_libraries(DynamicBottleLiquidsSE PRIVATE CommonLibSSE::CommonLibSSE nlohmann_json::nlohmann_json minhook::minhook d3d11 d3dcompiler)
if(MSVC)
    target_compile_options(DynamicBottleLiquidsSE PRIVATE
        /W4 /permissive- /utf-8 /external:anglebrackets /external:W0 /wd4324 /wd4459
        $<$<CONFIG:Release>:/Zi /GL>)
    target_link_options(DynamicBottleLiquidsSE PRIVATE
        $<$<CONFIG:Release>:/DEBUG /OPT:REF /OPT:ICF /LTCG /PDBALTPATH:%_PDB%>)
endif()

include(CTest)
if(BUILD_TESTING)
    add_subdirectory(tests)
endif()
