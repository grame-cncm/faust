file(GLOB tests *dsp)

foreach(test ${tests})
    string(REPLACE .dsp "" test_name ${test} )

    add_test(NAME ${test_name}
         COMMAND faust ${test})

    set_property(TEST ${test_name}
        PROPERTY WILL_FAIL TRUE)
endforeach()

# An option given without its value is refused, not read past the end of argv
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/missing-value.dsp "process = _;\n")
foreach(opt -style -fx-size -ftz -etai -fm -ns -es -ct -temp -stage -mindelay)
    add_test(NAME missing-value${opt}
         COMMAND faust ${CMAKE_CURRENT_BINARY_DIR}/missing-value.dsp ${opt})

    set_property(TEST missing-value${opt}
        PROPERTY PASS_REGULAR_EXPRESSION "unrecognized option")
endforeach()
