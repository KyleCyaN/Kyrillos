# ==============================================================================
#  Kyrillos — Root CMakeLists.txt
# ==============================================================================
cmake_minimum_required(VERSION 3.21)
project(Kyrillos
        VERSION 1.0.0
        DESCRIPTION "Kyrillos Game Module & Injector"
        LANGUAGES C CXX
)

# ==============================================================================
#  1. Bootstrap — ensure include/ dependencies exist
# ==============================================================================
#  Everything under include/ is auto-provisioned here so the directory is NOT
#  tracked by git.  First-time configure runs may be slower due to git clone.
#  Subsequent runs skip cloning when the dependency already exists.

file(MAKE_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}/include")

# -- git must be available for the clones below ---------------------------------
find_package(Git REQUIRED)

# -- imgui (https://github.com/ocornut/imgui) ----------------------------------
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/include/imgui/imgui.cpp")
    message(STATUS "[bootstrap] Cloning imgui (one-time, ~2 MB)...")
    execute_process(
            COMMAND ${GIT_EXECUTABLE} clone --depth 1
                    https://github.com/ocornut/imgui.git
                    "${CMAKE_CURRENT_SOURCE_DIR}/include/imgui"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            RESULT_VARIABLE _imgui_rc
    )
    if(NOT _imgui_rc EQUAL 0)
        message(FATAL_ERROR "Failed to clone imgui — check your network / git installation")
    endif()
endif()

# -- zstd (https://github.com/facebook/zstd, v1.5.5) --------------------------
if(NOT EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/include/zstd/build/cmake/CMakeLists.txt")
    message(STATUS "[bootstrap] Cloning zstd v1.5.5 (one-time, ~5 MB)...")
    execute_process(
            COMMAND ${GIT_EXECUTABLE} clone --depth 1 --branch v1.5.5
                    https://github.com/facebook/zstd.git
                    "${CMAKE_CURRENT_SOURCE_DIR}/include/zstd"
            WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
            RESULT_VARIABLE _zstd_rc
    )
    if(NOT _zstd_rc EQUAL 0)
        message(FATAL_ERROR "Failed to clone zstd — check your network / git installation")
    endif()
endif()

# -- imgui CMakeLists.txt (generated, not tracked by git) ----------------------
file(WRITE "${CMAKE_CURRENT_SOURCE_DIR}/include/imgui/CMakeLists.txt"
[=[
# imgui — static library (Win32 desktop subset, auto-generated)

set(IMGUI_SOURCES
        imgui.cpp
        imgui_demo.cpp
        imgui_draw.cpp
        imgui_tables.cpp
        imgui_widgets.cpp
        backends/imgui_impl_dx9.cpp
        backends/imgui_impl_dx10.cpp
        backends/imgui_impl_dx11.cpp
        backends/imgui_impl_dx12.cpp
        backends/imgui_impl_win32.cpp
)

add_library(imgui STATIC ${IMGUI_SOURCES})

target_include_directories(imgui
        PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
        PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/backends
)
]=]
)

# ==============================================================================
#  2. Global Settings & Policies
# ==============================================================================
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_language(RC)
set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} /I\"${CMAKE_CURRENT_SOURCE_DIR}\"")

set(CMAKE_POLICY_VERSION_MINIMUM 3.5 CACHE STRING "" FORCE)

# Keep the existing Ninja layout; isolate each Visual Studio configuration.
get_property(KYRILLOS_MULTI_CONFIG GLOBAL PROPERTY GENERATOR_IS_MULTI_CONFIG)
if(KYRILLOS_MULTI_CONFIG)
    set(KYRILLOS_CONFIGURATION_ROOT "${CMAKE_BINARY_DIR}/$<CONFIG>")
    foreach(KYRILLOS_CONFIG IN LISTS CMAKE_CONFIGURATION_TYPES)
        file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/${KYRILLOS_CONFIG}/private-symbols")
    endforeach()
else()
    if(NOT CMAKE_BUILD_TYPE)
        set(CMAKE_BUILD_TYPE "Debug" CACHE STRING "Build configuration" FORCE)
    endif()
    set(KYRILLOS_CONFIGURATION_ROOT "${CMAKE_BINARY_DIR}")
    file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/private-symbols")
endif()

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${KYRILLOS_CONFIGURATION_ROOT}/bin")
set(CMAKE_LIBRARY_OUTPUT_DIRECTORY "${KYRILLOS_CONFIGURATION_ROOT}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${KYRILLOS_CONFIGURATION_ROOT}/lib")
# Private developer symbols, never release payload.
set(CMAKE_PDB_OUTPUT_DIRECTORY "${KYRILLOS_CONFIGURATION_ROOT}/private-symbols")
set(CMAKE_COMPILE_PDB_OUTPUT_DIRECTORY "${KYRILLOS_CONFIGURATION_ROOT}/private-symbols/compile")

# ==============================================================================
#  3. Compiler & Linker Configuration (MSVC)
# ==============================================================================
if(MSVC)
    add_compile_options(
            /utf-8
            /FS
            /Zc:__cplusplus
            /permissive-
            "$<$<CONFIG:Debug>:/Zi>"
            "$<$<CONFIG:Debug>:/Od>"
            "$<$<CONFIG:RelWithDebInfo>:/Zi>"
            "$<$<CONFIG:Release>:/Zi>"
    )
    add_link_options(
            "$<$<CONFIG:Debug>:/DEBUG:FULL>"
            "$<$<CONFIG:RelWithDebInfo>:/DEBUG>"
            "$<$<CONFIG:Release>:/DEBUG:FULL>"
            "$<$<CONFIG:Release>:/OPT:REF>"
            "$<$<CONFIG:Release>:/OPT:ICF>"
    )
