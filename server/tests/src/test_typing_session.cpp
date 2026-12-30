#include "config/bool_config_items.h"
#include "engine/contracts/ipc_negotiation.h"
#include "engine/contracts/multilingual_input.h"
#include "engine/contracts/paging_helpcode.h"
#include "ipc/event_listener_internal.h"
#include "ipc/input_key_policy.h"
#include "session/engine_input_session.h"
#include "session/input_cadence.h"
#include "tests/includes/test_config_fixture.h"
#include "tests/includes/test_framework.h"
#include "utils/common_utils.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
#include <sqlite3.h>
#include <string>
#include <utility>
#include <vector>

namespace
{
struct Reply
{
    UINT type = 0;
    std::wstring text;
};

constexpr std::uint32_t kCurrentClientCapabilities =
    FanyImeProtocol::Capabilities | FanyImeProtocol::CharacterSetShortcut | FanyImeProtocol::CompositionRestore |
    FanyImeProtocol::CaretStateIndicator | FanyImeProtocol::LanguageSwitchRequest |
    FanyImeProtocol::InputStateShortcuts | FanyImeProtocol::JapaneseCandidateKeys |
    FanyImeProtocol::JapaneseScriptKeys | FanyImeProtocol::JapaneseUnitEditing | FanyImeProtocol::JapaneseKanaLayout |
    FanyImeProtocol::JapaneseStandaloneMarks | FanyImeProtocol::JapaneseModeShortcut |
    FanyImeProtocol::ReverseTemporaryInput | FanyImeProtocol::TemporaryJapaneseLongVowel |
    FanyImeProtocol::ServerCompositionCancel | FanyImeProtocol::FocusFieldAttestation |
    FanyImeProtocol::VoiceInsertReceipt | FanyImeProtocol::LongCommitText | FanyImeProtocol::VerbatimCandidate |
    FanyImeProtocol::JapaneseBracketCandidates | FanyImeProtocol::LanguageSwitchTarget |
    FanyImeProtocol::HostSettingsSnapshot | FanyImeProtocol::JapaneseScriptComposition;
constexpr std::uint32_t kLegacyClientCapabilities = 0;

struct Recorded
{
    std::uint32_t capabilities = kCurrentClientCapabilities;
    std::vector<std::string> learned_english;
    std::vector<std::string> log;
    std::vector<Reply> replies;
    bool push_delivered = true;
    std::vector<Reply> pushes;
    std::vector<AiAssistant::Request> ai_requests;
    int activation_checks = 0;
    bool english_running = false;
    bool english_current = false;
    std::uint64_t cloud_generation = 0;
    std::string cloud_input;
    std::vector<std::string> cloud_inputs;
    std::uint64_t ai_generation = 0;
    FanyImeIpc::RememberedSpellingLookup remembered;
    std::vector<std::pair<std::string, std::string>> learned;
    std::vector<std::string> writes;
    std::vector<std::size_t> translation_miss_counts;
    int translation_clears = 0;
    int cloud_translation_clears = 0;
    int selections_counted = 0;
};

Recorded g_recorded;

class RecordingReplyOutlet final : public typing::ReplyOutlet
{
  public:
    explicit RecordingReplyOutlet(Recorded &recorded) : recorded_(recorded)
    {
    }
    bool ClientNegotiatedCompositionRestore(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::CompositionRestore);
    }
    bool ClientNegotiatedJapaneseCandidateKeys(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseCandidateKeys);
    }
    bool ClientNegotiatedJapaneseBracketCandidates(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseBracketCandidates);
    }
    bool ClientNegotiatedJapaneseUnitEditing(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseUnitEditing);
    }
    bool ClientNegotiatedJapaneseKanaLayout(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseKanaLayout);
    }
    bool ClientNegotiatedJapaneseScriptKeys(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseScriptKeys);
    }
    bool ClientNegotiatedJapaneseScriptComposition(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseScriptComposition);
    }
    bool ClientNegotiatedJapaneseModeShortcut(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::JapaneseModeShortcut);
    }
    bool ClientNegotiatedReverseTemporaryInput(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::ReverseTemporaryInput);
    }
    bool ClientNegotiatedCaretStateIndicator(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::CaretStateIndicator);
    }
    bool ClientNegotiatedLanguageSwitchRequest(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::LanguageSwitchRequest);
    }
    bool ClientNegotiatedLanguageSwitchTarget(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::LanguageSwitchTarget);
    }
    bool ClientNegotiatedInputStateShortcuts(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::InputStateShortcuts);
    }
    bool ClientNegotiatedTemporaryJapanese(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::TemporaryJapaneseLongVowel);
    }
    bool ClientNegotiatedServerCompositionCancel(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::ServerCompositionCancel);
    }
    bool ClientNegotiatedLongCommitText(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::LongCommitText);
    }
    bool ClientNegotiatedVerbatimCandidate(uint64_t) override
    {
        return Negotiated(FanyImeProtocol::VerbatimCandidate);
    }
    bool IsPipeActivationCurrent(uint64_t, uint64_t) override
    {
        ++recorded_.activation_checks;
        return true;
    }
    bool SendToTsfClientViaNamedpipe(uint64_t, uint64_t, UINT msg_type, uint64_t, const std::wstring &pipeData) override
    {
        recorded_.log.push_back("reply:" + std::to_string(msg_type));
        recorded_.replies.push_back({msg_type, pipeData});
        return true;
    }
    bool SendLongCommitTextToTsfClient(uint64_t, uint64_t, UINT, uint64_t, const std::wstring &) override
    {
        return false;
    }
    bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t, UINT, const std::wstring &) override
    {
        return false;
    }
    bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t, uint64_t, UINT msg_type,
                                                 const std::wstring &pipeData) override
    {
        recorded_.pushes.push_back({msg_type, pipeData});
        return recorded_.push_delivered;
    }
    void SendToTsfWorkerThreadViaNamedpipe(UINT, const std::wstring &) override
    {
    }
    void BroadcastToTsfWorkerThreadViaNamedpipe(UINT, const std::wstring &) override
    {
    }
    void BroadcastConfiguredInputModeState(uint64_t) override
    {
    }
    int WriteDataToSharedMemory(const std::wstring &, bool) override
    {
        recorded_.log.push_back("page");
        return 0;
    }

  private:
    bool Negotiated(std::uint32_t capability) const
    {
        return (recorded_.capabilities & capability) != 0;
    }

    Recorded &recorded_;
};

class RecordingWindowOutlet final : public typing::WindowOutlet
{
  public:
    explicit RecordingWindowOutlet(Recorded &recorded) : recorded_(recorded)
    {
    }
    HWND CandidateWindow() override
    {
        return nullptr;
    }
    HWND CaretStateWindow() override
    {
        return nullptr;
    }
    HWND ToolbarWindow() override
    {
        return nullptr;
    }
    BOOL PostWindowMessage(HWND, UINT, WPARAM, LPARAM) override
    {
        return {};
    }
    BOOL IsWindow(HWND) override
    {
        return {};
    }
    int GetServerCapsLockState() override
    {
        return {};
    }

  private:
    Recorded &recorded_;
};

class RecordingAsyncRequestOutlet final : public typing::AsyncRequestOutlet
{
  public:
    explicit RecordingAsyncRequestOutlet(Recorded &recorded) : recorded_(recorded)
    {
    }
    void AiInputChanged(AiAssistant::Request request, std::uint64_t generation) override
    {
        recorded_.ai_generation = generation;
        recorded_.ai_requests.push_back(std::move(request));
    }
    void CloudInputChanged(const std::string &input, bool, std::uint64_t generation) override
    {
        recorded_.cloud_generation = generation;
        recorded_.cloud_input = input;
        recorded_.cloud_inputs.push_back(input);
    }
    bool EnglishIsRunning() override
    {
        return recorded_.english_running;
    }
    void EnglishInputChanged(const std::string &, bool, size_t, std::uint64_t) override
    {
    }
    bool EnglishIsCurrent(const std::string &, uint64_t, bool) override
    {
        return recorded_.english_current;
    }
    bool IsTranslationCurrent(uint64_t) override
    {
        return false;
    }
    void RequestTranslations(std::vector<EnglishIme::TranslationQuery>, bool, bool) override
    {
    }
    void ClearTranslations() override
    {
        ++recorded_.translation_clears;
    }
    void RequestPhonetics(std::vector<std::string>) override
    {
    }
    void MixedInputChanged(MixedCandidates::Request, std::uint64_t) override
    {
    }
    bool MixedIsCurrent(const std::string &, uint64_t) override
    {
        return false;
    }
    void RequestTranslationMisses(std::vector<EnglishIme::TranslationQuery> queries, uint64_t) override
    {
        recorded_.translation_miss_counts.push_back(queries.size());
    }
    void ClearCloudTranslations() override
    {
        ++recorded_.cloud_translation_clears;
    }
    std::string LookupTranslationCache(const std::string &, EnglishIme::TranslationDirection) override
    {
        return {};
    }
    std::string TranslationProviderScope() override
    {
        return {};
    }
    void PreloadChineseConverter() override
    {
    }

