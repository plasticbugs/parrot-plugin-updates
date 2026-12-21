# test/host/plugin.cmake -- what a plugin's CMakeLists.txt says, for the
# builds that run it on this computer: test/host/build.sh and the simulator
# (sim/CMakeLists.txt). One reader, so the two always agree.
#
# The CMakeLists.txt is the plugin folder's own, if it calls cvcart_plugin()
# or cvcart_features(), else the one above it (a plugin's src/).
#
#   include(test/host/plugin.cmake)
#   plugin_read(DIR FEATURES_VAR ID_VAR NAME_VAR)
#       FEATURES_VAR  the USB features cvcart_features() turns on, as a list
#                     of CVUSB_<FEATURE>=1 (PADS KEYBOARD MOUSE MIDI_IN
#                     MIDI_OUT MIDI_TIMED NET PICO_UF2; PSRAM and CARD need no switch,
#                     but NET with CARD is CVNET_CARD=1 too), and
#                     CVF_CTRL2=1 if parrotcart_frames() has CONTROLLER2
#                     (or there's a cvframes_controller2()), and
#                     CVF_BACK_TO_BACK=1 if it has BACK_TO_BACK, and
#                     CVPLUGIN_NEED0="/PATH" ... for cvcart_plugin()'s NEEDS,
#                     as cvplugin.cmake defines them, and the defines of
#                     PLUGIN_SHARED_DEFINES the file gives (DIPS_NO_CREATE),
#                     and CVLUA_HOME="/PATH" for parrotcart_lua()'s HOME, as
#                     cmake/parrotcart.cmake defines it
#       ID_VAR        cvcart_plugin()'s ID, or ""
#       NAME_VAR      its NAME, or "" (a ${VAR}: the file's last set(VAR ...))
#
#   plugin_parts(DIR KIT SOURCES_VAR INCLUDES_VAR)
#       what the device build takes from outside DIR, so the builds here
#       take it too: SOURCES_VAR the kit's lib/ files that add_executable()
#       and target_sources() give the plugin's target (${PARROTCART_DIR}/lib/...),
#       INCLUDES_VAR the folders its target_include_directories() names.
#       Read only from a CMakeLists.txt with one cvcart_plugin(), and only
#       paths written out (relative, or from ${PARROTCART_DIR},
#       ${PARROTCART_SDK}, ${CMAKE_CURRENT_LIST_DIR} or
#       ${CMAKE_CURRENT_SOURCE_DIR}); defines stay the tests' --define, since
#       many are for the chip alone (but those of PLUGIN_SHARED_DEFINES, which
#       plugin_read() gives)
#
#   cmake -DPLUGIN_DIR=DIR -P test/host/plugin.cmake
#       prints the switches as compiler flags: -DCVUSB_PADS=1 ...
#   cmake -DPLUGIN_DIR=DIR -DPLUGIN_PARTS=1 -P test/host/plugin.cmake
#       prints plugin_parts(), a line each: "src FILE" and "inc FOLDER"
#   cmake -DPLUGIN_DIR=DIR -DPLUGIN_LUA=1 -P test/host/plugin.cmake
#       prints plugin_lua(), a line each: "main FILE" and "file FILE" (a
#       Lua app's scripts, for test/lua-app.sh)
#
#   plugin_lua(DIR KIT MAIN_VAR FILES_VAR)
#       parrotcart_lua()'s MAIN and FILES, as full paths ("" without a MAIN,
#       and a path holding a variable this can't know is left out)
#
# Comments are left out. The last cvcart_features() in the file counts,
# and only the words written in it: a feature in a ${VARIABLE} isn't seen.

set(PLUGIN_USB_FEATURES PADS KEYBOARD MOUSE MIDI_IN MIDI_OUT MIDI_TIMED NET PICO_UF2)
# defines that change what a plugin does, not only how the chip builds it:
# wherever the CMakeLists.txt gives one (target_compile_definitions(), a
# source's COMPILE_DEFINITIONS), the builds here define it for every file
# (lib/dips's DIPS_NO_CREATE: the page's "not saved" path, as on the cart)
set(PLUGIN_SHARED_DEFINES DIPS_NO_CREATE)

