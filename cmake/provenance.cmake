# Presentation build provenance is separate from historical sealed experiments.
file(GLOB_RECURSE rp_sources CONFIGURE_DEPENDS RELATIVE "${CMAKE_SOURCE_DIR}"
  "${CMAKE_SOURCE_DIR}/include/*.hpp" "${CMAKE_SOURCE_DIR}/src/*.cpp"
  "${CMAKE_SOURCE_DIR}/examples/*.cpp" "${CMAKE_SOURCE_DIR}/cmake/*.cmake")
list(APPEND rp_sources CMakeLists.txt)
list(SORT rp_sources)
set(rp_inventory "")
foreach(path IN LISTS rp_sources)
  file(SHA256 "${CMAKE_SOURCE_DIR}/${path}" digest)
  string(APPEND rp_inventory "${digest}  ${path}\n")
endforeach()
string(SHA256 RP_SOURCE_HASH "${rp_inventory}")
string(SHA256 RP_BUILD_CONTRACT_HASH "${RP_SOURCE_HASH}|${CMAKE_CXX_COMPILER_ID}|${CMAKE_CXX_COMPILER_VERSION}|${CMAKE_BUILD_TYPE}")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/generated/research")
file(WRITE "${CMAKE_BINARY_DIR}/source-manifest.sha256" "${rp_inventory}")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated/research/build.hpp" CONTENT [[
#pragma once
namespace research {
inline constexpr char source_hash[] = "@RP_SOURCE_HASH@";
inline constexpr char build_contract_hash[] = "@RP_BUILD_CONTRACT_HASH@";
inline constexpr char compiler_id[] = "@CMAKE_CXX_COMPILER_ID@ @CMAKE_CXX_COMPILER_VERSION@";
inline constexpr char build_type[] = "@CMAKE_BUILD_TYPE@";
}
]] @ONLY)
