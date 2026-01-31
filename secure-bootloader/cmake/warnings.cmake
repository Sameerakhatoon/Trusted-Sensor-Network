# SPDX-License-Identifier: Apache-2.0
# Warning set for first-party C (spec s7.7 item 3). Third-party code gets
# its own relaxed flags so a vendored release stays byte-identical.
set(TSN_WARNINGS
  -Wall -Wextra -Werror
  -Wconversion -Wsign-conversion -Wshadow -Wcast-align -Wstrict-prototypes
  -Wundef -Wdouble-promotion -Wmissing-prototypes -Wvla -Wformat=2
)

function(tsn_first_party target)
  target_compile_options(${target} PRIVATE ${TSN_WARNINGS})
  if(TSN_FUZZ AND NOT CMAKE_CROSSCOMPILING)
    # libFuzzer coverage instrumentation for the code under test
    target_compile_options(${target} PRIVATE -fsanitize=fuzzer-no-link)
  endif()
  if(TSN_SANITIZE AND NOT CMAKE_CROSSCOMPILING)
    target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer
                                             -fno-sanitize-recover=all)
    target_link_options(${target} PRIVATE -fsanitize=address,undefined)
  endif()
  if(TSN_COVERAGE AND NOT CMAKE_CROSSCOMPILING)
    target_compile_options(${target} PRIVATE --coverage -O0)
    target_link_options(${target} PRIVATE --coverage)
  endif()
endfunction()
