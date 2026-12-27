#include "ipc/candidate_menu_actions.h"
#include "tests/includes/test_framework.h"

#include <string>
#include <vector>

using FanyNamedPipe::CandidateMenuRefresh;
using Action = FanyNamedPipe::CandidateUiAction;
using Source = CandidateSource;

namespace
{
struct RecordingStore final : FanyNamedPipe::CandidateMenuStore
{
    bool accepts = true;
    std::string calls;
    std::vector<std::wstring> log;

    bool Record(const std::string &call)
    {
        calls += call + ";";
        return accepts;
    }
    bool PinEnglish(const std::string &context, const std::vector<WordItem> &, const std::string &key,
                    const std::string &) override
    {
        return Record("pin-english " + context + " " + key);
    }
    bool MoveEnglishSlotToFirst(const std::string &code) override
    {
        return Record("slot " + code);
    }
    bool PinWord(const std::string &context, const std::vector<WordItem> &, const std::string &key, const std::string &,
                 user_dictionary::DictionaryKind kind) override
    {
        return Record(std::string("pin-") + user_dictionary::dictionary_kind_name(kind) + " " + context + " " + key);
    }
    bool DeleteEnglish(const std::string &key, const std::string &) override
    {
        return Record("delete-english " + key);
    }
    bool DeleteJapanese(const std::string &key, const std::string &) override
    {
        return Record("delete-japanese " + key);
    }
    bool DeleteEngineWord(const std::string &pinyin, const std::string &, SchemeType) override
    {
        return Record("delete-word " + pinyin);
    }
    bool FixPosition(const std::string &context, const std::string &key, const std::string &word, int position) override
    {
        return Record("fix " + context + " " + key + " " + word + " " + std::to_string(position));
    }
    bool ClearPosition(const std::string &context, const std::string &key, const std::string &word) override
    {
        return Record("clear " + context + " " + key + " " + word);
    }
    bool PinDateTimeFormat(const std::string &category, const std::vector<std::string> &,
                           const std::string &format) override
    {
        return Record("pin-" + category + " " + format);
    }
    void RememberVariant(const FanyImeIpc::VariantChoiceScope &, const WordItem &) override
    {
        Record("remember");
    }
    void ForgetVariants(const FanyImeIpc::VariantChoiceScope &, const WordItem &) override
    {
        Record("forget");
    }
    void LogFailure(const std::wstring &line) override
    {
        log.push_back(line);
    }
};

const std::vector<WordItem> kPage;

std::string Run(Action action, const WordItem &item, RecordingStore &store)
{
    FanyNamedPipe::CandidateMenuContext context{
        kPage, "ctx", "key", "english:in", "in", {}, user_dictionary::DictionaryKind::Wubi98};
    const auto refresh = FanyNamedPipe::ApplyCandidateMenuAction(action, item, 3, context, store);
    const char *after = refresh == CandidateMenuRefresh::None       ? "-"
                        : refresh == CandidateMenuRefresh::DateTime ? "dates"
                                                                    : "list";
    return store.calls + after;
}

WordItem Item(Source source, SchemeType scheme = SchemeType::Quanpin, const std::string &word = "词语",
              const std::string &pinyin = "ci'yu")
{
    WordItem item(pinyin, word, 1, source);
    item.scheme = scheme;
    return item;
}

struct Row
{
    const char *name;
    WordItem item;
    // 依次是置顶、删除、固定位置、取消固定。
    std::string expected[4];
};
} // namespace

