add_library(silicon_worksheet STATIC
        src/Worksheet.cpp
        src/SExpression.cpp
        src/Unrecognized.cpp
        src/Detail/Reader.cpp)
set_target_properties(silicon_worksheet PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
target_include_directories(silicon_worksheet
        PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/include"
        PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/src")
target_compile_features(silicon_worksheet PUBLIC cxx_std_23)
