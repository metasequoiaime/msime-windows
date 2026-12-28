#include "config/bool_config_items.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "src/session/engine_input_session.h"
#include "src/config/ime_config.h"
#include "src/config/ime_config_internal.h"
#include "engine/common/helpcode_utils.h"
#include "engine/contracts/paging_helpcode.h"
#include "engine/quanpin/quanpin_query.h"
#include "engine/shuangpin/shuangpin_dictionary.h"
#include "src/ipc/candidate_selection_policy.h"
#include "src/global/globals.h"
#include "src/typing/composition.h"
#include "src/ipc/input_key_policy.h"
#include <windows.h>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <system_error>

namespace
{
void InputLetters(EngineInputSession &session, const std::string &keys)
{
    for (const char ch : keys)
    {
        const bool is_upper = ch >= 'A' && ch <= 'Z';
        const char upper = is_upper ? ch : static_cast<char>(ch - ('a' - 'A'));
        session.handle_key(static_cast<UINT>(upper), 0, static_cast<WCHAR>(ch));
    }
}

void InputSequence(EngineInputSession &session, const std::string &keys)
{
    for (const char ch : keys)
    {
        if (ch == '\'')
        {
            session.handle_key(VK_OEM_7, 0, L'\'');
            continue;
        }
        const bool is_upper = ch >= 'A' && ch <= 'Z';
        const char upper = is_upper ? ch : static_cast<char>(ch - ('a' - 'A'));
        session.handle_key(static_cast<UINT>(upper), 0, static_cast<WCHAR>(ch));
    }
}

// 把 ime 配置重定向到一次性目录：SetConfiguredFuzzyPinyinRule 会真实落盘，
// 不能写进开发机的用户配置。用 METASEQUOIA_IME_CONFIG_DIR 而不是改 LOCALAPPDATA：
// 后者已经不是配置位置的权威（安装器会把数据目录写进 HKLM），而且它会把引擎词库
// 一起带走——本用例的候选断言正需要真实词库。
class ScopedConfigRoot
{
  public:
    ScopedConfigRoot()
    {
        wchar_t buffer[32768];
        const DWORD length = GetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", buffer, 32768);
        had_previous_ = length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
        previous_.assign(buffer, length);
        root_ = test::TempRoot() / (L"msime-模糊音注入测试-" + std::to_wstring(GetCurrentProcessId()));
        const auto data_dir = root_ / L"metasequoiaime";
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(data_dir, ec);
        std::filesystem::copy_file(MSIME_DEFAULT_CONFIG_PATH, data_dir / L"config.default.toml",
                                   std::filesystem::copy_options::overwrite_existing, ec);
        // 拷贝失败（如仓库路径含非 ASCII 字符被 ACP 转换破坏）必须在源头报出来，
        // 否则后面的 SetConfiguredFuzzyPinyinRule 会以无关断言的形式失败。
        REQUIRE(!ec);
        SetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", data_dir.c_str());
    }
    ~ScopedConfigRoot()
    {
        SetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", had_previous_ ? previous_.c_str() : nullptr);
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    ScopedConfigRoot(const ScopedConfigRoot &) = delete;
    ScopedConfigRoot &operator=(const ScopedConfigRoot &) = delete;

  private:
    std::wstring previous_;
    bool had_previous_ = false;
    std::filesystem::path root_;
};

// 测辅助码行为的用例自己把开关打开：开关的默认值跟出厂模板走，模板改成新用户默认关闭后，
// 依赖默认值的用例就会在辅助码关着的情况下运行。只改内存里的开关、不写配置文件，开发机上跑
// 也不会动用户配置；结束时还原。会话在构造时读取开关，所以要先于会话构造。
class ScopedHelpcodesEnabled
{
  public:
    ScopedHelpcodesEnabled() : previous_(*ime_config_detail::CurrentImeSettings())
    {
        ime_config_detail::EditImeSettings([](ime_config_detail::ImeSettings &settings) {
            settings.shuangpin_helpcode_enabled = true;
            settings.quanpin_helpcode_enabled = true;
            settings.shuangpin_helpcode_schema = "lantian";
            settings.quanpin_helpcode_schema = "lantian";
            return true;
        });
    }
    ~ScopedHelpcodesEnabled()
    {
        ime_config_detail::EditImeSettings([this](ime_config_detail::ImeSettings &settings) {
            settings.shuangpin_helpcode_enabled = previous_.shuangpin_helpcode_enabled;
            settings.quanpin_helpcode_enabled = previous_.quanpin_helpcode_enabled;
            settings.shuangpin_helpcode_schema = previous_.shuangpin_helpcode_schema;
            settings.quanpin_helpcode_schema = previous_.quanpin_helpcode_schema;
            return true;
        });
    }

    ScopedHelpcodesEnabled(const ScopedHelpcodesEnabled &) = delete;
    ScopedHelpcodesEnabled &operator=(const ScopedHelpcodesEnabled &) = delete;

  private:
    const ime_config_detail::ImeSettings previous_;
};

bool HasCandidateWithCanonicalPrefix(const EngineInputSession &session, const char *prefix)
{
    for (const auto &item : session.get_candidates())
    {
        if (item.canonical_pinyin.rfind(prefix, 0) == 0)
            return true;
    }
    return false;
}
} // namespace

TEST_CASE(EngineSessionRejectsOnlineResponsesFromOtherSessionsAndPriorCompositions)
{
    EngineInputSession first(SchemeType::Quanpin), second(SchemeType::Quanpin);
    InputLetters(first, "nihao");
    InputLetters(second, "nihao");
    const auto query = first.online_query();
    REQUIRE(query.has_value());
    REQUIRE(!second.apply_online_candidate(*query, "跨会话测试候选", CandidateSource::CloudSuggestion));
    first.reset_state();
    InputLetters(first, "nihao");
    REQUIRE(!first.apply_online_candidate(*query, "旧组合测试候选", CandidateSource::CloudSuggestion));
    const auto current = first.online_query();
    REQUIRE(current.has_value());
    REQUIRE(first.apply_online_candidate(*current, "本次测试候选", CandidateSource::CloudSuggestion));
    const auto &candidates = first.get_candidates();
    const auto accepted = std::find_if(candidates.begin(), candidates.end(), [](const auto &item) {
        return item.word == "本次测试候选" && item.source == CandidateSource::CloudSuggestion;
    });
    REQUIRE(accepted != candidates.end());
    REQUIRE(!first.apply_online_candidate(*current, "本次测试候选", CandidateSource::CloudSuggestion));
}

TEST_CASE(EngineShuangpinSessionYoFindsDictionaryCandidate)
{
    EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    InputLetters(session, "yo");

    const auto &candidates = session.get_candidates();
    REQUIRE(std::any_of(candidates.begin(), candidates.end(),
                        [](const auto &item) { return item.word == "哟" && item.canonical_pinyin == "yo"; }));
    REQUIRE_EQ(session.get_quanpin(), std::string("yo"));
}

TEST_CASE(EngineShuangpinSessionContinuesCompositionWithoutHelpcode)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xitele");

    const auto transition = session.advance_composition_after_selection("xi", "西", "xi");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(transition.consumed_raw_input_with_cases, std::string("xi"));
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("tele"));
}

TEST_CASE(ShuangpinHelpcodeHintsFollowAnyHelpcodeMode)
{
    // 设置页把末尾辅助码选「关」写的是 shuangpin_helpcode；只开句中辅助码时候选上照样要有辅码提示。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredBool(BoolConfig::ShowSpHelpcodeInCandidateWindow, true));
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(false));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(false));
    REQUIRE(!IsConfiguredShuangpinHelpcodeHintShown());

    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(IsConfiguredShuangpinHelpcodeHintShown());
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(IsConfiguredShuangpinHelpcodeHintShown());
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(!IsConfiguredShuangpinHelpcodeHintShown());

    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(true));
    REQUIRE(IsConfiguredShuangpinHelpcodeHintShown());
    REQUIRE(SetConfiguredBool(BoolConfig::ShowSpHelpcodeInCandidateWindow, false));
    REQUIRE(!IsConfiguredShuangpinHelpcodeHintShown());
}

TEST_CASE(EngineShuangpinTerminalHelpcodeTransitionRoundTripsThroughSelectionHistory)
{
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("xiaohe"));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(false));
    for (const bool direct : {false, true})
    {
        REQUIRE(SetConfiguredShuangpinHelpcodeDirect(direct));
        for (const std::string codes : {"f", "fR"})
        {
            EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
            const std::string tail = (direct ? std::string() : "|") + codes;
            const std::string raw = "nihc" + tail;
            session.set_pinyin_sequence(raw);
            session.set_pinyin_sequence_with_cases(raw);
            session.recompute_candidates();
            const auto &items = session.get_candidates();
            const auto found =
                std::find_if(items.begin(), items.end(), [](const auto &item) { return item.word == "拟"; });
            REQUIRE(found != items.end());
            const auto picked = *found;
            const auto transition = session.advance_composition_after_selection(picked.pinyin, picked.word,
                                                                                picked.canonical_pinyin, picked.scheme);
            REQUIRE(transition.continues_composition);
            REQUIRE_EQ(transition.consumed_terminal_helpcode_with_cases, tail);
            REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("hc"));
            REQUIRE_EQ(session.segment_raw_boundaries(), std::vector<std::size_t>({0, 2}));
            REQUIRE(std::any_of(session.get_candidates().begin(), session.get_candidates().end(),
                                [](const auto &item) { return item.word == "好"; }));

            typing::Composition composition;
            composition.push_selection_snapshot(transition.consumed_raw_input_with_cases, -1, "",
                                                transition.consumed_terminal_helpcode_with_cases);
            composition.raw_input_with_cases = session.get_pinyin_sequence_with_cases();
            composition.caret_position = composition.raw_input_with_cases.size();
            REQUIRE(composition.restore_last_selection());
            REQUIRE_EQ(composition.raw_input_with_cases, raw);
            REQUIRE_EQ(composition.caret_position, raw.size());
            session.set_pinyin_sequence(composition.raw_input_with_cases);
            session.set_pinyin_sequence_with_cases(composition.raw_input_with_cases);
            session.set_caret(std::nullopt);
            session.recompute_candidates();
            REQUIRE_EQ(session.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 4, raw.size()}));
            REQUIRE_EQ(FanyImeIpc::PreviousSegmentBoundary(session.segment_raw_boundaries(), raw.size()),
                       std::size_t(4));
            REQUIRE_EQ(FanyImeIpc::NextSegmentBoundary(session.segment_raw_boundaries(), 4), raw.size());
            REQUIRE(std::any_of(session.get_candidates().begin(), session.get_candidates().end(),
                                [](const auto &item) { return item.word == "拟"; }));
            REQUIRE(!composition.restore_last_selection());
        }
    }
}

TEST_CASE(EngineShuangpinMicrosoftSemicolonFinalStaysInConsumedInput)
{
    EngineInputSession session(SchemeType::Shuangpin, GetMicrosoftShuangpinProfile());
    // In the Microsoft profile ';' is the "ing" final: "b;" is bing, "ni" is ni.
    session.handle_key('B', 0, L'b');
    session.handle_key(VK_OEM_1, 0, L';');
    session.handle_key('N', 0, L'n');
    session.handle_key('I', 0, L'i');

    const auto transition = session.advance_composition_after_selection("b;", "冰", "bing");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(transition.consumed_raw_input_with_cases, std::string("b;"));
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("ni"));
}

// 模糊音是会话级注入：总开关 + 规则位两层。总开关关 → 聚合 getter 全零，候选不出现；
// 开规则 + 开总开关 → zang 候选出现（全拼 zhang / 双拼 vh，AC1/AC2）；仅关总开关（规则保留）→
// 候选消失；重开总开关 → 恢复（AC2b）。
TEST_CASE(EngineSessionAppliesFuzzyPinyinRulesForQuanpinAndShuangpin)
{
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
    REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);

    // A：默认全关，zhang 只命中 zhang 读音。
    {
        EngineInputSession quanpin(SchemeType::Quanpin);
        InputLetters(quanpin, "zhang");
        REQUIRE(!HasCandidateWithCanonicalPrefix(quanpin, "zang"));
    }

    // 开规则、总开关仍关：getter 全零，行为不变。
    REQUIRE(SetConfiguredFuzzyPinyinRule("fuzzy_z_zh", true));
    REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
    {
        EngineInputSession quanpin(SchemeType::Quanpin);
        InputLetters(quanpin, "zhang");
        REQUIRE(!HasCandidateWithCanonicalPrefix(quanpin, "zang"));
    }

    // B：开总开关 —— 首次启用会播种全部规则（产品语义）；本用例要的是「只有 z/zh 一条
    // 规则」的纯净场景，播种后把其余规则关回去，此后总开关翻动不再碰规则位。
    REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
    for (const char *key : {"fuzzy_c_ch", "fuzzy_s_sh", "fuzzy_n_l", "fuzzy_f_h", "fuzzy_r_l", "fuzzy_an_ang",
                            "fuzzy_en_eng", "fuzzy_in_ing", "fuzzy_ian_iang", "fuzzy_uan_uang"})
        REQUIRE(SetConfiguredFuzzyPinyinRule(key, false));
    REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules,
               static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::Z_ZH));
    {
        EngineInputSession quanpin(SchemeType::Quanpin);
        InputLetters(quanpin, "zhang");
        REQUIRE(HasCandidateWithCanonicalPrefix(quanpin, "zang"));
    }
    {
        EngineInputSession shuangpin(SchemeType::Shuangpin);
        InputLetters(shuangpin, "vh");
        REQUIRE(HasCandidateWithCanonicalPrefix(shuangpin, "zang"));
    }

    // A：仅关总开关（规则位保留）—— 候选消失。
    REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
    REQUIRE_EQ(GetConfiguredFuzzyPinyinRuleStates().rules,
               static_cast<std::uint32_t>(metasequoia::FuzzyPinyinRule::Z_ZH));
    {
        EngineInputSession quanpin(SchemeType::Quanpin);
        InputLetters(quanpin, "zhang");
        REQUIRE(!HasCandidateWithCanonicalPrefix(quanpin, "zang"));
    }

    // B：重开总开关 —— 恢复。
    REQUIRE(SetConfiguredFuzzyPinyinEnabled(true));
    {
        EngineInputSession quanpin(SchemeType::Quanpin);
        InputLetters(quanpin, "zhang");
        REQUIRE(HasCandidateWithCanonicalPrefix(quanpin, "zang"));
    }

    // 收尾：总开关与规则位归零，不留脏状态给进程内后续用例。
    REQUIRE(SetConfiguredFuzzyPinyinEnabled(false));
    REQUIRE(SetConfiguredFuzzyPinyinRule("fuzzy_z_zh", false));
    REQUIRE_EQ(GetConfiguredFuzzyPinyinOptions().rules, 0u);
    REQUIRE(!GetConfiguredFuzzyPinyinEnabled());
}