function(plugin_read dir features_var id_var name_var)
  set(text "")
  foreach(cm "${dir}/CMakeLists.txt" "${dir}/../CMakeLists.txt")
    if(EXISTS "${cm}")
      file(READ "${cm}" text)
      # its comments out, one at a time: a # that isn't in a "string"
      while(text MATCHES "^[^\"#]*(\"[^\"]*\"[^\"#]*)*#")
        string(REGEX REPLACE "^([^\"#]*(\"[^\"]*\"[^\"#]*)*)#[^\n]*" "\\1" text "${text}")
      endwhile()
      if(text MATCHES "cvcart_(plugin|features)[ \t]*\\(")
        break()
      endif()
      set(text "")
    endif()
  endforeach()

  # cvcart_features(TARGET WORD ...): the words, the target left out
  set(features "")
  string(REGEX MATCHALL "cvcart_features[ \t]*\\([^)]*\\)" calls "${text}")
  if(calls)
    list(GET calls -1 call)
    string(REGEX REPLACE "^cvcart_features[ \t]*\\(([^)]*)\\)$" "\\1" words "${call}")
    string(STRIP "${words}" words)
    string(REGEX REPLACE "[ \t\r\n]+" ";" words "${words}")
    if(words)
      list(REMOVE_AT words 0)
    endif()
    foreach(w IN LISTS words)
      list(FIND PLUGIN_USB_FEATURES "${w}" at)       # (not IN_LIST: CMake 3 in script mode lacks it)
      if(NOT at EQUAL -1)
        list(APPEND features "CVUSB_${w}=1")
      endif()
    endforeach()
    # NET with CARD: cvnet_get_file() (cvnet.h), as cvplugin.cmake sets it
    list(FIND words NET at_net)
    list(FIND words CARD at_card)
    if(NOT at_net EQUAL -1 AND NOT at_card EQUAL -1)
      list(APPEND features "CVNET_CARD=1")
    endif()
    list(REMOVE_DUPLICATES features)
  endif()

  # parrotcart_frames(TARGET CONTROLLER2): controller 2, for the frame kernel's model
  if(text MATCHES "parrotcart_frames[ \t]*\\([^)]*CONTROLLER2" OR text MATCHES "cvframes_controller2[ \t]*\\(")
    list(APPEND features "CVF_CTRL2=1")
  endif()
  # parrotcart_frames(TARGET BACK_TO_BACK): lists that run back to back, for the model's checks
  if(text MATCHES "parrotcart_frames[ \t]*\\([^)]*BACK_TO_BACK")
    list(APPEND features "CVF_BACK_TO_BACK=1")
  endif()

  # cvcart_plugin(TARGET ID id NAME "name" ...)
  set(id "")
  set(name "")
  if(text MATCHES "cvcart_plugin[ \t]*\\(([^)]*)\\)")
    set(args "${CMAKE_MATCH_1}")
    if(args MATCHES "ID[ \t\r\n]+([^ \t\r\n)]+)")
      set(id "${CMAKE_MATCH_1}")
    endif()
    if(args MATCHES "NAME[ \t\r\n]+\"([^\"]*)\"")
      set(name "${CMAKE_MATCH_1}")
    elseif(args MATCHES "NAME[ \t\r\n]+(\\$\\{[A-Za-z0-9_]+\\})")
      set(name "${CMAKE_MATCH_1}")
    endif()
    # NEEDS /PATH ...: CVPLUGIN_NEED0 ..., as cvplugin.cmake has them
    if(args MATCHES "NEEDS(([ \t\r\n]+/[^ \t\r\n)]*)+)")
      string(REGEX MATCHALL "/[^ \t\r\n)]*" needs "${CMAKE_MATCH_1}")
      set(k 0)
      foreach(n IN LISTS needs)
        list(APPEND features "CVPLUGIN_NEED${k}=\"${n}\"")
        math(EXPR k "${k} + 1")
      endforeach()
    endif()
    # given as ${VAR}: the last set(VAR value) in the file
    foreach(v id name)
      if(${v} MATCHES "^\\$\\{([A-Za-z0-9_]+)\\}$")
        set(var "${CMAKE_MATCH_1}")
        string(REGEX MATCHALL "set\\(${var}[ \t]+(\"[^\"]*\"|[^ \t)]+)" sets "${text}")
        set(${v} "")
        foreach(one IN LISTS sets)
          string(REGEX REPLACE "^set\\(${var}[ \t]+\"?([^\"]*)\"?$" "\\1" ${v} "${one}")
        endforeach()
      endif()
    endforeach()
  endif()

  # parrotcart_lua(TARGET ... HOME /PATH): the Lua app's home (lua/main.c's
  # CVLUA_HOME), "/Game Boy" in quotes or /Lua without
  if(text MATCHES "parrotcart_lua[ \t]*\\(([^)]*)\\)")
    set(args "${CMAKE_MATCH_1}")
    if(args MATCHES "HOME[ \t\r\n]+\"(/[^\"]*)\"")      # (each MATCHES alone: if() tries both sides of an OR)
      list(APPEND features "CVLUA_HOME=\"${CMAKE_MATCH_1}\"")
    elseif(args MATCHES "HOME[ \t\r\n]+(/[^ \t\r\n)]*)")
      list(APPEND features "CVLUA_HOME=\"${CMAKE_MATCH_1}\"")
    endif()
  endif()

  # PLUGIN_SHARED_DEFINES given anywhere in it (comments are out already)
  foreach(d IN LISTS PLUGIN_SHARED_DEFINES)
    if(text MATCHES "(^|[^A-Za-z0-9_])(-D)?${d}(=[^ \t\r\n)\"]*)?([^A-Za-z0-9_=]|$)")
      list(APPEND features "${d}${CMAKE_MATCH_3}")
    endif()
  endforeach()

  set(${features_var} "${features}" PARENT_SCOPE)
  set(${id_var} "${id}" PARENT_SCOPE)
  set(${name_var} "${name}" PARENT_SCOPE)