  private:
    Recorded &recorded_;
};

class RecordingLearningOutlet final : public typing::LearningOutlet
{
  public:
    explicit RecordingLearningOutlet(Recorded &recorded) : recorded_(recorded)
    {
    }
    void EnqueueAdjustCandidateRankingTask(bool, bool, const std::string &, const std::string &, const std::string &,
                                           uint64_t, uint64_t, const std::string &, bool, bool,
                                           const std::vector<WordItem> *, bool) override
    {
        recorded_.writes.push_back("ranking");
    }
    void EnqueueBumpPinyinWeightTask(const std::string &, const std::string &, uint64_t, uint64_t) override
    {
        recorded_.writes.push_back("weight");
    }
    void EnqueueLearnEnteredEnglishWordTask(const std::string &word) override
    {
        recorded_.writes.push_back("english-word");
        recorded_.learned_english.push_back(word);
    }
    void EnqueueLearnQuickPhraseOrderTask(const std::string &, const std::string &, bool, int, uint64_t,
                                          uint64_t) override
    {
        recorded_.writes.push_back("quick-phrase");
    }
    void EnqueueLearnEnglishSlotTask(const std::string &, int, std::optional<int>, int, uint64_t, uint64_t) override
    {
        recorded_.writes.push_back("english-slot");
    }
    void EnqueueLearnDateTimeOrderTask(const std::string &, uint64_t, uint64_t) override
    {
        recorded_.writes.push_back("date-time");
    }
    void EnqueueRememberOrForgetSelectedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &,
                                                           const WordItem &) override
    {
        recorded_.writes.push_back("variant");
    }
    void EnqueueRememberOrForgetComposedTraditionalVariant(const FanyImeIpc::VariantChoiceScope &,
                                                           const FanyImeIpc::ComposedWordSegments &,
                                                           const std::string &, const std::string &,
                                                           const std::string &) override
    {
        recorded_.writes.push_back("composed-variant");
    }
    void EnqueueStoreUserPhraseTask(const std::string &pinyin, const std::string &word, bool, bool) override
    {
        recorded_.writes.push_back("phrase");
        recorded_.learned.emplace_back(pinyin, word);
    }
    const FanyImeIpc::RememberedSpellingLookup &RememberedSpellingFromUserJournal() override
    {
        return recorded_.remembered;
    }
    void RecordCandidateSelection(bool, int) override
    {
        ++recorded_.selections_counted;
    }

  private:
    Recorded &recorded_;
};

constexpr uint64_t kEpoch = 1;

void Press(uint64_t client, UINT keycode, WCHAR wch, UINT modifiers = 0)
{
    FanyImeNamedpipeData packet{};
    packet.event_type = FanyImePipeEventType::KeyEvent;
    packet.client_id = client;
    packet.keycode = keycode;
    packet.wch = wch;
    packet.modifiers_down = modifiers;
    FanyImeIpc::TopCommitHideLedger top_commit_hides;
    FanyNamedPipe::HandleImeKey(packet, client, kEpoch, 1, top_commit_hides);
}

void TypeNi(uint64_t client, UINT modifiers = 0)
{
    Press(client, 'N', L'n', modifiers);
    Press(client, 'I', L'i', modifiers);
}

void PickFromPage(uint64_t client, const std::string &word, UINT modifiers = 0)
{
    const auto &ui = typing::Session().candidate_list().ui;
    const auto found =
        std::find_if(ui.items.begin(), ui.items.end(), [&](const WordItem &item) { return item.word == word; });
    REQUIRE(found != ui.items.end() && found - ui.items.begin() < ui.page_size);
    const auto digit = static_cast<WCHAR>(L'1' + (found - ui.items.begin()));
    Press(client, digit, digit, modifiers);
}

class TypingConfig
{
  public:
    TypingConfig()
    {
        config_.Load("[general]\n");
    }

  private:
    std::wstring dictionaries_ = CommonUtils::get_ime_data_path_w();
    test::IsolatedConfig config_{L"typing"};
    test::ScopedEnv data_{L"METASEQUOIA_IME_DATA_DIR", dictionaries_};
};

struct Typing
{
    const TypingConfig config;

    Typing()
    {
        event_listener_detail::g_authoritative_cn_mode = -1;
        typing::Session().engine_sessions().Rebuild(
            [] { return std::make_shared<EngineInputSession>(SchemeType::Quanpin); });
        FanyNamedPipe::ClearState();
        g_recorded = {};
    }
    ~Typing()
    {
        FanyNamedPipe::ClearState();
        g_recorded = {};
        SetTypingInProgress(false);
    }
};

void Type(uint64_t client, const std::string &letters)
{
    for (const char ch : letters)
    {
        const bool upper = ch >= 'A' && ch <= 'Z';
        const bool lower = ch >= 'a' && ch <= 'z';
        Press(client, static_cast<UINT>(lower ? ch - 'a' + 'A' : ch), static_cast<WCHAR>(ch),
              upper ? FanyImeIpc::kModifierShift : 0);
    }
}

Reply PressForReply(uint64_t client, UINT keycode, WCHAR wch, UINT modifiers = 0)
{
    const std::size_t answered = g_recorded.replies.size();
    Press(client, keycode, wch, modifiers);
    REQUIRE_EQ(g_recorded.replies.size(), answered + 1);
    return g_recorded.replies.back();
}

void RequireReply(const Reply &reply, UINT type, const std::wstring &text)
{
    REQUIRE_EQ(reply.type, type);
    REQUIRE(reply.text == text);
}

std::string Raw()
{
    return typing::Session().Engine()->get_pinyin_sequence_with_cases();
}

bool Listed(const std::string &word)
{
    const auto &items = typing::Session().candidate_list().ui.items;
    return std::any_of(items.begin(), items.end(), [&](const WordItem &item) { return item.word == word; });
}

void ComposeNiThenHao(uint64_t client)
{
    Type(client, "nihao");
    FanyNamedPipe::PrepareCandidateList(client, kEpoch);
    PickFromPage(client, "\xe4\xbd\xa0");
    REQUIRE(typing::Session().composition().creating_word.active);
    REQUIRE_EQ(Raw(), std::string("hao"));
}

std::wstring CrtDataDirectory()
{
    const wchar_t *directory = _wgetenv(L"METASEQUOIA_IME_DATA_DIR");
    return directory ? directory : L"";
}

class ZhuyinTyping
{
  public:
    ZhuyinTyping()
    {
        std::filesystem::create_directories(directory_);
        sqlite3 *db = nullptr;
        const std::string path = test::Utf8(directory_ / L"msime-zhuyin.db");
        REQUIRE(sqlite3_open(path.c_str(), &db) == SQLITE_OK);
        const char *sql = "CREATE TABLE metadata(name TEXT PRIMARY KEY, value TEXT NOT NULL) WITHOUT ROWID;"
                          "CREATE TABLE syllables(syllable TEXT PRIMARY KEY) WITHOUT ROWID;"
                          "CREATE TABLE entries(key TEXT NOT NULL, text TEXT NOT NULL, weight INTEGER NOT NULL,"
                          " PRIMARY KEY(key, text)) WITHOUT ROWID;"
                          "CREATE INDEX entries_by_key_weight ON entries(key, weight DESC);"
                          "INSERT INTO metadata VALUES('format_version', '1');"
                          "INSERT INTO syllables VALUES('ㄋㄧˇ'), ('ㄏㄠˇ');"
                          "INSERT INTO entries VALUES('ㄋㄧˇ ㄏㄠˇ', '你好', 30), ('ㄋㄧˇ', '你', 30), ('ㄏㄠˇ', '好', "
                          "20), ('ㄏㄠˇ', '郝', 10);";
        const int result = sqlite3_exec(db, sql, nullptr, nullptr, nullptr);
        sqlite3_close(db);
        REQUIRE_EQ(result, SQLITE_OK);
        _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", directory_.c_str());
        typing::Session().engine_sessions().Rebuild(
            [] { return std::make_shared<EngineInputSession>(SchemeType::Zhuyin); });
    }
    ~ZhuyinTyping()
    {
        _wputenv_s(L"METASEQUOIA_IME_DATA_DIR", previous_.c_str());
        FanyNamedPipe::ClearState();
        typing::Session().engine_sessions().Rebuild(
            [] { return std::make_shared<EngineInputSession>(SchemeType::Quanpin); });
        std::error_code ec;
        std::filesystem::remove_all(directory_, ec);
    }

