# SPDX-License-Identifier: GPL-3.0-or-later
# Shared by the headless build and the standalone source overlays.
include_guard()

function(write_derived path content)
    # Preserve timestamps when an overlay is unchanged; otherwise every
    # configure needlessly recompiles hundreds of dependent source files.
    file(WRITE "${path}.in" "${content}")
    configure_file("${path}.in" "${path}" COPYONLY)
endfunction()

# Use a variable name for source text throughout. A check may precede a group of
# related edits, or guard a single replacement of all occurrences.
function(eden_require variable anchor context)
    string(FIND "${${variable}}" "${anchor}" offset)
    if(offset LESS 0)
        message(FATAL_ERROR "${context}\nMissing in ${variable}: '${anchor}'")
    endif()
endfunction()

# An optional fourth argument describes what to review when the anchor disappears.
function(eden_patch variable old new)
    if(ARGC GREATER 3)
        set(reason "${ARGV3}")
    else()
        set(reason "Pinned Eden source changed")
    endif()
    eden_require(${variable} "${old}" "${reason}")
    string(REPLACE "${old}" "${new}" changed "${${variable}}")
    set(${variable} "${changed}" PARENT_SCOPE)
endfunction()

# Count literal, non-overlapping matches just as string(REPLACE) does. C++ code can
# contain semicolons and regex metacharacters, so never split it into a CMake list.
function(eden_replace_exact variable input expected old new)
    string(REPLACE "${old}" "" without "${${variable}}")
    string(LENGTH "${${variable}}" before)
    string(LENGTH "${without}" after)
    string(LENGTH "${old}" each)
    math(EXPR found "(${before} - ${after}) / ${each}")
    if(NOT found EQUAL expected)
        message(FATAL_ERROR "Pinned ${input}: expected ${expected} matches, found ${found} for '${old}'")
    endif()
    string(REPLACE "${old}" "${new}" changed "${${variable}}")
    set(${variable} "${changed}" PARENT_SCOPE)
endfunction()

# Replace [begin_anchor, end_anchor), keeping the next function or marker intact.
function(eden_replace_block variable begin_anchor end_anchor replacement)
    string(FIND "${${variable}}" "${begin_anchor}" begin)
    string(FIND "${${variable}}" "${end_anchor}" end)
    if(begin LESS 0 OR end LESS begin)
        message(FATAL_ERROR "Pinned ${variable}: expected a block from '${begin_anchor}' to '${end_anchor}'")
    endif()
    string(SUBSTRING "${${variable}}" 0 ${begin} prefix)
    string(SUBSTRING "${${variable}}" ${end} -1 suffix)
    set(${variable} "${prefix}${replacement}${suffix}" PARENT_SCOPE)
endfunction()

# A target's SOURCES can name a file relative to its own directory or by absolute
# path. Always remove exactly one input before adding the derived translation unit.
function(eden_source_override target original replacement)
    get_target_property(sources "${target}" SOURCES)
    list(LENGTH sources before)
    if(IS_ABSOLUTE "${original}")
        list(REMOVE_ITEM sources "${original}")
    else()
        get_target_property(source_dir "${target}" SOURCE_DIR)
        list(REMOVE_ITEM sources "${original}" "${source_dir}/${original}")
    endif()
    list(LENGTH sources after)
    math(EXPR found "${before} - ${after}")
    if(NOT found EQUAL 1)
        message(FATAL_ERROR
            "${target}: expected one source '${original}', found ${found}. Cannot install ${replacement}.")
    endif()
    list(APPEND sources "${replacement}")
    set_property(TARGET "${target}" PROPERTY SOURCES "${sources}")
endfunction()

# Eden's C++20 Named Modules put interface units in a CXX_MODULES file set, not in an include
# path. Replace one interface unit there by a derived copy (same base name) instead of shadowing
# a header.
function(eden_module_override target file_set pattern replacement)
    get_target_property(module_sources "${target}" "CXX_MODULE_SET_${file_set}")
    if(NOT module_sources)
        message(FATAL_ERROR
            "${target}/${file_set}: missing or empty CXX_MODULES file set. "
            "Expected 1 match for '${pattern}', found 0 (no candidates).")
    endif()

    # A renamed unit would leave two providers. An ambiguous match would silently drop one.
    set(matches "${module_sources}")
    list(FILTER matches INCLUDE REGEX "${pattern}")
    list(LENGTH matches match_count)
    if(NOT match_count EQUAL 1)
        if(match_count EQUAL 0)
            list(JOIN module_sources "\n  " candidates)
        else()
            list(JOIN matches "\n  " candidates)
        endif()
        message(FATAL_ERROR
            "${target}/${file_set}: expected 1 match for '${pattern}', found ${match_count}. "
            "Cannot install ${replacement}. Candidates:\n  ${candidates}")
    endif()

    list(REMOVE_ITEM module_sources "${matches}")
    list(APPEND module_sources "${replacement}")
    set_property(TARGET "${target}" PROPERTY "CXX_MODULE_SET_${file_set}" "${module_sources}")
    get_target_property(module_dirs "${target}" "CXX_MODULE_DIRS_${file_set}")
    if(NOT module_dirs)
        set(module_dirs "")
    endif()
    foreach(dir IN ITEMS "${PORT_BUILD_DIR}/modules" "${PORT_BUILD_DIR}/multiplayer")
        if(NOT dir IN_LIST module_dirs)
            list(APPEND module_dirs "${dir}")
        endif()
    endforeach()
    set_property(TARGET "${target}" PROPERTY "CXX_MODULE_DIRS_${file_set}" "${module_dirs}")
endfunction()