endif()

# ==============================================================================
#  4. Dependencies — zstd & imgui (local, static)
# ==============================================================================

# -- zstd ---------------------------------------------------------------------
set(ZSTD_BUILD_PROGRAMS OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_SHARED   OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_STATIC   ON  CACHE BOOL "" FORCE)
set(ZSTD_BUILD_CONTRIB  OFF CACHE BOOL "" FORCE)
set(ZSTD_BUILD_TESTS    OFF CACHE BOOL "" FORCE)

set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>" CACHE STRING "" FORCE)

add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/include/zstd/build/cmake"
        "${CMAKE_BINARY_DIR}/zstd"
)

# -- imgui --------------------------------------------------------------------
add_subdirectory(
        "${CMAKE_CURRENT_SOURCE_DIR}/include/imgui"
        "${CMAKE_BINARY_DIR}/imgui"
)
target_compile_definitions(imgui PUBLIC
        IMGUI_DISABLE_FREETYPE
        IMGUI_DISABLE_WIN32_DEFAULT_IME_FUNCTIONS
        IMGUI_IMPL_WIN32_DISABLE_GAMEPAD
        # Release must not emit ImGui debug-tool output to TTY/DebugView.
        "$<$<NOT:$<CONFIG:Debug>>:IMGUI_DISABLE_DEBUG_TOOLS>"
        "$<$<NOT:$<CONFIG:Debug>>:IMGUI_DISABLE_TTY_FUNCTIONS>"
)

# imgui contains a function-local static (a "magic static", e.g.
# ImFontAtlasGetFontLoaderForStbTruetype's `static ImFontLoader loader`).
# MSVC guards magic statics with a per-thread TLS variable; on a manually-mapped
# DLL that TLS guard is never initialized on threads that already existed before
# injection (the game's render thread), so the first access faults
# (mov rax,[rax+rcx*8] -> mov eax,[rdx+rax] with a NULL TLS block).  Disable
# thread-safe static init so magic statics use a plain (non-TLS) guard instead.
target_compile_options(imgui PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/Zc:threadSafeInit->
)

# ==============================================================================
#  5. Path Aliases
# ==============================================================================
set(ROOT     "${CMAKE_CURRENT_SOURCE_DIR}")
set(INCLUDE  "${ROOT}/include")
set(IMGUI    "${INCLUDE}/imgui")
set(DLLCORE  "${ROOT}/DLLCore/src")
set(LANGS    "${ROOT}/languages")
set(SHARED   "${ROOT}/Shared")
set(INJECTOR "${ROOT}/Injector/src")
set(ENCRYPTO "${ROOT}/Encrypto/src")

# ==============================================================================
#  6. Generated Files (build_info.h + version resources)
# ==============================================================================
set(GEN_ROOT "${CMAKE_CURRENT_BINARY_DIR}/generated")
set(GEN_TEMPLATE_DIR "${GEN_ROOT}/templates")
if(KYRILLOS_MULTI_CONFIG)
    set(GEN_DIR "${GEN_ROOT}/$<CONFIG>")
else()
    set(GEN_DIR "${GEN_ROOT}")
endif()
file(MAKE_DIRECTORY "${GEN_TEMPLATE_DIR}")

# -- 6.1  Git metadata --------------------------------------------------------
if(Git_FOUND)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE KYRILLOS_GIT_HASH
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --short HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE KYRILLOS_GIT_HASH_SHORT
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} rev-parse --abbrev-ref HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE KYRILLOS_GIT_BRANCH
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
    execute_process(COMMAND ${GIT_EXECUTABLE} diff --quiet
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            RESULT_VARIABLE _git_dirty_rc
            ERROR_QUIET)
    if(_git_dirty_rc EQUAL 0)
        set(KYRILLOS_GIT_DIRTY 0)
    else()
        set(KYRILLOS_GIT_DIRTY 1)
    endif()

    execute_process(COMMAND ${GIT_EXECUTABLE} rev-list --count HEAD
            WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
            OUTPUT_VARIABLE KYRILLOS_VERSION_BUILD
            OUTPUT_STRIP_TRAILING_WHITESPACE
            ERROR_QUIET)
else()
    set(KYRILLOS_GIT_HASH          "unknown")
    set(KYRILLOS_GIT_HASH_SHORT    "unknown")
    set(KYRILLOS_GIT_BRANCH        "unknown")
    set(KYRILLOS_GIT_DIRTY         0)
    set(KYRILLOS_VERSION_BUILD     0)
endif()

if(NOT KYRILLOS_VERSION_BUILD)
    set(KYRILLOS_VERSION_BUILD 0)
endif()