// 四个纠错开关各写各的键、各读各的键，互不联动：只开漏字 / 多字时 legacy 两位不动，
// 且 InitImeConfig 重读后保持。写入失败时（本机沙箱拒绝替换已存在文件，与其它
// SetConfigured* 用例同类）跳过落盘断言，内存值与掩码派生仍由下面的断言覆盖；
// 引擎行为在 test_quanpin_scheme.cpp 的 QuanpinAutocorrectSwitchMaskDerivationIsOneToOne /
// QuanpinDictionaryAutocorrectSingleSwitchMasksStayIndependent 断言。
TEST_CASE(EngineSessionQuanpinAutocorrectSwitchesRoundTripIndependently)
{
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
    REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
    REQUIRE(!GetConfiguredQuanpinAutocorrectDeletion());
    REQUIRE(!GetConfiguredQuanpinAutocorrectInsertion());

    // 四个开关一一映射到四个位，互不联动（不落盘，任何环境都成立）。
    REQUIRE_EQ(quanpin::autocorrect_types_from_switches(
                   GetConfiguredQuanpinAutocorrectTransposition(), GetConfiguredQuanpinAutocorrectNeighbor(),
                   GetConfiguredQuanpinAutocorrectDeletion(), GetConfiguredQuanpinAutocorrectInsertion()),
               0u);

    if (SetConfiguredBool(BoolConfig::AutocorrectDeletion, true) &&
        SetConfiguredBool(BoolConfig::AutocorrectInsertion, true))
    {
        REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
        REQUIRE_EQ(quanpin::autocorrect_types_from_switches(
                       GetConfiguredQuanpinAutocorrectTransposition(), GetConfiguredQuanpinAutocorrectNeighbor(),
                       GetConfiguredQuanpinAutocorrectDeletion(), GetConfiguredQuanpinAutocorrectInsertion()),
                   quanpin::kAutocorrectDeletion | quanpin::kAutocorrectInsertion);

        InitImeConfig();
        REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
        REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
        REQUIRE(GetConfiguredQuanpinAutocorrectDeletion());
        REQUIRE(GetConfiguredQuanpinAutocorrectInsertion());

        // 收尾：两个开关关回去，不留脏状态给进程内后续用例。写回同样可能被沙箱拒绝，
        // 失败时用 InitImeConfig 从磁盘收敛（上面那段已证明磁盘读回是「关」以外的独立路径）。
        if (SetConfiguredBool(BoolConfig::AutocorrectDeletion, false) &&
            SetConfiguredBool(BoolConfig::AutocorrectInsertion, false))
        {
            InitImeConfig();
            REQUIRE(!GetConfiguredQuanpinAutocorrectDeletion());
            REQUIRE(!GetConfiguredQuanpinAutocorrectInsertion());
        }
    }
    // 不论上面的落盘分支是否走到，内存值都必须能被 InitImeConfig 从隔离配置收敛回全关。
    // 走到这里时磁盘上只有测试自己写过的键，写回失败也不会残留「开」的文件状态。
    InitImeConfig();
    REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
    REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());
}

TEST_CASE(CloudCandidateNeverEntersCreatingWordMode)
{
    REQUIRE(!FanyImeIpc::ShouldEnterCreatingWord(CandidateSource::CloudSuggestion, true));
    REQUIRE(!FanyImeIpc::ShouldEnterCreatingWord(CandidateSource::CloudSuggestion, false));
    REQUIRE(FanyImeIpc::ShouldEnterCreatingWord(CandidateSource::Database, true));
    REQUIRE(!FanyImeIpc::ShouldEnterCreatingWord(CandidateSource::Database, false));
}

TEST_CASE(OnlyGeneratedSentencesWithBothCanonicalHalvesStoreAtTheEarlyReturn)
{
    // Generated is the only special source that can end a creating-word session
    // with a real reading; the other early-return sources are self-contained.
    REQUIRE(FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, true, "xi", "ni'hao'zhong'guo"));
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Emoji, true, "xi", "ni'hao'zhong'guo"));
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::QuickPhrase, true, "xi", "ni'hao'zhong'guo"));
    // Fallback whole-sentence candidates take the normal path, where the
    // creating-word completion block persists them.
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Fallback, true, "xi", "ni'hao'zhong'guo"));
    // 没有造词前缀的整句也要落库：它自己就是完整的一条，而词库里没有它那一行，
    // 调频改不到它。前缀为空时不看前缀读音。
    REQUIRE(FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, false, "", "ni'hao'zhong'guo"));
    REQUIRE(FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, false, "xi", "ni'hao'zhong'guo"));
    // 造词中而前缀没有读音，或整句自己没有读音，都拼不出完整读音，不能落库。
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, true, "", "ni'hao'zhong'guo"));
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, true, "xi", ""));
    REQUIRE(!FanyImeIpc::ShouldStoreEarlyReturnPhrase(CandidateSource::Generated, false, "", ""));
}

TEST_CASE(StandaloneWholeSentenceCandidatesAreLearnedWithinThePhraseLengthCap)
{
    // 两条整句来源都要落库：词格走提前返回，Google 解码器走普通路径，同一条规则。
    REQUIRE(FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Generated, "na'yi'tiao"));
    REQUIRE(FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Fallback, "na'yi'tiao"));
    REQUIRE(FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Generated, "na"));
    // 词库里本来就有的候选不用落库，调频改得到它自己那一行。
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Database, "na'yi'tiao"));
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::UserDatabase, "na'yi'tiao"));
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::CloudSuggestion, "na'yi'tiao"));
    // 没有读音就拼不出词条。
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Generated, ""));
    // 长度上限：7 音节落库，8 音节不落。
    REQUIRE(FanyImeIpc::CountCanonicalSyllables("a'a'a'a'a'a'a") == 7);
    REQUIRE(FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Generated, "a'a'a'a'a'a'a"));
    REQUIRE(!FanyImeIpc::ShouldStoreStandaloneSentence(CandidateSource::Generated, "a'a'a'a'a'a'a'a"));
}

TEST_CASE(MixedAsyncCandidatesKeepReservedSlotsForEveryArrivalOrder)
{
    const auto local = [](std::string word) { return WordItem("ni", std::move(word), 100); };
    const auto english = [] { return WordItem("ni", "nice", 1, CandidateSource::EnglishDictionary); };
    const auto emoji = [] { return WordItem("ni", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };
    const auto cloud = [] { return WordItem("ni", "云候选", 1, CandidateSource::CloudSuggestion); };
    const auto ai = [] { return WordItem("ni", "AI联想", 1, CandidateSource::AiSuggestion); };

    std::vector<WordItem> items = {local("你"), english(), local("呢"), ai(), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("你"));
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[2].source, CandidateSource::AiSuggestion);
    REQUIRE_EQ(items[3].source, CandidateSource::EnglishDictionary);

    items = {local("你"), ai(), local("呢"), english()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[2].source, CandidateSource::AiSuggestion);

    items = {local("你"), cloud(), local("呢"), english()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[2].source, CandidateSource::EnglishDictionary);
}

TEST_CASE(EnglishWeightNeverOutranksChineseAcrossDictionaries)
{
    // 用户反馈：zai 下 zaire 选过一次后永远排第一。英文权重和中文权重不是一个量纲，再大也不能
    // 让英文越过默认位置。
    std::vector<WordItem> items = {
        WordItem("zai", "在", 19195987),
        WordItem("zai", "再", 2681503),
        WordItem("zaire", "zaire", 19196987, CandidateSource::EnglishDictionary),
    };
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("在"));
    REQUIRE_EQ(items[1].word, std::string("zaire"));
}

TEST_CASE(LearnedEnglishSlotCanMakeEnglishTheFirstMixedCandidate)
{
    const auto local = [](std::string word) { return WordItem("github", std::move(word), 100); };
    const auto cloud = [] { return WordItem("github", "云候选", 1, CandidateSource::CloudSuggestion); };
    const auto ai = [] { return WordItem("github", "AI联想", 1, CandidateSource::AiSuggestion); };

    std::vector<WordItem> items = {
        local("个"), cloud(), ai(), WordItem("github", "GitHub", 1, CandidateSource::EnglishDictionary), local("给"),
    };
    FanyImeIpc::EnglishPlacement placement;
    placement.slot = 0;
    placement.input = "github";
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);

    REQUIRE_EQ(items[0].word, std::string("GitHub"));
    REQUIRE_EQ(items[1].word, std::string("个"));
    REQUIRE_EQ(items[2].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[3].source, CandidateSource::AiSuggestion);
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{0});
}

TEST_CASE(LearnedEnglishSlotMovesEnglishBehindItsDefaultPosition)
{
    const auto local = [](std::string word) { return WordItem("ni", std::move(word), 100); };
    const auto english = [] { return WordItem("ni", "nice", 1, CandidateSource::EnglishDictionary); };
    const auto emoji = [] { return WordItem("ni", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };

    std::vector<WordItem> items = {local("你"), local("呢"), local("泥"), local("尼"), english(), emoji()};
    FanyImeIpc::EnglishPlacement placement;
    placement.slot = 3;
    placement.input = "ni";
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    // 槽位是列表下标：英文挪到下标 3；emoji 排在候选列表末尾，不挤占中文候选。
    REQUIRE_EQ(items[0].word, std::string("你"));
    REQUIRE_EQ(items[1].word, std::string("呢"));
    REQUIRE_EQ(items[2].word, std::string("泥"));
    REQUIRE_EQ(items[3].word, std::string("nice"));
    REQUIRE_EQ(items[4].word, std::string("尼"));
    REQUIRE_EQ(items[5].source, CandidateSource::Emoji);
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{3});
}

TEST_CASE(PinyinInputPrefersExactEnglishAndParksCompletionsOnTheFirstPage)
{
    const auto local = [](std::string word) { return WordItem("bus", std::move(word), 100); };
    FanyImeIpc::EnglishPlacement placement;
    placement.require_exact = true;
    placement.input = "bus";
    placement.page_size = 5;

    // 精确匹配占槽位、默认紧跟第一个中文候选，其余补全词（哪怕权重更高）排到末尾。
    std::vector<WordItem> items = {
        local("不是"),
        WordItem("business", "business", 900000, CandidateSource::EnglishDictionary),
        local("不少"),
        WordItem("bus", "bus", 0, CandidateSource::EnglishDictionary),
    };
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[0].word, std::string("不是"));
    REQUIRE_EQ(items[1].word, std::string("bus"));
    REQUIRE_EQ(items[2].word, std::string("不少"));
    REQUIRE_EQ(items[3].word, std::string("business"));
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{1});

    // 没有精确匹配：最前的补全词默认放在首页末位（每页 5 个 → 下标 4），不沉到列表底部。
    placement.input = "zai";
    const auto zai_items = [] {
        return std::vector<WordItem>{
            WordItem("zai", "在", 19195987), WordItem("zaire", "zaire", 19196987, CandidateSource::EnglishDictionary),
            WordItem("zai", "再", 2681503),  WordItem("zai", "载", 127412),
            WordItem("zai", "灾", 83099),    WordItem("zai", "宰", 58463),
            WordItem("zai", "崽", 1000),
        };
    };
    items = zai_items();
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[0].word, std::string("在"));
    REQUIRE_EQ(items[1].word, std::string("再"));
    REQUIRE_EQ(items[4].word, std::string("zaire"));
    REQUIRE_EQ(items[5].word, std::string("宰"));
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{4});

    // 学到的槽位优先于默认位置，补全词可以一直升到首位。
    placement.slot = 0;
    items = zai_items();
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[0].word, std::string("zaire"));
    REQUIRE_EQ(items[1].word, std::string("在"));

    // 槽位不超过首页末位。
    placement.slot = 9;
    items = zai_items();
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{4});
}

TEST_CASE(FixedEnglishCandidateKeepsItsMixedCandidatePosition)
{
    const auto local = [](std::string word) { return WordItem("github", std::move(word), 100); };
    const auto cloud = [] { return WordItem("github", "云候选", 1, CandidateSource::CloudSuggestion); };
    const auto ai = [] { return WordItem("github", "AI联想", 1, CandidateSource::AiSuggestion); };
    WordItem english("github", "GitHub", 1100, CandidateSource::EnglishDictionary);
    english.fixed_position = 1;

    std::vector<WordItem> items = {local("个"), english, local("给")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("GitHub"));

    items.push_back(cloud());
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("GitHub"));

    items.push_back(ai());
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("GitHub"));

    english.fixed_position = 3;
    items = {local("个"), english, ai(), cloud(), local("给")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[2].word, std::string("GitHub"));
}

