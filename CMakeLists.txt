cmake_minimum_required(VERSION 3.14)
project(rticonnextdds_gateway_protobuf VERSION 1.0.0 LANGUAGES CXX)

option(RTIGATEWAY_ENABLE_TESTS "Build unit tests for rtiprotobuftransf" ON)
option(RTIGATEWAY_ENABLE_EXAMPLES "Install Routing Service Protobuf examples" ON)
option(RTIGATEWAY_ENABLE_DOCS "Build HTML documentation with Sphinx" OFF)

if(NOT DEFINED CONNEXTDDS_DIR)
    if(DEFINED RTI_CONNEXTDDS_DIR)
        set(CONNEXTDDS_DIR "${RTI_CONNEXTDDS_DIR}")
    elseif(DEFINED ENV{CONNEXTDDS_DIR})
        set(CONNEXTDDS_DIR "$ENV{CONNEXTDDS_DIR}")
    elseif(DEFINED ENV{NDDSHOME})
        set(CONNEXTDDS_DIR "$ENV{NDDSHOME}")
    else()
        message(FATAL_ERROR "Set CONNEXTDDS_DIR or NDDSHOME to your RTI Connext DDS installation.")
    endif()
endif()
file(TO_CMAKE_PATH "${CONNEXTDDS_DIR}" CONNEXTDDS_DIR)

if(NOT DEFINED CONNEXTDDS_ARCH AND EXISTS "${CONNEXTDDS_DIR}/lib")
    file(GLOB _connext_arch_dirs LIST_DIRECTORIES true "${CONNEXTDDS_DIR}/lib/*")
    foreach(_cand IN LISTS _connext_arch_dirs)
        if(IS_DIRECTORY "${_cand}")
            file(GLOB _ndds_libs "${_cand}/*nddscore*")
            if(_ndds_libs)
                get_filename_component(CONNEXTDDS_ARCH "${_cand}" NAME)
                break()
            endif()
        endif()
    endforeach()
endif()

list(APPEND CMAKE_MODULE_PATH "${CONNEXTDDS_DIR}/resource/cmake")
find_package(RTIConnextDDS "7.3.0" REQUIRED COMPONENTS routing_service)
find_package(Protobuf CONFIG QUIET)
if(NOT Protobuf_FOUND)
    find_package(Protobuf REQUIRED)
endif()

set(PROTOBUF_TARGET protobuf::libprotobuf)
if(NOT TARGET protobuf::libprotobuf)
    set(PROTOBUF_TARGET ${Protobuf_LIBRARIES})
endif()

add_library(rtiprotobuftransf_core STATIC
    src/ProtobufDynamicDataConverter.cpp
)
target_compile_features(rtiprotobuftransf_core PUBLIC cxx_std_17)
set_target_properties(rtiprotobuftransf_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
target_include_directories(rtiprotobuftransf_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}/include"
    ${Protobuf_INCLUDE_DIRS}
)
target_compile_definitions(rtiprotobuftransf_core PUBLIC
    NOMINMAX
    WIN32_LEAN_AND_MEAN
    ${CONNEXTDDS_COMPILE_DEFINITIONS}
)
target_link_libraries(rtiprotobuftransf_core PUBLIC
    RTIConnextDDS::routing_service_cpp2
    ${PROTOBUF_TARGET}
)

add_library(rtiprotobuftransf SHARED
    src/ProtobufTransformationPlugin.cpp
)
set_target_properties(rtiprotobuftransf PROPERTIES
    CXX_STANDARD 17
    CXX_STANDARD_REQUIRED YES
    DEBUG_POSTFIX "d"
    PREFIX "${CMAKE_SHARED_LIBRARY_PREFIX}"
)
if(WIN32)
    set_target_properties(rtiprotobuftransf PROPERTIES PREFIX "")
endif()
target_link_libraries(rtiprotobuftransf PRIVATE rtiprotobuftransf_core)

if(WIN32 AND TARGET protobuf::libprotobuf)
    add_custom_command(TARGET rtiprotobuftransf POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE:protobuf::libprotobuf>"
            "$<TARGET_FILE_DIR:rtiprotobuftransf>"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "$<TARGET_FILE_DIR:protobuf::libprotobuf>/abseil_dll.dll"
            "$<TARGET_FILE_DIR:rtiprotobuftransf>"
    )
endif()

include(GNUInstallDirs)
install(TARGETS rtiprotobuftransf
    RUNTIME DESTINATION "${CMAKE_INSTALL_BINDIR}"
    LIBRARY DESTINATION "${CMAKE_INSTALL_LIBDIR}"
    ARCHIVE DESTINATION "${CMAKE_INSTALL_LIBDIR}"
)
install(DIRECTORY include/ DESTINATION "${CMAKE_INSTALL_INCLUDEDIR}")
install(DIRECTORY idl/ DESTINATION "${CMAKE_INSTALL_DATADIR}/rti_gateway_protobuf/idl")

if(RTIGATEWAY_ENABLE_EXAMPLES)
    install(DIRECTORY examples/ DESTINATION "${CMAKE_INSTALL_DATADIR}/rti_gateway_protobuf/examples")
endif()

if(RTIGATEWAY_ENABLE_DOCS)
    find_program(SPHINX_EXECUTABLE NAMES sphinx-build REQUIRED)
    add_custom_target(rtiprotobuftransf_docs ALL
        COMMAND "${SPHINX_EXECUTABLE}" -b html
            "${CMAKE_CURRENT_SOURCE_DIR}/doc"
            "${CMAKE_CURRENT_BINARY_DIR}/doc/html"
        COMMENT "Building RTI Routing Service Protobuf Transformation HTML documentation"
    )
    install(DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/doc/html/"
        DESTINATION "${CMAKE_INSTALL_DOCDIR}"
    )
endif()

if(RTIGATEWAY_ENABLE_TESTS)
    enable_testing()
    add_executable(test_protobuf_converter test/test_converter.cpp)
    target_link_libraries(test_protobuf_converter PRIVATE rtiprotobuftransf_core)
    if(WIN32 AND TARGET protobuf::libprotobuf)
        add_custom_command(TARGET test_protobuf_converter POST_BUILD
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE:protobuf::libprotobuf>"
                "$<TARGET_FILE_DIR:test_protobuf_converter>"
            COMMAND ${CMAKE_COMMAND} -E copy_if_different
                "$<TARGET_FILE_DIR:protobuf::libprotobuf>/abseil_dll.dll"
                "$<TARGET_FILE_DIR:test_protobuf_converter>"
        )
    endif()
    add_test(NAME ProtobufConverterRoundTrip COMMAND test_protobuf_converter)
endif()
