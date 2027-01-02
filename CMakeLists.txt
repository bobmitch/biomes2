cmake_minimum_required(VERSION 3.20)
project(biomes2 CXX)

# One build definition for local and CI. The golden hashes are sensitive to
# floating-point flags, so a second set of build rules would eventually pin a
# different world than the one CI checks.

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

# Binaries land in build/ so the paths in the docs hold on every generator.
foreach(cfg "" _DEBUG _RELEASE _RELWITHDEBINFO _MINSIZEREL)
  set(CMAKE_RUNTIME_OUTPUT_DIRECTORY${cfg} ${PROJECT_SOURCE_DIR}/build)
endforeach()

# Never fast-math. FMA contraction breaks CPU/GPU parity, and this build is
# the determinism authority for the golden hashes (ADR-001) -- a GPU cannot
# produce a stable hash at all.
function(worldgen_strict_fp target)
  if(MSVC)
    target_compile_options(${target} PRIVATE /fp:precise /W3 /D_CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -ffp-contract=off -fno-fast-math -Wall)
  endif()
endfunction()

find_package(Threads REQUIRED)

# The generator: the field function, the cell scatter, world build, layer 3.
# Everything upstream of the golden hash lives here and nothing else does.
add_library(worldgen STATIC
  worldgen/assign/assign.cpp
  worldgen/assign/archetypes.cpp
  worldgen/world.cpp)
target_include_directories(worldgen PUBLIC ${PROJECT_SOURCE_DIR})
target_link_libraries(worldgen PUBLIC Threads::Threads)
worldgen_strict_fp(worldgen)

# The CI gate.
add_executable(validate tools/validate/validate.cpp)
target_link_libraries(validate PRIVATE worldgen)
worldgen_strict_fp(validate)

# M2: the golden gate runs as part of the BUILD, not as something to remember.
#
# The discipline it enforces -- "the hashes moved, so revert or bump the
# version" -- only survives a year of tuning if forgetting is impossible, and
# a check you have to run by hand is a check you will skip on the commit that
# needed it. So: eight seeds, no sweep, no contact sheet, and a non-zero exit
# fails `cmake --build`.
#
# It depends on validate rather than on a list of sources, and that is the
# point: ANY change to a worldgen header or source relinks validate, so the
# gate re-runs. A list would be a second place to remember, which is the thing
# being designed out. The two data files are named explicitly because nothing
# compiles them.
set(GOLDEN_STAMP ${CMAKE_CURRENT_BINARY_DIR}/golden.stamp)
add_custom_command(
  OUTPUT ${GOLDEN_STAMP}
  COMMAND $<TARGET_FILE:validate> --golden
  COMMAND ${CMAKE_COMMAND} -E touch ${GOLDEN_STAMP}
  DEPENDS validate
          ${PROJECT_SOURCE_DIR}/worldgen/data/archetypes.json
          ${PROJECT_SOURCE_DIR}/worldgen/golden/golden.json
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  COMMENT "golden seeds: is this the world that is pinned?"
  VERBATIM)
add_custom_target(golden_gate ALL DEPENDS ${GOLDEN_STAMP})

# The world with no graphics (ADR-036 phase 3): what a server runs and what the
# renderer reads. THE RULE IS THIS TARGET: it builds on Linux, in CI, where
# there is no windows.h and no D3D12, so nothing in it can come to include the
# renderer. Jolt, Lua and Recast are the submodules it needs; without them,
# skipped, as the engine is (the reason is below).
set(BIOMES2_SERVER OFF)
if(EXISTS ${PROJECT_SOURCE_DIR}/third_party/JoltPhysics/Build/CMakeLists.txt AND
   EXISTS ${PROJECT_SOURCE_DIR}/third_party/lua/lua.h AND
   EXISTS ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/CMakeLists.txt AND
   EXISTS ${PROJECT_SOURCE_DIR}/third_party/GameNetworkingSockets/CMakeLists.txt AND
   EXISTS ${PROJECT_SOURCE_DIR}/third_party/protobuf/CMakeLists.txt)
  set(BIOMES2_SERVER ON)
else()
  message(STATUS "server: SKIPPED -- third_party/JoltPhysics, lua, recastnavigation, GameNetworkingSockets or protobuf not checked out. "
    "Run  git submodule update --init  to build it.")
