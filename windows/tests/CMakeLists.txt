cmake_minimum_required(VERSION 3.25)

# Also usable without the TSF DLL, the Windows SDK or the engine.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(MsimeTsfLocalPolicyTests LANGUAGES CXX)
    enable_testing()
    # windows/CMakeLists.txt sets this for the in-tree build; the sources and headers are UTF-8.
    if(MSVC)
        add_compile_options(/utf-8)
    endif()
endif()

add_executable(test_vim_mode vim_mode.cpp ../src/Key/VimMode.cpp)
target_include_directories(test_vim_mode PRIVATE ../src)
target_compile_features(test_vim_mode PRIVATE cxx_std_17)
add_test(NAME vim_mode COMMAND test_vim_mode)

# The real config reader, so the unreadable-file cases are the ones a host process meets.
find_package(fmt CONFIG QUIET)
if(WIN32 AND fmt_FOUND)
    add_executable(test_punctuation_lock punctuation_lock.cpp ../src/Utils/FanyUtils.cpp ../src/Key/VimMode.cpp)
    target_include_directories(test_punctuation_lock PRIVATE
        ../src ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_punctuation_lock PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_punctuation_lock PRIVATE UNICODE _UNICODE)
    target_compile_features(test_punctuation_lock PRIVATE cxx_std_17)
    target_link_libraries(test_punctuation_lock PRIVATE fmt::fmt-header-only advapi32 user32)
    add_test(NAME punctuation_lock COMMAND test_punctuation_lock)
endif()

add_executable(test_client_fallback client_fallback.cpp)
target_include_directories(test_client_fallback PRIVATE ../src)
target_compile_features(test_client_fallback PRIVATE cxx_std_17)
add_test(NAME client_fallback COMMAND test_client_fallback)

add_executable(test_key_repeat_guard key_repeat_guard.cpp)
target_include_directories(test_key_repeat_guard PRIVATE ../src)
target_compile_features(test_key_repeat_guard PRIVATE cxx_std_17)
add_test(NAME key_repeat_guard COMMAND test_key_repeat_guard)

add_executable(test_modifier_click_watch modifier_click_watch.cpp)
target_include_directories(test_modifier_click_watch PRIVATE ../src)
target_compile_features(test_modifier_click_watch PRIVATE cxx_std_17)
add_test(NAME modifier_click_watch COMMAND test_modifier_click_watch)

add_executable(test_caps_lock_punctuation_policy caps_lock_punctuation_policy.cpp)
target_include_directories(test_caps_lock_punctuation_policy PRIVATE ../src)
target_compile_features(test_caps_lock_punctuation_policy PRIVATE cxx_std_17)
add_test(NAME caps_lock_punctuation_policy COMMAND test_caps_lock_punctuation_policy)

add_executable(test_caps_lock_input_policy caps_lock_input_policy.cpp)
target_include_directories(test_caps_lock_input_policy PRIVATE ../src)
target_compile_features(test_caps_lock_input_policy PRIVATE cxx_std_17)
add_test(NAME caps_lock_input_policy COMMAND test_caps_lock_input_policy)

add_executable(test_candidate_digit_policy candidate_digit_policy.cpp)
target_include_directories(test_candidate_digit_policy PRIVATE ../src)
target_compile_features(test_candidate_digit_policy PRIVATE cxx_std_17)
add_test(NAME candidate_digit_policy COMMAND test_candidate_digit_policy)

add_executable(test_zhuyin_key_policy zhuyin_key_policy.cpp)
target_include_directories(test_zhuyin_key_policy PRIVATE ../src)
target_compile_features(test_zhuyin_key_policy PRIVATE cxx_std_17)
add_test(NAME zhuyin_key_policy COMMAND test_zhuyin_key_policy)

add_executable(test_pinyin_commit_shortcut_policy pinyin_commit_shortcut_policy.cpp)
target_include_directories(test_pinyin_commit_shortcut_policy PRIVATE ../src)
target_compile_features(test_pinyin_commit_shortcut_policy PRIVATE cxx_std_17)
add_test(NAME pinyin_commit_shortcut_policy COMMAND test_pinyin_commit_shortcut_policy)

