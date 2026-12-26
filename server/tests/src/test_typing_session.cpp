#include "config/bool_config_items.h"
#include "ipc/event_listener_internal.h"
#include "ipc/input_key_policy.h"
#include "session/engine_input_session.h"
#include "session/input_cadence.h"
#include "tests/includes/test_framework.h"

#include <algorithm>
#include <chrono>
#include <functional>
#include <future>
#include <memory>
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

struct Recorded
{
    std::vector<std::string> log;
    std::vector<Reply> replies;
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
        return {};
    }
    bool ClientNegotiatedJapaneseCandidateKeys(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedJapaneseBracketCandidates(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedJapaneseUnitEditing(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedJapaneseKanaLayout(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedJapaneseScriptKeys(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedJapaneseModeShortcut(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedReverseTemporaryInput(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedCaretStateIndicator(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedLanguageSwitchRequest(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedLanguageSwitchTarget(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedInputStateShortcuts(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedTemporaryJapanese(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedServerCompositionCancel(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedLongCommitText(uint64_t) override
    {
        return false;
    }
    bool ClientNegotiatedVerbatimCandidate(uint64_t) override
    {
        return false;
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
    bool SendToTsfWorkerThreadClientViaNamedpipe(uint64_t, uint64_t, UINT, const std::wstring &) override
    {
        return false;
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
    void EnqueueLearnEnteredEnglishWordTask(const std::string &) override
    {
        recorded_.writes.push_back("english-word");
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
    namedpipeData = {};
    namedpipeData.event_type = FanyImePipeEventType::KeyEvent;
    namedpipeData.client_id = client;
    namedpipeData.keycode = keycode;
    namedpipeData.wch = wch;
    namedpipeData.modifiers_down = modifiers;
    FanyImeIpc::TopCommitHideLedger top_commit_hides;
    FanyNamedPipe::HandleImeKey(client, kEpoch, 1, top_commit_hides);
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

struct Typing
{
    Typing()
    {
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

TEST_CASE(typing_enter_backspace_and_escape_end_the_composition)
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

    TypeNi(111);
    Press(111, 'H', L'h');
    Press(111, 'A', L'a');
    Press(111, 'O', L'o');
    FanyNamedPipe::PrepareCandidateList(111, kEpoch);
    PickFromPage(111, "\xe4\xbd\xa0");
    REQUIRE(composition.creating_word.active);
    Press(111, VK_ESCAPE, 0x1B);
    REQUIRE(raw().empty() && !composition.creating_word.active && composition.creating_word.word.empty());
}
