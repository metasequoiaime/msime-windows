#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "config/ime_config.h"
#include "global/globals.h"
#include "engine/contracts/zhuyin_key_policy.h"
#include "ipc/input_key_policy.h"
#include "session/engine_input_session.h"
#include "session/session_factory.h"

#include <Windows.h>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string>

namespace
{
class ScopedEnvVar
{
  public:
    ScopedEnvVar(const wchar_t *name, const std::wstring &value) : name_(name)
    {
        wchar_t *prev = nullptr;
        size_t sz = 0;
        if (_wdupenv_s(&prev, &sz, name) == 0 && prev != nullptr)
        {
            had_prev_ = true;
            prev_ = prev;
            free(prev);
        }
        _wputenv_s(name, value.c_str());
    }
    ~ScopedEnvVar()
    {
        restore();
    }
    void restore()
    {
        if (restored_)
            return;
        restored_ = true;
        _wputenv_s(name_.c_str(), had_prev_ ? prev_.c_str() : L"");
    }

  private:
    std::wstring name_;
    std::wstring prev_;
    bool had_prev_ = false;
    bool restored_ = false;
};
} // namespace

TEST_CASE(ZhuyinConfigPersistsSchemaAndForcesServerPreeditStyle)
{
    const auto root = test::TempRoot() / (L"msime-zhuyin-config-test-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / L"metasequoiaime", ec);
    std::filesystem::copy_file(MSIME_DEFAULT_CONFIG_PATH, root / L"metasequoiaime" / L"config.default.toml",
                               std::filesystem::copy_options::overwrite_existing, ec);
    REQUIRE(!ec);

    ScopedEnvVar local_app(L"LOCALAPPDATA", root.wstring());
    ScopedEnvVar config_dir(L"METASEQUOIA_IME_CONFIG_DIR", (root / L"metasequoiaime").wstring());
    ScopedEnvVar data_dir(L"METASEQUOIA_IME_DATA_DIR", (root / L"metasequoiaime").wstring());

    InitImeConfig();
    REQUIRE(SetConfiguredTsfPreeditStyle("raw"));
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string(GlobalSettings::TsfPreeditStyle::Raw));

    REQUIRE(SetConfiguredInputScheme("zhuyin"));
    REQUIRE_EQ(GetConfiguredInputSchemeName(), std::string("zhuyin"));
    REQUIRE(GetConfiguredInputScheme() == SchemeType::Zhuyin);
    REQUIRE(GetConfiguredActiveInputScheme() == SchemeType::Zhuyin);
    REQUIRE_EQ(DescribeEffectiveInputSessionBackendFromConfig(), std::string("engine-zhuyin"));
    // Zhuyin forces Server-driven preedit so inline composition shows converted Traditional Chinese + bopomofo.
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string(GlobalSettings::TsfPreeditStyle::Pinyin));

    // Switching back to quanpin restores the user's raw preedit preference.
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE_EQ(GlobalSettings::getTsfPreeditStyle(), std::string(GlobalSettings::TsfPreeditStyle::Raw));

    data_dir.restore();
    config_dir.restore();
    local_app.restore();
    InitImeConfig();
    std::filesystem::remove_all(root, ec);
}

TEST_CASE(ZhuyinDictionaryAvailabilityGatesOption)
{
    const auto root = test::TempRoot() / (L"msime-zhuyin-avail-test-" + std::to_wstring(GetCurrentProcessId()));
    std::error_code ec;
    std::filesystem::remove_all(root, ec);
    std::filesystem::create_directories(root / L"metasequoiaime", ec);
    REQUIRE(!ec);

    ScopedEnvVar data_dir(L"METASEQUOIA_IME_DATA_DIR", (root / L"metasequoiaime").wstring());
    REQUIRE(!IsZhuyinDictionaryAvailable());

    {
        std::ofstream marker(root / L"metasequoiaime" / L"msime-zhuyin.db", std::ios::binary);
        marker << "stub";
    }
    REQUIRE(IsZhuyinDictionaryAvailable());

    data_dir.restore();
    std::filesystem::remove_all(root, ec);
}

TEST_CASE(ZhuyinInputKeyPolicyAndSessionSmoke)
{
    REQUIRE(
        FanyImeIpc::ShouldSendCompositionReply(false, false, false, false, false, /*is_zhuyin_composition_key=*/true));
    REQUIRE(!FanyImeIpc::ShouldSendCompositionReply(false, false, false, false, false, false));

    EngineInputSession session(SchemeType::Zhuyin);
    REQUIRE(session.current_scheme_type() == SchemeType::Zhuyin);
    session.handle_key('S', 0, L's'); // ㄋ
    session.handle_key('U', 0, L'u'); // ㄧ
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("ㄋㄧ"));
    session.handle_key(VK_BACK, 0, L'\b');
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("ㄋ"));

    // Pending-only Enter discards pending bopomofo and produces empty commit text (TSF cancels cleanly).
    session.handle_key(VK_RETURN, 0, L'\r');
    REQUIRE_EQ(session.take_zhuyin_committed(), std::string(""));
    REQUIRE(session.get_pinyin_sequence_with_cases().empty());

    // Completed syllable + Shift punctuation commits converted text + Taiwan full-width mark.
    session.handle_key('S', 0, L's');
    session.handle_key('U', 0, L'u');
    session.handle_key('3', 0, L'3');
    REQUIRE(!session.get_pinyin_sequence_with_cases().empty());
    session.handle_key(VK_OEM_4, 0, L'[');
    const std::string punct_commit = session.take_zhuyin_committed();
    REQUIRE(!punct_commit.empty());
    REQUIRE(punct_commit.find("\xE3\x80\x8C") != std::string::npos); // 「
    REQUIRE(session.get_pinyin_sequence_with_cases().empty());

    // Backspace after a completed syllable clears the whole syllable in one press.
    session.handle_key('S', 0, L's');
    session.handle_key('U', 0, L'u');
    session.handle_key('3', 0, L'3');
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("su3"));
    session.handle_key(VK_BACK, 0, L'\b');
    REQUIRE(session.get_pinyin_sequence_with_cases().empty());

    // Esc when list is closed cancels composition completely.
    session.handle_key('S', 0, L's');
    session.handle_key('U', 0, L'u');
    session.handle_key('3', 0, L'3');
    REQUIRE(!session.zhuyin_list_open());
    session.handle_key(VK_ESCAPE, 0, 0x1B);
    REQUIRE(session.get_pinyin_sequence_with_cases().empty());
}