TEST_CASE(EmojiMixedCandidatesStayAtTheEndWithCloudAndAi)
{
    const auto local = [](std::string word) { return WordItem("ni", std::move(word), 100); };
    const auto english = [] { return WordItem("ni", "nice", 1, CandidateSource::EnglishDictionary); };
    const auto emoji = [] { return WordItem("ni", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };
    const auto cloud = [] { return WordItem("ni", "云候选", 1, CandidateSource::CloudSuggestion); };
    const auto ai = [] { return WordItem("ni", "AI联想", 1, CandidateSource::AiSuggestion); };

    // 基础情况：英文在第 2 位，中文候选正常排列，emoji 始终追加在末尾。
    std::vector<WordItem> items = {local("你"), emoji(), local("呢"), english()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("你"));
    REQUIRE_EQ(items[1].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[2].word, std::string("呢"));
    REQUIRE_EQ(items[3].source, CandidateSource::Emoji);

    // 纯中文候选 + emoji：emoji 追加在末尾，不挤占任何中文候选。
    items = {local("你"), local("呢"), local("泥"), emoji()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("你"));
    REQUIRE_EQ(items[1].word, std::string("呢"));
    REQUIRE_EQ(items[2].word, std::string("泥"));
    REQUIRE_EQ(items[3].source, CandidateSource::Emoji);

    // 云候选 + AI 联想占第 2/3 位，英文占第 4 位，emoji 落在末尾。
    items = {local("你"), emoji(), english(), ai(), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[2].source, CandidateSource::AiSuggestion);
    REQUIRE_EQ(items[3].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[4].source, CandidateSource::Emoji);

    // 仅云候选：云占第 2 位，英文占第 3 位，后续中文候选不被挤占，emoji 落在末尾。
    items = {local("你"), emoji(), local("呢"), english(), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[2].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[3].word, std::string("呢"));
    REQUIRE_EQ(items[4].source, CandidateSource::Emoji);
}

TEST_CASE(BestEmojiMixedCandidateTakesTheLastSlotOfTheFirstPage)
{
    const auto local = [](std::string word) { return WordItem("zai", std::move(word), 100); };
    const auto emoji = [](std::string word) { return WordItem("zai", std::move(word), 1, CandidateSource::Emoji); };
    const auto kaomoji = [] { return WordItem("zai", "(^_^)", 1, CandidateSource::Kaomoji); };
    FanyImeIpc::EnglishPlacement placement;
    placement.page_size = 5;

    // 最匹配的 emoji（查询结果里的第一个）在首页末位（下标 4），其余 emoji 排在所有候选末尾，颜文字仍紧随其后。
    std::vector<WordItem> items = {local("在"),
                                   emoji("\xF0\x9F\x91\x8B"),
                                   emoji("\xF0\x9F\x98\x80"),
                                   local("再"),
                                   local("载"),
                                   local("灾"),
                                   local("宰"),
                                   local("崽"),
                                   kaomoji()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items.size(), size_t{9});
    REQUIRE_EQ(items[0].word, std::string("在"));
    REQUIRE_EQ(items[3].word, std::string("灾"));
    REQUIRE_EQ(items[4].word, std::string("\xF0\x9F\x91\x8B"));
    REQUIRE_EQ(items[5].word, std::string("宰"));
    REQUIRE_EQ(items[6].word, std::string("崽"));
    REQUIRE_EQ(items[7].word, std::string("\xF0\x9F\x98\x80"));
    REQUIRE_EQ(items[8].source, CandidateSource::Kaomoji);

    // 不满一页时首个 emoji 就落在末尾。
    items = {local("在"), emoji("\xF0\x9F\x91\x8B"), local("再")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[2].word, std::string("\xF0\x9F\x91\x8B"));

    // 补全词默认也想占首页末位：emoji 占末位，补全词让到倒数第二位，两者都在首页。
    placement.require_exact = true;
    placement.input = "zai";
    items = {local("在"),
             WordItem("zaire", "zaire", 1, CandidateSource::EnglishDictionary),
             local("再"),
             local("载"),
             local("灾"),
             local("宰"),
             emoji("\xF0\x9F\x91\x8B")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[3].word, std::string("zaire"));
    REQUIRE_EQ(items[4].word, std::string("\xF0\x9F\x91\x8B"));
    REQUIRE_EQ(*FanyImeIpc::SlottedEnglishIndex(items), size_t{3});

    // 学到的槽位在首页末位时同样让到倒数第二位。
    placement.slot = 4;
    items = {local("在"),
             WordItem("zaire", "zaire", 1, CandidateSource::EnglishDictionary),
             local("再"),
             local("载"),
             local("灾"),
             local("宰"),
             emoji("\xF0\x9F\x91\x8B")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[3].word, std::string("zaire"));
    REQUIRE_EQ(items[4].word, std::string("\xF0\x9F\x91\x8B"));
}

TEST_CASE(KaomojiMixedCandidatesFollowEmojiAtTheEnd)
{
    const auto local = [](std::string word) { return WordItem("ni", std::move(word), 100); };
    const auto english = [] { return WordItem("ni", "nice", 1, CandidateSource::EnglishDictionary); };
    const auto emoji = [] { return WordItem("ni", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };
    const auto kaomoji = [] { return WordItem("ni", "(^_^)", 1, CandidateSource::Kaomoji); };
    const auto cloud = [] { return WordItem("ni", "云候选", 1, CandidateSource::CloudSuggestion); };
    const auto ai = [] { return WordItem("ni", "AI联想", 1, CandidateSource::AiSuggestion); };

    // 基础情况：英文在第 2 位，中文候选正常排列，emoji 和颜文字追加在末尾且颜文字紧随 emoji。
    std::vector<WordItem> items = {local("你"), kaomoji(), emoji(), local("呢"), english()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[2].word, std::string("呢"));
    REQUIRE_EQ(items[3].source, CandidateSource::Emoji);
    REQUIRE_EQ(items[4].source, CandidateSource::Kaomoji);

    // 云候选 + AI 联想占第 2/3 位，英文占第 4 位，emoji 和颜文字排在末尾。
    items = {local("你"), kaomoji(), emoji(), english(), ai(), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[2].source, CandidateSource::AiSuggestion);
    REQUIRE_EQ(items[3].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[4].source, CandidateSource::Emoji);
    REQUIRE_EQ(items[5].source, CandidateSource::Kaomoji);
}

TEST_CASE(FirstSymbolMixedCandidateTakesTheLastSlotOfTheFirstPage)
{
    const auto local = [](std::string word) { return WordItem("yi", std::move(word), 100); };
    const auto emoji = [] { return WordItem("yi", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };
    const auto kaomoji = [] { return WordItem("yi", "(^_^)", 1, CandidateSource::Kaomoji); };
    const auto symbol = [](std::string word) { return WordItem("yi", std::move(word), 1, CandidateSource::Symbol); };
    const auto cloud = [] { return WordItem("yi", "云候选", 1, CandidateSource::CloudSuggestion); };
    FanyImeIpc::EnglishPlacement placement;
    placement.page_size = 5;

    // 首个符号在首页末位，其余符号排在最后。
    std::vector<WordItem> items = {local("一"), symbol("①"), symbol("⑴"), local("以"),
                                   local("已"), local("意"), local("义"), local("亿")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items.size(), size_t{8});
    REQUIRE_EQ(items[0].word, std::string("一"));
    REQUIRE_EQ(items[1].word, std::string("以"));
    REQUIRE_EQ(items[4].word, std::string("①"));
    REQUIRE_EQ(items[5].word, std::string("义"));
    REQUIRE_EQ(items.back().word, std::string("⑴"));

    // 有 emoji 和云候选时：云候选仍紧跟首个中文候选；首页末位归 emoji，符号在它前一位；其余符号排在颜文字之后。
    items = {local("一"), symbol("①"), symbol("⑴"), kaomoji(), emoji(), cloud(), local("以"), local("已"), local("意")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[1].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[3].word, std::string("①"));
    REQUIRE_EQ(items[4].source, CandidateSource::Emoji);
    REQUIRE_EQ(items[items.size() - 2].source, CandidateSource::Kaomoji);
    REQUIRE_EQ(items.back().word, std::string("⑴"));

    // 再归一化一次位置不变（异步结果回来、翻页扩展都会重排）。
    const auto before = items;
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    for (size_t index = 0; index < items.size(); ++index)
        REQUIRE_EQ(items[index].word, before[index].word);
}

TEST_CASE(DateTimeMixedCandidateLeadsAsyncCandidates)
{
    const auto local = [](std::string word) { return WordItem("rq", std::move(word), 100); };
    const auto date = [](std::string word) { return WordItem("", std::move(word), 1, CandidateSource::DateTime); };
    const auto english = [] { return WordItem("rq", "rq", 1, CandidateSource::EnglishDictionary); };
    const auto emoji = [] { return WordItem("rq", "\xF0\x9F\x98\x80", 1, CandidateSource::Emoji); };
    const auto cloud = [] { return WordItem("rq", "云候选", 1, CandidateSource::CloudSuggestion); };

    // 日期紧跟首个中文候选，排在云、英文前面；中文候选不被 emoji 挤占；emoji 与其余日期格式在末尾。
    std::vector<WordItem> items = {local("人群"), emoji(),       english(),         date("2026年10月2日"),
                                   cloud(),       local("日期"), date("2026-10-02")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("人群"));
    REQUIRE_EQ(items[1].word, std::string("2026年10月2日"));
    REQUIRE_EQ(items[2].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[3].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[4].word, std::string("日期"));
    REQUIRE_EQ(items[5].source, CandidateSource::Emoji);
    REQUIRE_EQ(items.back().word, std::string("2026-10-02"));

    // 快捷短语组仍排在日期前面，不被拆开。
    items = {local("人群"), date("2026年10月2日"), WordItem("rq", "如期而至", 100000, CandidateSource::QuickPhrase)};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].source, CandidateSource::QuickPhrase);
    REQUIRE_EQ(items[2].source, CandidateSource::DateTime);

    // 展开全部格式的入口紧跟日期，落在第三位，云、英文在它后面。
    const WordItem menu = metasequoia::local_modes::date_time_menu_item("rq");
    REQUIRE(metasequoia::local_modes::is_date_time_menu_item(menu));
    REQUIRE_EQ(metasequoia::local_modes::date_time_menu_keyword(menu), std::string("rq"));
    REQUIRE(!metasequoia::local_modes::is_date_time_menu_item(date("2026年10月2日")));
    items = {local("日期"), english(), cloud(), date("2026年10月2日"), date("2026-10-02"), menu, local("日起")};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("日期"));
    REQUIRE_EQ(items[1].word, std::string("2026年10月2日"));
    REQUIRE(metasequoia::local_modes::is_date_time_menu_item(items[2]));
    REQUIRE_EQ(items[3].source, CandidateSource::CloudSuggestion);
    REQUIRE_EQ(items[4].source, CandidateSource::EnglishDictionary);
    REQUIRE_EQ(items[5].word, std::string("日起"));
    REQUIRE_EQ(items.back().word, std::string("2026-10-02"));
}

TEST_CASE(QuickPhraseGroupStaysWholeAndAheadOfAsyncCandidates)
{
    const auto local = [](std::string word) { return WordItem("ni", std::move(word), 100); };
    const auto phrase = [](std::string word) {
        return WordItem("ni", std::move(word), 100000, CandidateSource::QuickPhrase);
    };
    const auto english = [](int weight) { return WordItem("ni", "nice", weight, CandidateSource::EnglishDictionary); };
    const auto cloud = [] { return WordItem("ni", "云候选", 1, CandidateSource::CloudSuggestion); };

    // 组在首位：异步候选排在第一个普通候选之后，不插进组里。
    std::vector<WordItem> items = {phrase("快捷一"), phrase("快捷二"), local("你"), local("呢"), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[0].word, std::string("快捷一"));
    REQUIRE_EQ(items[1].word, std::string("快捷二"));
    REQUIRE_EQ(items[2].word, std::string("你"));
    REQUIRE_EQ(items[3].source, CandidateSource::CloudSuggestion);

    // 组退到第一个普通候选之后：同一位置上组在异步候选前面。
    items = {local("你"), phrase("快捷一"), local("呢"), cloud()};
    FanyImeIpc::NormalizeMixedCandidateOrder(items);
    REQUIRE_EQ(items[1].word, std::string("快捷一"));
    REQUIRE_EQ(items[2].source, CandidateSource::CloudSuggestion);

    // 槽位学到最前的英文也排在首位的组后面。
    items = {phrase("快捷一"), local("你"), english(1)};
    FanyImeIpc::EnglishPlacement placement;
    placement.slot = 0;
    placement.input = "ni";
    FanyImeIpc::NormalizeMixedCandidateOrder(items, 1, placement);
    REQUIRE_EQ(items[0].word, std::string("快捷一"));
    REQUIRE_EQ(items[1].word, std::string("nice"));
    REQUIRE_EQ(items[2].word, std::string("你"));
}

