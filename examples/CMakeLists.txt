# Example strategies: clients of the public C API only.

# The example formulas, written byte for byte by cnf/generate.py.
set(TACTIX_EXAMPLE_CNFS random3sat-sat.cnf pigeonhole-9-8.cnf tseitin-40.cnf)
list(TRANSFORM TACTIX_EXAMPLE_CNFS PREPEND ${CMAKE_CURRENT_BINARY_DIR}/cnf/)
add_custom_command(OUTPUT ${TACTIX_EXAMPLE_CNFS}
  COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/cnf/generate.py ${CMAKE_CURRENT_BINARY_DIR}/cnf
  DEPENDS cnf/generate.py)
add_custom_target(example_cnfs ALL DEPENDS ${TACTIX_EXAMPLE_CNFS})

foreach(demo demo1_dpll demo2_no_restarts demo3_scripted_default)
  add_executable(${demo} ${demo}.c)
  target_link_libraries(${demo} PRIVATE tactix_lib)
  if(TACTIX_BUILD_TESTS)
    add_test(NAME ${demo} COMMAND ${demo})
  endif()
endforeach()
target_link_libraries(demo3_scripted_default PRIVATE m)

add_executable(tactix-cruxmiter-policy cruxmiter_policy.c)
target_link_libraries(tactix-cruxmiter-policy PRIVATE tactix_lib)

# Paper strategy for symbreak's Chvatal SAT subproblems.
add_executable(tactix-chvatal-policy chvatal_policy.c)
target_link_libraries(tactix-chvatal-policy PRIVATE tactix_lib)

# Hidden-pigeonhole (MI) strategy: a Hall violator refuted by counting.
add_executable(tactix-hall-policy hall_policy.c)
target_link_libraries(tactix-hall-policy PRIVATE tactix_lib)

# Tseitin (RT) strategy: an inconsistent XOR subset refuted by parity.
add_executable(tactix-tseitin-policy tseitin_policy.c)
target_link_libraries(tactix-tseitin-policy PRIVATE tactix_lib)

# Vertex-cover cardinality (TS) strategy: a clique cover refutes the counter;
# other inputs run the command-line defaults.
add_executable(tactix-vertex-cover-policy vertex_cover_policy.c)
target_link_libraries(tactix-vertex-cover-policy PRIVATE tactix_lib m)

# ER definitions followed by ordinary solving, public API only.
add_executable(tactix-php-er php_er_policy.c)
target_link_libraries(tactix-php-er PRIVATE tactix_lib)

if(TACTIX_BUILD_TESTS)
  add_test(NAME php_er_policy COMMAND ${CMAKE_COMMAND} -E env python3
    ${CMAKE_SOURCE_DIR}/tests/test_php_er_policy.py
    $<TARGET_FILE:tactix-php-er>)
  tactix_label_extended_tests()
endif()

# The default strategy over tactix.h alone; test_c_default_correspondence
# drives it beside DefaultPolicy. An object library: a client links it with
# tactix_lib.
add_library(tactix_default OBJECT default_strategy/default_strategy.c
            default_strategy/settings.c default_strategy/search.c
            default_strategy/inprocess.c default_strategy/services.c)
target_include_directories(tactix_default PUBLIC default_strategy)
target_link_libraries(tactix_default PUBLIC tactix_lib m)
set_target_properties(tactix_default PROPERTIES C_STANDARD 11 C_STANDARD_REQUIRED ON
                      C_EXTENSIONS OFF)
target_compile_options(tactix_default PRIVATE -Wall -Wextra -Wpedantic)
add_executable(tactix-default default_strategy/main.c)
target_link_libraries(tactix-default PRIVATE tactix_default tactix_lib)