# -- 6.2  Version numbers -----------------------------------------------------
set(KYRILLOS_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(KYRILLOS_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(KYRILLOS_VERSION_PATCH ${PROJECT_VERSION_PATCH})
set(KYRILLOS_VERSION_FULL  "${KYRILLOS_VERSION_MAJOR}.${KYRILLOS_VERSION_MINOR}.${KYRILLOS_VERSION_PATCH}.${KYRILLOS_VERSION_BUILD}")

# -- 6.3  Timestamps ----------------------------------------------------------
string(TIMESTAMP KYRILLOS_BUILD_TIME "%Y-%m-%d %H:%M:%S UTC" UTC)
string(TIMESTAMP KYRILLOS_BUILD_DATE "%Y-%m-%d" UTC)
string(TIMESTAMP KYRILLOS_BUILD_YEAR "%Y" UTC)
set(KYRILLOS_BUILD_CONFIG "$<CONFIG>")
set(KYRILLOS_PROJECT_NAME "Kyrillos")

# -- 6.4  Shared header: build_info.h -----------------------------------------
configure_file(
        "${ROOT}/build_info.h.in"
        "${GEN_TEMPLATE_DIR}/build_info.h.in"
        @ONLY
)
file(GENERATE
        OUTPUT "${GEN_DIR}/build_info.h"
        INPUT "${GEN_TEMPLATE_DIR}/build_info.h.in"
)

# -- 6.5  Injector version resource (VFT_APP) ---------------------------------
set(KYRILLOS_FILE_DESCRIPTION   "Kyrillos Injector")
set(KYRILLOS_INTERNAL_NAME      "Kyrillos")
set(KYRILLOS_ORIGINAL_FILENAME  "Kyrillos.exe")
set(KYRILLOS_FILETYPE           "VFT_APP")
configure_file(
        "${ROOT}/version.rc.in"
        "${GEN_TEMPLATE_DIR}/version_injector.rc.in"
        @ONLY
)
file(GENERATE
        OUTPUT "${GEN_DIR}/version_injector.rc"
        INPUT "${GEN_TEMPLATE_DIR}/version_injector.rc.in"
)

# -- 6.6  DLL version resource (VFT_DLL) --------------------------------------
set(KYRILLOS_FILE_DESCRIPTION   "Kyrillos Game Module")
set(KYRILLOS_INTERNAL_NAME      "DLL")
set(KYRILLOS_ORIGINAL_FILENAME  "Kyrillos.dll")
set(KYRILLOS_FILETYPE           "VFT_DLL")
configure_file(
        "${ROOT}/version.rc.in"
        "${GEN_TEMPLATE_DIR}/version_dll.rc.in"
        @ONLY
)
file(GENERATE
        OUTPUT "${GEN_DIR}/version_dll.rc"
        INPUT "${GEN_TEMPLATE_DIR}/version_dll.rc.in"
)

# ==============================================================================
#  7. Language Header Generation
# ==============================================================================
list(APPEND CMAKE_MODULE_PATH "${ROOT}/cmake")
include(GenerateLanguageHeader)

set(LANGUAGES
        ar_SA
        en_US
        es_ES
        fr_FR
        ja_JP
        ko_KR
        pt_BR
        ru_RU
        zh_CN_HT
        zh_CN_SP
)

foreach(LANG ${LANGUAGES})
    generate_language_header(
            "${LANGS}/json/${LANG}.json"
            "${LANGS}/generated/${LANG}.json.h"
            ${LANG}_JSON
    )
endforeach()

set(LANGUAGE_HEADERS
        # -- languages/
        "${LANGS}/language.h"

        # -- languages/generated/
        "${LANGS}/generated/ar_SA.json.h"
        "${LANGS}/generated/en_US.json.h"
        "${LANGS}/generated/es_ES.json.h"
        "${LANGS}/generated/fr_FR.json.h"
        "${LANGS}/generated/ja_JP.json.h"
        "${LANGS}/generated/ko_KR.json.h"
        "${LANGS}/generated/pt_BR.json.h"
        "${LANGS}/generated/ru_RU.json.h"
        "${LANGS}/generated/zh_CN_HT.json.h"
        "${LANGS}/generated/zh_CN_SP.json.h"
)

# Common ABI and header-only helpers used by DLL and Injector.
set(SHARED_HEADERS
        # -- Shared/
        "${SHARED}/AutoTriggerMode.h"
        "${SHARED}/BoundedText.h"
        "${SHARED}/ChamsSettings.h"
        "${SHARED}/ConfigValidation.h"
        "${SHARED}/EspStyle.h"
        "${SHARED}/ExclusiveMapping.h"
        "${SHARED}/KeyNames.h"
        "${SHARED}/MenuLayout.h"
        "${SHARED}/ReviveConditions.h"
        "${SHARED}/ReviveMovementHold.h"
        "${SHARED}/RuntimeLogging.h"
        "${SHARED}/shared.h"
        "${SHARED}/SharedInput.h"
        "${SHARED}/TlsAllocationOrigin.h"
)

# ==============================================================================
#  8. Targets — Build-time Tools & Libraries
# ==============================================================================
#  Defined FIRST because Injector / DLL depend on them.

# -- 8.1  Encrypto (static library) -------------------------------------------
set(ENCRYPTO_SOURCES
        # -- Encrypto/src/
        "${ENCRYPTO}/AES256GCM.cpp"
        "${ENCRYPTO}/AntiDebugger.cpp"
        "${ENCRYPTO}/Bootstrap.cpp"
        "${ENCRYPTO}/Encrypto.cpp"
        "${ENCRYPTO}/Packer.cpp"
        "${ENCRYPTO}/PEUtils.cpp"
        "${ENCRYPTO}/WhiteBoxAES.cpp"
        "${ENCRYPTO}/ZstdCompress.cpp"
)

set(ENCRYPTO_HEADERS
        # -- Encrypto/src/
        "${ENCRYPTO}/AES256GCM.h"
        "${ENCRYPTO}/AntiDebugger.h"
        "${ENCRYPTO}/Bootstrap.h"
        "${ENCRYPTO}/CheckedCrypto.h"
        "${ENCRYPTO}/CryptoPrimitives.h"
        "${ENCRYPTO}/Encrypto.h"
        "${ENCRYPTO}/EncStr.h"
        "${ENCRYPTO}/Obfuscator.h"
        "${ENCRYPTO}/PackageFormat.h"
        "${ENCRYPTO}/Packer.h"
        "${ENCRYPTO}/PEUtils.h"
        "${ENCRYPTO}/WhiteBoxAES.h"
        "${ENCRYPTO}/ZstdCompress.h"

        # -- Shared/
        "${SHARED}/RuntimeLogging.h"
)

add_library(Encrypto STATIC ${ENCRYPTO_SOURCES} ${ENCRYPTO_HEADERS})

target_include_directories(Encrypto
        PUBLIC  ${ENCRYPTO}
        PRIVATE ${ROOT}/include/zstd/lib
                ${INJECTOR}/utils
)

target_link_libraries(Encrypto
        PUBLIC  libzstd_static
                bcrypt
)

target_compile_definitions(Encrypto PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        ZSTD_STATIC_LINKING_ONLY
)

if(MSVC)
    set_target_properties(Encrypto PROPERTIES
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

# -- 8.2  Packer (build-time tool) --------------------------------------------
add_executable(Packer
        "${ENCRYPTO}/PackMain.cpp"
        ${ENCRYPTO_HEADERS}
)

target_link_libraries(Packer PRIVATE Encrypto)

target_compile_definitions(Packer PRIVATE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
)

if(MSVC)
    set_target_properties(Packer PROPERTIES
            MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
    )
endif()

# -- 8.3  retained_minhook (static library) -------------------------------------
set(RETAINED_MINHOOK_SOURCES
        "${INCLUDE}/minhook/src/buffer.c"
        "${INCLUDE}/minhook/src/hook.c"
        "${INCLUDE}/minhook/src/trampoline.c"

        "${INCLUDE}/minhook/src/hde/hde64.c"
)

set(RETAINED_MINHOOK_HEADERS
        "${INCLUDE}/minhook/include/MinHook.h"

        "${INCLUDE}/minhook/src/buffer.h"
        "${INCLUDE}/minhook/src/trampoline.h"

        "${INCLUDE}/minhook/src/hde/hde64.h"
        "${INCLUDE}/minhook/src/hde/pstdint.h"
        "${INCLUDE}/minhook/src/hde/table64.h"
)

add_library(retained_minhook STATIC
        ${RETAINED_MINHOOK_SOURCES}
        ${RETAINED_MINHOOK_HEADERS}
)

set_target_properties(retained_minhook PROPERTIES
        MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

# ==============================================================================
#  9. Target — DLL (Shared Library)
# ==============================================================================

set(DLL_SOURCES
        # -- DLLCore/src/
        "${DLLCORE}/dllmain.cpp"
        "${DLLCORE}/features.cpp"
        "${DLLCORE}/ManualMapAllocator.cpp"
        "${DLLCORE}/memory.cpp"
        "${DLLCORE}/menu.cpp"
        "${DLLCORE}/MenuInputGate.cpp"
        "${DLLCORE}/NativeMenuInput.cpp"

        # -- DLLCore/src/features/common/
        "${DLLCORE}/features/common/Bones.cpp"
        "${DLLCORE}/features/common/ObstacleDetection.cpp"
        "${DLLCORE}/features/common/Players.cpp"
        "${DLLCORE}/features/common/WorldObjects.cpp"
        "${DLLCORE}/features/common/GlobalChat.cpp"

        # -- DLLCore/src/features/configs/
        "${DLLCORE}/features/configs/Indicators.cpp"

        # -- DLLCore/src/features/legit/
        "${DLLCORE}/features/legit/Aimbot.cpp"
        "${DLLCORE}/features/legit/AutoTrigger.cpp"

        # -- DLLCore/src/features/misc/
        "${DLLCORE}/features/misc/AntiCrash.cpp"
        "${DLLCORE}/features/misc/AntiFreeze.cpp"
        "${DLLCORE}/features/misc/Assassination.cpp"
        "${DLLCORE}/features/misc/BattlePass.cpp"
        "${DLLCORE}/features/misc/BotLobby.cpp"
        "${DLLCORE}/features/misc/ChangeMatch.cpp"
        "${DLLCORE}/features/misc/CorePropertiesModifier.cpp"
        "${DLLCORE}/features/misc/EndEvents.cpp"
        "${DLLCORE}/features/misc/FastMovement.cpp"
        "${DLLCORE}/features/misc/FastRespawn.cpp"
        "${DLLCORE}/features/misc/FlyHack.cpp"
        "${DLLCORE}/features/misc/NoClip.cpp"
        "${DLLCORE}/features/misc/Respawn.cpp"
        "${DLLCORE}/features/misc/Revive.cpp"
        "${DLLCORE}/features/misc/SpeedHack.cpp"
        "${DLLCORE}/features/misc/TeamSwitch.cpp"
        "${DLLCORE}/features/misc/UnderMap.cpp"
        "${DLLCORE}/features/misc/UnlimitedArmor.cpp"
        "${DLLCORE}/features/misc/UnlockCoreSlot.cpp"
        "${DLLCORE}/features/misc/UnlockItems.cpp"
        "${DLLCORE}/features/misc/VIP.cpp"
        "${DLLCORE}/features/misc/ZombieEvent.cpp"

        # -- DLLCore/src/features/rage/
        "${DLLCORE}/features/rage/Accuracy.cpp"
        "${DLLCORE}/features/rage/ChangeBullet.cpp"
        "${DLLCORE}/features/rage/Crash.cpp"
        "${DLLCORE}/features/rage/DoubleTap.cpp"
        "${DLLCORE}/features/rage/Ghost.cpp"
        "${DLLCORE}/features/rage/InfiniteAmmo.cpp"
        "${DLLCORE}/features/rage/InstantReload.cpp"
        "${DLLCORE}/features/rage/NoPump.cpp"
        "${DLLCORE}/features/rage/RapidFire.cpp"
        "${DLLCORE}/features/rage/Recoilless.cpp"
        "${DLLCORE}/features/rage/SilentAimbot.cpp"
        "${DLLCORE}/features/rage/Spinbot.cpp"
        "${DLLCORE}/features/rage/TeleportToHead.cpp"

        # -- DLLCore/src/features/visuals/
        "${DLLCORE}/features/visuals/Chams.cpp"
        "${DLLCORE}/features/visuals/ChamsGhost.cpp"
        "${DLLCORE}/features/visuals/ChamsMaterial.cpp"
        "${DLLCORE}/features/visuals/ChamsTargets.cpp"
        "${DLLCORE}/features/visuals/EspDraw.cpp"
        "${DLLCORE}/features/visuals/EspGeometry.cpp"
        "${DLLCORE}/features/visuals/EspItems.cpp"
        "${DLLCORE}/features/visuals/EspPreview.cpp"
        "${DLLCORE}/features/visuals/EspScene.cpp"
        "${DLLCORE}/features/visuals/ESP.cpp"
        "${DLLCORE}/features/visuals/Radar.cpp"
        "${DLLCORE}/features/visuals/SceneStage.cpp"
        "${DLLCORE}/features/visuals/ThermalVision.cpp"
        "${DLLCORE}/features/visuals/ThirdPerson.cpp"
        "${DLLCORE}/features/visuals/Wallhack.cpp"

        # -- DLLCore/src/utils/
        "${DLLCORE}/utils/DllLogger.cpp"
        "${DLLCORE}/utils/ProcessWatcher.cpp"
        "${DLLCORE}/utils/utils.cpp"

        # -- languages/
        "${LANGS}/language.cpp"
)

set(DLL_HEADERS
        # -- DLLCore/src/
        "${DLLCORE}/features.h"
        "${DLLCORE}/ManualMapAllocator.h"
        "${DLLCORE}/memory.h"
        "${DLLCORE}/menu.h"
        "${DLLCORE}/MenuInputGate.h"
        "${DLLCORE}/MenuInputGateSignatures.h"
        "${DLLCORE}/NativeMenuInput.h"
        "${DLLCORE}/NativeMenuInputBootstrap.h"
        "${DLLCORE}/RetainedNativeDetour.h"

        # -- DLLCore/src/features/common/
        "${DLLCORE}/features/common/AimLine.h"
        "${DLLCORE}/features/common/Bones.h"
        "${DLLCORE}/features/common/EntryPatch.h"
        "${DLLCORE}/features/common/MultiplayerMatch.h"
        "${DLLCORE}/features/common/MultiplayerMatchState.h"
        "${DLLCORE}/features/common/ObstacleDetection.h"
        "${DLLCORE}/features/common/Players.h"
        "${DLLCORE}/features/common/RetainedDetour.h"
        "${DLLCORE}/features/common/WorldObjects.h"

        # -- DLLCore/src/features/configs/
        "${DLLCORE}/features/configs/Indicators.h"

        # -- DLLCore/src/features/legit/
        "${DLLCORE}/features/legit/Aimbot.h"
        "${DLLCORE}/features/legit/AutoTrigger.h"
        "${DLLCORE}/features/legit/AutoTriggerCadence.h"

        # -- DLLCore/src/features/misc/
        "${DLLCORE}/features/misc/AntiCrash.h"
        "${DLLCORE}/features/misc/AntiFreeze.h"
        "${DLLCORE}/features/misc/Assassination.h"
        "${DLLCORE}/features/misc/BattlePass.h"
        "${DLLCORE}/features/misc/BotLobby.h"
        "${DLLCORE}/features/misc/ChangeMatch.h"
        "${DLLCORE}/features/misc/CorePropertiesModifier.h"
        "${DLLCORE}/features/misc/EndEvents.h"
        "${DLLCORE}/features/misc/FastMovement.h"
        "${DLLCORE}/features/misc/FastRespawn.h"
        "${DLLCORE}/features/misc/FlyHack.h"
        "${DLLCORE}/features/misc/NoClip.h"
        "${DLLCORE}/features/misc/Respawn.h"
        "${DLLCORE}/features/misc/RespawnFade.h"
        "${DLLCORE}/features/misc/Revive.h"
        "${DLLCORE}/features/misc/SpeedHack.h"
        "${DLLCORE}/features/misc/TeamSwitch.h"
        "${DLLCORE}/features/misc/TeamSwitchPolicy.h"
        "${DLLCORE}/features/misc/UnderMap.h"
        "${DLLCORE}/features/misc/UnlimitedArmor.h"
        "${DLLCORE}/features/misc/UnlockCoreSlot.h"
        "${DLLCORE}/features/misc/UnlockItems.h"
        "${DLLCORE}/features/misc/UnlockItemsEquip.h"
        "${DLLCORE}/features/misc/UnlockItemsGate.h"
        "${DLLCORE}/features/misc/UnlockItemsStub.h"
        "${DLLCORE}/features/misc/UnlockItemsTrace.h"
        "${DLLCORE}/features/misc/VIP.h"
        "${DLLCORE}/features/misc/ZombieEvent.h"

        # -- DLLCore/src/features/rage/
        "${DLLCORE}/features/rage/Accuracy.h"
        "${DLLCORE}/features/rage/ChangeBullet.h"
        "${DLLCORE}/features/rage/Crash.h"
        "${DLLCORE}/features/rage/DoubleTap.h"
        "${DLLCORE}/features/rage/Ghost.h"
        "${DLLCORE}/features/rage/InfiniteAmmo.h"
        "${DLLCORE}/features/rage/InstantReload.h"
        "${DLLCORE}/features/rage/NoPump.h"
        "${DLLCORE}/features/rage/RapidFire.h"
        "${DLLCORE}/features/rage/Recoilless.h"
        "${DLLCORE}/features/rage/SilentAimbot.h"
        "${DLLCORE}/features/rage/Spinbot.h"
        "${DLLCORE}/features/rage/TeleportToHead.h"

        # -- DLLCore/src/features/visuals/
        "${DLLCORE}/features/visuals/Chams.h"
        "${DLLCORE}/features/visuals/ChamsGhost.h"
        "${DLLCORE}/features/visuals/ChamsMaterial.h"
        "${DLLCORE}/features/visuals/ChamsTargets.h"
        "${DLLCORE}/features/visuals/EspDraw.h"
        "${DLLCORE}/features/visuals/EspGeometry.h"
        "${DLLCORE}/features/visuals/EspItems.h"
        "${DLLCORE}/features/visuals/EspPreview.h"
        "${DLLCORE}/features/visuals/EspScene.h"
        "${DLLCORE}/features/visuals/ESP.h"
        "${DLLCORE}/features/visuals/Radar.h"
        "${DLLCORE}/features/visuals/SceneStage.h"
        "${DLLCORE}/features/visuals/ThermalVision.h"
        "${DLLCORE}/features/visuals/ThirdPerson.h"
        "${DLLCORE}/features/visuals/Wallhack.h"

        # -- DLLCore/src/ui/
        "${DLLCORE}/ui/IndicatorFonts.h"
        "${DLLCORE}/ui/Theme.h"

        # -- DLLCore/src/utils/
        "${DLLCORE}/utils/DllLogger.h"
        "${DLLCORE}/utils/LDE.h"
        "${DLLCORE}/utils/ProcessWatcher.h"
        "${DLLCORE}/utils/utils.h"

        # -- fonts/
        "${ROOT}/fonts/noto_arabic_font.h"

        # -- languages/ and Shared/
        ${LANGUAGE_HEADERS}
        ${SHARED_HEADERS}

        # -- Build-generated headers
        "${GEN_DIR}/build_info.h"
)

add_library(DLL SHARED ${DLL_SOURCES} ${DLL_HEADERS} "${GEN_DIR}/version_dll.rc")

set_target_properties(DLL PROPERTIES
        AUTOUIC               OFF
        AUTOMOC               OFF
        OUTPUT_NAME           "Kyrillos"
        PREFIX                ""
        SUFFIX                ".dll"
        PDB_NAME              "Kyrillos.dll"
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        MSVC_RUNTIME_LIBRARY  "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

target_include_directories(DLL PRIVATE
        ${INCLUDE}
        ${DLLCORE}
        ${LANGS}
        ${SHARED}
        ${GEN_DIR}
)

target_link_libraries(DLL
        retained_minhook
        Encrypto
        imgui
        user32
        gdi32
        d3d11
        dxgi
        d3dcompiler
        dwmapi
        shell32
        advapi32
        Shcore
        version
        runtimeobject
)

target_compile_definitions(DLL PRIVATE
        UNICODE
        _UNICODE
        WIN32_LEAN_AND_MEAN
        NOMINMAX
        _CRT_SECURE_NO_WARNINGS
        _SCL_SECURE_NO_WARNINGS
)

# The DLL is manually mapped, so any magic static (function-local static with a
# non-trivial constructor) must not use MSVC's thread-safe init — its per-thread
# TLS guard is never set up on threads that predate injection, causing a crash
# on first access.  /Zc:threadSafeInit- makes magic statics use a plain guard.
target_compile_options(DLL PRIVATE
        $<$<CXX_COMPILER_ID:MSVC>:/Zc:threadSafeInit->
)

# ==============================================================================
# 10. Target — Injector (Executable)
# ==============================================================================

set(INJECTOR_SOURCES
        # -- Injector/src/
        "${INJECTOR}/InjectorGUI.cpp"
        "${INJECTOR}/main.cpp"
        "${INJECTOR}/MenuConfig.cpp"

        # -- Injector/src/core/
        "${INJECTOR}/core/Inject.cpp"
        "${INJECTOR}/core/ManualMap.cpp"

        # -- Injector/src/utils/
        "${INJECTOR}/utils/DllLogReader.cpp"

        # -- languages/
        "${LANGS}/language.cpp"
)

set(INJECTOR_HEADERS
        # -- Injector/src/
        "${INJECTOR}/InjectorGUI.h"
        "${INJECTOR}/MenuConfig.h"

        # -- Injector/src/core/
        "${INJECTOR}/core/ExportView.h"
        "${INJECTOR}/core/Inject.h"
        "${INJECTOR}/core/ManualMap.h"
        "${INJECTOR}/core/ManualMapStub.h"
        "${INJECTOR}/core/PeView.h"
        "${INJECTOR}/core/RemoteExports.h"

        # -- Injector/src/utils/
        "${INJECTOR}/utils/DllLogReader.h"

        # -- languages/ and Shared/
        ${LANGUAGE_HEADERS}
        ${SHARED_HEADERS}

        # -- Build-generated headers
        "${GEN_DIR}/build_info.h"
)

# LINK_DEPENDS does not affect Visual Studio. Refresh a real RC input when
# the DLL or packaging inputs change, so MSBuild relinks the EXE before packing.
set(INJECTOR_VERSION_RESOURCE "${GEN_DIR}/version_injector.rc")
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    set(INJECTOR_VERSION_RESOURCE "${GEN_DIR}/version_injector_link.rc")
    add_custom_command(
            OUTPUT "${INJECTOR_VERSION_RESOURCE}"
            COMMAND "${CMAKE_COMMAND}" -E copy
                    "${GEN_DIR}/version_injector.rc"
                    "${INJECTOR_VERSION_RESOURCE}"
            DEPENDS DLL "$<TARGET_FILE:DLL>"
                    "${GEN_DIR}/version_injector.rc"
                    "${ROOT}/cmake/PackRelease.cmake"
            COMMENT "Refreshing Injector resource after DLL/package input changes"
            VERBATIM
    )
endif()

add_executable(Injector ${INJECTOR_SOURCES} ${INJECTOR_HEADERS}
        "${GEN_DIR}/icon.rc"
        "${INJECTOR_VERSION_RESOURCE}"
)

# Building/debugging Injector also prepares its DLL and build-time tools.
add_dependencies(Injector DLL Packer)

# Export the root config.ini as the default configuration beside the EXE.
# A custom target runs on every build; POST_BUILD would only run on relink.
# This intentionally replaces settings saved in the build directory.
add_custom_target(ExportConfig ALL
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E copy_if_different
                "${ROOT}/config.ini"
                "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/config.ini"
        COMMENT "Exporting default config.ini"
        VERBATIM
)
add_dependencies(Injector ExportConfig)

set_target_properties(Injector PROPERTIES
        OUTPUT_NAME           "Kyrillos"
        PDB_NAME              "Kyrillos.exe"
        WIN32_EXECUTABLE      ON
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        MSVC_RUNTIME_LIBRARY  "MultiThreaded$<$<CONFIG:Debug>:Debug>"
)

target_include_directories(Injector PRIVATE
        ${INCLUDE}
        ${ROOT}
        ${GEN_DIR}
        ${SHARED}
)

target_link_libraries(Injector
        Encrypto
        advapi32
        ole32
        user32
        kernel32
        shell32
        psapi
        gdi32
)

# -- Icon: icon.svg artwork, multi-resolution ICO for native Windows -----------
set(KYRILLOS_ICON_FILE "${ROOT}/icon.ico")
configure_file("${ROOT}/icon.rc" "${GEN_TEMPLATE_DIR}/icon.rc.in" @ONLY)
file(GENERATE
        OUTPUT "${GEN_DIR}/icon.rc"
        INPUT "${GEN_TEMPLATE_DIR}/icon.rc.in"
)
# Recompile the resource when the ICO changes; do not use a stale ICO
# copied into the build working directory.
set_source_files_properties("${GEN_DIR}/icon.rc" PROPERTIES
        OBJECT_DEPENDS "${KYRILLOS_ICON_FILE}"
)

# ==============================================================================
# 11. Post-Build — Pack Kyrillos.dll into Kyrillos.exe  (Release only)
# ==============================================================================
# A configure-time CMAKE_BUILD_TYPE check is wrong for multi-config generators.
# PackRelease.cmake selects behavior using the configuration actually built.

# Ninja/Make track these directly; Visual Studio tracks the RC input above.
set_property(TARGET Injector APPEND PROPERTY LINK_DEPENDS
        "$<TARGET_FILE:DLL>"
        "${ROOT}/cmake/PackRelease.cmake"
)

add_custom_command(TARGET Injector POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
                "-DKYRILLOS_CONFIG=$<CONFIG>"
                "-DKYRILLOS_BIN_DIR=$<TARGET_FILE_DIR:Injector>"
                "-DKYRILLOS_SOURCE_DIR=${ROOT}"
                "-DKYRILLOS_DLL=$<TARGET_FILE:DLL>"
                "-DKYRILLOS_PACKER=$<TARGET_FILE:Packer>"
                -P "${ROOT}/cmake/PackRelease.cmake"
        COMMENT "Checking configuration-specific Kyrillos packaging"
        VERBATIM
)

# ==============================================================================
# 12. Utility Targets
# ==============================================================================

set_property(DIRECTORY APPEND PROPERTY
        ADDITIONAL_CLEAN_FILES "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
)

add_custom_target(clean-bin
        COMMAND "${CMAKE_COMMAND}" -E remove_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}"
        COMMENT "Cleaning bin directory..."
)

if(TARGET clean-all)
    add_dependencies(clean-all clean-bin)
endif()

# VS otherwise selects this dependency of zstd's excluded clean-all project
# for Build Solution, which would erase bin during a normal parallel build.
set_target_properties(clean-bin PROPERTIES EXCLUDE_FROM_DEFAULT_BUILD TRUE)

if(MSVC)
    # Keep compiler PDBs distinct across parallel projects and from linker PDBs.
    foreach(KYRILLOS_TARGET IN ITEMS
            DLL Injector Encrypto Packer retained_minhook imgui libzstd_static)
        set_target_properties(${KYRILLOS_TARGET} PROPERTIES
                COMPILE_PDB_NAME "${KYRILLOS_TARGET}"
        )
    endforeach()

    target_link_options(DLL PRIVATE
            "$<$<CONFIG:Debug>:/ILK:${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Kyrillos.dll.ilk>"
    )
    target_link_options(Injector PRIVATE
            "$<$<CONFIG:Debug>:/ILK:${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/Kyrillos.exe.ilk>"
    )
endif()

# ==============================================================================
# 13. Visual Studio — solution organization and debug startup
# ==============================================================================
if(CMAKE_GENERATOR MATCHES "^Visual Studio")
    set_property(GLOBAL PROPERTY USE_FOLDERS ON)
    set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT Injector)
    # Keep noncompiled project inputs visible in Solution Explorer as in IDEA.
    set(KYRILLOS_PROJECT_FILES
            "${ROOT}/.gitignore"
            "${ROOT}/build_info.h.in"
            "${ROOT}/CMakeLists.txt"
            "${ROOT}/CMakePresets.json"
            "${ROOT}/config.ini"
            "${ROOT}/icon.ico"
            "${ROOT}/icon.rc"
            "${ROOT}/icon.svg"
            "${ROOT}/version.rc.in"
            "${ROOT}/cmake/GenerateLanguageHeader.cmake"
            "${ROOT}/cmake/PackRelease.cmake"
            "${INJECTOR}/core/ManualMapStub.asm"
    )
    foreach(KYRILLOS_LANGUAGE IN LISTS LANGUAGES)
        list(APPEND KYRILLOS_PROJECT_FILES "${LANGS}/json/${KYRILLOS_LANGUAGE}.json")
    endforeach()
    add_custom_target(ProjectFiles SOURCES ${KYRILLOS_PROJECT_FILES})
    set_target_properties(ProjectFiles PROPERTIES FOLDER "Project")
    source_group(TREE "${ROOT}" FILES ${KYRILLOS_PROJECT_FILES})
    set_target_properties(Injector PROPERTIES
            VS_DEBUGGER_WORKING_DIRECTORY "$<TARGET_FILE_DIR:Injector>"
    )

    set_target_properties(DLL Injector PROPERTIES FOLDER "Application")
    set_target_properties(Encrypto retained_minhook PROPERTIES FOLDER "Libraries")
    set_target_properties(Packer ExportConfig PROPERTIES FOLDER "Tools")
    set_target_properties(imgui libzstd_static PROPERTIES FOLDER "Dependencies")
    foreach(KYRILLOS_MAINTENANCE_TARGET IN ITEMS clean-bin clean-all uninstall)
        if(TARGET ${KYRILLOS_MAINTENANCE_TARGET})
            set_target_properties(${KYRILLOS_MAINTENANCE_TARGET} PROPERTIES
                    EXCLUDE_FROM_DEFAULT_BUILD TRUE
                    FOLDER "Maintenance"
            )
        endif()
    endforeach()

    # zstd's old configuration-time Debug check does not cover VS configurations.
    target_compile_definitions(libzstd_static PRIVATE "$<$<CONFIG:Debug>:DEBUGLEVEL=1>")

    source_group(TREE "${ROOT}" FILES
            ${ENCRYPTO_SOURCES} ${ENCRYPTO_HEADERS}
            ${DLL_SOURCES} ${INJECTOR_SOURCES}
            ${LANGUAGE_HEADERS} ${SHARED_HEADERS}
            "${ROOT}/fonts/noto_arabic_font.h"
    )
    foreach(KYRILLOS_HEADER IN LISTS DLL_HEADERS INJECTOR_HEADERS)
        if(NOT KYRILLOS_HEADER MATCHES "\\$<")
            source_group(TREE "${ROOT}" FILES "${KYRILLOS_HEADER}")
        endif()
    endforeach()
    source_group("Generated Files" REGULAR_EXPRESSION "/generated/")
endif()