TEST_CASE(JapaneseSingleKanaPairStaysAheadOfCloudCandidate)
{
    std::vector<WordItem> items = {
        WordItem("Ka", "か", 1000000, CandidateSource::Generated),
        WordItem("Ka", "カ", 999999, CandidateSource::Generated),
        WordItem("ka", "蚊", 1, CandidateSource::CloudSuggestion),
        WordItem("ka", "科", 100, CandidateSource::Database),
    };

    FanyImeIpc::NormalizeMixedCandidateOrder(items, 2);
    REQUIRE_EQ(items[0].word, std::string("か"));
    REQUIRE_EQ(items[1].word, std::string("カ"));
    REQUIRE_EQ(items[2].source, CandidateSource::CloudSuggestion);
}

TEST_CASE(EngineShuangpinAiCandidateConsumesFullRawInput)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "geziaa");

    const auto transition = session.advance_composition_after_selection("geziaa", "鸽子啊", "ge'zi'a");
    REQUIRE(!transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("geziaa"));
}

TEST_CASE(EngineShuangpinSessionContinuesCompositionWithSingleHelpcode)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xitelea");

    const auto transition = session.advance_composition_after_selection("xi", "西", "xi");
    REQUIRE(transition.continues_composition);
    // The active helpcode is not part of what the selection consumed.
    REQUIRE_EQ(transition.consumed_raw_input_with_cases, std::string("xi"));
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("tele"));
}

TEST_CASE(EngineShuangpinUppercaseSingleHelpcodePrefersSecondCodeMatches)
{
    ScopedHelpcodesEnabled helpcodes;
    REQUIRE(HelpcodeUtils::select_helpcode_schema("lantian"));
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "nid");
    session.reset_state();
    InputLetters(session, "niD");

    const auto &candidates = session.get_candidates();
    const auto index_of = [&](const std::string &word) {
        const auto found = std::find_if(candidates.begin(), candidates.end(),
                                        [&](const IInputSession::WordItem &item) { return item.word == word; });
        return static_cast<size_t>(std::distance(candidates.begin(), found));
    };

    const size_t ni = index_of("泥");
    const size_t ni_second_code = index_of("溺");
    const size_t ni_other_second_code = index_of("腻");
    REQUIRE(ni < candidates.size());
    REQUIRE(ni_second_code < candidates.size());
    REQUIRE(ni_other_second_code < candidates.size());
    REQUIRE(ni_second_code < ni);
    REQUIRE(ni_other_second_code < ni);
}

TEST_CASE(EngineShuangpinSessionContinuesCompositionWithDoubleHelpcode)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xiteleaA");

    const auto transition = session.advance_composition_after_selection("xi", "西", "xi");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("tele"));
}

TEST_CASE(EngineShuangpinDoubleHelpcodesAreDisplayedAsOneSegment)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "yakP");

    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("ya'kP"));
}

TEST_CASE(EngineShuangpinSessionExposesBothPreeditForms)
{
    // 外观里的「双拼显示全拼」要同时拿到原串切分和全拼切分，不能受 shuangpin_preedit_mode 左右。
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "nihc");

    const auto forms = session.get_shuangpin_preedit_forms();
    REQUIRE_EQ(forms.raw, std::string("ni'hc"));
    REQUIRE_EQ(forms.quanpin, std::string("ni'hao"));

    EngineInputSession quanpin(SchemeType::Quanpin);
    InputLetters(quanpin, "nihao");
    REQUIRE(quanpin.get_shuangpin_preedit_forms().quanpin.empty());
}

TEST_CASE(EngineShuangpinSessionCloudQueryMatchesLegacyTiming)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);

    InputLetters(session, "xi");
    auto state = session.get_cloud_query_state();
    REQUIRE(state.should_query);

    session.reset_state();
    InputLetters(session, "xia");
    state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);

    session.reset_state();
    InputLetters(session, "xiA");
    state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
    REQUIRE_EQ(state.cache_key, std::string("xi"));

    session.reset_state();
    InputLetters(session, "xI");
    state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
}

TEST_CASE(EngineShuangpinSessionCloudQueryDoesNotTriggerWhenHelpcodesApply)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);

    InputLetters(session, "xitelea");
    auto state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
    REQUIRE_EQ(state.cache_key, std::string("xitele"));

    session.reset_state();
    InputLetters(session, "xiteleaA");
    state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
    REQUIRE_EQ(state.cache_key, std::string("xitele"));
}

TEST_CASE(EngineShuangpinSessionCloudCommitUsesRawShuangpinSequence)
{
    EngineInputSession session(SchemeType::Shuangpin);

    InputLetters(session, "vh");
    const auto state = session.get_cloud_query_state();

    REQUIRE(state.should_query);
    REQUIRE_EQ(state.query_text, std::string("zhang"));
    REQUIRE_EQ(state.cache_key, std::string("vh"));
    REQUIRE_EQ(state.committed_pinyin, std::string("vh"));
}

TEST_CASE(EngineShuangpinSessionCloudQueryUsesGoogleSpellingForU)
{
    EngineInputSession session(SchemeType::Shuangpin);

    // 小鹤的 nt 转成词库那侧的 canonical 写法是 nve，但云输入和本地 Google 解码器
    // 的音节表里只有 nue：nve'dai'dong'wu 会被它们拆成 nv + e，「虐待动物」变成
    // 「女蛾黛动物」。送出去的那一份必须是 nue'dai'dong'wu，撇号照旧带上。
    InputLetters(session, "ntdddswu");
    const auto state = session.get_cloud_query_state();

    REQUIRE(state.should_query);
    REQUIRE_EQ(state.query_text, std::string("nue'dai'dong'wu"));
    REQUIRE_EQ(state.cache_key, std::string("ntdddswu"));
}

TEST_CASE(EngineShuangpinSessionStoresMultiSyllableDynamicPhrase)
{
    EngineInputSession session(SchemeType::Shuangpin);

    // Cloud and AI candidates are committed with their raw shuangpin sequence.
    // "vsgo" must retain the converted boundary "zhong'guo" before entering
    // the strict canonical-pinyin storage path. "中国" already exists in the
    // shipped dictionary, so this verifies the route without mutating user data.
    REQUIRE_EQ(session.store_user_phrase("vsgo", "中国"), 0);
}

TEST_CASE(EngineQuanpinSessionCloudQueryDoesNotTriggerWhenHelpcodesApply)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Quanpin);

    InputLetters(session, "xiteleA");
    auto state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
    REQUIRE_EQ(state.cache_key, std::string("xitele"));

    session.reset_state();
    InputLetters(session, "xiteleAA");
    state = session.get_cloud_query_state();
    REQUIRE(!state.should_query);
    REQUIRE_EQ(state.cache_key, std::string("xitele"));

    session.reset_state();
    InputLetters(session, "xitelR");
    state = session.get_cloud_query_state();
    REQUIRE(state.should_query);
}

TEST_CASE(EngineQuanpinSessionContinuesCompositionForCreatingWord)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "xitele");

    const auto transition = session.advance_composition_after_selection("xi", "西", "xi");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(transition.consumed_raw_input_with_cases, std::string("xi"));
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("tele"));
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("te'le"));
}

TEST_CASE(EngineQuanpinSessionCompletesCreatingWordProgress)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "xitele");

    const auto first_transition = session.advance_composition_after_selection("xi", "西", "xi");
    const auto first_progress = session.update_creating_word_progress("", "", "西", first_transition);
    REQUIRE(!first_progress.completed);
    REQUIRE_EQ(first_progress.pinyin, std::string("xi"));
    REQUIRE_EQ(first_progress.word, std::string("西"));
    REQUIRE_EQ(first_progress.preedit, std::string("西te'le"));

    const auto second_transition = session.advance_composition_after_selection("te'le", "特乐", "te'le");
    REQUIRE(!second_transition.continues_composition);
    const auto second_progress =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "特乐", second_transition);
    REQUIRE(second_progress.completed);
    REQUIRE(second_progress.can_store);
    REQUIRE_EQ(second_progress.pinyin, std::string("xi'te'le"));
    REQUIRE_EQ(second_progress.word, std::string("西特乐"));
}

TEST_CASE(EngineQuanpinAbbreviationsContinueAndCreateWithCanonicalPinyin)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "zgrm");

    const auto first = session.advance_composition_after_selection("z'g", "中国", "zhong'guo");
    REQUIRE(first.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("rm"));
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("r'm"));

    const auto first_progress = session.update_creating_word_progress("", "", "中国", first);
    REQUIRE(!first_progress.completed);
    REQUIRE_EQ(first_progress.pinyin, std::string("zhong'guo"));
    REQUIRE_EQ(first_progress.word, std::string("中国"));

    const auto second = session.advance_composition_after_selection("r'm", "人民", "ren'min");
    REQUIRE(!second.continues_composition);
    const auto completed =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "人民", second);
    REQUIRE(completed.completed);
    REQUIRE(completed.can_store);
    REQUIRE_EQ(completed.pinyin, std::string("zhong'guo'ren'min"));
    REQUIRE_EQ(completed.word, std::string("中国人民"));
}

TEST_CASE(EngineQuanpinAbbreviationCandidatesRetainDatabaseCanonicalPinyin)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "zgrm");

    const auto &candidates = session.get_candidates();
    const auto candidate = std::find_if(candidates.begin(), candidates.end(), [](const IInputSession::WordItem &item) {
        return item.source == CandidateSource::Database && item.pinyin != item.canonical_pinyin;
    });
    REQUIRE(candidate != candidates.end());
    REQUIRE(!candidate->canonical_pinyin.empty());
    REQUIRE_EQ(quanpin::split_segments(candidate->canonical_pinyin).size(),
               HelpcodeUtils::count_han_chars(candidate->word));
}

TEST_CASE(EngineQuanpinSelectionPreservesManualSeparatorsInRemainingInput)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "zgrm'gh");

    const auto first = session.advance_composition_after_selection("z'g", "中国", "zhong'guo");
    REQUIRE(first.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("rm'gh"));
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("rm'gh"));

    const auto second = session.advance_composition_after_selection("r'm", "人民", "ren'min");
    REQUIRE(second.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("gh"));
}

TEST_CASE(EngineQuanpinSelectionConsumesOnlyTheLeadingManualBoundary)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "zg'rm'gh");

    const auto transition = session.advance_composition_after_selection("z'g", "中国", "zhong'guo");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("rm'gh"));
}

TEST_CASE(EngineShuangpinIncompleteManualSegmentsContinueCreatingWord)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputSequence(session, "v'x'r'm");

    const auto first = session.advance_composition_after_selection("v", "中", "zhong");
    REQUIRE(first.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("x'r'm"));

    const auto first_progress = session.update_creating_word_progress("", "", "中", first);
    REQUIRE(!first_progress.completed);
    REQUIRE_EQ(first_progress.pinyin, std::string("zhong"));
    REQUIRE_EQ(first_progress.word, std::string("中"));

    const auto second = session.advance_composition_after_selection("x", "西", "xi");
    REQUIRE(second.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("r'm"));
    const auto second_progress =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "西", second);

    const auto third = session.advance_composition_after_selection("r", "人", "ren");
    REQUIRE(third.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("m"));
    const auto third_progress =
        session.update_creating_word_progress(second_progress.pinyin, second_progress.word, "人", third);

    const auto fourth = session.advance_composition_after_selection("m", "民", "min");
    REQUIRE(!fourth.continues_composition);
    const auto completed =
        session.update_creating_word_progress(third_progress.pinyin, third_progress.word, "民", fourth);
    REQUIRE(completed.completed);
    REQUIRE(completed.can_store);
    REQUIRE_EQ(completed.pinyin, std::string("zhong'xi'ren'min"));
    REQUIRE_EQ(completed.word, std::string("中西人民"));
}

TEST_CASE(EngineShuangpinWholeSentenceCandidateCompletesCreatingWordWithCanonicalPinyin)
{
    // 小鹤双拼 xi'ni'hc'vs'go：先选「西」，再用整句候选「你好中国」收尾。
    // 整句候选（Google 整句 fallback / lattice 整句）只有带上 canonical quanpin，
    // 造词才能拼出完整读音并落库。
    EngineInputSession session(SchemeType::Shuangpin);
    InputSequence(session, "xi'ni'hc'vs'go");

    const auto first = session.advance_composition_after_selection("xi", "西", "xi");
    REQUIRE(first.continues_composition);
    const auto first_progress = session.update_creating_word_progress("", "", "西", first);
    REQUIRE_EQ(first_progress.pinyin, std::string("xi"));
    REQUIRE_EQ(first_progress.word, std::string("西"));

    // 整句候选提交的是剩余的全部编码。
    const std::string remaining = session.get_pinyin_sequence();
    const auto second = session.advance_composition_after_selection(remaining, "你好中国", "ni'hao'zhong'guo");
    REQUIRE(!second.continues_composition);

    const auto completed =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "你好中国", second);
    REQUIRE(completed.completed);
    REQUIRE(completed.can_store);
    REQUIRE_EQ(completed.pinyin, std::string("xi'ni'hao'zhong'guo"));
    REQUIRE_EQ(completed.word, std::string("西你好中国"));
}

TEST_CASE(EngineShuangpinWholeSentenceCandidateWithoutCanonicalPinyinCannotBeStored)
{
    // 这条记录的是修复前的行为：整句 fallback 候选的 canonical_pinyin 为空时，
    // 前缀 + 整句只能上屏，永远学不到词库里。
    EngineInputSession session(SchemeType::Shuangpin);
    InputSequence(session, "xi'ni'hc'vs'go");

    const auto first = session.advance_composition_after_selection("xi", "西", "xi");
    const auto first_progress = session.update_creating_word_progress("", "", "西", first);

    const std::string remaining = session.get_pinyin_sequence();
    const auto second = session.advance_composition_after_selection(remaining, "你好中国", "");
    const auto completed =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "你好中国", second);
    REQUIRE(completed.completed);
    REQUIRE(!completed.can_store);
    REQUIRE(completed.pinyin.empty());
    REQUIRE_EQ(completed.word, std::string("西你好中国"));
}

