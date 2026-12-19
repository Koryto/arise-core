# Generic module discovery and migration registration for Project Arise.
#
# The public core (arise-core) builds standalone with -DAOC_ENABLE_PRIVATE_MODULES=OFF:
# every module slot falls back to its core no-op implementation and zero private module
# migrations are linked.
#
# In the private super-repo (or monorepo), AOC_ENABLE_PRIVATE_MODULES defaults to ON and
# modules are discovered either from AOC_MODULE_DIRS (semicolon-separated directories, each
# either a module directory matching <name> or a parent directory containing <name>/) or
# from the default in-tree ${CMAKE_CURRENT_SOURCE_DIR}/modules/<name>.

option(AOC_ENABLE_PRIVATE_MODULES
    "Discover and link private modules under AOC_MODULE_DIRS or modules/ (OFF = pure public core build)"
    ON)

set(AOC_MODULE_DIRS "" CACHE STRING
    "Semicolon-separated list of private module directories or module parent directories")

set_property(GLOBAL PROPERTY AOC_MODULE_MIGRATION_TARGETS "")
set_property(GLOBAL PROPERTY AOC_MODULE_MIGRATION_SYMBOLS "")
set_property(GLOBAL PROPERTY AOC_MODULE_MIGRATIONS_FINALIZED FALSE)

# Resolve the directory of a named module slot into OUT_VAR (or empty string if disabled / absent).
#
#   aoc_discover_module_dir(NAME <name> OUT_VAR <var> [LEGACY_CACHE_VAR <cache_var>])
function(aoc_discover_module_dir)
    cmake_parse_arguments(ARG "" "NAME;OUT_VAR;LEGACY_CACHE_VAR" "" ${ARGN})
    if(NOT ARG_NAME OR NOT ARG_OUT_VAR)
        message(FATAL_ERROR "aoc_discover_module_dir requires NAME and OUT_VAR")
    endif()

    set(_resolved "")
    if(NOT AOC_ENABLE_PRIVATE_MODULES)
        message(STATUS "AOC module '${ARG_NAME}': disabled (AOC_ENABLE_PRIVATE_MODULES=OFF)")
        set(${ARG_OUT_VAR} "" PARENT_SCOPE)
        return()
    endif()

    # Respect an existing per-module legacy cache variable (e.g. AOC_ANTICHEAT_MODULE_DIR)
    # including an explicit empty override (-DAOC_ANTICHEAT_MODULE_DIR=).
    if(ARG_LEGACY_CACHE_VAR AND DEFINED CACHE{${ARG_LEGACY_CACHE_VAR}})
        set(_legacy "${${ARG_LEGACY_CACHE_VAR}}")
        if("${_legacy}" STREQUAL "")
            message(STATUS "AOC module '${ARG_NAME}': disabled (${ARG_LEGACY_CACHE_VAR} is empty)")
            set(${ARG_OUT_VAR} "" PARENT_SCOPE)
            return()
        elseif(EXISTS "${_legacy}/CMakeLists.txt")
            set(_resolved "${_legacy}")
        else()
            message(FATAL_ERROR
                "AOC module '${ARG_NAME}': ${ARG_LEGACY_CACHE_VAR}='${_legacy}' has no CMakeLists.txt")
        endif()
    endif()

    # Search AOC_MODULE_DIRS if not resolved yet.
    if(NOT _resolved AND AOC_MODULE_DIRS)
        foreach(_entry IN LISTS AOC_MODULE_DIRS)
            if(NOT _entry)
                continue()
            endif()
            get_filename_component(_base "${_entry}" NAME)
            if("${_base}" STREQUAL "${ARG_NAME}" AND EXISTS "${_entry}/CMakeLists.txt")
                set(_resolved "${_entry}")
                break()
            elseif(EXISTS "${_entry}/${ARG_NAME}/CMakeLists.txt")
                set(_resolved "${_entry}/${ARG_NAME}")
                break()
            endif()
        endforeach()
    endif()

    # Fall back to the default in-tree modules/<name> directory when present.
    if(NOT _resolved)
        set(_default_dir "${CMAKE_CURRENT_SOURCE_DIR}/modules/${ARG_NAME}")
        if(EXISTS "${_default_dir}/CMakeLists.txt")
            set(_resolved "${_default_dir}")
        endif()
    endif()

    if(_resolved)
        message(STATUS "AOC module '${ARG_NAME}': ${_resolved}")
    else()
        message(STATUS "AOC module '${ARG_NAME}': not present (public core default)")
    endif()
    set(${ARG_OUT_VAR} "${_resolved}" PARENT_SCOPE)
endfunction()