add_executable(test_commit_candidate_and_continue_payload commit_candidate_and_continue_payload.cpp)
target_include_directories(test_commit_candidate_and_continue_payload PRIVATE ../src)
target_compile_features(test_commit_candidate_and_continue_payload PRIVATE cxx_std_17)
add_test(NAME commit_candidate_and_continue_payload COMMAND test_commit_candidate_and_continue_payload)

add_executable(test_punctuation_commit_text punctuation_commit_text.cpp)
target_include_directories(test_punctuation_commit_text PRIVATE ../src)
target_compile_features(test_punctuation_commit_text PRIVATE cxx_std_17)
add_test(NAME punctuation_commit_text COMMAND test_punctuation_commit_text)

add_executable(test_character_width_follows_language character_width_follows_language.cpp)
target_include_directories(test_character_width_follows_language PRIVATE ../src)
target_compile_features(test_character_width_follows_language PRIVATE cxx_std_17)
add_test(NAME character_width_follows_language COMMAND test_character_width_follows_language)

add_executable(test_japanese_pair_punctuation japanese_pair_punctuation.cpp)
target_include_directories(test_japanese_pair_punctuation PRIVATE ../src)
target_compile_features(test_japanese_pair_punctuation PRIVATE cxx_std_17)
add_test(NAME japanese_pair_punctuation COMMAND test_japanese_pair_punctuation)

add_executable(test_candidate_ui_less_policy candidate_ui_less_policy.cpp)
target_include_directories(test_candidate_ui_less_policy PRIVATE ../src)
target_compile_features(test_candidate_ui_less_policy PRIVATE cxx_std_17)
add_test(NAME candidate_ui_less_policy COMMAND test_candidate_ui_less_policy)

add_executable(test_multiline_commit multiline_commit.cpp)
target_include_directories(test_multiline_commit PRIVATE ../src)
target_compile_features(test_multiline_commit PRIVATE cxx_std_17)
add_test(NAME multiline_commit COMMAND test_multiline_commit)

add_executable(test_input_state_shortcuts input_state_shortcuts.cpp)
target_compile_features(test_input_state_shortcuts PRIVATE cxx_std_17)
target_compile_definitions(test_input_state_shortcuts PRIVATE MSIME_SHORTCUT_FIXTURE_PATH="${CMAKE_CURRENT_SOURCE_DIR}/../../engine/contracts/tests/input_state_shortcuts.json")
add_test(NAME input_state_shortcuts COMMAND test_input_state_shortcuts)

# The classifier and the event queue are compiled into this target directly:
# they must stay free of TSF and DLL lifecycle dependencies.
add_executable(test_statistics statistics.cpp ../src/Statistics/char_classify.cpp)
target_include_directories(test_statistics PRIVATE ../src)
target_compile_features(test_statistics PRIVATE cxx_std_17)
add_test(NAME statistics COMMAND test_statistics)

# The real config reader, not a copy of its parsing.
find_package(fmt CONFIG QUIET)
if(WIN32 AND fmt_FOUND)
    add_executable(test_translation_chords translation_chords.cpp ../src/Utils/FanyUtils.cpp ../src/Key/VimMode.cpp)
    target_include_directories(test_translation_chords PRIVATE
        ../src ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_translation_chords PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_translation_chords PRIVATE UNICODE _UNICODE)
    target_compile_features(test_translation_chords PRIVATE cxx_std_17)
    target_link_libraries(test_translation_chords PRIVATE fmt::fmt-header-only advapi32 user32)
    add_test(NAME translation_chords COMMAND test_translation_chords)
endif()

add_executable(test_key_focus_recovery key_focus_recovery.cpp)
target_include_directories(test_key_focus_recovery PRIVATE ../src)
target_compile_features(test_key_focus_recovery PRIVATE cxx_std_17)
add_test(NAME key_focus_recovery COMMAND test_key_focus_recovery)