TEST_CASE(WholeSentenceCandidatesAlwaysCarryAStoreableCanonicalPinyin)
{
    // 整句候选（lattice 的 Generated、Google 整句的 Fallback）是造词最后一段
    // 最常选中的东西，必须带上完整的 canonical quanpin，否则 update_creating_word_progress
    // 拼不出读音，前缀 + 整句只上屏、学不到词库里。
    // 整句是否产出取决于装了哪套词库/模型，所以这里只校验产出的那些；
    // 「双拼编码能转出完整 quanpin 读音」这一前提则无条件断言，
    // 那正是修复里挂到整句候选上的那个字符串。
    const auto check = [](EngineInputSession &session) {
        for (const auto &item : session.get_candidates())
        {
            if (item.source != CandidateSource::Generated && item.source != CandidateSource::Fallback)
                continue;
            REQUIRE(!item.canonical_pinyin.empty());
            REQUIRE_EQ(quanpin::split_segments(item.canonical_pinyin).size(),
                       HelpcodeUtils::count_han_chars(item.word));
        }
    };

    EngineInputSession shuangpin(SchemeType::Shuangpin);
    InputSequence(shuangpin, "ni'hc'vs'go");
    REQUIRE_EQ(shuangpin.get_quanpin(), std::string("nihaozhongguo"));
    check(shuangpin);

    EngineInputSession quanpin(SchemeType::Quanpin);
    InputSequence(quanpin, "ni'hao'zhong'guo");
    check(quanpin);
}

TEST_CASE(QuanpinGoogleSentenceIsNotRepeatedForShorterPrefixes)
{
    // 前缀查不到词时曾各补一条 Google 整句，长句后面于是缀上「输入长据的是 / 输入长据的 /
    // 输入长据」这样一串越来越短的〔Unigram〕子串。整句联想只对完整输入出一句。
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "shuruchangjudeshihou");

    size_t google_sentences = 0;
    for (const auto &item : session.get_candidates())
    {
        if (item.source != CandidateSource::Fallback || !item.sentence_association)
            continue;
        ++google_sentences;
        REQUIRE_EQ(HelpcodeUtils::count_han_chars(item.word), static_cast<size_t>(7));
    }
    REQUIRE(google_sentences <= 1);
}

TEST_CASE(EngineQuanpinIncompleteUppercaseSuffixIsNotConsumedAsHelpcode)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "zgR");

    const auto transition = session.advance_composition_after_selection("z", "中", "zhong");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("gr"));
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("gR"));
}

TEST_CASE(EngineQuanpinCompleteHelpcodeIsDiscardedButManualRemainderIsPreserved)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "ni'shuo'neNV");

    const auto transition = session.advance_composition_after_selection("ni'shuo", "你说", "ni'shuo");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("ne"));
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("ne"));
}

TEST_CASE(EngineCreatingWordDoesNotStoreWhenAnySelectedPartLacksCanonicalPinyin)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "zgrm");

    const auto first = session.advance_composition_after_selection("z'g", "中国", "");
    REQUIRE(first.continues_composition);
    const auto first_progress = session.update_creating_word_progress("", "", "中国", first);
    REQUIRE(first_progress.pinyin.empty());

    const auto second = session.advance_composition_after_selection("r'm", "人民", "ren'min");
    const auto completed =
        session.update_creating_word_progress(first_progress.pinyin, first_progress.word, "人民", second);
    REQUIRE(completed.completed);
    REQUIRE(!completed.can_store);
    REQUIRE(completed.pinyin.empty());
}

TEST_CASE(EngineQuanpinSessionContinuesCompositionAfterMultiSyllableSelection)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "zhengxianghuafen");

    const auto transition = session.advance_composition_after_selection("zheng'xiang", "正向", "zheng'xiang");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("huafen"));
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("hua'fen"));

    const auto progress = session.update_creating_word_progress("", "", "正向", transition);
    REQUIRE_EQ(progress.pinyin, std::string("zheng'xiang"));
    REQUIRE_EQ(progress.word, std::string("正向"));
    REQUIRE_EQ(progress.preedit, std::string("正向hua'fen"));
}

TEST_CASE(EngineQuanpinSessionContinuesCompositionWithoutRetainingHelpcodes)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "nishuoneNV");

    const auto transition = session.advance_composition_after_selection("ni'shuo", "你说", "ni'shuo");
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("ne"));
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("ne"));
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), std::string("ne"));

    const auto progress = session.update_creating_word_progress("", "", "你说", transition);
    REQUIRE_EQ(progress.pinyin, std::string("ni'shuo"));
    REQUIRE_EQ(progress.word, std::string("你说"));
    REQUIRE_EQ(progress.preedit, std::string("你说ne"));
}

TEST_CASE(EngineShuangpinSessionDynamicCloudCandidateParticipatesInHelpcodesQuery)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xitele");

    const auto state = session.get_cloud_query_state();
    REQUIRE(state.should_query);

    session.cache_dynamic_candidate(state.cache_key, "云词", CandidateSource::CloudSuggestion);
    InputLetters(session, "a");

    const auto &candidates = session.get_candidates();
    const auto found = std::find_if(candidates.begin(), candidates.end(),
                                    [](const IInputSession::WordItem &item) { return item.word == "云词"; });
    REQUIRE(found != candidates.end());
    REQUIRE(found->source == CandidateSource::CloudSuggestion);
}

TEST_CASE(EngineShuangpinSessionDynamicCandidateCacheDedupesRepeatedInserts)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xitele");

    const auto state = session.get_cloud_query_state();
    REQUIRE(state.should_query);

    session.cache_dynamic_candidate(state.cache_key, "云词", CandidateSource::CloudSuggestion);
    session.cache_dynamic_candidate(state.cache_key, "云词", CandidateSource::CloudSuggestion);
    session.cache_dynamic_candidate(state.cache_key, "AI词", CandidateSource::AiSuggestion);
    session.cache_dynamic_candidate(state.cache_key, "AI词", CandidateSource::AiSuggestion);
    session.cache_dynamic_candidate(state.cache_key, "AI词2", CandidateSource::AiSuggestion);

    // Force a fresh query so candidates are rebuilt from the series cache.
    session.handle_key(VK_BACK, 0, 0);
    InputLetters(session, "e");

    const auto &candidates = session.get_candidates();
    const auto cloud_count =
        std::count_if(candidates.begin(), candidates.end(), [](const IInputSession::WordItem &item) {
            return item.source == CandidateSource::CloudSuggestion && item.word == "云词";
        });
    const auto ai_count = std::count_if(candidates.begin(), candidates.end(), [](const IInputSession::WordItem &item) {
        return item.source == CandidateSource::AiSuggestion;
    });
    const auto ai_latest = std::count_if(candidates.begin(), candidates.end(), [](const IInputSession::WordItem &item) {
        return item.source == CandidateSource::AiSuggestion && item.word == "AI词2";
    });
    const auto ai_stale = std::count_if(candidates.begin(), candidates.end(), [](const IInputSession::WordItem &item) {
        return item.source == CandidateSource::AiSuggestion && item.word == "AI词";
    });

    REQUIRE_EQ(cloud_count, 1);
    REQUIRE_EQ(ai_count, 1);
    REQUIRE_EQ(ai_latest, 1);
    REQUIRE_EQ(ai_stale, 0);
}

TEST_CASE(EngineQuanpinSessionDynamicCloudCandidateParticipatesInHelpcodesQuery)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "xitele");

    const auto state = session.get_cloud_query_state();
    REQUIRE(state.should_query);

    session.cache_dynamic_candidate(state.cache_key, "云词", CandidateSource::CloudSuggestion);
    InputLetters(session, "A");

    const auto &candidates = session.get_candidates();
    const auto found = std::find_if(candidates.begin(), candidates.end(),
                                    [](const IInputSession::WordItem &item) { return item.word == "云词"; });
    REQUIRE(found != candidates.end());
    REQUIRE(found->source == CandidateSource::CloudSuggestion);
}

TEST_CASE(EngineShuangpinSessionHasActiveHelpcodeTracksCloudQueryGate)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "xitele");

    REQUIRE(session.is_all_complete_pure_pinyin());
    REQUIRE(!session.has_active_helpcode());
    REQUIRE(session.get_cloud_query_state().should_query);

    InputLetters(session, "a");

    REQUIRE(session.is_all_complete_pure_pinyin());
    REQUIRE(session.has_active_helpcode());
    REQUIRE(!session.get_cloud_query_state().should_query);
}

TEST_CASE(EngineQuanpinSessionHasActiveHelpcodeTracksCloudQueryGate)
{
    ScopedHelpcodesEnabled helpcodes;
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "xitele");

    REQUIRE(session.is_all_complete_pure_pinyin());
    REQUIRE(!session.has_active_helpcode());
    REQUIRE(session.get_cloud_query_state().should_query);

    InputLetters(session, "A");

    REQUIRE(session.is_all_complete_pure_pinyin());
    REQUIRE(session.has_active_helpcode());
    REQUIRE(!session.get_cloud_query_state().should_query);
}

TEST_CASE(EngineSessionsDistinguishCompletePinyinFromPartialInput)
{
    // CurrentEnglishPlacement 用这个判据决定精确英文命中时要不要隐藏整句猜测：markdown 这类简拼/不完整
    // 输入不是完整拼音，banana 这类整串都是完整音节的是。
    EngineInputSession quanpin_markdown(SchemeType::Quanpin);
    InputLetters(quanpin_markdown, "markdown");
    REQUIRE(!quanpin_markdown.is_all_complete_pure_pinyin());

    EngineInputSession quanpin_banana(SchemeType::Quanpin);
    InputLetters(quanpin_banana, "banana");
    REQUIRE(quanpin_banana.is_all_complete_pure_pinyin());

    // 双拼同样按音节判定，不按「两键一个音节」一律放行：banana 在默认小鹤方案下切成 ba'na'na，判为完整；
    // markdown 的 rk/ow/wn 都解不出音节，贪心切分里留下单字母段（ma'r'kai'o'w'n），判为不完整。
    EngineInputSession shuangpin_banana(SchemeType::Shuangpin);
    InputLetters(shuangpin_banana, "banana");
    REQUIRE(shuangpin_banana.is_all_complete_pure_pinyin());

    EngineInputSession shuangpin_markdown(SchemeType::Shuangpin);
    InputLetters(shuangpin_markdown, "markdown");
    REQUIRE(!shuangpin_markdown.is_all_complete_pure_pinyin());
}

TEST_CASE(EngineShuangpinSessionUsesZiranmaProfileEndToEnd)
{
    EngineInputSession session(SchemeType::Shuangpin, GetZiranmaShuangpinProfile());

    InputLetters(session, "xd");
    const auto state = session.get_cloud_query_state();

    REQUIRE(state.should_query);
    REQUIRE_EQ(state.query_text, std::string("xiang"));
    REQUIRE_EQ(session.get_quanpin(), std::string("xiang"));
}

TEST_CASE(LegacyShuangpinDictionaryUsesZiranmaProfile)
{
    ShuangpinDictionary dictionary(GetZiranmaShuangpinProfile());
    dictionary.handleVkCode('X', 0, L'x');
    dictionary.handleVkCode('D', 0, L'd');

    REQUIRE_EQ(dictionary.get_quanpin(), std::string("xiang"));
}

TEST_CASE(EngineShuangpinInitialVQueriesZhCandidatesAndExpands)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputLetters(session, "v");

    const auto &initial_candidates = session.get_candidates();
    REQUIRE_EQ(initial_candidates.size(), static_cast<std::size_t>(24));
    REQUIRE(std::all_of(initial_candidates.begin(), initial_candidates.end(), [](const IInputSession::WordItem &item) {
        return item.pinyin == "v" && item.canonical_pinyin.rfind("zh", 0) == 0;
    }));
    const auto initial_count = initial_candidates.size();

    REQUIRE(session.can_expand_initial_candidates());
    REQUIRE(session.expand_initial_candidates());
    REQUIRE(!session.can_expand_initial_candidates());
    const auto &expanded_candidates = session.get_candidates();
    REQUIRE(expanded_candidates.size() > initial_count);
    REQUIRE(
        std::all_of(expanded_candidates.begin(), expanded_candidates.end(), [](const IInputSession::WordItem &item) {
            return item.pinyin == "v" && item.canonical_pinyin.rfind("zh", 0) == 0;
        }));
}

TEST_CASE(EngineQuanpinInitialCandidatesStartLimitedAndExpand)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "z");

    const auto &initial_candidates = session.get_candidates();
    REQUIRE_EQ(initial_candidates.size(), static_cast<std::size_t>(24));
    REQUIRE(std::all_of(initial_candidates.begin(), initial_candidates.end(),
                        [](const IInputSession::WordItem &item) { return item.pinyin.rfind("z", 0) == 0; }));
    const auto initial_count = initial_candidates.size();

    REQUIRE(session.can_expand_initial_candidates());
    REQUIRE(session.expand_initial_candidates());
    // 展开过一次就到底了：候选窗满页末页的下一页箭头靠这个置灰。
    REQUIRE(!session.can_expand_initial_candidates());
    REQUIRE(!session.expand_initial_candidates());
    const auto &expanded_candidates = session.get_candidates();
    REQUIRE(expanded_candidates.size() > initial_count);
}