# Register a module's migration provider with the core schema runner.
#
#   aoc_register_module_migrations(TARGET <cmake_target> SYMBOL <qualified_cpp_fn>)
#
# The symbol must have signature:
#   const std::vector<aoc::storage::pg::Migration>& <qualified_cpp_fn>();
#
# TARGET must NOT depend on aoc_postgres_connection (it needs only headers), because
# aoc_postgres_connection links aoc_module_migrations.
function(aoc_register_module_migrations)
    cmake_parse_arguments(ARG "" "TARGET;SYMBOL" "" ${ARGN})
    if(NOT ARG_TARGET OR NOT ARG_SYMBOL)
        message(FATAL_ERROR "aoc_register_module_migrations requires TARGET and SYMBOL")
    endif()
    get_property(_finalized GLOBAL PROPERTY AOC_MODULE_MIGRATIONS_FINALIZED)
    if(_finalized)
        message(FATAL_ERROR
            "aoc_register_module_migrations(${ARG_TARGET} / ${ARG_SYMBOL}) called AFTER aoc_finalize_module_migrations(). "
            "Move aoc_finalize_module_migrations() after all module add_subdirectory() calls.")
    endif()
    set_property(GLOBAL APPEND PROPERTY AOC_MODULE_MIGRATION_TARGETS "${ARG_TARGET}")
    set_property(GLOBAL APPEND PROPERTY AOC_MODULE_MIGRATION_SYMBOLS "${ARG_SYMBOL}")
endfunction()

# Declare the aoc_module_migrations target early so aoc_postgres_connection can link it
# while later modules (e.g. modules/shop) can still call aoc_register_module_migrations()
# before aoc_finalize_module_migrations() runs at the end of module discovery.
function(aoc_init_module_migrations)
    if(TARGET aoc_module_migrations)
        return()
    endif()
    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${_gen_dir}")
    set(_gen_cpp "${_gen_dir}/module_migrations_registry.cpp")
    if(NOT EXISTS "${_gen_cpp}")
        file(WRITE "${_gen_cpp}" "// Pending aoc_finalize_module_migrations()\n")
    endif()
    add_library(aoc_module_migrations STATIC "${_gen_cpp}")
    target_include_directories(aoc_module_migrations PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}/src")
    target_compile_features(aoc_module_migrations PUBLIC cxx_std_20)
endfunction()

# Generate module_migrations_registry.cpp and link all registered module migration targets
# into aoc_module_migrations. Must be called once AFTER every module add_subdirectory().
function(aoc_finalize_module_migrations)
    aoc_init_module_migrations()
    get_property(_targets GLOBAL PROPERTY AOC_MODULE_MIGRATION_TARGETS)
    get_property(_symbols GLOBAL PROPERTY AOC_MODULE_MIGRATION_SYMBOLS)

    set(_decls "")
    set(_calls "")
    foreach(_sym IN LISTS _symbols)
        if(_sym MATCHES "^(.+)::([^:]+)$")
            set(_ns "${CMAKE_MATCH_1}")
            set(_fn "${CMAKE_MATCH_2}")
            string(APPEND _decls "namespace ${_ns} {\nconst std::vector<aoc::storage::pg::Migration>& ${_fn}();\n}\n")
        else()
            string(APPEND _decls "const std::vector<aoc::storage::pg::Migration>& ${_sym}();\n")
        endif()
        string(APPEND _calls "        {\n            const auto& part = ${_sym}();\n            out.insert(out.end(), part.begin(), part.end());\n        }\n")
    endforeach()

    string(CONCAT _content
"// Generated by cmake/AocModules.cmake — do not edit.\n"
"#include \"storage/postgres/module_migrations.h\"\n"
"\n"
"${_decls}\n"
"namespace aoc::storage::pg {\n"
"\n"
"const std::vector<Migration>& registered_module_migrations() {\n"
"    static const std::vector<Migration> all = [] {\n"
"        std::vector<Migration> out;\n"
"${_calls}"
"        return out;\n"
"    }();\n"
"    return all;\n"
"}\n"
"\n"
"}  // namespace aoc::storage::pg\n")

    set(_gen_dir "${CMAKE_CURRENT_BINARY_DIR}/generated")
    file(MAKE_DIRECTORY "${_gen_dir}")
    set(_gen_cpp "${_gen_dir}/module_migrations_registry.cpp")

    set(_write_file TRUE)
    if(EXISTS "${_gen_cpp}")
        file(READ "${_gen_cpp}" _existing)
        if("${_existing}" STREQUAL "${_content}")
            set(_write_file FALSE)
        endif()
    endif()
    if(_write_file)
        file(WRITE "${_gen_cpp}" "${_content}")
    endif()

    if(_targets)
        target_link_libraries(aoc_module_migrations PUBLIC ${_targets})
    endif()
    set_property(GLOBAL PROPERTY AOC_MODULE_MIGRATIONS_FINALIZED TRUE)
endfunction()