  private:
    Typing typing_;
    std::filesystem::path directory_ =
        test::TempRoot() / (L"msime-typing-zhuyin-" + std::to_wstring(GetCurrentProcessId()));
    std::wstring previous_ = CrtDataDirectory();
};

struct AiEnabled
{
    AiEnabled()
    {
        SetConfiguredAiAssistantBool("enabled", true);
    }
    ~AiEnabled()
    {
        SetConfiguredAiAssistantBool("enabled", false);
    }
};

class CloudSwitch
{
  public:
    explicit CloudSwitch(bool on)
    {
        SetConfiguredBool(BoolConfig::CloudCandidates, on);
    }
    ~CloudSwitch()
    {
        SetConfiguredBool(BoolConfig::CloudCandidates, was_);
    }
    CloudSwitch(const CloudSwitch &) = delete;
    CloudSwitch &operator=(const CloudSwitch &) = delete;

  private:
    bool was_ = GetConfiguredCloudCandidatesEnabled();
};

std::function<void()> g_before_next_online_query;

class InterruptibleSession final : public EngineInputSession
{
  public:
    using EngineInputSession::EngineInputSession;
    std::optional<metasequoia::OnlineQuery> online_query() const override
    {
        if (const auto interrupt = std::exchange(g_before_next_online_query, nullptr))
            interrupt();
        return EngineInputSession::online_query();
    }
};

constexpr std::chrono::milliseconds kAmpleForAnUnblockedCancel{200};
} // namespace

typing::Outlets &SessionOutlets()
{
    static RecordingReplyOutlet reply{g_recorded};
    static RecordingWindowOutlet window{g_recorded};
    static RecordingAsyncRequestOutlet async{g_recorded};
    static RecordingLearningOutlet learning{g_recorded};
    static typing::Outlets outlets{reply, window, async, learning, typing::Session().input_history()};
    return outlets;
}

TEST_CASE(typing_ni_then_space_commits_the_first_candidate)
{
    const Typing typing;
    TypeNi(101);
    Press(101, VK_SPACE, L' ');
    REQUIRE(!g_recorded.replies.empty());
    REQUIRE_EQ(g_recorded.replies.back().type, static_cast<UINT>(Global::DataFromServerMsgType::Normal));
    REQUIRE(g_recorded.replies.back().text == L"\u4f60");
}

TEST_CASE(typing_paging_replies_before_the_new_page_is_published)
{
    const Typing typing;
    TypeNi(102);
    FanyNamedPipe::PrepareCandidateList(102, kEpoch);
    g_recorded.log.clear();
    Press(102, VK_OEM_PLUS, L'=');
    const std::vector<std::string> expected{"reply:" + std::to_string(Global::DataFromServerMsgType::MovePageNext),
                                            "page"};
    std::string actual;
    for (const std::string &entry : g_recorded.log)
        actual += entry + " ";
    REQUIRE_EQ(actual, expected[0] + " " + expected[1] + " ");
}

TEST_CASE(typing_committed_words_reach_the_next_ai_request)
{
    const Typing typing;
    const AiEnabled ai;
    TypeNi(103);
    Press(103, VK_SPACE, L' ');
    TypeNi(103);
    REQUIRE(!g_recorded.ai_requests.empty());
    REQUIRE(g_recorded.ai_requests.back().context.find("\xe4\xbd\xa0") != std::string::npos);
}

TEST_CASE(typing_in_a_sensitive_field_leaves_no_ai_context)
{
    const Typing typing;
    const AiEnabled ai;
    TypeNi(104, FanyImePipeFlags::SensitiveField);
    Press(104, VK_SPACE, L' ', FanyImePipeFlags::SensitiveField);
    REQUIRE(!g_recorded.ai_requests.empty());
    REQUIRE(std::all_of(
        g_recorded.ai_requests.begin(), g_recorded.ai_requests.end(), [](const AiAssistant::Request &request) {
            return request.identity.empty() && request.pinyin_segments.empty() && request.context.empty();
        }));
    TypeNi(104);
    REQUIRE(!g_recorded.ai_requests.empty());
    REQUIRE(g_recorded.ai_requests.back().context.empty());
}

TEST_CASE(typing_in_a_sensitive_field_sends_nothing_out_and_writes_no_learning)
{
    const Typing typing;
    const AiEnabled ai;
    const CloudSwitch cloud(true);
    const auto sensitive = FanyImePipeFlags::SensitiveField;
    const auto type_a_word_in_two_parts = [](uint64_t client, UINT modifiers) {
        for (const char letter : std::string("NIHAO"))
            Press(client, static_cast<UINT>(letter), static_cast<WCHAR>(letter - 'A' + L'a'), modifiers);
        FanyNamedPipe::PrepareCandidateList(client, kEpoch);
        PickFromPage(client, "\xe4\xbd\xa0", modifiers);
        Press(client, VK_SPACE, L' ', modifiers);
    };

    type_a_word_in_two_parts(113, sensitive);
    REQUIRE(g_recorded.replies.back().text == L"\u4f60\u597d");
    REQUIRE(std::all_of(g_recorded.cloud_inputs.begin(), g_recorded.cloud_inputs.end(),
                        [](const std::string &input) { return input.empty(); }));
    REQUIRE(std::all_of(g_recorded.ai_requests.begin(), g_recorded.ai_requests.end(),
                        [](const AiAssistant::Request &request) { return request.pinyin_segments.empty(); }));
    REQUIRE(g_recorded.writes.empty());
    REQUIRE_EQ(g_recorded.selections_counted, 1);
    REQUIRE(typing::Session().input_history().Text().empty());

    g_recorded = {};
    type_a_word_in_two_parts(113, 0);
    REQUIRE(std::any_of(g_recorded.cloud_inputs.begin(), g_recorded.cloud_inputs.end(),
                        [](const std::string &input) { return !input.empty(); }));
    REQUIRE(std::any_of(g_recorded.ai_requests.begin(), g_recorded.ai_requests.end(),
                        [](const AiAssistant::Request &request) { return !request.pinyin_segments.empty(); }));
    REQUIRE(std::all_of(g_recorded.ai_requests.begin(), g_recorded.ai_requests.end(),
                        [](const AiAssistant::Request &request) { return request.context.empty(); }));
    REQUIRE(std::find(g_recorded.writes.begin(), g_recorded.writes.end(), "phrase") != g_recorded.writes.end());
}

TEST_CASE(typing_no_outlet_carries_content_out_of_a_sensitive_field)
{
    const Typing typing;
    const auto use_every_outlet = [] {
        auto &async = SessionOutlets().async;
        AiAssistant::Request request;
        request.pinyin_segments = {"ni"};
        request.context = "secret";
        request.identity = "ni";
        async.AiInputChanged(std::move(request), 1);
        async.CloudInputChanged("ni", false, 1);
        async.RequestTranslationMisses({EnglishIme::TranslationQuery{}}, 1);
        auto &learning = SessionOutlets().learning;
        learning.EnqueueAdjustCandidateRankingTask(false, false, "ni", "ni", "x", 1, kEpoch, "ni", false, true);
        learning.EnqueueBumpPinyinWeightTask("ni", "x", 1, kEpoch);
        learning.EnqueueLearnEnteredEnglishWordTask("x");
        learning.EnqueueLearnQuickPhraseOrderTask("x", "x", true, 0, 1, kEpoch);
        learning.EnqueueLearnEnglishSlotTask("x", 0, std::nullopt, 1, 1, kEpoch);
        learning.EnqueueLearnDateTimeOrderTask("x", 1, kEpoch);
        learning.EnqueueRememberOrForgetSelectedTraditionalVariant({}, WordItem{});
        learning.EnqueueRememberOrForgetComposedTraditionalVariant({}, {}, "ni", "x", "x");
        learning.EnqueueStoreUserPhraseTask("ni", "x");
        learning.RecordCandidateSelection(true);
    };

    typing::Session().input_history().OnFocus(114, kEpoch, true);
    use_every_outlet();
    REQUIRE(g_recorded.ai_requests.back().context.empty());
    REQUIRE(g_recorded.ai_requests.back().pinyin_segments.empty());
    REQUIRE(g_recorded.cloud_input.empty());
    REQUIRE(g_recorded.translation_miss_counts == std::vector<std::size_t>{0});
    REQUIRE(g_recorded.writes.empty());
    REQUIRE_EQ(g_recorded.selections_counted, 1);

    g_recorded = {};
    typing::Session().input_history().OnFocus(114, kEpoch, false);
    use_every_outlet();
    REQUIRE_EQ(g_recorded.ai_requests.back().context, std::string("secret"));
    REQUIRE_EQ(g_recorded.cloud_input, std::string("ni"));
    REQUIRE(g_recorded.translation_miss_counts == std::vector<std::size_t>{1});
    REQUIRE_EQ(g_recorded.writes.size(), size_t{9});
}

