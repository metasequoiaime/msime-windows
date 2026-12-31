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
    add_executable(test_punctuation_lock punctuation_lock.cpp
        ../src/Utils/FanyUtils.cpp ../src/Config/HostSettings.cpp ../src/Config/PunctuationLock.cpp ../src/Config/HostConfigFile.cpp ../src/Key/VimMode.cpp)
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

add_executable(test_lang_bar_sink lang_bar_sink.cpp)
target_include_directories(test_lang_bar_sink PRIVATE ../src)
target_compile_definitions(test_lang_bar_sink PRIVATE UNICODE _UNICODE)
target_compile_features(test_lang_bar_sink PRIVATE cxx_std_17)
target_link_libraries(test_lang_bar_sink PRIVATE uuid)
add_test(NAME lang_bar_sink COMMAND test_lang_bar_sink)

if(WIN32)
    add_executable(test_enum_tf_candidates enum_tf_candidates.cpp ../src/Candidate/EnumTfCandidates.cpp)
    target_include_directories(test_enum_tf_candidates PRIVATE ../src/Candidate ../src/Global ../src/Header ../src/IME)
    target_compile_definitions(test_enum_tf_candidates PRIVATE UNICODE _UNICODE)
    target_compile_features(test_enum_tf_candidates PRIVATE cxx_std_17)
    target_link_libraries(test_enum_tf_candidates PRIVATE uuid)
    add_test(NAME enum_tf_candidates COMMAND test_enum_tf_candidates)
endif()

add_executable(test_client_fallback client_fallback.cpp)
target_include_directories(test_client_fallback PRIVATE ../src)
target_compile_features(test_client_fallback PRIVATE cxx_std_17)
add_test(NAME client_fallback COMMAND test_client_fallback)

add_executable(test_key_repeat_guard key_repeat_guard.cpp)
target_include_directories(test_key_repeat_guard PRIVATE ../src)
target_compile_features(test_key_repeat_guard PRIVATE cxx_std_17)
add_test(NAME key_repeat_guard COMMAND test_key_repeat_guard)

if(WIN32)
    add_executable(test_sensitive_input_scope sensitive_input_scope.cpp)
    target_include_directories(test_sensitive_input_scope PRIVATE ../src)
    target_compile_features(test_sensitive_input_scope PRIVATE cxx_std_17)
    target_link_libraries(test_sensitive_input_scope PRIVATE ole32 oleaut32 uuid)
    add_test(NAME sensitive_input_scope COMMAND test_sensitive_input_scope)
endif()

add_executable(test_diagnostic_key_label diagnostic_key_label.cpp)
target_compile_features(test_diagnostic_key_label PRIVATE cxx_std_17)
add_test(NAME diagnostic_key_label COMMAND test_diagnostic_key_label)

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

add_executable(test_server_reply_action server_reply_action.cpp)
target_include_directories(test_server_reply_action PRIVATE ../src)
target_compile_features(test_server_reply_action PRIVATE cxx_std_17)
add_test(NAME server_reply_action COMMAND test_server_reply_action)

add_executable(test_commit_candidate_and_continue_payload commit_candidate_and_continue_payload.cpp)
target_include_directories(test_commit_candidate_and_continue_payload PRIVATE ../src)
target_compile_features(test_commit_candidate_and_continue_payload PRIVATE cxx_std_17)
add_test(NAME commit_candidate_and_continue_payload COMMAND test_commit_candidate_and_continue_payload)

add_executable(test_offline_commit_policy offline_commit_policy.cpp)
target_include_directories(test_offline_commit_policy PRIVATE ../src)
target_compile_features(test_offline_commit_policy PRIVATE cxx_std_17)
add_test(NAME offline_commit_policy COMMAND test_offline_commit_policy)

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
    add_executable(test_translation_chords translation_chords.cpp
        ../src/Utils/FanyUtils.cpp ../src/Config/HostSettings.cpp ../src/Config/PunctuationLock.cpp ../src/Config/HostConfigFile.cpp ../src/Key/VimMode.cpp)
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

add_executable(test_reconnect_recovery reconnect_recovery.cpp)
target_include_directories(test_reconnect_recovery PRIVATE ../src)
target_compile_features(test_reconnect_recovery PRIVATE cxx_std_17)
add_test(NAME reconnect_recovery COMMAND test_reconnect_recovery)

add_executable(test_focus_activation focus_activation.cpp)
target_include_directories(test_focus_activation PRIVATE ../src)
target_compile_features(test_focus_activation PRIVATE cxx_std_17)
add_test(NAME focus_activation COMMAND test_focus_activation)

