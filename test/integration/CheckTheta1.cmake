# Check the theta1 written to <case>.sg for a section whose walls all run along
# y2 or y3. <case>.theta1.txt gives the expected share of elements per wall
# direction, one "<0|90> <percent>" per line (theta1 modulo 180 degrees).
set(tolerance 1)  # percent of elements

file(STRINGS "${TEST_DIR}/${CASE_NAME}.sg" counts
  REGEX "^ +[0-9]+ +[0-9]+ +[0-9]+$")
list(GET counts 1 counts)  # "nnode nelem nmaterial" follows the flag line
string(REGEX MATCHALL "[0-9]+" counts "${counts}")
list(GET counts 1 n_elem)

# "element layer_type theta1" records; the layer-type table follows them.
file(STRINGS "${TEST_DIR}/${CASE_NAME}.sg" records LIMIT_COUNT ${n_elem}
  REGEX "^ +[0-9]+ +[0-9]+ +[-0-9.]+e[-+][0-9]+$")

set(pattern_0 " (-?0\\.0+e\\+00|-?1\\.80*e\\+02)$")
set(pattern_90 " -?9\\.0+e\\+01$")

file(STRINGS "${TEST_DIR}/${CASE_NAME}.theta1.txt" expected REGEX "^[0-9]")
foreach(line IN LISTS expected)
  string(REPLACE " " ";" line "${line}")
  list(GET line 0 angle)
  list(GET line 1 percent)
  set(matched "${records}")
  list(FILTER matched INCLUDE REGEX "${pattern_${angle}}")
  list(LENGTH matched n)
  math(EXPR diff "100 * ${n} - ${percent} * ${n_elem}")
  math(EXPR limit "${tolerance} * ${n_elem}")
  if(diff GREATER limit OR diff LESS -${limit})
    message(FATAL_ERROR "${CASE_NAME}: theta1 = ${angle} on ${n} of "
      "${n_elem} elements, expected ${percent}%")
  endif()
endforeach()