endfunction()

# the CMakeLists.txt plugin_read() reads, without its comments, and its folder
function(plugin_text dir text_var cmdir_var)
  set(text "")
  set(cmdir "")
  foreach(cm "${dir}/CMakeLists.txt" "${dir}/../CMakeLists.txt")
    if(EXISTS "${cm}")
      file(READ "${cm}" text)
      while(text MATCHES "^[^\"#]*(\"[^\"]*\"[^\"#]*)*#")
        string(REGEX REPLACE "^([^\"#]*(\"[^\"]*\"[^\"#]*)*)#[^\n]*" "\\1" text "${text}")
      endwhile()
      if(text MATCHES "cvcart_(plugin|features)[ \t]*\\(")
        get_filename_component(cmdir "${cm}" DIRECTORY)
        get_filename_component(cmdir "${cmdir}" ABSOLUTE)
        break()
      endif()
      set(text "")
    endif()
  endforeach()
  set(${text_var} "${text}" PARENT_SCOPE)
  set(${cmdir_var} "${cmdir}" PARENT_SCOPE)
endfunction()

# a path as the CMakeLists.txt in folder cmdir writes it, made whole, or ""
# when it holds a variable this can't know
function(plugin_path word cmdir kit out_var)
  set(w "${word}")
  string(REGEX REPLACE "^\"(.*)\"$" "\\1" w "${w}")
  string(REPLACE "\${PARROTCART_SDK}" "${kit}/sdk/firmware/revc" w "${w}")
  string(REPLACE "\${PARROTCART_DIR}" "${kit}" w "${w}")
  foreach(v CMAKE_CURRENT_LIST_DIR CMAKE_CURRENT_SOURCE_DIR CMAKE_SOURCE_DIR PROJECT_SOURCE_DIR)
    string(REPLACE "\${${v}}" "${cmdir}" w "${w}")
  endforeach()
  if(w MATCHES "\\$[{<]" OR w STREQUAL "")
    set(w "")
  else()
    get_filename_component(w "${w}" ABSOLUTE BASE_DIR "${cmdir}")
  endif()
  set(${out_var} "${w}" PARENT_SCOPE)
endfunction()

