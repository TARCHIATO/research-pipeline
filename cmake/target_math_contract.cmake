set(target_math_files
  include/research/ablation.hpp
  include/research/contracts.hpp
  include/research/cost_policy.hpp
  include/research/strategy.hpp
  include/research/target_policy.hpp
  include/research/units.hpp
  src/ablation.cpp
  src/cost_policy.cpp
  src/strategy.cpp
  src/target_policy.cpp
  src/units.cpp)
set(target_math_inventory "")
set(target_math_names "")
foreach(path IN LISTS target_math_files)
  file(SHA256 "${CMAKE_SOURCE_DIR}/${path}" digest)
  string(APPEND target_math_inventory "${digest}  ${path}\n")
  string(APPEND target_math_names "\"${path}\",\n")
endforeach()
string(SHA256 target_math_hash "${target_math_inventory}")
file(CONFIGURE OUTPUT "${CMAKE_BINARY_DIR}/generated/research/target_math_contract.hpp"
  CONTENT "#pragma once\n#include <array>\n#include <string_view>\nnamespace research::target_reference {\ninline constexpr char math_contract_hash[] = \"${target_math_hash}\";\ninline constexpr std::array<std::string_view,11> math_files{\n${target_math_names}};\n}\n" @ONLY)