add_executable(test_focus_session focus_session.cpp)
target_include_directories(test_focus_session PRIVATE ../src)
target_compile_definitions(test_focus_session PRIVATE UNICODE _UNICODE)
target_compile_features(test_focus_session PRIVATE cxx_std_17)
add_test(NAME focus_session COMMAND test_focus_session)

add_executable(test_date_time_mode_sync date_time_mode_sync.cpp)
target_include_directories(test_date_time_mode_sync PRIVATE ../src)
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

# Link the same inline key classifier used by normal and queued TSF paths.
if(WIN32)
    # Compile actual preview write/cancel bodies; the text store is in memory, with no host UI.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(voice_composition_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/Composition.cpp")
    set(voice_key_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyHandler.cpp")
    set(voice_fixture_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_voice_ownership_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${voice_composition_source}" "${voice_key_source}" "${voice_fixture_generator}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/fixture_source.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${voice_fixture_generator}"
        "${voice_composition_source}" "${voice_key_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/voice_ownership_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_voice_composition_ownership voice_composition_ownership.cpp)
    target_include_directories(test_voice_composition_ownership PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(test_voice_composition_ownership PRIVATE cxx_std_17)
    add_test(NAME voice_composition_ownership COMMAND test_voice_composition_ownership)

    set(session_restart_service_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME.cpp")
    set(session_restart_composition_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/EndComposition.cpp")
    set(session_restart_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_session_restart_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${session_restart_service_source}" "${session_restart_composition_source}" "${session_restart_generator}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/fixture_source.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${session_restart_generator}"
        "${session_restart_service_source}" "${session_restart_composition_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/session_restart_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_session_restart_composition session_restart_composition.cpp)
    target_include_directories(test_session_restart_composition PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(test_session_restart_composition PRIVATE cxx_std_17)
    add_test(NAME session_restart_composition COMMAND test_session_restart_composition)

    set(book_title_modes_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/CompositionProcessorEngine_Modes.cpp")
    set(book_title_composition_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Composition/Composition.cpp")
    set(book_title_handler_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyHandler.cpp")
    set(book_title_sink_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink.cpp")
    set(book_title_window_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/IME/MetasequoiaIME_WindowProc.cpp")
    set(book_title_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_book_title_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${book_title_modes_source}" "${book_title_composition_source}" "${book_title_handler_source}"
        "${book_title_sink_source}" "${book_title_window_source}" "${book_title_generator}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/fixture_source.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${book_title_generator}"
        "${book_title_modes_source}" "${book_title_composition_source}" "${book_title_handler_source}"
        "${book_title_sink_source}" "${book_title_window_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/book_title_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_book_title_nesting book_title_nesting.cpp)
    target_include_directories(test_book_title_nesting PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_definitions(test_book_title_nesting PRIVATE UNICODE _UNICODE)
    target_compile_features(test_book_title_nesting PRIVATE cxx_std_17)
    add_test(NAME book_title_nesting COMMAND test_book_title_nesting)

    add_executable(test_temporary_japanese_input temporary_japanese_input.cpp)
    target_include_directories(test_temporary_japanese_input PRIVATE ../src/Header)
    target_compile_features(test_temporary_japanese_input PRIVATE cxx_std_17)
    add_test(NAME temporary_japanese_input COMMAND test_temporary_japanese_input)
    set(modifier_click_hotkey_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink_Hotkeys.cpp")
    set(modifier_click_sink_source "${CMAKE_CURRENT_SOURCE_DIR}/../src/Key/KeyEventSink.cpp")
    set(modifier_click_generator "${CMAKE_CURRENT_SOURCE_DIR}/generate_modifier_click_fixture.py")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${modifier_click_hotkey_source}" "${modifier_click_sink_source}" "${modifier_click_generator}" "${CMAKE_CURRENT_SOURCE_DIR}/../../scripts/fixture_source.py")
    execute_process(COMMAND "${Python3_EXECUTABLE}" -B "${modifier_click_generator}"
        "${modifier_click_hotkey_source}" "${modifier_click_sink_source}"
        "${CMAKE_CURRENT_BINARY_DIR}/modifier_click_source.h" COMMAND_ERROR_IS_FATAL ANY)
    add_executable(test_modifier_click_toggle modifier_click_toggle.cpp)
    target_include_directories(test_modifier_click_toggle PRIVATE ../src "${CMAKE_CURRENT_BINARY_DIR}")
    target_compile_features(test_modifier_click_toggle PRIVATE cxx_std_17)
    add_test(NAME modifier_click_toggle COMMAND test_modifier_click_toggle)
endif()

add_executable(test_commit_reply_not_ready commit_reply_not_ready.cpp ../src/Key/CommitReplyPoller.cpp)
target_include_directories(test_commit_reply_not_ready PRIVATE ../src ../src/Header)
target_compile_features(test_commit_reply_not_ready PRIVATE cxx_std_17)
add_test(NAME commit_reply_not_ready COMMAND test_commit_reply_not_ready)

# Which settings a host answers with: this connection's snapshot, the config file, or the last snapshot received.
if(WIN32 AND fmt_FOUND)
    add_executable(test_host_settings_source host_settings_source.cpp
        ../src/Utils/FanyUtils.cpp ../src/Config/HostSettings.cpp ../src/Config/PunctuationLock.cpp ../src/Config/HostConfigFile.cpp ../src/Key/VimMode.cpp)
    target_include_directories(test_host_settings_source PRIVATE
        ../src ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_host_settings_source PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_host_settings_source PRIVATE UNICODE _UNICODE)
    target_compile_features(test_host_settings_source PRIVATE cxx_std_17)
    target_link_libraries(test_host_settings_source PRIVATE fmt::fmt-header-only advapi32 user32)
    add_test(NAME host_settings_source COMMAND test_host_settings_source)
endif()

if(WIN32 AND fmt_FOUND)
    add_executable(test_vim_mode_process_name vim_mode_process_name.cpp
        ../src/Utils/FanyUtils.cpp ../src/Config/HostSettings.cpp ../src/Config/PunctuationLock.cpp ../src/Config/HostConfigFile.cpp ../src/Key/VimMode.cpp)
    target_include_directories(test_vim_mode_process_name PRIVATE
        ../src ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_vim_mode_process_name PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_vim_mode_process_name PRIVATE UNICODE _UNICODE)
    target_compile_features(test_vim_mode_process_name PRIVATE cxx_std_17)
    target_link_libraries(test_vim_mode_process_name PRIVATE fmt::fmt-header-only advapi32 user32)
    add_test(NAME vim_mode_process_name COMMAND test_vim_mode_process_name)
endif()

# Every Server message that carries a setting, against the state it may change.
if(WIN32 AND fmt_FOUND)
    add_executable(test_host_setting_frames host_setting_frames.cpp
        ../src/IPC/HostSettingFrames.cpp ../src/Utils/FanyUtils.cpp ../src/Config/HostSettings.cpp ../src/Config/PunctuationLock.cpp ../src/Config/HostConfigFile.cpp ../src/Key/VimMode.cpp)
    target_include_directories(test_host_setting_frames PRIVATE
        ../src ../src/Candidate ../src/Compartment ../src/Composition ../src/DisplayAttribute ../src/Edit ../src/FanyLog ../src/Global ../src/Header ../src/IME ../src/IPC ../src/Key ../src/LanguageBar ../src/Register ../src/Statistics ../src/Tf ../src/Thread ../src/UI ../src/Utils ../../engine/utfcpp/source)
    if(DEFINED VCPKG_TARGET_TRIPLET)
        target_include_directories(test_host_setting_frames PRIVATE
            "${CMAKE_BINARY_DIR}/vcpkg_installed/${VCPKG_TARGET_TRIPLET}/include")
    endif()
    target_compile_definitions(test_host_setting_frames PRIVATE UNICODE _UNICODE)
    target_compile_features(test_host_setting_frames PRIVATE cxx_std_17)
    target_link_libraries(test_host_setting_frames PRIVATE fmt::fmt-header-only advapi32 user32)
    add_test(NAME host_setting_frames COMMAND test_host_setting_frames)
endif()

add_executable(test_host_settings_channel host_settings_channel.cpp)
target_include_directories(test_host_settings_channel PRIVATE ../src)
target_compile_features(test_host_settings_channel PRIVATE cxx_std_17)
add_test(NAME host_settings_channel COMMAND test_host_settings_channel)

add_executable(test_process_elevation process_elevation.cpp)
target_include_directories(test_process_elevation PRIVATE ../src)
target_compile_features(test_process_elevation PRIVATE cxx_std_17)
if(WIN32)
    target_link_libraries(test_process_elevation PRIVATE advapi32)
endif()
add_test(NAME process_elevation COMMAND test_process_elevation)