function(plugin_parts dir kit sources_var includes_var)
  get_filename_component(kit "${kit}" ABSOLUTE)
  plugin_text("${dir}" text cmdir)
  set(sources "")
  set(includes "")
  string(REGEX MATCHALL "cvcart_plugin[ \t]*\\([ \t\r\n]*[A-Za-z0-9_.+-]+" plugins "${text}")
  list(LENGTH plugins nplugins)
  if(nplugins EQUAL 1)
    string(REGEX REPLACE "^cvcart_plugin[ \t]*\\([ \t\r\n]*" "" target "${plugins}")
    foreach(cmd add_executable target_sources target_include_directories)
      string(REGEX MATCHALL "${cmd}[ \t]*\\([^)]*\\)" calls "${text}")
      foreach(call IN LISTS calls)
        string(REGEX REPLACE "^${cmd}[ \t]*\\(([^)]*)\\)$" "\\1" words "${call}")
        string(STRIP "${words}" words)
        string(REGEX REPLACE "[ \t\r\n]+" ";" words "${words}")
        if(NOT words)
          continue()
        endif()
        list(GET words 0 first)
        if(NOT first STREQUAL target)
          continue()
        endif()
        list(REMOVE_AT words 0)
        foreach(w IN LISTS words)
          if(w MATCHES "^(PRIVATE|PUBLIC|INTERFACE|SYSTEM|BEFORE|AFTER)$")
            continue()
          endif()
          plugin_path("${w}" "${cmdir}" "${kit}" p)
          if(p STREQUAL "")
            continue()
          endif()
          if(cmd STREQUAL target_include_directories)
            if(IS_DIRECTORY "${p}")
              list(APPEND includes "${p}")
            endif()
          elseif(p MATCHES "\\.(c|cc|cpp)$" AND EXISTS "${p}")
            string(FIND "${p}" "${kit}/lib/" at)
            if(at EQUAL 0)
              list(APPEND sources "${p}")
            endif()
          endif()
        endforeach()
      endforeach()
    endforeach()
  endif()
  list(REMOVE_DUPLICATES sources)
  list(REMOVE_DUPLICATES includes)
  set(${sources_var} "${sources}" PARENT_SCOPE)
  set(${includes_var} "${includes}" PARENT_SCOPE)
endfunction()

function(plugin_lua dir kit main_var files_var)
  get_filename_component(kit "${kit}" ABSOLUTE)
  plugin_text("${dir}" text cmdir)
  set(main "")
  set(files "")
  if(text MATCHES "parrotcart_lua[ \t]*\\(([^)]*)\\)")
    string(REGEX MATCHALL "\"[^\"]*\"|[^ \t\r\n\"]+" words "${CMAKE_MATCH_1}")    # ("a path" with spaces is a word)
    set(in "")
    foreach(w IN LISTS words)
      if(w MATCHES "^(MAIN|FILES|HOME)$")
        set(in "${w}")
        continue()
      endif()
      if(in STREQUAL "MAIN" OR in STREQUAL "FILES")
        plugin_path("${w}" "${cmdir}" "${kit}" p)
        if(p STREQUAL "")
          continue()
        endif()
        if(in STREQUAL "MAIN")
          set(main "${p}")
        else()
          list(APPEND files "${p}")
        endif()
      endif()
    endforeach()
  endif()
  set(${main_var} "${main}" PARENT_SCOPE)
  set(${files_var} "${files}" PARENT_SCOPE)
endfunction()

# cmake -P: the switches, as flags for the compiler
if(CMAKE_SCRIPT_MODE_FILE STREQUAL CMAKE_CURRENT_LIST_FILE)
  if(NOT PLUGIN_DIR)
    message(FATAL_ERROR "usage: cmake -DPLUGIN_DIR=DIR -P plugin.cmake")
  endif()
  if(PLUGIN_PARTS)
    get_filename_component(kit "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    plugin_parts("${PLUGIN_DIR}" "${kit}" sources includes)
    set(lines "")
    foreach(s IN LISTS sources)
      string(APPEND lines "src ${s}\n")
    endforeach()
    foreach(i IN LISTS includes)
      string(APPEND lines "inc ${i}\n")
    endforeach()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo_append "${lines}")
    return()
  endif()
  if(PLUGIN_LUA)
    get_filename_component(kit "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
    plugin_lua("${PLUGIN_DIR}" "${kit}" main files)
    set(lines "")
    if(main)
      string(APPEND lines "main ${main}\n")
    endif()
    foreach(f IN LISTS files)
      string(APPEND lines "file ${f}\n")
    endforeach()
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo_append "${lines}")
    return()
  endif()
  plugin_read("${PLUGIN_DIR}" features id name)
  set(flags "")
  foreach(f IN LISTS features)
    string(REPLACE " " "\\040" f "${f}")     # (a space in a "string": the shell splits the flags at spaces)
    string(APPEND flags " -D${f}")
  endforeach()
  string(STRIP "${flags}" flags)
  execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${flags}")
endif()
