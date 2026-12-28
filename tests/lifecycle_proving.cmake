# Evaluate the adapted R14 proving program and compare the complete result to the Python fixture.
# Write the request in the build directory and fail on timeout, refusal, or output differences.
set(fixture "${CMAKE_CURRENT_LIST_DIR}/fixtures/r14_proving_lifecycle")
file(READ "${fixture}.genia" source)
file(READ "${fixture}.expected.json" expected)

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