TEST_CASE(typing_a_sensitive_field_docks_no_word_to_the_dictionary_popup)
{
    const Typing typing;
    typing::Session().set_english_input_mode(true);
    struct Restored
    {
        bool dr_dict = GetConfiguredDrDictEnabled();
        bool popup = GetConfiguredBool(BoolConfig::EnglishPopup);
        ~Restored()
        {
            SetConfiguredDrDictEnabled(dr_dict);
            SetConfiguredBool(BoolConfig::EnglishPopup, popup);
            typing::Session().set_english_input_mode(false);
            typing::Session().input_history().OnFocus(1, kEpoch, false);
        }
    } restored;
    SetConfiguredDrDictEnabled(true);
    SetConfiguredBool(BoolConfig::EnglishPopup, true);
    const WordItem highlighted("", "nice", 0, CandidateSource::EnglishDictionary);

    typing::Session().input_history().OnFocus(1, kEpoch, false);
    REQUIRE(!FanyNamedPipe::DrDictDockWord(highlighted).empty());
    typing::Session().input_history().OnFocus(1, kEpoch, true);
    REQUIRE(FanyNamedPipe::DrDictDockWord(highlighted).empty());
}

TEST_CASE(typing_entering_a_sensitive_field_voids_the_requests_already_waiting)
{
    const Typing typing;
    const AiEnabled ai;
    const CloudSwitch cloud(true);
    for (const char letter : std::string("NIHAO"))
        Press(115, static_cast<UINT>(letter), static_cast<WCHAR>(letter - 'A' + L'a'));
    FanyNamedPipe::PrepareCandidateList(115, kEpoch);
    const std::string cloud_input = g_recorded.cloud_input;
    const std::uint64_t cloud_generation = g_recorded.cloud_generation;
    const std::string ai_identity = g_recorded.ai_requests.back().identity;
    const std::uint64_t ai_generation = g_recorded.ai_generation;
    REQUIRE(!cloud_input.empty());
    REQUIRE(!ai_identity.empty());
    const auto query = typing::Session().Engine()->online_query();
    const int translation_clears = g_recorded.translation_clears;
    const int cloud_translation_clears = g_recorded.cloud_translation_clears;

    event_listener_detail::NoteKeyField(115, kEpoch, true);
    REQUIRE(g_recorded.cloud_input.empty());
    REQUIRE(g_recorded.translation_clears > translation_clears);
    REQUIRE(g_recorded.cloud_translation_clears > cloud_translation_clears);
    FanyNamedPipe::ApplyCloudCandidate("\xe5\xb0\xbc\xe6\xaf\xab", cloud_input, cloud_generation, query);
    FanyNamedPipe::ApplyAiCandidate("\xe6\xb3\xa5\xe8\xb1\xaa", ai_identity, ai_generation, query);
    const auto &items = typing::Session().candidate_list().ui.items;
    REQUIRE(std::none_of(items.begin(), items.end(), [](const WordItem &item) {
        return item.word == "\xe5\xb0\xbc\xe6\xaf\xab" || item.word == "\xe6\xb3\xa5\xe8\xb1\xaa";
    }));

    const int cleared_inside = g_recorded.translation_clears;
    event_listener_detail::NoteKeyField(115, kEpoch, false);
    REQUIRE(g_recorded.translation_clears > cleared_inside);
}

TEST_CASE(typing_idle_requery_is_skipped_while_keys_are_still_arriving)
{
    const Typing typing;
    TypeNi(105);
    FanyNamedPipe::PrepareCandidateList(105, kEpoch);
    event_listener_detail::PublishCandidateUiOwner(105, kEpoch);
    g_recorded.activation_checks = 0;
    SetTypingInProgress(true);
    FanyNamedPipe::RunIdleRequeryTask();
    REQUIRE_EQ(g_recorded.activation_checks, 0);
    SetTypingInProgress(false);
    FanyNamedPipe::RunIdleRequeryTask();
    REQUIRE(g_recorded.activation_checks > 0);
}

TEST_CASE(typing_picking_one_character_of_a_longer_spelling_keeps_composing)
{
    const Typing typing;
    TypeNi(106);
    Press(106, 'H', L'h');
    Press(106, 'A', L'a');
    Press(106, 'O', L'o');
    FanyNamedPipe::PrepareCandidateList(106, kEpoch);
    const auto &ui = typing::Session().candidate_list().ui;
    int slot = -1;
    for (int index = 0; index < ui.page_size && index < static_cast<int>(ui.items.size()); ++index)
    {
        if (ui.items[index].word == "\xe4\xbd\xa0")
        {
            slot = index;
            break;
        }
    }
    REQUIRE(slot >= 0);
    Press(106, '1' + slot, static_cast<WCHAR>(L'1' + slot));
    REQUIRE_EQ(g_recorded.replies.back().type, static_cast<UINT>(Global::DataFromServerMsgType::NeedToCreateWord));
    REQUIRE_EQ(typing::Session().composition().creating_word.word, std::string("\xe4\xbd\xa0"));
}

TEST_CASE(typing_an_english_answer_forgets_the_highlight_moved_while_waiting)
{
    const Typing typing;
    typing::Session().set_english_input_mode(true);
    struct BackToChinese
    {
        ~BackToChinese()
        {
            typing::Session().set_english_input_mode(false);
        }
    } back;
    g_recorded.english_running = true;
    g_recorded.english_current = true;
    TypeNi(107);
    FanyNamedPipe::PrepareCandidateList(107, kEpoch);
    typing::Session().candidate_list().ui.selection_started = true;
    FanyNamedPipe::ApplyEnglishCandidates({WordItem("", "nice", 0, CandidateSource::EnglishDictionary)}, "ni", 1);
    REQUIRE(!typing::Session().candidate_list().ui.selection_started);
}

TEST_CASE(typing_answers_arriving_after_the_switch_is_off_are_dropped)
{
    const Typing typing;
    const AiEnabled ai;
    struct CloudRestored
    {
        bool was = GetConfiguredCloudCandidatesEnabled();
        ~CloudRestored()
        {
            SetConfiguredBool(BoolConfig::CloudCandidates, was);
        }
    } cloud;
    SetConfiguredBool(BoolConfig::CloudCandidates, true);
    TypeNi(108);
    Press(108, 'H', L'h');
    Press(108, 'A', L'a');
    Press(108, 'O', L'o');
    FanyNamedPipe::PrepareCandidateList(108, kEpoch);
    const auto listed = [](const std::string &word) {
        const auto &items = typing::Session().candidate_list().ui.items;
        return std::any_of(items.begin(), items.end(), [&](const WordItem &item) { return item.word == word; });
    };
    const auto query = typing::Session().Engine()->online_query();
    const auto ai_identity = g_recorded.ai_requests.back().identity;

    SetConfiguredBool(BoolConfig::CloudCandidates, false);
    SetConfiguredAiAssistantBool("enabled", false);
    FanyNamedPipe::ApplyCloudCandidate("\xe5\xb0\xbc\xe6\xaf\xab", g_recorded.cloud_input, g_recorded.cloud_generation,
                                       query);
    FanyNamedPipe::ApplyAiCandidate("\xe6\xb3\xa5\xe8\xb1\xaa", ai_identity, g_recorded.ai_generation, query);
    REQUIRE(!listed("\xe5\xb0\xbc\xe6\xaf\xab"));
    REQUIRE(!listed("\xe6\xb3\xa5\xe8\xb1\xaa"));

    SetConfiguredBool(BoolConfig::CloudCandidates, true);
    SetConfiguredAiAssistantBool("enabled", true);
    FanyNamedPipe::ApplyCloudCandidate("\xe5\xb0\xbc\xe6\xaf\xab", g_recorded.cloud_input, g_recorded.cloud_generation,
                                       query);
    FanyNamedPipe::ApplyAiCandidate("\xe6\xb3\xa5\xe8\xb1\xaa", ai_identity, g_recorded.ai_generation, query);
    REQUIRE(listed("\xe5\xb0\xbc\xe6\xaf\xab"));
    REQUIRE(listed("\xe6\xb3\xa5\xe8\xb1\xaa"));
}

TEST_CASE(typing_session_ui_less_follows_the_packets_and_clears_on_deactivation)
{
    struct Step
    {
        UINT event_type;
        UINT keycode;
        UINT modifiers;
        bool ui_less;
    };
    const Step steps[] = {
        {FanyImePipeEventType::ClientActivated, 1, 0, true},
        {FanyImePipeEventType::KeyEvent, 0, 0, true},
        {FanyImePipeEventType::ClientDeactivated, 0, 0, false},
        {FanyImePipeEventType::ClientActivated, 0, 0, false},
        {FanyImePipeEventType::KeyEvent, 0, FanyImePipeFlags::UiLess, true},
        {FanyImePipeEventType::ShowCandidateWnd, 0, 0, false},
        {FanyImePipeEventType::MoveCandidateWnd, 0, FanyImePipeFlags::UiLess, true},
        {FanyImePipeEventType::ClientDeactivated, 0, 0, false},
    };
    typing::TypingSession session;
    for (const Step &step : steps)
    {
        session.ApplyUiLessEvent(step.event_type, step.keycode, step.modifiers);
        REQUIRE_EQ(session.ui_less(), step.ui_less);
    }
}