TEST_CASE(candidate_menu_actions_write_the_store_that_owns_each_kind_of_candidate)
{
    const std::string fix = "fix ctx key 词语 3;remember;list";
    const std::string clear = "clear ctx key 词语;list";
    const std::string remove = "delete-word ci'yu;forget;list";
    const std::string pin = "pin-pinyin ctx key;remember;list";
    const std::string fixed_dates = "fix date_time:date date:ymd_dash date:ymd_dash 3;dates";
    WordItem shuangpin = Item(Source::Database, SchemeType::Shuangpin, "词语", "ciyu");
    shuangpin.canonical_pinyin = "ci'yu";
    WordItem latin = Item(Source::Database);
    latin.latin_word = true;
    WordItem completion = Item(Source::Database);
    completion.prefix_completion = true;
    const Row rows[] = {
        {"pinyin", Item(Source::Database), {pin, remove, fix, clear}},
        {"shuangpin", shuangpin, {pin, remove, fix, clear}},
        {"user word", Item(Source::UserDatabase), {pin, remove, fix, clear}},
        {"cloud", Item(Source::CloudSuggestion), {pin, remove, fix, clear}},
        {"ai", Item(Source::AiSuggestion), {pin, remove, fix, clear}},
        {"wubi", Item(Source::Database, SchemeType::Wubi), {"pin-wubi98 ctx key;remember;list", remove, fix, clear}},
        {"japanese",
         Item(Source::Database, SchemeType::JapaneseRomaji),
         {"pin-japanese ctx key;remember;list", "delete-japanese key;list", fix, clear}},
        {"japanese generated",
         Item(Source::Generated, SchemeType::JapaneseRomaji),
         {"pin-japanese ctx key;remember;list", "delete-japanese key;list", fix, clear}},
        {"single character",
         Item(Source::Database, SchemeType::Quanpin, "词"),
         {pin, "-", "fix ctx key 词 3;remember;list", "clear ctx key 词;list"}},
        {"prefix completion", completion, {"-", remove, "-", clear}},
        {"english",
         Item(Source::EnglishDictionary, SchemeType::Quanpin, "w", "word"),
         {"pin-english english:in word;slot in;remember;list", "delete-english word;list",
          "fix english:in word w 3;remember;list", "clear english:in word w;list"}},
        {"zhuyin", Item(Source::Database, SchemeType::Zhuyin), {"-", "-", "-", "-"}},
        {"latin word", latin, {"-", "-", "-", "-"}},
        {"quick phrase", Item(Source::QuickPhrase), {"-", "-", "-", "-"}},
        {"emoji", Item(Source::Emoji), {"-", "-", "-", "-"}},
        {"generated", Item(Source::Generated), {"-", "-", "-", "-"}},
        {"date menu entry", Item(Source::DateTime, SchemeType::Quanpin, "日期", "menu:rq"), {"-", "-", "-", "-"}},
        {"date format",
         Item(Source::DateTime, SchemeType::Quanpin, "2026-01-02", "date:ymd_dash"),
         {"pin-date date:ymd_dash;dates", "dates", fixed_dates,
          "clear date_time:date date:ymd_dash date:ymd_dash;dates"}},
        {"custom date format",
         Item(Source::DateTime, SchemeType::Quanpin, "1/2", "date:custom"),
         {"dates", "dates", "dates", "dates"}},
    };
    const Action actions[] = {Action::Pin, Action::Delete, Action::FixPosition, Action::ClearPosition};
    std::string mismatches;
    for (const Row &row : rows)
    {
        for (int i = 0; i < 4; ++i)
        {
            RecordingStore store;
            const std::string actual = Run(actions[i], row.item, store);
            if (actual != row.expected[i] || !store.log.empty())
                mismatches += std::string(row.name) + " #" + std::to_string(i) + ": " + actual + "\n";
        }
    }
    REQUIRE_EQ(mismatches, std::string());
}

TEST_CASE(a_candidate_menu_write_that_is_not_applied_logs_one_line_without_the_text)
{
    for (const Action action : {Action::Pin, Action::Delete, Action::FixPosition, Action::ClearPosition})
    {
        RecordingStore store;
        store.accepts = false;
        Run(action, Item(Source::Database), store);
        REQUIRE_EQ(store.log.size(), size_t{1});
        REQUIRE(store.log[0].find(L"action=") != std::wstring::npos);
        REQUIRE(store.log[0].find(L"词语") == std::wstring::npos);
        REQUIRE(store.log[0].find(L"ci'yu") == std::wstring::npos);
        REQUIRE(store.log[0].find(L"ctx") == std::wstring::npos);
        REQUIRE(store.calls.find("forget") == std::string::npos);
    }
}