TEST_CASE(EngineQuanpinFullSyllableCandidatesCannotExpand)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "nihao");

    REQUIRE(!session.get_candidates().empty());
    REQUIRE(!session.can_expand_initial_candidates());
    REQUIRE(!session.expand_initial_candidates());
}

TEST_CASE(EngineQuanpinSegmentedInitialCandidatesExpandInPlace)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputSequence(session, "l'shi");

    const auto count_initials = [](const std::vector<IInputSession::WordItem> &items) {
        return std::count_if(items.begin(), items.end(), [](const IInputSession::WordItem &item) {
            return item.source == CandidateSource::Database && item.pinyin == "l";
        });
    };
    const auto count_other_candidates = [](const std::vector<IInputSession::WordItem> &items) {
        return std::count_if(items.begin(), items.end(), [](const IInputSession::WordItem &item) {
            return item.source != CandidateSource::Database || item.pinyin != "l";
        });
    };

    const auto initial_candidates = session.get_candidates();
    REQUIRE_EQ(count_initials(initial_candidates), 24);
    const auto other_count = count_other_candidates(initial_candidates);

    REQUIRE(session.expand_initial_candidates());
    const auto &expanded_candidates = session.get_candidates();
    REQUIRE(count_initials(expanded_candidates) > 24);
    REQUIRE_EQ(count_other_candidates(expanded_candidates), other_count);
}

TEST_CASE(EngineShuangpinSegmentedInitialCandidatesExpandInPlace)
{
    EngineInputSession session(SchemeType::Shuangpin);
    InputSequence(session, "v'ui");

    const auto count_initials = [](const std::vector<IInputSession::WordItem> &items) {
        return std::count_if(items.begin(), items.end(), [](const IInputSession::WordItem &item) {
            return item.source == CandidateSource::Database && item.pinyin == "v";
        });
    };
    const auto count_other_candidates = [](const std::vector<IInputSession::WordItem> &items) {
        return std::count_if(items.begin(), items.end(), [](const IInputSession::WordItem &item) {
            return item.source != CandidateSource::Database || item.pinyin != "v";
        });
    };

    const auto initial_candidates = session.get_candidates();
    REQUIRE_EQ(count_initials(initial_candidates), 24);
    const auto other_count = count_other_candidates(initial_candidates);

    REQUIRE(session.expand_initial_candidates());
    const auto &expanded_candidates = session.get_candidates();
    REQUIRE(count_initials(expanded_candidates) > 24);
    REQUIRE_EQ(count_other_candidates(expanded_candidates), other_count);
}

TEST_CASE(EngineSessionsKeepHelpcodeFilteringAndAnnotationsTogether)
{
    // The integration runner supplies an isolated config and the locked release dictionaries.
    InitImeConfig();
    struct RestoreConfiguration
    {
        std::string quanpin = GetConfiguredQuanpinHelpcodeSchema();
        std::string shuangpin = GetConfiguredShuangpinHelpcodeSchema();
        bool quanpin_enabled = GetConfiguredQuanpinHelpcodeEnabled();
        bool shuangpin_enabled = GetConfiguredShuangpinHelpcodeEnabled();
        ~RestoreConfiguration()
        {
            SetConfiguredQuanpinHelpcodeSchema(quanpin);
            SetConfiguredShuangpinHelpcodeSchema(shuangpin);
            SetConfiguredQuanpinHelpcodeEnabled(quanpin_enabled);
            SetConfiguredShuangpinHelpcodeEnabled(shuangpin_enabled);
        }
    } restore;
    REQUIRE(SetConfiguredQuanpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredQuanpinHelpcodeSchema("lantian"));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));

    EngineInputSession quanpin(SchemeType::Quanpin);
    EngineInputSession shuangpin(SchemeType::Shuangpin);
    REQUIRE_EQ(quanpin.get_helpcode_annotation("你", true), std::string("(RX)"));
    REQUIRE_EQ(shuangpin.get_helpcode_annotation("你", false), std::string("(rE)"));

    InputLetters(quanpin, "niRX");
    REQUIRE(!quanpin.get_candidates().empty());
    REQUIRE(std::any_of(quanpin.get_candidates().begin(), quanpin.get_candidates().end(),
                        [](const auto &item) { return item.word == "你"; }));
    InputLetters(shuangpin, "ni");
    shuangpin.recompute_candidates();
    quanpin.recompute_candidates();
    REQUIRE_EQ(quanpin.get_helpcode_annotation("你", true), std::string("(RX)"));
    REQUIRE_EQ(shuangpin.get_helpcode_annotation("你", false), std::string("(rE)"));
    REQUIRE(std::any_of(quanpin.get_candidates().begin(), quanpin.get_candidates().end(),
                        [](const auto &item) { return item.word == "你"; }));

    // A settings change is adopted by the next refresh, including candidate annotations.
    REQUIRE(SetConfiguredQuanpinHelpcodeSchema("ziranma"));
    quanpin.reset_state();
    InputLetters(quanpin, "niRE");
    REQUIRE_EQ(quanpin.get_helpcode_annotation("你", true), std::string("(RE)"));
    REQUIRE(std::any_of(quanpin.get_candidates().begin(), quanpin.get_candidates().end(),
                        [](const auto &item) { return item.word == "你"; }));
    REQUIRE_EQ(shuangpin.get_helpcode_annotation("你", false), std::string("(rE)"));
    quanpin.switch_scheme(SchemeType::Shuangpin);
    REQUIRE_EQ(quanpin.get_helpcode_annotation("你", false), std::string("(rE)"));
}

TEST_CASE(SegmentBoundariesFollowTheDisplayedQuanpinSyllables)
{
    EngineInputSession session(SchemeType::Quanpin);
    InputLetters(session, "nihaoma");
    REQUIRE_EQ(session.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 5, 7}));

    // Manual delimiters are boundaries too, and every offset indexes the raw
    // spelling (case included) rather than the displayed segmentation.
    EngineInputSession delimited(SchemeType::Quanpin);
    InputSequence(delimited, "ni'hao");
    REQUIRE_EQ(delimited.segment_raw_boundaries(), std::vector<std::size_t>({0, 3, 6}));

    EngineInputSession cased(SchemeType::Quanpin);
    InputLetters(cased, "NiHaoMa");
    REQUIRE_EQ(cased.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 5, 7}));

    // With autocorrection off (the default) the alias layer no longer rewrites
    // the letters, so the display is the literal greedy cut ("sa'h'n'g") and
    // every greedy unit is its own boundary. (The correction-on display that
    // collapses to one unit is covered by the engine-level autocorrect tests.)
    EngineInputSession corrected(SchemeType::Quanpin);
    InputLetters(corrected, "sahng");
    REQUIRE_EQ(corrected.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 3, 4, 5}));

    EngineInputSession partial(SchemeType::Quanpin);
    InputLetters(partial, "nih");
    REQUIRE_EQ(partial.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 3}));

    EngineInputSession empty(SchemeType::Quanpin);
    REQUIRE(empty.segment_raw_boundaries().empty());
}

TEST_CASE(SegmentBoundariesFollowShuangpinSyllableSegmentation)
{
    EngineInputSession xiaohe(SchemeType::Shuangpin);
    InputLetters(xiaohe, "nihaoma");
    REQUIRE_EQ(xiaohe.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 4, 5, 7}));

    // One complete syllable is one unit.
    EngineInputSession single(SchemeType::Shuangpin);
    InputLetters(single, "ni");
    REQUIRE_EQ(single.segment_raw_boundaries(), std::vector<std::size_t>({0, 2}));

    // The Microsoft ';' final key belongs to the syllable that consumes it.
    EngineInputSession microsoft(SchemeType::Shuangpin, GetMicrosoftShuangpinProfile());
    InputLetters(microsoft, "b");
    microsoft.handle_key(VK_OEM_1, 0, L';');
    InputLetters(microsoft, "ni");
    REQUIRE_EQ(microsoft.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 4}));

    // Same ';' final after several syllables: 你好病 = ni | hk | b; in the
    // Microsoft layout (ao sits on 'k'), so the last unit spans 'b' and ';'.
    EngineInputSession microsoft_long(SchemeType::Shuangpin, GetMicrosoftShuangpinProfile());
    InputLetters(microsoft_long, "nihkb");
    microsoft_long.handle_key(VK_OEM_1, 0, L';');
    REQUIRE_EQ(microsoft_long.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 4, 6}));

    // Greedy longest-pair parsing is the contract: 'cb' is a valid Microsoft
    // code (cou), so it wins over pairing 'b' with the trailing ';'. The
    // preedit shows the same cut, and the deletion follows the preedit.
    EngineInputSession microsoft_greedy(SchemeType::Shuangpin, GetMicrosoftShuangpinProfile());
    InputLetters(microsoft_greedy, "nihcb");
    microsoft_greedy.handle_key(VK_OEM_1, 0, L';');
    REQUIRE_EQ(microsoft_greedy.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 3, 5, 6}));
}

TEST_CASE(UnitlessSchemesReportNoSegmentBoundaries)
{
    EngineInputSession wubi(SchemeType::Wubi);
    InputLetters(wubi, "nihao");
    REQUIRE(wubi.segment_raw_boundaries().empty());

    EngineInputSession japanese(SchemeType::JapaneseRomaji);
    InputLetters(japanese, "nihao");
    REQUIRE(japanese.segment_raw_boundaries().empty());
}

TEST_CASE(SegmentBoundariesKeepHelpcodeAndJianpinTailAsTheirOwnUnits)
{
    // The deletion follows the preedit, so the correction switches decide what
    // the preedit looks like. Keep them off here so the test pins the plain
    // syllable separators instead of the developer's own configuration.
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredBool(BoolConfig::AutocorrectTransposition, false));
    REQUIRE(SetConfiguredBool(BoolConfig::AutocorrectNeighbor, false));
    InitImeConfig();
    REQUIRE(!GetConfiguredQuanpinAutocorrectTransposition());
    REQUIRE(!GetConfiguredQuanpinAutocorrectNeighbor());

    // A single trailing helpcode is one editable unit of its own, exactly as the
    // preedit draws the separator before it.
    EngineInputSession helpcode(SchemeType::Quanpin);
    InputLetters(helpcode, "nihao");
    InputLetters(helpcode, "V");
    REQUIRE_EQ(helpcode.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 5, 6}));

    // A jianpin tail after a complete syllable stays a unit of its own so only
    // the tail is deleted.
    EngineInputSession jianpin(SchemeType::Quanpin);
    InputLetters(jianpin, "zheg");
    REQUIRE_EQ(jianpin.segment_raw_boundaries(), std::vector<std::size_t>({0, 3, 4}));
}

TEST_CASE(SegmentBoundariesKeepShuangpinHelpcodeBlocksAsTheirOwnUnits)
{
    // Ctrl+Backspace / Ctrl+方向在辅助码串上也按单元走：每个音节和挂在它后面的辅码段各算一个单元。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));

    const auto apply = [](EngineInputSession &session, const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };

    // 句中辅助码：ba`f | wo | kj | ui`d | le。
    EngineInputSession mid_sentence(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    apply(mid_sentence, "ba`fwokjui`dle");
    REQUIRE_EQ(mid_sentence.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 4, 6, 8, 10, 12, 14}));

    // 手动分隔符跟在辅码段后面：边界落在下一个音节的首字母上，删掉前一段后不会留下空段。
    EngineInputSession delimited(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    apply(delimited, "ba`f'wo");
    REQUIRE_EQ(delimited.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 5, 7}));

    // 直接辅助码：三码 uiX 拆成 ui | X 两个单元（石狮 = uiX uiY）。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    EngineInputSession direct(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    const auto first_code = [&direct](const std::string &hanzi) {
        const std::string annotation = direct.get_helpcode_annotation(hanzi, false);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };
    const char stone = first_code("石");
    const char lion = first_code("狮");
    REQUIRE(stone != '\0' && lion != '\0');
    apply(direct, std::string("ui") + stone + "ui" + lion);
    REQUIRE_EQ(direct.segment_raw_boundaries(), std::vector<std::size_t>({0, 2, 3, 5, 6}));
}

TEST_CASE(EngineShuangpinDirectHelpcodeDecodesWithoutGuideKey)
{
    // 直接辅助码（万象式）走 Server 的真实路径：整串写回会话再重算，真实词库、词格与 Google 整句都开着。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));
    REQUIRE(SetConfiguredBool(BoolConfig::SentenceWordlattice, true));
    REQUIRE(SetConfiguredBool(BoolConfig::SentenceGoogle, true));
    const bool shuangpin_active = GetConfiguredInputScheme() == SchemeType::Shuangpin;
    REQUIRE_EQ(FormatDirectHelpcodeWorkerPayload(), std::wstring(shuangpin_active ? L"1" : L"0"));
    // 直接辅助码接管辅码：句中辅助码的触发键跟着失效，TSF 收到的载荷也是 "0"。
    REQUIRE(!IsConfiguredMidSentenceHelpcodeTrigger(L'`'));
    REQUIRE_EQ(FormatMidSentenceHelpcodeWorkerPayload(), std::wstring(L"0"));

    EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    const auto first_code = [&session](const std::string &hanzi) {
        const std::string annotation = session.get_helpcode_annotation(hanzi, false);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };
    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    const char stone = first_code("石");
    const char lion = first_code("狮");
    REQUIRE(stone != '\0' && lion != '\0');

    // 小鹤 shi = ui：三码不要引导键，uiX uiY 直接解成 石狮。
    const std::string typed = std::string("ui") + stone + "ui" + lion;
    apply(typed);
    const auto &candidates = session.get_candidates();
    REQUIRE(std::any_of(candidates.begin(), candidates.end(), [](const auto &item) { return item.word == "石狮"; }));
    REQUIRE(!candidates.empty() && first_code(HelpcodeUtils::get_first_han_char(candidates.front().word)) == stone);
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), typed);

    // 四码后的 / 只在「两键 + 两码」之后收。
    apply("uiab");
    REQUIRE(session.accepts_direct_helpcode_slash(4));
    REQUIRE(!session.accepts_direct_helpcode_slash(3));
    // 四码标记至少留一个；只留大写时 / 不再收，TSF 收到 "2"。
    REQUIRE(!SetConfiguredShuangpinDirectHelpcodeSlash(false));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeUppercase(true));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeSlash(false));
    REQUIRE(!session.accepts_direct_helpcode_slash(4));
    REQUIRE_EQ(FormatDirectHelpcodeWorkerPayload(), std::wstring(shuangpin_active ? L"2" : L"0"));
    REQUIRE(!SetConfiguredShuangpinDirectHelpcodeUppercase(false));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeSlash(true));
    REQUIRE(session.accepts_direct_helpcode_slash(4));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(!session.accepts_direct_helpcode_slash(4));
    REQUIRE_EQ(FormatDirectHelpcodeWorkerPayload(), std::wstring(L"0"));
}