add_executable(test_deferred_key_failure_policy deferred_key_failure_policy.cpp)
target_include_directories(test_deferred_key_failure_policy PRIVATE ../src)
target_compile_features(test_deferred_key_failure_policy PRIVATE cxx_std_17)
add_test(NAME deferred_key_failure_policy COMMAND test_deferred_key_failure_policy)

add_executable(test_caret_anchor_policy caret_anchor_policy.cpp)
target_include_directories(test_caret_anchor_policy PRIVATE ../src)
target_compile_features(test_caret_anchor_policy PRIVATE cxx_std_17)
add_test(NAME caret_anchor_policy COMMAND test_caret_anchor_policy)

add_executable(test_focus_announcement_policy focus_announcement_policy.cpp)
target_include_directories(test_focus_announcement_policy PRIVATE ../src)
target_compile_features(test_focus_announcement_policy PRIVATE cxx_std_17)
add_test(NAME focus_announcement_policy COMMAND test_focus_announcement_policy)

# Exercise the production reconnect sequencing without loading a TIP into a host.
# Regenerate the fixture when either handler changes, so a missing recovery step
# cannot be hidden by a copied implementation in the test.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(reconnect_window_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_WindowProc.cpp")
set(reconnect_key_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink_DeferredKeys.cpp")
set(reconnect_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_reconnect_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${reconnect_window_source}" "${reconnect_key_source}" "${reconnect_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${reconnect_fixture_generator}"
        "${reconnect_window_source}" "${reconnect_key_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/reconnect_recovery_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_reconnect_recovery reconnect_recovery.cpp)
target_include_directories(test_reconnect_recovery PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_reconnect_recovery PRIVATE cxx_std_17)
add_test(NAME reconnect_recovery COMMAND test_reconnect_recovery)

# All activation callers share this IPC gate, including ordinary background
# status packets that do not enter either reconnect handler.
set(focus_activation_ipc_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.cpp")
set(focus_activation_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_focus_activation_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${focus_activation_ipc_source}" "${focus_activation_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${focus_activation_generator}"
        "${focus_activation_ipc_source}" "${CMAKE_CURRENT_BINARY_DIR}/focus_activation_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_focus_activation focus_activation.cpp)
target_include_directories(test_focus_activation PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_focus_activation PRIVATE cxx_std_17)
add_test(NAME focus_activation COMMAND test_focus_activation)

# Shift+T sync: the TSF key classifier and the DateTimeModeChanged handler are compiled from the production
# sources, so a switch hard-wired on or stored inverted fails here; a removed handler branch fails the generator.
set(date_time_key_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/CompositionProcessorEngine_KeyClassify.cpp")
set(date_time_worker_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_IpcWorker.cpp")
set(date_time_ipc_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.h")
set(date_time_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_date_time_mode_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${date_time_key_source}" "${date_time_worker_source}" "${date_time_ipc_source}" "${date_time_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${date_time_fixture_generator}"
        "${date_time_key_source}" "${date_time_worker_source}" "${date_time_ipc_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/date_time_mode_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_date_time_mode_sync date_time_mode_sync.cpp)
target_include_directories(test_date_time_mode_sync PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_date_time_mode_sync PRIVATE cxx_std_17)
add_test(NAME date_time_mode_sync COMMAND test_date_time_mode_sync)

if(WIN32 AND fmt_FOUND)
    add_executable(test_manual_punctuation manual_punctuation.cpp)
    target_include_directories(test_manual_punctuation PRIVATE
        ../src ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_manual_punctuation PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_manual_punctuation PRIVATE UNICODE _UNICODE)
    target_compile_features(test_manual_punctuation PRIVATE cxx_std_17)
    target_link_libraries(test_manual_punctuation PRIVATE fmt::fmt-header-only)
    add_test(NAME manual_punctuation COMMAND test_manual_punctuation)
endif()

# Exercise both production extent handlers with clipped and collapsed host rectangles
set(caret_layout_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Tf/TfTextLayoutSink.cpp")
set(caret_edit_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Edit/GetTextExtentEditSession.cpp")
set(caret_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_caret_extent_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${caret_layout_source}" "${caret_edit_source}" "${caret_fixture_generator}" "${reconnect_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" -B "${caret_fixture_generator}"
        "${caret_layout_source}" "${caret_edit_source}" "${CMAKE_CURRENT_BINARY_DIR}/caret_extent_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_caret_extent caret_extent.cpp)
target_include_directories(test_caret_extent PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_caret_extent PRIVATE cxx_std_17)
add_test(NAME caret_extent COMMAND test_caret_extent)

# Link the same inline key classifier used by normal and queued TSF paths.
if(WIN32)
    # Compile actual preview write/cancel bodies; the text store is in memory, with no host UI.
    set(voice_composition_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/Composition.cpp")
    set(voice_key_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyHandler.cpp")
    set(voice_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_voice_ownership_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${voice_composition_source}" "${voice_key_source}" "${voice_fixture_generator}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${voice_fixture_generator}"
        "${voice_composition_source}" "${voice_key_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/voice_ownership_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_voice_composition_ownership voice_composition_ownership.cpp)
    target_include_directories(test_voice_composition_ownership PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(test_voice_composition_ownership PRIVATE cxx_std_17)
    add_test(NAME voice_composition_ownership COMMAND test_voice_composition_ownership)

    add_executable(test_temporary_japanese_input temporary_japanese_input.cpp)
    target_include_directories(test_temporary_japanese_input PRIVATE ../src/Header)
    target_compile_features(test_temporary_japanese_input PRIVATE cxx_std_17)
    add_test(NAME temporary_japanese_input COMMAND test_temporary_japanese_input)
    set(modifier_click_hotkey_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink_Hotkeys.cpp")
    set(modifier_click_sink_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink.cpp")
    set(modifier_click_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_modifier_click_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${modifier_click_hotkey_source}" "${modifier_click_sink_source}" "${modifier_click_generator}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${modifier_click_generator}"
        "${modifier_click_hotkey_source}" "${modifier_click_sink_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/modifier_click_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_modifier_click_toggle modifier_click_toggle.cpp)
    target_include_directories(test_modifier_click_toggle PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(test_modifier_click_toggle PRIVATE cxx_std_17)
    add_test(NAME modifier_click_toggle COMMAND test_modifier_click_toggle)
endif()

# Exercise the session-side commit-reply contract without loading a TIP into a host. The paths
# that decide what an unready committing reply costs are compiled from the production sources
# (see generate_commit_reply_fixture.py); only the pipe probe, the message window and the clock
# are doubles. Regenerate whenever one of those paths changes, so a removed step cannot hide
# behind a copy in the test.
set(commit_reply_ipc_header "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.h")
set(commit_reply_ipc_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IPC/Ipc.cpp")
set(commit_reply_ime_header "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME.h")
set(commit_reply_async_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_AsyncRequests.cpp")
set(commit_reply_session_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyHandlerEditSession.cpp")
set(commit_reply_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_commit_reply_fixture.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${commit_reply_ipc_header}" "${commit_reply_ipc_source}" "${commit_reply_ime_header}"
    "${commit_reply_async_source}" "${commit_reply_session_source}" "${commit_reply_fixture_generator}")
execute_process(
    COMMAND "${Python3_EXECUTABLE}" "${commit_reply_fixture_generator}"
        "${commit_reply_ipc_header}" "${commit_reply_ipc_source}" "${commit_reply_ime_header}"
        "${commit_reply_async_source}" "${commit_reply_session_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/commit_reply_types_source.h"
        "${CMAKE_CURRENT_BINARY_DIR}/commit_reply_source.h"
    COMMAND_ERROR_IS_FATAL ANY)
add_executable(test_commit_reply_not_ready commit_reply_not_ready.cpp)
target_include_directories(test_commit_reply_not_ready PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
target_compile_features(test_commit_reply_not_ready PRIVATE cxx_std_17)
add_test(NAME commit_reply_not_ready COMMAND test_commit_reply_not_ready)
