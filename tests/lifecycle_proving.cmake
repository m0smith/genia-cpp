# Evaluate genia-2026's R14 repeated-record proving example and compare the complete result
# with the Python reference result in fixtures/r14_proving_lifecycle.expected.json.
#
# Inputs: `adapter` (the genia-adapter executable), `example` (the example file in the pinned
# genia-2026 checkout) and `require` (ON when a missing checkout must fail rather than skip).
# The program is derived from the documented example at test time instead of committing a copy:
# this host cannot parse `@doc` or triple-quoted module docstrings yet, and does not support
# `split` (all deferred to C5). Each rewrite must match exactly as expected; any drift in the
# example fails the test with a message naming the rewrite, and a result change fails the
# comparison. Without a checkout the test prints GENIA_SKIP and CTest reports it skipped.
# string(JSON) and COMMAND_ERROR_IS_FATAL need CMake 3.19, above the project minimum.
cmake_minimum_required(VERSION 3.19)
if(NOT EXISTS "${example}")
  if(require)
    message(FATAL_ERROR "Pinned genia-2026 example not found: ${example}")
  endif()
  message("GENIA_SKIP: no genia-2026 checkout at ${example}; set GENIA_2026_DIR")
  return()
endif()
file(READ "${example}" source)
file(READ "${CMAKE_CURRENT_LIST_DIR}/fixtures/r14_proving_lifecycle.expected.json" expected)

# 1. Drop the module docstring: the first line that is exactly three quotes, through the next
#    such line. Only comment lines may precede it.
string(FIND "${source}" "\n\"\"\"\n" open)
if(open LESS 0)
  message(FATAL_ERROR "Rewrite 1: the example has no module docstring")
endif()
string(SUBSTRING "${source}" 0 ${open} header)
string(REGEX MATCH "(^|\n)[^#]" code_before "${header}")
if(code_before)
  message(FATAL_ERROR "Rewrite 1: code precedes the module docstring")
endif()
math(EXPR rest_start "${open} + 5")
string(SUBSTRING "${source}" ${rest_start} -1 rest)
string(FIND "${rest}" "\n\"\"\"\n" close)
if(close LESS 0)
  message(FATAL_ERROR "Rewrite 1: the module docstring is not closed")
endif()
math(EXPR body_start "${close} + 5")
string(SUBSTRING "${rest}" ${body_start} -1 body)
set(source "${header}\n${body}")

# 2. Drop the one-line `@doc "..."` annotations.
string(REGEX REPLACE "(^|\n)@doc \"[^\"\n]*\"" "\\1" stripped "${source}")
if(stripped STREQUAL source)
  message(FATAL_ERROR "Rewrite 2: the example has no @doc annotations to remove")
endif()
set(source "${stripped}")

# 3. Replace split with a fixed lookup over this program's records. Any other record raises,
#    as split does for a non-string, so that element's work fails.
string(REPLACE "split(record, \",\")" "fields_of(record)" replaced "${source}")
if(replaced STREQUAL source)
  message(FATAL_ERROR "Rewrite 3: the example no longer calls split(record, \",\")")
endif()
set(source "fields_of(record) =
  \"1,Ada,ok\" -> [\"1\", \"Ada\", \"ok\"] |
  \"2,Grace,ok\" -> [\"2\", \"Grace\", \"ok\"] |
  \"bad\" -> [\"bad\"] |
  \"3,Lin,ok\" -> [\"3\", \"Lin\", \"ok\"] |
  \"10,Amy,ok\" -> [\"10\", \"Amy\", \"ok\"] |
  \"20,Ben,ok\" -> [\"20\", \"Ben\", \"ok\"] |
  \"30,Cara,ok\" -> [\"30\", \"Cara\", \"ok\"] |
  \"40,Drew,ok\" -> [\"40\", \"Drew\", \"ok\"] |
  _ -> 1 / 0
${replaced}")

foreach(unsupported "@doc" "\"\"\"" "split(")
  string(FIND "${source}" "${unsupported}" found)
  if(NOT found LESS 0)
    message(FATAL_ERROR "The derived program still contains ${unsupported}")
  endif()
endforeach()

# Quote the multiline Genia source as a JSON string before inserting it into the request.
string(REPLACE "\\" "\\\\" source "${source}")
string(REPLACE "\"" "\\\"" source "${source}")
string(REPLACE "\n" "\\n" source "${source}")
string(REPLACE "\t" "\\t" source "${source}")
string(REPLACE "\r" "\\r" source "${source}")
string(JSON request SET
  [[{"protocol_version":"1","case_id":"r14-proving-lifecycle","operation":"eval","input":{}}]]
  input source "\"${source}\"")
set(input "${CMAKE_CURRENT_BINARY_DIR}/r14-proving-lifecycle.json")
file(WRITE "${input}" "${request}")
execute_process(COMMAND "${adapter}" INPUT_FILE "${input}" OUTPUT_VARIABLE response
                TIMEOUT 5 COMMAND_ERROR_IS_FATAL ANY)
string(JSON status GET "${response}" status)
string(JSON result GET "${response}" result)
string(JSON matches EQUAL "${result}" "${expected}")
if(NOT status STREQUAL "ok" OR NOT matches)
  message(FATAL_ERROR "Expected ${expected}, received ${response}")
endif()