TEST_CASE(EngineShuangpinDirectHelpcodeEndTriggerRewritesToPlainShuangpin)
{
    // 直接辅助码下用 ; 进入末尾辅助码：Server 先问会话能不能改写，再把整串换成「纯双拼 + 末尾段」交回会话。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredInputScheme("shuangpin"));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));
    // 开关默认关：TSF 收到 "0"，会话也不改写。
    REQUIRE(!GetConfiguredShuangpinDirectHelpcodeEndTrigger());
    REQUIRE_EQ(FormatDirectHelpcodeEndTriggerWorkerPayload(), std::wstring(L"0"));

    EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    const auto first_code = [&session](const std::string &hanzi) {
        const std::string annotation = session.get_helpcode_annotation(hanzi, false);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };
    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    const auto has_word = [&session](const char *word) {
        const auto &candidates = session.get_candidates();
        return std::any_of(candidates.begin(), candidates.end(),
                           [word](const auto &item) { return item.word == word; });
    };
    const char stone = first_code("石");
    const char lion = first_code("狮");
    REQUIRE(stone != '\0' && lion != '\0');

    // 小鹤 shi = ui：uiX uiY 按直接辅助码切成 uiX'uiY（石狮）。
    const std::string typed = std::string("ui") + stone + "ui" + lion;
    apply(typed);
    REQUIRE(!session.direct_helpcode_end_trigger_prefix(typed).has_value());

    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEndTrigger(true));
    // 引导键来自末尾辅助码的触发键设置：出厂只勾了分号（位 2）；再勾上反引号（位 1）。大写字母不算。
    REQUIRE_EQ(FormatDirectHelpcodeEndTriggerWorkerPayload(), std::wstring(L"2"));
    REQUIRE(IsConfiguredDirectHelpcodeEndTriggerKey(L';') && !IsConfiguredDirectHelpcodeEndTriggerKey(L'`'));
    REQUIRE(SetConfiguredShuangpinHelpcodeTriggerBacktick(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeTriggerUppercase(true));
    REQUIRE_EQ(FormatDirectHelpcodeEndTriggerWorkerPayload(), std::wstring(L"3"));
    REQUIRE(IsConfiguredDirectHelpcodeEndTriggerKey(L'`'));
    apply(typed);
    // 每个音节上的辅码删掉，剩下纯双拼；本来就不带辅码的原样返回。
    REQUIRE_EQ(session.direct_helpcode_end_trigger_prefix(typed).value_or("?"), std::string("uiui"));
    REQUIRE_EQ(session.direct_helpcode_end_trigger_prefix("uiui").value_or("?"), std::string("uiui"));
    // 半个音节、已经有末尾段、大写开头（特殊模式）、光标前不是字母或 / 的都不收。
    REQUIRE(!session.direct_helpcode_end_trigger_prefix("u").has_value());
    REQUIRE(!session.direct_helpcode_end_trigger_prefix("uiui|").has_value());
    REQUIRE(!session.direct_helpcode_end_trigger_prefix("Uiui").has_value());
    REQUIRE(!session.direct_helpcode_end_trigger_prefix("uiui'").has_value());

    // 改写后的整串：末尾段不再交给直接辅助码的解析器，前面按纯双拼出候选，末尾段的码按末尾辅助码筛。
    apply("uiui|");
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("uiui|"));
    REQUIRE(has_word("石狮"));
    apply(std::string("uiui|") + stone);
    const auto &reordered = session.get_candidates();
    REQUIRE(!reordered.empty());
    const std::string &front = reordered.front().word;
    REQUIRE(first_code(HelpcodeUtils::get_first_han_char(front)) == stone ||
            first_code(HelpcodeUtils::get_last_han_char(front)) == stone);
    // 两码筛：多字词的首字第一码、末字第一码分别对上。
    apply(std::string("uiui|") + stone + lion);
    REQUIRE(has_word("石狮"));
    for (const auto &item : session.get_candidates())
    {
        if (item.source != CandidateSource::Database || HelpcodeUtils::count_han_chars(item.word) < 2)
            continue;
        REQUIRE(first_code(HelpcodeUtils::get_first_han_char(item.word)) == stone);
        REQUIRE(first_code(HelpcodeUtils::get_last_han_char(item.word)) == lion);
    }

    // 直接辅助码关掉时开关也跟着不生效。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE_EQ(FormatDirectHelpcodeEndTriggerWorkerPayload(), std::wstring(L"0"));
    apply(typed);
    REQUIRE(!session.direct_helpcode_end_trigger_prefix(typed).has_value());
}

TEST_CASE(EnginePagingHelpcodeShuangpinCoexistsWithEveryTrigger)
{
    // 翻页键触发辅助码与末尾辅助码（紧跟、引导键）、句中辅助码、万象式直接辅助码都能同时开着：Server 问会话翻页后的
    // 字母要接在哪个串后面，写进去的末尾段按末尾辅助码筛，选词时整段消耗。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredInputScheme("shuangpin"));
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("xiaohe"));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(false));

    EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    const auto has_word = [&session](const char *word) {
        const auto &candidates = session.get_candidates();
        return std::any_of(candidates.begin(), candidates.end(),
                           [word](const auto &item) { return item.word == word; });
    };

    // 出厂全关：TSF 收到 "0"，会话也不收。
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(), 0u);
    REQUIRE_EQ(FormatPagingHelpcodeWorkerPayload(), std::wstring(L"0"));
    apply("nihc");
    REQUIRE(!session.paging_helpcode_prefix("nihc").has_value());

    // 每组各自开关，翻页键本身关着的组不生效（[ ] 翻页出厂关）。
    REQUIRE(SetConfiguredPagingHelpcodeGroup(FanyImePagingHelpcode::kPageUpDown, true));
    REQUIRE(SetConfiguredPagingHelpcodeGroup(FanyImePagingHelpcode::kBrackets, true));
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(), FanyImePagingHelpcode::kPageUpDown);
    REQUIRE(IsConfiguredPagingHelpcodeKey(VK_NEXT) && IsConfiguredPagingHelpcodeKey(VK_PRIOR));
    REQUIRE(!IsConfiguredPagingHelpcodeKey(VK_OEM_6) && !IsConfiguredPagingHelpcodeKey(VK_OEM_PLUS));
    REQUIRE(SetConfiguredPagingBracketsEnabled(true));
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(),
               FanyImePagingHelpcode::kPageUpDown | FanyImePagingHelpcode::kBrackets);
    REQUIRE_EQ(FormatPagingHelpcodeWorkerPayload(),
               std::wstring(1, FanyImePagingHelpcode::PayloadFor<wchar_t>(FanyImePagingHelpcode::kPageUpDown |
                                                                          FanyImePagingHelpcode::kBrackets)));

    for (const bool direct : {true, false})
    {
        // 末尾辅助码紧跟式与引导键式。
        REQUIRE(SetConfiguredShuangpinHelpcodeDirect(direct));
        apply("nihc");
        REQUIRE_EQ(session.paging_helpcode_prefix("nihc").value_or("?"), std::string("nihc|"));
        // 半个音节：紧跟式下末尾这一键本来就是单码，挪进末尾段当第一码；引导键式下它是声母，不进辅助码。
        apply("nih");
        if (direct)
            REQUIRE_EQ(session.paging_helpcode_prefix("nih").value_or("?"), std::string("ni|h"));
        else
            REQUIRE(!session.paging_helpcode_prefix("nih").has_value());
        // 末尾已经有一段末尾段：接着敲的是它的第二码，不再开新的一段。
        apply("nihc|f");
        REQUIRE(!session.paging_helpcode_prefix("nihc|f").has_value());

        // 写进来的末尾段在两种方式下都按末尾辅助码筛，选词时整段消耗。
        REQUIRE(has_word("拟"));
        const auto &items = session.get_candidates();
        const auto found = std::find_if(items.begin(), items.end(), [](const auto &item) { return item.word == "拟"; });
        const auto picked = *found;
        const auto transition = session.advance_composition_after_selection(picked.pinyin, picked.word,
                                                                            picked.canonical_pinyin, picked.scheme);
        REQUIRE(transition.continues_composition);
        REQUIRE_EQ(transition.consumed_terminal_helpcode_with_cases, std::string("|f"));
        REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("hc"));
    }

    // 句中辅助码同时开着：前面的句中段照常约束，末尾段接在后面。
    REQUIRE(SetConfiguredShuangpinHelpcodeDirect(false));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    apply("ni`fhc");
    REQUIRE_EQ(session.paging_helpcode_prefix("ni`fhc").value_or("?"), std::string("ni`fhc|"));

    // 万象式直接辅助码：不需要引导键的开关，前面整理成纯双拼再接末尾段；写进来的末尾段不再交给直接辅助码的解析器。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(!GetConfiguredShuangpinDirectHelpcodeEndTrigger());
    REQUIRE(!session.direct_helpcode_end_trigger_prefix("uiui").has_value());
    apply("uiui");
    REQUIRE_EQ(session.paging_helpcode_prefix("uiui").value_or("?"), std::string("uiui|"));
    apply("u");
    REQUIRE(!session.paging_helpcode_prefix("u").has_value());
    apply("nihc|f");
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("nihc|f"));
    REQUIRE(has_word("拟"));

    // 双拼辅助码与直接辅助码都关掉时没有辅码可筛，整个功能不生效。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(false));
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(false));
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(), 0u);
    apply("nihc");
    REQUIRE(!session.paging_helpcode_prefix("nihc").has_value());
}

TEST_CASE(EnginePagingHelpcodeQuanpinRequiresCompletePinyin)
{
    // 全拼只有每一节都是完整拼音时才进辅助码；末尾段按辅码筛候选，显示接在切分后面，选词时整段消耗。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE(SetConfiguredQuanpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredQuanpinHelpcodeSchema("xiaohe"));
    REQUIRE(SetConfiguredPagingHelpcodeGroup(FanyImePagingHelpcode::kMinusEqual, true));
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(), FanyImePagingHelpcode::kMinusEqual);

    EngineInputSession session(SchemeType::Quanpin);
    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    const auto first_code = [&session](const std::string &hanzi) {
        const std::string annotation = session.get_helpcode_annotation(hanzi, true);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };

    apply("nihao");
    REQUIRE_EQ(session.paging_helpcode_prefix("nihao").value_or("?"), std::string("nihao|"));
    apply("ni'hao");
    REQUIRE_EQ(session.paging_helpcode_prefix("ni'hao").value_or("?"), std::string("ni'hao|"));
    // 有一节不是完整拼音（简拼、半个音节、结尾的 '）：字母仍是拼音。
    for (const std::string partial : {"nih", "ni'h", "nh", "nihao'"})
    {
        apply(partial);
        REQUIRE(!session.paging_helpcode_prefix(partial).has_value());
    }
    // 末尾的大写单码挪进末尾段当第一码；已经两码不收；已经有末尾段不收。
    apply("nihaoX");
    REQUIRE_EQ(session.paging_helpcode_prefix("nihaoX").value_or("?"), std::string("nihao|x"));
    apply("nihaoXY");
    REQUIRE(!session.paging_helpcode_prefix("nihaoXY").has_value());

    // 末尾段：宿主回读原串，显示是切分接上段，候选按「你」的第一码重排（首字或末字对上）。
    const char code = first_code("你");
    REQUIRE(code != '\0');
    const std::string block = std::string("|") + code;
    apply("nihao" + block);
    REQUIRE(!session.paging_helpcode_prefix("nihao" + block).has_value());
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), "nihao" + block);
    REQUIRE_EQ(session.get_pinyin_segmentation_with_cases(), "ni'hao" + block);
    REQUIRE(session.has_active_helpcode());
    const auto &reordered = session.get_candidates();
    REQUIRE(!reordered.empty());
    const std::string &front = reordered.front().word;
    REQUIRE(first_code(HelpcodeUtils::get_first_han_char(front)) == code ||
            first_code(HelpcodeUtils::get_last_han_char(front)) == code);

    // 造词：选「你」消耗末尾段，剩下的拼音不再带着它。
    const auto found =
        std::find_if(reordered.begin(), reordered.end(), [](const auto &item) { return item.word == "你"; });
    REQUIRE(found != reordered.end());
    const auto picked = *found;
    const auto transition =
        session.advance_composition_after_selection(picked.pinyin, picked.word, picked.canonical_pinyin, picked.scheme);
    REQUIRE(transition.continues_composition);
    REQUIRE_EQ(transition.consumed_terminal_helpcode_with_cases, block);
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), std::string("hao"));
    REQUIRE(!session.has_active_helpcode());

    // 末尾段后面又接了拼音：段只当分隔符，后面的拼音照常查。
    apply("nihao" + block + "ma");
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), "nihao" + block + "ma");
    REQUIRE(!session.get_candidates().empty());

    // 全拼辅助码关掉时整个功能不生效。
    REQUIRE(SetConfiguredQuanpinHelpcodeEnabled(false));
    REQUIRE_EQ(GetConfiguredPagingHelpcodeActiveGroups(), 0u);
    apply("nihao");
    REQUIRE(!session.paging_helpcode_prefix("nihao").has_value());
}