TEST_CASE(typing_switching_cloud_candidates_off_voids_the_waiting_request_at_once)
{
    const Typing typing;
    TypeNi(109);
    Press(109, 'H', L'h');
    Press(109, 'A', L'a');
    Press(109, 'O', L'o');
    FanyNamedPipe::PrepareCandidateList(109, kEpoch);
    const std::string input = g_recorded.cloud_input;
    const std::uint64_t waiting = g_recorded.cloud_generation;
    REQUIRE(!input.empty());
    const auto query = typing::Session().Engine()->online_query();

    FanyNamedPipe::CancelCloudCandidateRequest();
    REQUIRE(g_recorded.cloud_input.empty());
    REQUIRE(g_recorded.cloud_generation > waiting);
    FanyNamedPipe::ApplyCloudCandidate("\xe5\xb0\xbc\xe6\xaf\xab", input, waiting, query);
    const auto &items = typing::Session().candidate_list().ui.items;
    REQUIRE(std::none_of(items.begin(), items.end(),
                         [](const WordItem &item) { return item.word == "\xe5\xb0\xbc\xe6\xaf\xab"; }));
}

TEST_CASE(typing_with_cloud_candidates_off_never_hands_the_cloud_module_any_input)
{
    const Typing typing;
    const CloudSwitch cloud(false);
    TypeNi(110);
    Press(110, 'H', L'h');
    Press(110, 'A', L'a');
    Press(110, 'O', L'o');
    REQUIRE(!g_recorded.cloud_inputs.empty());
    REQUIRE(std::all_of(g_recorded.cloud_inputs.begin(), g_recorded.cloud_inputs.end(),
                        [](const std::string &input) { return input.empty(); }));
}

TEST_CASE(typing_cloud_candidates_switched_off_while_a_request_is_composed_send_nothing)
{
    const Typing typing;
    const CloudSwitch cloud(true);
    typing::Session().engine_sessions().Rebuild(
        [] { return std::make_shared<InterruptibleSession>(SchemeType::Quanpin); });
    TypeNi(111);
    Press(111, 'H', L'h');
    Press(111, 'A', L'a');
    REQUIRE(!g_recorded.cloud_input.empty());

    g_recorded.cloud_inputs.clear();
    std::future<void> cancel;
    bool cancel_waited_for_the_request = false;
    g_before_next_online_query = [&] {
        SetConfiguredBool(BoolConfig::CloudCandidates, false);
        cancel = std::async(std::launch::async, FanyNamedPipe::CancelCloudCandidateRequest);
        cancel_waited_for_the_request = cancel.wait_for(kAmpleForAnUnblockedCancel) == std::future_status::timeout;
    };
    Press(111, 'O', L'o');
    REQUIRE(cancel.valid());
    cancel.get();
    REQUIRE(cancel_waited_for_the_request);
    REQUIRE(!g_recorded.cloud_inputs.empty());
    REQUIRE(std::all_of(g_recorded.cloud_inputs.begin(), g_recorded.cloud_inputs.end(),
                        [](const std::string &input) { return input.empty(); }));
}

TEST_CASE(typing_marks_the_canonical_spelling_of_a_fuzzy_word_by_default)
{
    const Typing typing;
    for (const char letter : std::string("ZANLUE"))
        Press(112, static_cast<UINT>(letter), static_cast<WCHAR>(letter - 'A' + L'a'));
    WordItem word("zan'lue", "战略", 90, CandidateSource::Database, "zhan'lve");
    word.fuzzy = true;
    typing::Session().candidate_list().Replace({word}, "simplified", false);
    event_listener_detail::EnsureCandidatePageReady();
    const auto &views = typing::Session().candidate_list().ui.page_views;
    REQUIRE_EQ(views.size(), size_t{1});
    REQUIRE_EQ(views[0].text, std::string("战(zhan)略"));
}

TEST_CASE(typing_finishing_a_word_picked_in_two_parts_learns_it)
{
    const Typing typing;
    TypeNi(110);
    Press(110, 'H', L'h');
    Press(110, 'A', L'a');
    Press(110, 'O', L'o');
    FanyNamedPipe::PrepareCandidateList(110, kEpoch);
    PickFromPage(110, "\xe4\xbd\xa0");
    Press(110, VK_SPACE, L' ');
    const std::vector<std::pair<std::string, std::string>> expected{{"ni'hao", "\xe4\xbd\xa0\xe5\xa5\xbd"}};
    REQUIRE(g_recorded.learned == expected);
}

TEST_CASE(typing_enter_and_backspace_end_the_composition)
{
    const Typing typing;
    const auto &composition = typing::Session().composition();
    const auto raw = [] { return typing::Session().Engine()->get_pinyin_sequence_with_cases(); };

    TypeNi(111);
    Press(111, VK_RETURN, L'\r', FanyImeIpc::kModifierShift);
    REQUIRE_EQ(g_recorded.replies.back().type, static_cast<UINT>(Global::DataFromServerMsgType::CommitExactText));
    REQUIRE(g_recorded.replies.back().text == L"ni");
    REQUIRE(raw().empty());

    TypeNi(111);
    const std::size_t answered = g_recorded.replies.size();
    Press(111, VK_RETURN, L'\r');
    REQUIRE_EQ(g_recorded.replies.size(), answered);
    REQUIRE(raw().empty() && composition.raw_input_with_cases.empty());

    TypeNi(111);
    Press(111, VK_BACK, L'\b');
    REQUIRE_EQ(raw(), std::string("n"));
    Press(111, VK_BACK, L'\b');
    REQUIRE(raw().empty() && composition.raw_input_with_cases.empty());
}

TEST_CASE(typing_escape_during_word_creation_keeps_or_drops_the_picked_word)
{
    struct Case
    {
        std::uint32_t capabilities;
        bool keep_option;
        std::size_t replies;
        bool word_kept;
    };
    const Case cases[] = {
        {kCurrentClientCapabilities, true, 1, true},
        {kCurrentClientCapabilities, false, 1, false},
        {kLegacyClientCapabilities, true, 0, false},
    };
    for (const Case &item : cases)
    {
        const Typing typing;
        g_recorded.capabilities = item.capabilities;
        SetConfiguredBool(BoolConfig::EscapeKeepsSelectedWord, item.keep_option);
        ComposeNiThenHao(120);
        const std::size_t answered = g_recorded.replies.size();
        Press(120, VK_ESCAPE, 0x1B);
        const auto &creating = typing::Session().composition().creating_word;
        REQUIRE_EQ(g_recorded.replies.size(), answered + item.replies);
        REQUIRE(Raw().empty());
        REQUIRE(typing::Session().candidate_list().ui.items.empty());
        REQUIRE_EQ(creating.active, item.word_kept);
        REQUIRE_EQ(creating.word, std::string(item.word_kept ? "\xe4\xbd\xa0" : ""));
        if (item.replies != 0)
            RequireReply(g_recorded.replies.back(), Global::DataFromServerMsgType::CompositionRestored,
                         item.word_kept ? L"\t\u4f60\t\u4f60\t0" : L"\t\t\t0");
        if (item.word_kept)
        {
            RequireReply(PressForReply(120, VK_ESCAPE, 0x1B), Global::DataFromServerMsgType::CompositionRestored,
                         L"\t\t\t0");
            REQUIRE(!creating.active);
        }
    }
}

TEST_CASE(typing_escape_on_a_plain_composition_clears_it_without_a_reply)
{
    const Typing typing;
    TypeNi(121);
    FanyNamedPipe::PrepareCandidateList(121, kEpoch);
    const std::size_t answered = g_recorded.replies.size();
    Press(121, VK_ESCAPE, 0x1B);
    REQUIRE(Raw().empty());
    REQUIRE(typing::Session().candidate_list().ui.items.empty());
    REQUIRE_EQ(g_recorded.replies.size(), answered);
}

