cmake_minimum_required(VERSION 3.25)

if(NOT TARGET msime_i18n)
    find_package(Python3 REQUIRED COMPONENTS Interpreter)

    set(MSIME_I18N_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}")
    set(MSIME_I18N_LOCALES_DIR "${MSIME_I18N_SOURCE_DIR}/locales")
    set(MSIME_I18N_GENERATED_DIR "${CMAKE_CURRENT_BINARY_DIR}/generated")
    set(MSIME_I18N_GENERATED_HEADER "${MSIME_I18N_GENERATED_DIR}/msime_i18n/strings.h")
    set(MSIME_I18N_GENERATED_TABLE "${MSIME_I18N_GENERATED_DIR}/strings_table.cpp")

    set(MSIME_I18N_LOCALE_FILES
        "${MSIME_I18N_LOCALES_DIR}/zh-CN.json"
        "${MSIME_I18N_LOCALES_DIR}/zh-TW.json"
        "${MSIME_I18N_LOCALES_DIR}/en-US.json"
    )

    # Reconfigure automatically when locale JSON files or the generator change so
    # generated headers exist immediately at configure time for IDEs and Ninja/MSBuild.
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${MSIME_I18N_SOURCE_DIR}/generate.py"
        ${MSIME_I18N_LOCALE_FILES}
    )

    execute_process(
        COMMAND "${Python3_EXECUTABLE}"
            "${MSIME_I18N_SOURCE_DIR}/generate.py"
            --locales-dir "${MSIME_I18N_LOCALES_DIR}"
            --out-dir "${MSIME_I18N_GENERATED_DIR}"
        RESULT_VARIABLE _msime_i18n_gen_result
    )
    if(NOT _msime_i18n_gen_result EQUAL 0)
        message(FATAL_ERROR "i18n/generate.py failed with exit code ${_msime_i18n_gen_result}")
    endif()

    add_custom_command(
        OUTPUT "${MSIME_I18N_GENERATED_HEADER}" "${MSIME_I18N_GENERATED_TABLE}"
        COMMAND "${Python3_EXECUTABLE}"
            "${MSIME_I18N_SOURCE_DIR}/generate.py"
            --locales-dir "${MSIME_I18N_LOCALES_DIR}"
            --out-dir "${MSIME_I18N_GENERATED_DIR}"
        DEPENDS
            "${MSIME_I18N_SOURCE_DIR}/generate.py"
            ${MSIME_I18N_LOCALE_FILES}
        COMMENT "Generating msime_i18n string tables"
        VERBATIM
    )

    add_library(msime_i18n STATIC
        "${MSIME_I18N_SOURCE_DIR}/src/i18n.cpp"
        "${MSIME_I18N_GENERATED_TABLE}"
        "${MSIME_I18N_GENERATED_HEADER}"
        "${MSIME_I18N_SOURCE_DIR}/include/msime_i18n/i18n.h"
    )
    add_library(MetasequoiaIme::I18n ALIAS msime_i18n)

    target_compile_features(msime_i18n PUBLIC cxx_std_17)
    target_include_directories(msime_i18n
        PUBLIC
            "${MSIME_I18N_SOURCE_DIR}/include"
            "${MSIME_I18N_GENERATED_DIR}"
    )

    if(MSVC)
        target_compile_options(msime_i18n PRIVATE /W4 /permissive- /utf-8)
    endif()
endif()