TEST_CASE(EngineShuangpinMidSentenceHelpcodeConstrainsSentenceSources)
{
    // 句中辅助码走 Server 的真实路径：整串写回会话再重算。词格和 Google 整句都打开，约束要在
    // 解码时生效——所有覆盖到第一个音节的汉字候选，首字都得满足那一码。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));
    REQUIRE(SetConfiguredBool(BoolConfig::SentenceWordlattice, true));
    REQUIRE(SetConfiguredBool(BoolConfig::SentenceGoogle, true));
    const bool shuangpin_active = GetConfiguredInputScheme() == SchemeType::Shuangpin;
    const std::wstring on = shuangpin_active ? L"1" : L"0";
    // 触发键可多选，反引号和分号各走一个 opcode，载荷都只能是单个 "0"/"1"——TSF 会丢掉更长的帧。
    REQUIRE_EQ(FormatMidSentenceHelpcodeWorkerPayload(), on);
    REQUIRE_EQ(FormatMidSentenceHelpcodeSemicolonWorkerPayload(), std::wstring(L"0"));
    REQUIRE(IsConfiguredMidSentenceHelpcodeTrigger(L'`'));
    REQUIRE(!IsConfiguredMidSentenceHelpcodeTrigger(L';'));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(true));
    REQUIRE(IsConfiguredMidSentenceHelpcodeTrigger(L';'));
    REQUIRE_EQ(FormatMidSentenceHelpcodeWorkerPayload(), on);
    REQUIRE_EQ(FormatMidSentenceHelpcodeSemicolonWorkerPayload(), on);
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeBacktick(false));
    REQUIRE(!IsConfiguredMidSentenceHelpcodeTrigger(L'`'));
    REQUIRE_EQ(FormatMidSentenceHelpcodeWorkerPayload(), std::wstring(L"0"));
    REQUIRE_EQ(FormatMidSentenceHelpcodeSemicolonWorkerPayload(), on);
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(false));
    REQUIRE_EQ(FormatMidSentenceHelpcodeSemicolonWorkerPayload(), std::wstring(L"0"));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(false));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeBacktick(true));

    EngineInputSession session(SchemeType::Shuangpin);
    const auto first_code = [&session](const std::string &hanzi) {
        const std::string annotation = session.get_helpcode_annotation(hanzi, false);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };
    const char code = first_code("泥");
    REQUIRE(code != '\0');

    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    apply("ni");
    REQUIRE(session.accepts_mid_sentence_helpcode_marker(2));
    apply("n");
    REQUIRE(!session.accepts_mid_sentence_helpcode_marker(1));
    // 光标移回句中：只看光标前的部分，落在音节中间不收。
    apply("nihc");
    REQUIRE(session.accepts_mid_sentence_helpcode_marker(2));
    REQUIRE(!session.accepts_mid_sentence_helpcode_marker(3));
    REQUIRE(session.accepts_mid_sentence_helpcode_marker(4));
    REQUIRE(!session.has_mid_sentence_helpcode());

    const std::string raw = std::string("ni`") + code + "hc";
    apply(raw);
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), raw);
    REQUIRE(!session.get_candidates().empty());
    REQUIRE(session.has_mid_sentence_helpcode());
    REQUIRE(!session.accepts_mid_sentence_helpcode_marker(2));
    // 调频的参照是去掉约束后的候选：里面要有首字不满足这一码的词，且组合本身不动。
    const auto unconstrained = session.candidates_without_mid_sentence_helpcode();
    REQUIRE(std::any_of(unconstrained.begin(), unconstrained.end(), [&](const auto &item) {
        return item.source == CandidateSource::Database && HelpcodeUtils::count_han_chars(item.word) > 0 &&
               first_code(HelpcodeUtils::get_first_han_char(item.word)) != code;
    }));
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), raw);
    bool has_sentence = false;
    for (const auto &item : session.get_candidates())
    {
        if (item.source != CandidateSource::Database && item.source != CandidateSource::UserDatabase &&
            item.source != CandidateSource::Generated && item.source != CandidateSource::Fallback)
            continue;
        if (HelpcodeUtils::count_han_chars(item.word) == 0 ||
            HelpcodeUtils::count_han_chars(item.word) != HelpcodeUtils::count_utf8_chars(item.word))
            continue;
        has_sentence = has_sentence || item.sentence_association;
        REQUIRE_EQ(first_code(HelpcodeUtils::get_first_han_char(item.word)), code);
    }
    REQUIRE(has_sentence);
}

TEST_CASE(ShuangpinDirectAndMidSentenceHelpcodeAreMutuallyExclusive)
{
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();

    // 开一个就关另一个，两个方向都是。
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(GetConfiguredShuangpinDirectHelpcodeEnabled());
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeEnabled());
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(GetConfiguredShuangpinMidSentenceHelpcodeEnabled());
    REQUIRE(!GetConfiguredShuangpinDirectHelpcodeEnabled());
    // 关掉一个不会把另一个打开。
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(false));
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeEnabled());
    REQUIRE(!GetConfiguredShuangpinDirectHelpcodeEnabled());
    // 互斥是落盘的：重新加载配置后还是同一个状态。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    InitImeConfig();
    REQUIRE(GetConfiguredShuangpinDirectHelpcodeEnabled());
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeEnabled());

    // 互斥之前存下的配置可能两个都是 true：加载时按直接辅助码生效，句中辅助码显示为关。
    wchar_t config_dir[32768];
    const DWORD length = GetEnvironmentVariableW(L"METASEQUOIA_IME_CONFIG_DIR", config_dir, 32768);
    REQUIRE(length > 0);
    const std::filesystem::path config_path = std::filesystem::path(std::wstring(config_dir, length)) / L"config.toml";
    std::string text;
    {
        std::ifstream in(config_path, std::ios::binary);
        REQUIRE(static_cast<bool>(in));
        text.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    }
    const std::string off = "shuangpin_mid_sentence_helpcode = false";
    const auto at = text.find(off);
    REQUIRE(at != std::string::npos);
    text.replace(at, off.size(), "shuangpin_mid_sentence_helpcode = true");
    {
        std::ofstream out(config_path, std::ios::binary | std::ios::trunc);
        out << text;
    }
    InitImeConfig();
    REQUIRE(GetConfiguredShuangpinDirectHelpcodeEnabled());
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeEnabled());
}

TEST_CASE(ShuangpinEndAndMidSentenceHelpcodeTriggersAreExclusive)
{
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();

    // 出厂：末尾辅助码直接触发，间接触发键是分号；句中辅助码的触发键是反引号。
    REQUIRE(GetConfiguredShuangpinHelpcodeDirect());
    REQUIRE(GetConfiguredShuangpinHelpcodeTriggerSemicolon());
    REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerBacktick() && !GetConfiguredShuangpinHelpcodeTriggerUppercase());
    REQUIRE(GetConfiguredShuangpinMidSentenceHelpcodeBacktick());
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeSemicolon());
    // 直接触发时引导键不生效。
    REQUIRE(!IsConfiguredEndHelpcodeTrigger(L';'));

    // 末尾一侧至少留一个。
    REQUIRE(!SetConfiguredShuangpinHelpcodeTriggerSemicolon(false));
    REQUIRE(GetConfiguredShuangpinHelpcodeTriggerSemicolon());

    // 勾上一边的键就把另一边的同一个键取消。
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeUppercase(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeTriggerBacktick(true));
    REQUIRE(GetConfiguredShuangpinHelpcodeTriggerBacktick());
    REQUIRE(!GetConfiguredShuangpinMidSentenceHelpcodeBacktick());
    REQUIRE(GetConfiguredShuangpinMidSentenceHelpcodeUppercase());

    // 反过来同理：句中一侧勾上分号，末尾一侧的分号随之取消。
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeSemicolon(true));
    REQUIRE(GetConfiguredShuangpinMidSentenceHelpcodeSemicolon());
    REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerSemicolon());
    REQUIRE(GetConfiguredShuangpinHelpcodeTriggerBacktick());

    // 拿走的是另一边最后一个键也照收：另一边一个都不剩，引导键不生效。
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeBacktick(true));
    REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerBacktick() && !GetConfiguredShuangpinHelpcodeTriggerSemicolon() &&
            !GetConfiguredShuangpinHelpcodeTriggerUppercase());

    // 落盘：重新加载后还是同一个状态，全关的一侧不补默认键。
    InitImeConfig();
    REQUIRE(!GetConfiguredShuangpinHelpcodeTriggerBacktick() && !GetConfiguredShuangpinHelpcodeTriggerSemicolon() &&
            !GetConfiguredShuangpinHelpcodeTriggerUppercase());
    REQUIRE(GetConfiguredShuangpinMidSentenceHelpcodeSemicolon() &&
            GetConfiguredShuangpinMidSentenceHelpcodeBacktick());
    REQUIRE(SetConfiguredShuangpinHelpcodeTriggerBacktick(true));
    REQUIRE(GetConfiguredShuangpinHelpcodeTriggerBacktick() && !GetConfiguredShuangpinMidSentenceHelpcodeBacktick());

    // 关掉直接触发后引导键生效；直接辅助码（万象式）接管辅码时又一律不生效。
    REQUIRE(SetConfiguredShuangpinHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeDirect(false));
    REQUIRE(IsConfiguredEndHelpcodeTrigger(L'`') && !IsConfiguredEndHelpcodeTrigger(L';'));
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(!IsConfiguredEndHelpcodeTrigger(L'`'));
}

TEST_CASE(EngineShuangpinMidSentenceUppercaseTriggerActsAsBacktick)
{
    // 大写触发：完整音节后的大写字母 ≡ 反引号 + 这个字母。走 Server 的真实路径与真实词库。
    struct ReloadConfigOnExit
    {
        ~ReloadConfigOnExit()
        {
            InitImeConfig();
        }
    } reload;
    ScopedConfigRoot config_root;
    InitImeConfig();
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeEnabled(true));
    REQUIRE(SetConfiguredShuangpinHelpcodeSchema("ziranma"));
    REQUIRE(SetConfiguredBool(BoolConfig::SentenceWordlattice, true));
    REQUIRE(!IsConfiguredMidSentenceHelpcodeUppercaseTrigger());
    REQUIRE_EQ(FormatMidSentenceHelpcodeUppercaseWorkerPayload(), std::wstring(L"0"));
    REQUIRE(SetConfiguredShuangpinMidSentenceHelpcodeUppercase(true));
    REQUIRE(IsConfiguredMidSentenceHelpcodeUppercaseTrigger());
    const bool shuangpin_active = GetConfiguredInputScheme() == SchemeType::Shuangpin;
    REQUIRE_EQ(FormatMidSentenceHelpcodeUppercaseWorkerPayload(), std::wstring(shuangpin_active ? L"1" : L"0"));

    EngineInputSession session(SchemeType::Shuangpin, GetXiaoheShuangpinProfile());
    const auto first_code = [&session](const std::string &hanzi) {
        const std::string annotation = session.get_helpcode_annotation(hanzi, false);
        return annotation.size() > 1 ? static_cast<char>(std::tolower(static_cast<unsigned char>(annotation[1])))
                                     : '\0';
    };
    const auto apply = [&session](const std::string &raw) {
        session.set_pinyin_sequence(raw);
        session.set_pinyin_sequence_with_cases(raw);
        session.recompute_candidates();
    };
    const char code = first_code("泥");
    REQUIRE(code != '\0');

    const std::string raw =
        std::string("ni") + static_cast<char>(std::toupper(static_cast<unsigned char>(code))) + "hc";
    apply(raw);
    REQUIRE_EQ(session.get_pinyin_sequence_with_cases(), raw);
    REQUIRE_EQ(session.get_pinyin_sequence(), std::string("ni'hc"));
    REQUIRE(session.has_mid_sentence_helpcode());
    bool has_hanzi = false;
    for (const auto &item : session.get_candidates())
    {
        if (item.source != CandidateSource::Database && item.source != CandidateSource::UserDatabase &&
            item.source != CandidateSource::Generated && item.source != CandidateSource::Fallback)
            continue;
        if (HelpcodeUtils::count_han_chars(item.word) == 0 ||
            HelpcodeUtils::count_han_chars(item.word) != HelpcodeUtils::count_utf8_chars(item.word))
            continue;
        has_hanzi = true;
        REQUIRE_EQ(first_code(HelpcodeUtils::get_first_han_char(item.word)), code);
    }
    REQUIRE(has_hanzi);

    // 直接辅助码接管辅码时大写触发不生效，TSF 收到的载荷也是 "0"。
    REQUIRE(SetConfiguredShuangpinDirectHelpcodeEnabled(true));
    REQUIRE(!IsConfiguredMidSentenceHelpcodeUppercaseTrigger());
    REQUIRE_EQ(FormatMidSentenceHelpcodeUppercaseWorkerPayload(), std::wstring(L"0"));
}