TEST_CASE(typing_backspace_during_word_creation_takes_back_the_last_pick)
{
    const Typing typing;
    ComposeNiThenHao(122);
    const Reply reply = PressForReply(122, VK_BACK, L'\b');
    REQUIRE_EQ(reply.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(reply.text.rfind(L"nihao\t\t", 0) == 0);
    REQUIRE_EQ(Raw(), std::string("nihao"));
    REQUIRE(!typing::Session().composition().creating_word.active);
    REQUIRE(Listed("\xe4\xbd\xa0\xe5\xa5\xbd"));
}

TEST_CASE(typing_space_after_moving_the_caret_picks_for_the_part_before_it)
{
    struct Case
    {
        std::uint32_t capabilities;
        UINT reply_type;
        std::string word;
        std::string raw;
    };
    const Case cases[] = {
        {kCurrentClientCapabilities, Global::DataFromServerMsgType::NeedToCreateWord, "\xe4\xbd\xa0", "hao"},
        {kLegacyClientCapabilities, Global::DataFromServerMsgType::Normal, "", ""},
    };
    for (const Case &item : cases)
    {
        const Typing typing;
        g_recorded.capabilities = item.capabilities;
        Type(123, "nihao");
        for (int step = 0; step < 3; ++step)
            Press(123, VK_LEFT, 0);
        const Reply reply = PressForReply(123, VK_SPACE, L' ');
        REQUIRE_EQ(reply.type, item.reply_type);
        REQUIRE_EQ(typing::Session().composition().creating_word.word, item.word);
        REQUIRE_EQ(Raw(), item.raw);
        if (item.raw.empty())
            REQUIRE(reply.text == L"\u4f60\u597d");
    }
}

TEST_CASE(typing_a_letter_after_a_paging_key_becomes_a_helpcode_until_deleted)
{
    const Typing typing;
    SetConfiguredPagingHelpcodeGroup(FanyImePagingHelpcode::kMinusEqual, true);
    Type(124, "shi");
    FanyNamedPipe::PrepareCandidateList(124, kEpoch);
    Press(124, VK_OEM_PLUS, L'=');
    REQUIRE_EQ(typing::Session().candidate_list().ui.page_index, 1);

    const Reply narrowed = PressForReply(124, 'A', L'a', FanyImePipeFlags::PagingHelpcodeRewrite);
    REQUIRE_EQ(narrowed.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(Raw() != "shia" && Raw().rfind("shi", 0) == 0 && Raw().back() == 'a');
    REQUIRE(narrowed.text.rfind(string_to_wstring(Raw()) + L"\t", 0) == 0);
    REQUIRE_EQ(typing::Session().candidate_list().ui.page_index, 0);

    const Reply restored = PressForReply(124, VK_BACK, L'\b', FanyImePipeFlags::PagingHelpcodeRewrite);
    REQUIRE_EQ(restored.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE_EQ(Raw(), std::string("shi"));
    REQUIRE_EQ(typing::Session().candidate_list().ui.page_index, 1);
}

TEST_CASE(typing_the_language_switch_commits_the_spelling_before_shift_can_reset_it)
{
    const Typing typing;
    ComposeNiThenHao(125);
    const Reply reply =
        PressForReply(125, VK_SHIFT, 0, FanyImeMultilingualInput::EncodeLanguageSwitchRequest(true, false));
    RequireReply(reply, Global::DataFromServerMsgType::LanguageSwitchDestination,
                 FanyImeMultilingualInput::BuildPayload(FanyImeMultilingualInput::Mode::English, L"\u4f60hao"));
    REQUIRE(Raw().empty());
}

TEST_CASE(typing_a_shifted_digit_punctuation_takes_the_highlighted_candidate)
{
    const Typing typing;
    TypeNi(126);
    FanyNamedPipe::PrepareCandidateList(126, kEpoch);
    Press(126, VK_DOWN, 0);
    const auto &ui = typing::Session().candidate_list().ui;
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    const std::wstring highlighted = string_to_wstring(ui.items[1].word);
    RequireReply(PressForReply(126, '1', L'!', FanyImeIpc::kModifierShift), Global::DataFromServerMsgType::Normal,
                 highlighted);
}

TEST_CASE(typing_in_r_mode_the_caret_counts_the_prefix_only_on_screen)
{
    const Typing typing;
    Type(127, "Rnihon");
    Press(127, VK_LEFT, 0);
    Type(127, "a");
    REQUIRE_EQ(typing::Session().composition().raw_input_with_cases, std::string("Rnihoan"));
    REQUIRE_EQ(typing::Session().composition().caret_position, std::size_t{6});
    Press(127, VK_END, 0);
    const Reply erased = PressForReply(127, VK_BACK, 0, FanyImePipeFlags::JapaneseUnitEditKey);
    const std::string shown = typing::Session().composition().raw_input_with_cases;
    REQUIRE_EQ(erased.type, Global::DataFromServerMsgType::CompositionRestored);
    REQUIRE_EQ(shown.front(), 'R');
    REQUIRE(erased.text == string_to_wstring(shown) + L"\t\t\t" + std::to_wstring(shown.size()));
}

TEST_CASE(typing_ctrl_digit_commits_the_gloss_of_that_row_not_of_the_highlighted_one)
{
    const Typing typing;
    SetConfiguredCandidateTranslationsEnabled(true);
    TypeNi(137);
    const auto &ui = typing::Session().candidate_list().ui;
    const char *glosses[] = {"first", "second"};
    FanyNamedPipe::PrepareCandidateList(137, kEpoch);
    REQUIRE(ui.items.size() >= 2);
    for (std::size_t row = 0; row < 2; ++row)
    {
        const std::string identity = event_listener_detail::TranslationIdentity(
            {ui.items[row].word, EnglishIme::TranslationDirection::ChineseToEnglish});
        typing::Session().annotations().StoreGloss(identity, {glosses[row], true});
    }
    FanyNamedPipe::PrepareCandidateList(137, kEpoch);
    Press(137, VK_DOWN, 0);
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    RequireReply(PressForReply(137, '1', L'1', FanyImeIpc::kModifierControl),
                 Global::DataFromServerMsgType::CommitExactText, L"first");
}

TEST_CASE(typing_shift_enter_learns_the_english_word_and_commits_it)
{
    const Typing typing;
    Type(128, "abcxyz");
    RequireReply(PressForReply(128, VK_RETURN, L'\r', FanyImeIpc::kModifierShift),
                 Global::DataFromServerMsgType::CommitExactText, L"abcxyz");
    REQUIRE(g_recorded.learned_english == std::vector<std::string>{"abcxyz"});
    Type(128, "abcxyz");
    Press(128, VK_RETURN, L'\r');
    REQUIRE((g_recorded.learned_english == std::vector<std::string>{"abcxyz", "abcxyz"}));
    FanyNamedPipe::ClearState();
    ComposeNiThenHao(128);
    RequireReply(PressForReply(128, VK_RETURN, L'\r', FanyImeIpc::kModifierShift),
                 Global::DataFromServerMsgType::CommitExactText, L"\u4f60hao");
}

TEST_CASE(typing_v_mode_takes_enter_and_the_dollar_sign_before_the_generic_paths)
{
    struct Case
    {
        std::string digits;
        UINT keycode;
        WCHAR wch;
        UINT modifiers;
        UINT reply_type;
        std::wstring text;
    };
    const Case cases[] = {
        {"1+2", VK_RETURN, L'\r', 0, Global::DataFromServerMsgType::Normal, L"3"},
        {"1+2", VK_RETURN, L'\r', FanyImeIpc::kModifierShift, Global::DataFromServerMsgType::Normal, L"3"},
        {"100", '4', L'$', FanyImeIpc::kModifierShift, Global::DataFromServerMsgType::CommitExactText,
         L"\u58f9\u4f70\u5143\u6574"},
    };
    for (const Case &item : cases)
    {
        const Typing typing;
        Type(129, "V");
        for (const char ch : item.digits)
            Press(129, ch == '+' ? VK_OEM_PLUS : static_cast<UINT>(ch), static_cast<WCHAR>(ch),
                  ch == '+' ? FanyImeIpc::kModifierShift : 0);
        REQUIRE_EQ(Raw(), "V" + item.digits);
        FanyNamedPipe::PrepareCandidateList(129, kEpoch);
        RequireReply(PressForReply(129, item.keycode, item.wch, item.modifiers), item.reply_type, item.text);
    }
}

TEST_CASE(typing_zhuyin_list_navigation_digit_selection_and_enter_commit_the_chosen_word)
{
    const ZhuyinTyping zhuyin;
    Type(130, "su3cl3");
    const auto &ui = typing::Session().candidate_list().ui;
    REQUIRE_EQ(PressForReply(130, VK_DOWN, 0).type,
               static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(typing::Session().Engine()->zhuyin_list_open());
    REQUIRE(Listed("\xe5\xa5\xbd") && Listed("\xe9\x83\x9d"));
    REQUIRE_EQ(PressForReply(130, VK_DOWN, 0).type,
               static_cast<UINT>(Global::DataFromServerMsgType::MoveSelectionNext));
    REQUIRE_EQ(ui.selected_index_in_page, 1);
    const Reply picked = PressForReply(130, '3', L'3');
    REQUIRE_EQ(picked.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(!typing::Session().Engine()->zhuyin_list_open());
    RequireReply(PressForReply(130, VK_RETURN, L'\r'), Global::DataFromServerMsgType::CommitExactText, L"\u4f60\u90dd");
    REQUIRE(Raw().empty());
}

TEST_CASE(typing_zhuyin_holds_a_numpad_digit_and_escape_cancels_with_a_reply)
{
    const ZhuyinTyping zhuyin;
    Type(131, "su");
    const std::string composing = Raw();
    REQUIRE_EQ(PressForReply(131, VK_NUMPAD1, L'1').type,
               static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE_EQ(Raw(), composing);
    const Reply cancelled = PressForReply(131, VK_ESCAPE, 0x1B);
    REQUIRE_EQ(cancelled.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(cancelled.text == L"\t\t");
    REQUIRE(Raw().empty());
}

namespace
{
void TypeOnNumpad(uint64_t client, const std::string &digits)
{
    for (const char ch : digits)
        Press(client, VK_NUMPAD0 + static_cast<UINT>(ch - '0'), static_cast<WCHAR>(ch),
              FanyImePipeFlags::NumpadDigitInput);
}

void RequireOnlyCandidate(const std::string &text)
{
    const auto &items = typing::Session().candidate_list().ui.items;
    REQUIRE_EQ(items.size(), std::size_t{1});
    REQUIRE_EQ(items.front().word, text);
}
} // namespace

TEST_CASE(typing_marked_numpad_digits_join_the_letters_and_commit_verbatim)
{
    const std::pair<SchemeType, std::string> cases[] = {
        {SchemeType::Quanpin, "abc"},    {SchemeType::Quanpin, "nihao"}, {SchemeType::Shuangpin, "abc"},
        {SchemeType::Shuangpin, "nihk"}, {SchemeType::Wubi, "abc"},      {SchemeType::Wubi, "abcde"},
    };
    for (const auto &[scheme, letters] : cases)
    {
        const Typing typing;
        typing::Session().engine_sessions().Rebuild(
            [scheme = scheme] { return std::make_shared<EngineInputSession>(scheme); });
        // 五笔四码可能唯一上屏，先进数字再敲够字母。
        Type(141, letters.substr(0, 1));
        TypeOnNumpad(141, "0");
        Type(141, letters.substr(1));
        g_recorded.cloud_inputs.clear();
        TypeOnNumpad(141, "123");
        Type(141, "D");
        TypeOnNumpad(141, "789");
        const std::string raw = letters.substr(0, 1) + "0" + letters.substr(1) + "123D789";
        REQUIRE_EQ(Raw(), raw);
        REQUIRE_EQ(typing::Session().composition().segmented_pinyin, raw);
        REQUIRE(g_recorded.pushes.empty());
        REQUIRE(std::all_of(g_recorded.cloud_inputs.begin(), g_recorded.cloud_inputs.end(),
                            [](const std::string &input) { return input.empty(); }));
        FanyNamedPipe::PrepareCandidateList(141, kEpoch);
        RequireOnlyCandidate(raw);
        RequireReply(PressForReply(141, VK_SPACE, L' '), Global::DataFromServerMsgType::Normal, string_to_wstring(raw));
    }
}

TEST_CASE(typing_erasing_the_numpad_digits_brings_the_candidates_back)
{
    const Typing typing;
    Type(142, "ni");
    TypeOnNumpad(142, "12");
    FanyNamedPipe::PrepareCandidateList(142, kEpoch);
    RequireOnlyCandidate("ni12");
    Press(142, VK_BACK, 0);
    Press(142, VK_BACK, 0);
    REQUIRE_EQ(Raw(), std::string("ni"));
    FanyNamedPipe::PrepareCandidateList(142, kEpoch);
    REQUIRE(Listed("\xe4\xbd\xa0"));
    PickFromPage(142, "\xe4\xbd\xa0");
}

TEST_CASE(typing_numpad_digits_go_in_at_the_caret_and_follow_a_selected_word)
{
    {
        const Typing typing;
        Type(143, "nihao");
        Press(143, VK_LEFT, 0);
        TypeOnNumpad(143, "7");
        REQUIRE_EQ(Raw(), std::string("niha7o"));
        REQUIRE_EQ(typing::Session().composition().caret_position, std::size_t{5});
    }
    const Typing typing;
    ComposeNiThenHao(143);
    TypeOnNumpad(143, "12");
    FanyNamedPipe::PrepareCandidateList(143, kEpoch);
    RequireOnlyCandidate("hao12");
    RequireReply(PressForReply(143, VK_SPACE, L' '), Global::DataFromServerMsgType::Normal, L"\u4f60hao12");
    REQUIRE(g_recorded.learned.empty());
}

TEST_CASE(typing_numpad_digits_still_belong_to_v_mode_and_date_time)
{
    const Typing typing;
    Type(144, "V");
    TypeOnNumpad(144, "12");
    FanyNamedPipe::PrepareCandidateList(144, kEpoch);
    REQUIRE(Listed("\xe5\x8d\x81\xe4\xba\x8c"));
}

TEST_CASE(typing_horizontal_arrows_move_the_highlight_until_it_is_first_then_the_caret)
{
    const Typing typing;
    Type(132, "nihao");
    FanyNamedPipe::PrepareCandidateList(132, kEpoch);
    const auto &ui = typing::Session().candidate_list().ui;
    const auto words = [&] {
        std::vector<std::string> result;
        for (const WordItem &item : ui.items)
            result.push_back(item.word);
        return result;
    };
    const std::vector<std::string> whole = words();
    struct Step
    {
        UINT keycode;
        UINT reply_type;
        int highlight;
        std::size_t caret;
        bool whole_page;
    };
    const Step steps[] = {
        {VK_RIGHT, Global::DataFromServerMsgType::MoveSelectionNext, 1, 5, true},
        {VK_LEFT, Global::DataFromServerMsgType::MoveSelectionPrevious, 0, 5, true},
        {VK_LEFT, Global::DataFromServerMsgType::CompositionRestored, 0, 4, false},
        {VK_RIGHT, Global::DataFromServerMsgType::CompositionRestored, 0, 5, true},
    };
    for (const Step &step : steps)
    {
        const Reply reply = PressForReply(132, step.keycode, 0, FanyImePipeFlags::HorizontalArrowSelection);
        REQUIRE_EQ(reply.type, step.reply_type);
        REQUIRE_EQ(ui.selected_index_in_page, step.highlight);
        REQUIRE_EQ(typing::Session().composition().caret_position, step.caret);
        REQUIRE_EQ(words() == whole, step.whole_page);
        if (reply.type == Global::DataFromServerMsgType::CompositionRestored)
            REQUIRE(reply.text == L"nihao\t\tni'hao\t" + std::to_wstring(step.caret));
    }
}

TEST_CASE(typing_wubi_fourth_and_fifth_letters_commit_through_the_worker_pipe)
{
    struct Case
    {
        std::string letters;
        bool delivered;
        std::wstring pushed;
        std::string raw;
        bool page_dropped;
    };
    const Case cases[] = {
        {"aaad", true, L"4\t\u5de5\u671f", "", true},
        {"aaad", false, L"4\t\u5de5\u671f", "", false},
        {"ggggg", true, L"4\t\u738b", "g", false},
    };
    for (const Case &item : cases)
    {
        const Typing typing;
        typing::Session().engine_sessions().Rebuild(
            [] { return std::make_shared<EngineInputSession>(SchemeType::Wubi); });
        g_recorded.push_delivered = item.delivered;
        Type(133, item.letters);
        REQUIRE_EQ(g_recorded.pushes.size(), std::size_t{1});
        RequireReply(g_recorded.pushes.back(),
                     Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue, item.pushed);
        REQUIRE_EQ(Raw(), item.raw);
        REQUIRE_EQ(typing::Session().candidate_list().ui.items.empty(), item.page_dropped);
        REQUIRE(g_recorded.replies.empty());
    }
}

TEST_CASE(typing_date_page_keeps_paging_and_space_but_leaves_before_backspace_edits)
{
    const Typing typing;
    TypeNi(134);
    FanyNamedPipe::PrepareCandidateList(134, kEpoch);
    const auto &list = typing::Session().candidate_list();
    const std::string first = list.ui.items.front().word;
    REQUIRE(FanyNamedPipe::EnterDateTimeCandidatePage("rq"));
    Press(134, VK_BACK, L'\b');
    REQUIRE(!list.DateTimePageActive());
    REQUIRE_EQ(list.ui.items.front().word, first);
    REQUIRE_EQ(Raw(), std::string("n"));

    REQUIRE(FanyNamedPipe::EnterDateTimeCandidatePage("rq"));
    const std::wstring date = string_to_wstring(list.ui.items.front().word);
    Press(134, VK_OEM_PLUS, L'=');
    REQUIRE(list.DateTimePageActive());
    Press(134, VK_OEM_MINUS, L'-');
    REQUIRE(list.DateTimePageActive());
    RequireReply(PressForReply(134, VK_SPACE, L' '), Global::DataFromServerMsgType::Normal, date);
}

class JapaneseTyping
{
  public:
    JapaneseTyping()
    {
        SetConfiguredJapaneseShortcutEnabled(true);
        REQUIRE(SetActiveInputMode("japanese", true));
        SetConfiguredJapaneseSchema("romaji");
        SetConfiguredBool(BoolConfig::JapaneseEditByKana, true);
        SetConfiguredBool(BoolConfig::JapaneseBracketCandidates, true);
        typing::Session().engine_sessions().Rebuild(
            [] { return std::make_shared<EngineInputSession>(SchemeType::JapaneseRomaji); });
    }
    ~JapaneseTyping()
    {
        SetActiveInputMode("chinese", true);
    }

  private:
    Typing typing_;
};

TEST_CASE(typing_a_letter_pushes_the_listed_japanese_bracket_out_and_starts_a_new_composition)
{
    const JapaneseTyping japanese;
    REQUIRE_EQ(PressForReply(135, VK_OEM_4, L'[', FanyImePipeFlags::JapaneseMarkRequest).type,
               static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(typing::Session().composition().JapaneseBracketActive());
    const std::wstring bracket = string_to_wstring(typing::Session().candidate_list().ui.items.front().word);
    Press(135, 'K', L'k');
    REQUIRE_EQ(g_recorded.pushes.size(), std::size_t{1});
    RequireReply(g_recorded.pushes.back(), Global::DataFromServerMsgTypeToTsfWorkerThread::CommitCandidateAndContinue,
                 L"1\t" + bracket);
    REQUIRE(!typing::Session().composition().JapaneseBracketActive());
    REQUIRE_EQ(Raw(), std::string("k"));
}

TEST_CASE(typing_japanese_script_keys_keep_the_composition_until_enter)
{
    const JapaneseTyping japanese;
    Type(138, "nihongo");
    REQUIRE_EQ(Raw(), std::string("nihongo"));

    const Reply katakana = PressForReply(138, VK_F7, 0);
    REQUIRE_EQ(katakana.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE(katakana.text == L"\tニホンゴ\tニホンゴ");
    REQUIRE_EQ(Raw(), std::string());
    REQUIRE(typing::Session().composition().creating_word.active);
    REQUIRE(typing::Session().composition().creating_word.prefix_text == "ニホンゴ");

    const Reply halfwidth = PressForReply(138, VK_F8, 0);
    REQUIRE(halfwidth.text == L"\tﾆﾎﾝｺﾞ\tﾆﾎﾝｺﾞ");
    const Reply hiragana = PressForReply(138, VK_F6, 0);
    REQUIRE(hiragana.text == L"\tにほんご\tにほんご");
    REQUIRE_EQ(Raw(), std::string());
}

TEST_CASE(typing_backspace_after_a_japanese_script_key_returns_to_the_romaji)
{
    // 按假名编辑开着时 TSF 会给退格带上 JapaneseUnitEditKey，两条路都要能退回去。
    for (const UINT flags : {0u, static_cast<UINT>(FanyImePipeFlags::JapaneseUnitEditKey)})
    {
        const JapaneseTyping japanese;
        Type(139, "nihongo");
        PressForReply(139, VK_F7, 0);
        PressForReply(139, VK_F8, 0);
        const Reply restored = PressForReply(139, VK_BACK, L'\b', flags);
        REQUIRE_EQ(restored.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
        const auto &composition = typing::Session().composition();
        REQUIRE_EQ(Raw(), std::string("nihongo"));
        REQUIRE(!composition.creating_word.active);
        REQUIRE(composition.japanese_script_reading.empty());
        REQUIRE(PressForReply(139, VK_F7, 0).text == L"\tニホンゴ\tニホンゴ");
    }
}

TEST_CASE(typing_after_a_japanese_script_key_keeps_the_converted_text)
{
    const JapaneseTyping japanese;
    Type(140, "nihongo");
    PressForReply(140, VK_F7, 0);
    Type(140, "ka");
    REQUIRE_EQ(Raw(), std::string("ka"));
    // 再按 F6 时原读音和后打的一起转换。
    REQUIRE(PressForReply(140, VK_F6, 0).text == L"\tにほんごか\tにほんごか");

    PressForReply(140, VK_F7, 0);
    Type(140, "ka");
    FanyNamedPipe::PrepareCandidateList(140, kEpoch);
    REQUIRE(!typing::Session().candidate_list().ui.items.empty());
    const std::wstring picked = string_to_wstring(typing::Session().candidate_list().ui.items.front().word);
    REQUIRE(PressForReply(140, VK_SPACE, L' ').text == L"ニホンゴカ" + picked);
}

TEST_CASE(typing_japanese_unit_editing_restores_the_composition_or_is_ignored)
{
    struct Case
    {
        UINT keycode;
        UINT modifiers;
        bool edit_by_kana;
        UINT reply_type;
        std::string raw;
        std::size_t caret;
    };
    const Case cases[] = {
        {VK_LEFT, 0, true, Global::DataFromServerMsgType::CompositionRestored, "kakiku", 4},
        {VK_BACK, 0, true, Global::DataFromServerMsgType::CompositionRestored, "kaki", 4},
        {VK_LEFT, FanyImeIpc::kModifierShift, true, Global::DataFromServerMsgType::NavigationIgnored, "kakiku", 6},
        {VK_BACK, 0, false, Global::DataFromServerMsgType::NavigationIgnored, "kakiku", 6},
    };
    for (const Case &item : cases)
    {
        const JapaneseTyping japanese;
        SetConfiguredBool(BoolConfig::JapaneseEditByKana, item.edit_by_kana);
        Type(136, "kakiku");
        const Reply reply = PressForReply(136, item.keycode, 0, item.modifiers | FanyImePipeFlags::JapaneseUnitEditKey);
        REQUIRE_EQ(reply.type, item.reply_type);
        REQUIRE_EQ(Raw(), item.raw);
        REQUIRE_EQ(typing::Session().composition().caret_position, item.caret);
        if (reply.type == Global::DataFromServerMsgType::CompositionRestored)
            REQUIRE(reply.text == string_to_wstring(item.raw) + L"\t\t\t" + std::to_wstring(item.caret));
    }
}

struct DirectHelpcodeEndTrigger
{
    DirectHelpcodeEndTrigger()
    {
        SetConfiguredShuangpinHelpcodeSchema("xiaohe");
        SetConfiguredShuangpinDirectHelpcodeEnabled(true);
        SetConfiguredShuangpinDirectHelpcodeEndTrigger(true);
    }
    ~DirectHelpcodeEndTrigger()
    {
        SetConfiguredShuangpinDirectHelpcodeEndTrigger(false);
        SetConfiguredShuangpinDirectHelpcodeEnabled(false);
        SetConfiguredShuangpinHelpcodeSchema("ziranma");
    }
};

TEST_CASE(typing_the_direct_helpcode_end_trigger_rewrites_the_spelling_until_it_is_deleted)
{
    const Typing typing;
    const DirectHelpcodeEndTrigger enabled;
    typing::Session().engine_sessions().Rebuild(
        [] { return std::make_shared<EngineInputSession>(SchemeType::Shuangpin); });
    Type(137, "nirxhcnz");
    const Reply rewritten = PressForReply(137, VK_OEM_1, L';', FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite);
    REQUIRE_EQ(rewritten.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE_EQ(Raw(), "nihc" + std::string(1, FanyImeMidSentenceHelpcode::kEndMarker));
    REQUIRE(rewritten.text.rfind(string_to_wstring(Raw()) + L"\t", 0) == 0);
    const Reply restored = PressForReply(137, VK_BACK, L'\b', FanyImePipeFlags::DirectHelpcodeEndTriggerRewrite);
    REQUIRE_EQ(restored.type, static_cast<UINT>(Global::DataFromServerMsgType::CompositionRestored));
    REQUIRE_EQ(Raw(), std::string("nirxhcnz"));
    REQUIRE(restored.text.rfind(L"nirxhcnz\t", 0) == 0);
}

TEST_CASE(typing_a_single_letter_in_traditional_lists_native_forms_only_after_expanding)
{
    const Typing typing;
    REQUIRE(SetConfiguredCharacterSet("traditional"));
    Type(150, "t");
    FanyNamedPipe::PrepareCandidateList(150, kEpoch);
    const auto &items = typing::Session().candidate_list().ui.items;
    const auto native = [](const WordItem &item) { return item.native_form; };
    REQUIRE(Listed("听"));
    REQUIRE(std::none_of(items.begin(), items.end(), native));
    REQUIRE(FanyNamedPipe::ExpandCandidatesKeepingPagePosition());
    REQUIRE(native(items.back()));
}