endif()

if(BIOMES2_SERVER)
  # OVERRIDE_CXX_FLAGS is OFF deliberately. Jolt defaults it ON, which rewrites
  # CMAKE_CXX_FLAGS_DEBUG and CMAKE_CXX_FLAGS_RELEASE. Those are the flags
  # invariant 8 rests on, and a dependency quietly editing the global C++ flags
  # is exactly how a project loses its determinism guarantee without noticing.
  # The golden hashes are what proves it did not: validate.exe must still pass.
  set(OVERRIDE_CXX_FLAGS OFF)
  set(DOUBLE_PRECISION OFF)
  # Jolt's own cross-platform determinism is not needed: physics never reaches
  # the golden hash, and it costs performance.
  set(CROSS_PLATFORM_DETERMINISTIC OFF)
  set(INTERPROCEDURAL_OPTIMIZATION OFF)
  set(ENABLE_ALL_WARNINGS OFF)
  set(TARGET_UNIT_TESTS OFF)
  set(TARGET_HELLO_WORLD OFF)
  set(TARGET_PERFORMANCE_TEST OFF)
  set(TARGET_SAMPLES OFF)
  set(TARGET_VIEWER OFF)
  add_subdirectory(third_party/JoltPhysics/Build EXCLUDE_FROM_ALL)

  # Jolt builds against the STATIC MSVC runtime by default; everything else
  # here uses the dynamic one, and mixing them is a link error. Jolt moves,
  # not the rest: worldgen and validate are the determinism authority, and
  # changing how they are built to suit a physics dependency is the wrong way
  # round. Needs CMP0091, which cmake_minimum_required(3.20) already sets NEW.
  set_property(TARGET Jolt PROPERTY MSVC_RUNTIME_LIBRARY
               "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")

  # Lua, compiled as C++ so a script error unwinds with an exception rather
  # than a longjmp straight over the destructors of the C++ that called it.
  # lua.c and onelua.c are the standalone interpreter, ltests.c the test
  # harness: not the library.
  file(GLOB _lua_src ${PROJECT_SOURCE_DIR}/third_party/lua/l*.c)
  list(FILTER _lua_src EXCLUDE REGEX "/(lua|ltests|onelua)\\.c$")
  set_source_files_properties(${_lua_src} PROPERTIES LANGUAGE CXX)
  add_library(biomes2_lua STATIC ${_lua_src})
  target_include_directories(biomes2_lua PUBLIC ${PROJECT_SOURCE_DIR}/third_party/lua)
  if(MSVC)
    target_compile_options(biomes2_lua PRIVATE /W0 /TP /D_CRT_SECURE_NO_WARNINGS)
  endif()
  # Recast/Detour (zlib licence; ADR-007's navmesh): the sources straight in,
  # no demo, no install. DetourCrowd is for moving creatures (phase 4).
  file(GLOB _recast_src
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/Recast/Source/*.cpp
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/Detour/Source/*.cpp
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/DetourCrowd/Source/*.cpp)
  add_library(biomes2_recast STATIC ${_recast_src})
  target_include_directories(biomes2_recast PUBLIC
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/Recast/Include
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/Detour/Include
    ${PROJECT_SOURCE_DIR}/third_party/recastnavigation/DetourCrowd/Include)
  if(MSVC)
    target_compile_options(biomes2_recast PRIVATE /W0)
  endif()

  # Two machines (ADR-036 phase 4): Valve's GameNetworkingSockets (BSD), its
  # sources straight in as Recast's are, because its own CMake wants a protobuf
  # that is installed. Its messages are protobuf's (BSD): 21.12, the last that
  # needs no Abseil, whose protoc writes them here as we build. What encrypts is
  # the system's: bcrypt on Windows, OpenSSL's libcrypto on Linux. No peer to peer
  # (ICE) yet: that is the Steam phase's.
  set(protobuf_BUILD_TESTS OFF CACHE BOOL "" FORCE)
  set(protobuf_INSTALL OFF CACHE BOOL "" FORCE)
  set(protobuf_WITH_ZLIB OFF CACHE BOOL "" FORCE)
  set(protobuf_MSVC_STATIC_RUNTIME OFF CACHE BOOL "" FORCE)
  set(protobuf_BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  add_subdirectory(third_party/protobuf EXCLUDE_FROM_ALL)
  set_target_properties(protoc PROPERTIES RUNTIME_OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/tools)

  enable_language(C)
  set(_gns ${PROJECT_SOURCE_DIR}/third_party/GameNetworkingSockets)
  set(_gns_pb ${CMAKE_CURRENT_BINARY_DIR}/gns_messages)
  file(MAKE_DIRECTORY ${_gns_pb})
  set(_gns_messages "")
  foreach(_m steamnetworkingsockets_messages_certs steamnetworkingsockets_messages steamnetworkingsockets_messages_udp)
    add_custom_command(
      OUTPUT ${_gns_pb}/${_m}.pb.cc ${_gns_pb}/${_m}.pb.h
      COMMAND protoc --cpp_out=${_gns_pb} -I${_gns}/src/common ${_gns}/src/common/${_m}.proto
      DEPENDS protoc ${_gns}/src/common/${_m}.proto
      VERBATIM)
    list(APPEND _gns_messages ${_gns_pb}/${_m}.pb.cc ${_gns_pb}/${_m}.pb.h)
  endforeach()
  file(GLOB _gns_src ${_gns}/src/steamnetworkingsockets/*.cpp ${_gns}/src/steamnetworkingsockets/clientlib/*.cpp)
  list(APPEND _gns_src
    ${_gns}/src/common/steamid.cpp ${_gns}/src/common/crypto.cpp ${_gns}/src/common/crypto_textencode.cpp
    ${_gns}/src/common/keypair.cpp ${_gns}/src/tier0/dbg.cpp ${_gns}/src/tier0/platformtime.cpp
    ${_gns}/src/tier0/valve_tracelogging.cpp ${_gns}/src/tier1/netadr.cpp ${_gns}/src/tier1/utlbuffer.cpp
    ${_gns}/src/tier1/utlmemory.cpp ${_gns}/src/tier1/ipv6text.c ${_gns}/src/vstdlib/strtools.cpp)
  if(WIN32)
    list(APPEND _gns_src ${_gns}/src/common/crypto_bcrypt.cpp ${_gns}/src/common/crypto_25519_donna.cpp
      ${_gns}/src/external/curve25519-donna/curve25519.c ${_gns}/src/external/curve25519-donna/curve25519_VALVE_sse2.c
      ${_gns}/src/external/ed25519-donna/ed25519_VALVE.c ${_gns}/src/external/ed25519-donna/ed25519_VALVE_sse2.c)
  else()
    list(APPEND _gns_src ${_gns}/src/common/crypto_openssl.cpp ${_gns}/src/common/crypto_25519_openssl.cpp
      ${_gns}/src/common/crypto_digest_opensslevp.cpp ${_gns}/src/common/crypto_symmetric_opensslevp.cpp
      ${_gns}/src/common/opensslwrapper.cpp)
  endif()
  add_library(biomes2_sockets STATIC ${_gns_src} ${_gns_messages})
  set_target_properties(biomes2_sockets PROPERTIES CXX_EXTENSIONS ON)
  target_include_directories(biomes2_sockets SYSTEM PUBLIC ${_gns}/include)
  target_include_directories(biomes2_sockets PRIVATE ${_gns}/src ${_gns}/src/common ${_gns}/src/public ${_gns_pb})
  target_compile_definitions(biomes2_sockets PUBLIC STEAMNETWORKINGSOCKETS_STATIC_LINK
    PRIVATE GOOGLE_PROTOBUF_NO_RTTI VALVE_CRYPTO_ENABLE_25519 ENABLE_OPENSSLCONNECTION)
  target_link_libraries(biomes2_sockets PRIVATE libprotobuf Threads::Threads)
  if(WIN32)
    target_compile_definitions(biomes2_sockets PRIVATE _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS
      VALVE_CRYPTO_BCRYPT VALVE_CRYPTO_25519_DONNA ED25519_HASH_BCRYPT)
    target_link_libraries(biomes2_sockets PRIVATE ws2_32 crypt32 winmm iphlpapi bcrypt)
  else()
    find_package(OpenSSL REQUIRED)
    target_compile_definitions(biomes2_sockets PRIVATE LINUX VALVE_CRYPTO_OPENSSL VALVE_CRYPTO_25519_OPENSSLEVP)
    target_link_libraries(biomes2_sockets PRIVATE OpenSSL::Crypto)
  endif()
  if(MSVC)
    target_compile_options(biomes2_sockets PRIVATE /W0)
  else()
    target_compile_options(biomes2_sockets PRIVATE -w -msse2 -fno-strict-aliasing)
  endif()

  add_library(game_world STATIC
    engine/world/seed_ground.cpp
    engine/world/game_world.cpp
    engine/world/weather.cpp
    engine/world/sun.cpp
    engine/svdag/brick_store.cpp
    engine/world/prop_shapes.cpp
    engine/trees/tree_field.cpp
    engine/trees/tree_mesh.cpp
    engine/rocks/rock_mesh.cpp
    engine/rocks/rock_field.cpp
    engine/rocks/rock_look.cpp
    engine/rocks/mining.cpp
    engine/props/forage.cpp
    engine/props/sea_beds.cpp
    engine/props/drops.cpp
    engine/props/drop_mesh.cpp
    engine/player/items.cpp
    engine/physics/physics_world.cpp
    engine/save/saves.cpp)
  target_link_libraries(game_world PUBLIC worldgen Jolt)
  if(MSVC)
    target_compile_options(game_world PRIVATE /W3 /bigobj /D_CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(game_world PRIVATE -Wall -ffp-contract=off)
  endif()

  # What lives in it, stepped at a fixed sixty a second (ADR-036 phase 3, step
  # 2): creatures, their senses, scripts and blows, the navmesh, what is built,
  # and ground to stand on. The game and the server both link it, by the same rule.
  add_library(game_server STATIC
    engine/server/simulation.cpp
    engine/server/hits.cpp
    engine/server/messages.cpp
    engine/server/host.cpp
    engine/server/story.cpp
    engine/server/store.cpp
    engine/server/company.cpp
    engine/server/keep.cpp
    engine/server/deeds.cpp
    engine/server/night.cpp
    engine/server/dedicated.cpp
    engine/server/link.cpp
    engine/server/transport.cpp
    engine/server/party.cpp
    engine/server/things.cpp
    engine/server/feed.cpp
    engine/server/mirror.cpp
    engine/server/picture.cpp
    engine/server/onlook.cpp
    engine/server/places.cpp
    engine/server/logs.cpp
    engine/server/ground_world.cpp
    engine/server/ground_tile.cpp
    engine/trees/felling.cpp
    engine/nav/nav_tile.cpp
    engine/nav/nav_world.cpp
    engine/mobs/combat.cpp
    engine/mobs/creature_table.cpp
    engine/mobs/creatures.cpp
    engine/mobs/locomotion.cpp
    engine/mobs/minds.cpp
    engine/player/swing_volume.cpp
    engine/build/piece_table.cpp
    engine/build/thatch.cpp
    engine/build/furniture.cpp
    engine/build/build_bvh.cpp
    engine/build/structures.cpp
    engine/build/cover.cpp
    engine/progress/world_state.cpp
    engine/progress/site_meanings.cpp
    engine/progress/dialogue.cpp
    engine/progress/progression.cpp
    engine/build/raft.cpp
    engine/player/recipes.cpp
    engine/player/inventory.cpp
    engine/player/journal.cpp
    engine/player/skills.cpp
    engine/player/survival.cpp
    engine/player/stealth.cpp
    engine/map/explored.cpp
    engine/build/prefabs.cpp
    engine/character/held_item.cpp
    engine/character/character_model.cpp
    engine/character/moves.cpp
    engine/character/quadruped.cpp)
  target_link_libraries(game_server PUBLIC game_world biomes2_recast biomes2_lua PRIVATE biomes2_sockets)
  if(MSVC)
    target_compile_options(game_server PRIVATE /W3 /bigobj /D_CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(game_server PRIVATE -Wall -ffp-contract=off)
  endif()

  # The windowless server, which will be the dedicated one. Today it opens a
  # world's save and keeps it running; `server --self-test` is CI's.
  add_executable(server tools/server/server.cpp tools/server/serve.cpp)
  target_link_libraries(server PRIVATE game_server)
  if(MSVC)
    target_compile_options(server PRIVATE /W3 /D_CRT_SECURE_NO_WARNINGS)
  endif()
endif()

# The native viewer (ADR-002). Windows-only by design: it is a debug tool, it
# links the shipping generator directly, and CI is headless so determinism
# coverage does not depend on it.
if(WIN32 AND EXISTS ${PROJECT_SOURCE_DIR}/tools/view/view.cpp)
  add_executable(view WIN32 tools/view/view.cpp)
  target_link_libraries(view PRIVATE worldgen comctl32)
  worldgen_strict_fp(view)
endif()

# Track B: the engine (ADR-003 -- Direct3D 12). Windows-only, like the viewer.
# Until M1 it did not link worldgen at all: Track B was built against the
# trivial analytic field in engine/field/ precisely so that pipeline bugs
# could never be confused with worldgen bugs. M1 ended that separation, which
# is what the milestone was.
#
# No strict-fp here on purpose. These flags exist to protect the golden
# hashes, nothing in engine/ feeds them, and pinning the renderer's maths
# would imply a determinism guarantee this binary does not make.
#
# A missing Jolt submodule SKIPS the engine. It used to be a FATAL_ERROR, and
# that error cost nine commits of Windows CI: actions/checkout does not fetch
# submodules by default, so every configure on windows-latest died here from
# the commit that added Jolt onwards. The Linux job stayed green and the run
# stayed red, which is the worst shape a failure can take -- the two-OS matrix
# is the ONLY thing that catches the libm divergence invariant 9 is about, and
# half of it was gone.
#
# The comment that error carried was already right: validate.exe never links
# the engine. So a checkout without the submodule is a perfectly good
# determinism gate, and refusing to configure one was the bug.
set(BIOMES2_ENGINE OFF)
if(WIN32 AND EXISTS ${PROJECT_SOURCE_DIR}/engine/main.cpp)
  # Every submodule the engine links. Missing any one skips the engine, for
  # the reason above: the gate must never depend on them.
  set(_missing "")
  foreach(_sub JoltPhysics/Build lua RmlUi freetype recastnavigation miniaudio)
    if(NOT EXISTS ${PROJECT_SOURCE_DIR}/third_party/${_sub}/CMakeLists.txt AND
       NOT EXISTS ${PROJECT_SOURCE_DIR}/third_party/${_sub}/lua.h)
      list(APPEND _missing ${_sub})
    endif()
  endforeach()
  if(_missing STREQUAL "")
    set(BIOMES2_ENGINE ON)
  else()
    message(STATUS
      "engine/: SKIPPED -- submodules not checked out: ${_missing}. "
      "Run  git submodule update --init --recursive  to build it. "
      "worldgen and validate, which are the determinism gate, do not need them.")
  endif()
endif()

if(BIOMES2_ENGINE)

  # --- Audio: miniaudio (docs/adr-020-audio.md) ---
  #
  # Public domain / MIT-0, one header. Its implementation and stb_vorbis's
  # (the Ogg decoder miniaudio uses when it has one) are compiled ONCE, as C,
  # in a library of their own, so main.cpp's build never sees 97k lines of
  # it and no engine warning flag reaches it. Engine only, like the rest.
  enable_language(C)
  add_library(biomes2_miniaudio STATIC engine/audio/miniaudio_impl.c)
  target_include_directories(biomes2_miniaudio PUBLIC ${PROJECT_SOURCE_DIR}/third_party/miniaudio)
  if(MSVC)
    target_compile_options(biomes2_miniaudio PRIVATE /W0)
  endif()

  # --- The UI and scripting layer: Lua 5.4 driving RmlUi (engine/ui/) ---
  #
  # All three are built from submodules, statically, and only here: nothing
  # in worldgen/ or validate links them, so the gate's build is unchanged.
  # FreeType is C, the one C dependency, so C is enabled for the engine only.
  enable_language(C)

  # FreeType: RmlUi's font engine. Every optional codec off -- the UI loads
  # plain TrueType and nothing else, and each of these would be one more
  # thing to find on a build machine.
  set(FT_DISABLE_ZLIB ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BZIP2 ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_PNG ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_HARFBUZZ ON CACHE BOOL "" FORCE)
  set(FT_DISABLE_BROTLI ON CACHE BOOL "" FORCE)
  set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
  set(SKIP_INSTALL_ALL ON CACHE BOOL "" FORCE)
  add_subdirectory(third_party/freetype EXCLUDE_FROM_ALL)
  add_library(Freetype::Freetype ALIAS freetype)

  # RmlUi aliases Lua::Lua, and an alias cannot be aliased: an imported
  # interface target over the real library.
  add_library(Lua::Lua INTERFACE IMPORTED GLOBAL)
  set_target_properties(Lua::Lua PROPERTIES
    INTERFACE_LINK_LIBRARIES biomes2_lua
    INTERFACE_INCLUDE_DIRECTORIES ${PROJECT_SOURCE_DIR}/third_party/lua)

  set(RMLUI_LUA_BINDINGS ON CACHE BOOL "" FORCE)
  set(RMLUI_LUA_BINDINGS_LIBRARY "lua_as_cxx" CACHE STRING "" FORCE)
  set(RMLUI_SAMPLES OFF CACHE BOOL "" FORCE)
  add_subdirectory(third_party/RmlUi EXCLUDE_FROM_ALL)

  # ADR-036 phase 0: what ground costs a server. It links no graphics on
  # purpose -- the first thing in engine/ that a windowless server could run.
  add_executable(ground_bench
    tools/ground_bench/ground_bench.cpp)
  target_include_directories(ground_bench PRIVATE ${PROJECT_SOURCE_DIR})
  target_link_libraries(ground_bench PRIVATE game_server)
  worldgen_strict_fp(ground_bench)

  add_executable(engine WIN32
    engine/main.cpp
    engine/render/renderer.cpp
    engine/meshing/chunk_mesher.cpp
    engine/svdag/brick_pager.cpp
    engine/field/world_gpu.cpp
    engine/trees/tree_renderer.cpp
    engine/foliage/foliage_renderer.cpp
    engine/foliage/trample.cpp
    engine/foliage/undergrowth.cpp
    engine/foliage/undergrowth_mesh.cpp
    engine/render/sky.cpp
    engine/render/fog.cpp
    engine/render/ocean_detail.cpp
    engine/render/whitecaps.cpp
    engine/render/wakes.cpp
    engine/render/far_wakes.cpp
    engine/render/clouds.cpp
    engine/render/rain.cpp
    engine/render/dred.cpp
    engine/particles/sixway.cpp
    engine/render/lightning.cpp
    engine/render/trails.cpp
    engine/render/canopy.cpp
    engine/render/height_gi.cpp
    engine/render/near_field.cpp
    engine/render/sky_access.cpp
    engine/render/far_shadow.cpp
    engine/render/build_field.cpp
    engine/render/scan_library.cpp
    engine/render/forest_map.cpp
    engine/map/map_paint.cpp
    engine/map/map_renderer.cpp
    engine/render/foam_pattern.cpp
    engine/particles/spray_cards.cpp
    engine/rocks/rock_renderer.cpp
    engine/props/glow_mushrooms.cpp
    engine/props/drop_renderer.cpp
    engine/props/forage_renderer.cpp
    engine/render/splats.cpp
    engine/render/fsr.cpp
    engine/build/placement.cpp
    engine/build/bow_spray.cpp
    engine/build/build_renderer.cpp
    engine/build/build_lightmap.cpp
    engine/audio/audio_table.cpp
    engine/audio/audio.cpp
    engine/audio/synth.cpp
    engine/particles/env_probe.cpp
    engine/particles/particle_table.cpp
    engine/particles/particles.cpp
    engine/particles/ambient.cpp
    engine/particles/smoke.cpp
    engine/particles/particle_test.cpp
    engine/player/icons.cpp
    engine/character/satyr.cpp
    engine/character/garment.cpp
    engine/character/bird.cpp
    engine/guide/guide.cpp
    engine/character/ragdoll.cpp
    engine/character/character_renderer.cpp
    engine/hair/groom.cpp
    engine/hair/hair_system.cpp
    engine/ui/ui.cpp
    engine/ui/ui_render_d3d12.cpp
    engine/ui/script_api.cpp
    engine/ui/own_addresses.cpp
    third_party/RmlUi/Backends/RmlUi_Platform_Win32.cpp)
  target_include_directories(engine PRIVATE ${PROJECT_SOURCE_DIR}
                             ${PROJECT_SOURCE_DIR}/third_party/RmlUi/Backends)
  target_link_libraries(engine PRIVATE RmlUi::RmlUi imm32 ws2_32 iphlpapi biomes2_recast biomes2_lua biomes2_miniaudio)
  # M1: the engine links the generator now. Track B was built against the
  # trivial field precisely so a pipeline bug could never be confused with a
  # worldgen bug; that separation ends here, which is what the milestone is.
  target_link_libraries(engine PRIVATE d3d12 dxgi d3dcompiler game_server)
  if(MSVC)
    target_compile_options(engine PRIVATE /W3 /bigobj /D_CRT_SECURE_NO_WARNINGS)
  endif()

  # DXC for Shader Model 6 (ADR-004 L0): the Windows SDK's dxcompiler.dll
  # and dxil.dll, copied beside engine.exe after every build. dxil.dll signs
  # the DXIL; D3D12 refuses an unsigned shader, so the two go together. The
  # newest SDK that has both wins. Missing is a WARNING, not an error -- the
  # SM 5.1 engine runs without them and only SM 6 shaders fail, by name, as a
  # missing Jolt only skips the engine (CLAUDE.md on the CI outage).
  set(BIOMES2_DXC_DIR "")
  if(DEFINED ENV{WindowsSdkBinPath} AND DEFINED ENV{WindowsSdkVersion})
    string(REGEX REPLACE "[\\\\/]$" "" _sdkver "$ENV{WindowsSdkVersion}")
    set(_cand "$ENV{WindowsSdkBinPath}/${_sdkver}/x64")
    if(EXISTS "${_cand}/dxcompiler.dll" AND EXISTS "${_cand}/dxil.dll")
      set(BIOMES2_DXC_DIR "${_cand}")
    endif()
  endif()
  if(NOT BIOMES2_DXC_DIR)
    file(GLOB _dxcs "C:/Program Files (x86)/Windows Kits/10/bin/10.*/x64/dxcompiler.dll")
    list(SORT _dxcs)
    list(REVERSE _dxcs)
    foreach(_d ${_dxcs})
      get_filename_component(_dir "${_d}" DIRECTORY)
      if(EXISTS "${_dir}/dxil.dll")
        set(BIOMES2_DXC_DIR "${_dir}")
        break()
      endif()
    endforeach()
  endif()
  # AMD FSR (ADR-024 phase 3): the FFX loader and the upscaler, fetched by
  # tools/fsr/fetch_fsr.py into third_party/ffx/bin and copied beside
  # engine.exe, which loads the loader at run time. Missing is a NOTE: the
  # engine then keeps its own TAA (engine/render/fsr.cpp compiles a stub).
  set(BIOMES2_FFX_BIN "${PROJECT_SOURCE_DIR}/third_party/ffx/bin")
  if(EXISTS "${BIOMES2_FFX_BIN}/amd_fidelityfx_loader_dx12.dll" AND
     EXISTS "${BIOMES2_FFX_BIN}/amd_fidelityfx_upscaler_dx12.dll")
    message(STATUS "engine: AMD FSR from ${BIOMES2_FFX_BIN}")
    add_custom_command(TARGET engine POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${BIOMES2_FFX_BIN}/amd_fidelityfx_loader_dx12.dll"
              "${BIOMES2_FFX_BIN}/amd_fidelityfx_upscaler_dx12.dll"
              "$<TARGET_FILE_DIR:engine>")
  else()
    message(STATUS "engine: no AMD FSR (python -I tools/fsr/fetch_fsr.py); TAA only")
  endif()
  if(BIOMES2_DXC_DIR)
    message(STATUS "engine: DXC from ${BIOMES2_DXC_DIR}")
    add_custom_command(TARGET engine POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different
              "${BIOMES2_DXC_DIR}/dxcompiler.dll" "${BIOMES2_DXC_DIR}/dxil.dll"
              "$<TARGET_FILE_DIR:engine>")
  else()
    message(WARNING "engine: no dxcompiler.dll + dxil.dll in any Windows SDK; "
                    "Shader Model 6 shaders (ray tracing) will not compile.")
  endif()
endif()
