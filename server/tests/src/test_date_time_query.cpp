#include "config/bool_config_items.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"
#include "config/ime_config.h"
#include "engine/local_modes/date_time_format.h"
#include "engine/local_modes/date_time_query.h"
#include "ipc/date_time_input_key.h"
#include "mixed/date_time_candidates.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <system_error>

namespace
{
using metasequoia::local_modes::LocalDateTime;

// The same instant the SYSTEMTIME version of this fixture described. Every expectation below is
// unchanged, so a divergence between the old module and the engine's port shows up as a failing
// assertion rather than as a silently different format.
LocalDateTime SampleTime()
{
    LocalDateTime value = {};
    value.year = 2026;
    value.month = 8;
    value.day = 9;
    value.weekday = 0;
    value.hour = 14;
    value.minute = 30;
    value.second = 0;
    return value;
}
} // namespace

TEST_CASE(date_time_query_accepts_all_date_wake_words)
{
    const LocalDateTime now = SampleTime();
    for (const char *keyword : std::array<const char *, 3>{"rq", "riqi", "date"})
    {
        const auto results = metasequoia::local_modes::query_date_time(keyword, &now);
        // 周数（date:iso_week）排在日期组末尾，rq 的候选从 17 条变成 18 条，这是有意的。
        const std::array<const char *, 18> expected = {
            "2026年8月9日",
            "2026-08-09",
            "2026/08/09",
            "2026.08.09",
            "20260809",
            "26年8月9日",
            "8月9日",
            "08-09",
            "0809",
            "2026年8月9日 星期日",
            "8月9日 周日",
            "2026-08-09 Sun",
            "2026-08-09 14:30",
            "8月9日 14:30",
            "二〇二六年八月九日",
            "贰零贰陆年捌月零玖日",
            "丙午年六月二十七日",
            "2026年第32周 星期日",
        };
        REQUIRE_EQ(results.size(), expected.size());
        for (size_t index = 0; index < expected.size(); ++index)
            REQUIRE_EQ(results[index].word, std::string(expected[index]));
        REQUIRE(results[0].source == CandidateSource::Generated);
    }
}

TEST_CASE(date_time_query_accepts_all_time_wake_words)
{
    const LocalDateTime now = SampleTime();
    for (const char *keyword : std::array<const char *, 3>{"sj", "shijian", "time"})
    {
        const auto results = metasequoia::local_modes::query_date_time(keyword, &now);
        const std::array<const char *, 13> expected = {
            "14:30",
            "14:30:00",
            "1430",
            "143000",
            "下午2:30",
            "下午2点30分",
            "下午两点半",
            "2:30 PM",
            "2:30pm",
            "02:30:00 PM",
            "2026-08-09 14:30:00",
            "2026年8月9日 14:30",
            "8月9日 下午2:30",
        };
        REQUIRE_EQ(results.size(), expected.size());
        for (size_t index = 0; index < expected.size(); ++index)
            REQUIRE_EQ(results[index].word, std::string(expected[index]));
    }
}

TEST_CASE(date_time_query_accepts_all_week_wake_words)
{
    const LocalDateTime sunday = SampleTime();
    for (const char *keyword : std::array<const char *, 4>{"xq", "xingqi", "week", "day"})
    {
        const auto results = metasequoia::local_modes::query_date_time(keyword, &sunday);
        const std::array<const char *, 4> expected = {
            "星期日",
            "星期天",
            "Sunday",
            "Sun",
        };
        REQUIRE_EQ(results.size(), expected.size());
        for (size_t index = 0; index < expected.size(); ++index)
            REQUIRE_EQ(results[index].word, std::string(expected[index]));
        REQUIRE(results[0].source == CandidateSource::Generated);
    }

    LocalDateTime monday = SampleTime();
    monday.weekday = 1;
    const auto results = metasequoia::local_modes::query_date_time("week", &monday);
    const std::array<const char *, 3> expected = {
        "星期一",
        "Monday",
        "Mon",
    };
    REQUIRE_EQ(results.size(), expected.size());
    for (size_t index = 0; index < expected.size(); ++index)
        REQUIRE_EQ(results[index].word, std::string(expected[index]));
    for (const char *keyword : std::array<const char *, 2>{"da", "days"})
    {
        REQUIRE(!metasequoia::local_modes::is_date_time_keyword(keyword));
        REQUIRE(!metasequoia::local_modes::is_date_time_query(keyword, &monday));
        REQUIRE(metasequoia::local_modes::query_date_time(keyword, &monday).empty());
    }
}

// 调频、置顶、固定位置都按格式 ID 记，ID 必须稳定、各组内不重复，且跟着候选走。
TEST_CASE(date_time_query_tags_each_candidate_with_a_stable_format_id)
{
    const LocalDateTime now = SampleTime();
    for (const char *keyword : std::array<const char *, 3>{"rq", "sj", "xq"})
    {
        const auto ids = metasequoia::local_modes::date_time_format_ids(keyword);
        const std::string category = metasequoia::local_modes::date_time_category(keyword);
        for (size_t index = 0; index < ids.size(); ++index)
        {
            REQUIRE_EQ(ids[index].rfind(category + ":", 0), static_cast<size_t>(0));
            REQUIRE(std::count(ids.begin(), ids.end(), ids[index]) == 1);
        }
        const auto results = metasequoia::local_modes::query_date_time(keyword, &now);
        for (const auto &result : results)
            REQUIRE(std::find(ids.begin(), ids.end(), result.pinyin) != ids.end());
    }
    REQUIRE_EQ(metasequoia::local_modes::date_time_category("riqi"), std::string("date"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_category("time"), std::string("time"));
    REQUIRE(metasequoia::local_modes::date_time_category("today").empty());

    // 星期天之外没有「星期天」这一条，ID 仍留在格式表里。
    LocalDateTime monday = SampleTime();
    monday.weekday = 1;
    const auto week = metasequoia::local_modes::query_date_time("xq", &monday);
    REQUIRE_EQ(week.size(), static_cast<size_t>(3));
    REQUIRE_EQ(week[1].pinyin, std::string("week:en_full"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_format_ids("xq").size(), static_cast<size_t>(4));
}

// Shift+T 后面写数字：指定的日期时间沿用唤醒词的格式 ID，学到的顺序、置顶、固定位置跟着走。
TEST_CASE(date_time_query_formats_a_specific_date_or_time)
{
    const LocalDateTime now = SampleTime();
    const auto date = metasequoia::local_modes::query_date_time("20241225", &now);
    REQUIRE_EQ(date.size(), static_cast<size_t>(16));
    REQUIRE_EQ(date[15].word, std::string("2024年第52周 星期三"));
    REQUIRE_EQ(date[0].word, std::string("2024年12月25日"));
    REQUIRE_EQ(date[9].word, std::string("2024年12月25日 星期三"));
    REQUIRE_EQ(date[0].pinyin, std::string("date:ymd_cn"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_category("20241225"), std::string("date"));

    const auto month_day = metasequoia::local_modes::query_date_time("1/5", &now);
    REQUIRE_EQ(month_day[0].word, std::string("2026年1月5日"));

    const auto year_month = metasequoia::local_modes::query_date_time("2024/12", &now);
    REQUIRE_EQ(year_month.size(), static_cast<size_t>(5));
    REQUIRE_EQ(year_month[0].word, std::string("2024年12月"));
    const auto date_ids = metasequoia::local_modes::date_time_format_ids("rq");
    for (const auto &item : year_month)
        REQUIRE(std::find(date_ids.begin(), date_ids.end(), item.pinyin) != date_ids.end());
    // 年月几种在唤醒词下给不出；周数排在末尾，rq 的候选从 17 条变成 18 条，这是有意的。
    REQUIRE_EQ(metasequoia::local_modes::query_date_time("rq", &now).size(), static_cast<size_t>(18));

    const auto time = metasequoia::local_modes::query_date_time("9:05", &now);
    REQUIRE_EQ(time[0].word, std::string("09:05"));
    REQUIRE_EQ(time[0].pinyin, std::string("time:hm"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_category("9:05"), std::string("time"));

    const auto date_time = metasequoia::local_modes::query_date_time("2024122514:30", &now);
    REQUIRE_EQ(date_time[0].word, std::string("2024-12-25 14:30:00"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_category("2024122514:30"), std::string("time"));

    REQUIRE(metasequoia::local_modes::is_date_time_query("2024/2/29", &now));
    REQUIRE(!metasequoia::local_modes::is_date_time_query("2023/2/29", &now));
    REQUIRE(!metasequoia::local_modes::is_date_time_query("1225", &now));
    REQUIRE(metasequoia::local_modes::query_date_time("25:00", &now).empty());
}

TEST_CASE(date_time_query_rejects_unknown_words_and_honors_limit)
{
    const LocalDateTime now = SampleTime();
    REQUIRE(!metasequoia::local_modes::is_date_time_keyword("today"));
    REQUIRE(metasequoia::local_modes::is_date_time_keyword("week"));
    REQUIRE(metasequoia::local_modes::query_date_time("today", &now).empty());
    REQUIRE(metasequoia::local_modes::query_date_time("rq", &now, 0).empty());
    REQUIRE_EQ(metasequoia::local_modes::query_date_time("rq", &now, 3).size(), static_cast<size_t>(3));
}

// 周数按 ISO 8601：周一开始，含 1 月 4 日的那周是第 1 周，周年可能与日历年不同。只写年月、只写时间时不给。
TEST_CASE(date_time_query_gives_iso_week_for_dates_and_wake_words_only)
{
    const LocalDateTime now = SampleTime();
    const auto iso_week = [](const std::string &input, const LocalDateTime &at) {
        for (const auto &item : metasequoia::local_modes::query_date_time(input, &at))
        {
            if (item.pinyin == "date:iso_week")
                return item.word;
        }
        return std::string();
    };
    REQUIRE_EQ(iso_week("20261202", now), std::string("2026年第49周 星期三"));
    REQUIRE_EQ(iso_week("20261231", now), std::string("2026年第53周 星期四"));
    REQUIRE_EQ(iso_week("20270101", now), std::string("2026年第53周 星期五"));
    REQUIRE_EQ(iso_week("20241230", now), std::string("2025年第1周 星期一"));
    REQUIRE_EQ(iso_week("20041231", now), std::string("2004年第53周 星期五"));
    REQUIRE_EQ(iso_week("rq", now), std::string("2026年第32周 星期日"));
    REQUIRE(iso_week("2024/12", now).empty());
    REQUIRE(iso_week("9:05", now).empty());
    REQUIRE(iso_week("2024122514:30", now).empty());
}

// 省略写法：留空的年、月取今天的值（今天是 2026 年 8 月），留空的时、分、秒取 0；取值不对或没写完都不出候选。
TEST_CASE(date_time_query_takes_today_for_omitted_year_month_and_zero_for_omitted_time)
{
    const LocalDateTime now = SampleTime();
    const auto first = [&now](const char *input) {
        const auto results = metasequoia::local_modes::query_date_time(input, &now);
        return results.empty() ? std::string() : results.front().word;
    };
    REQUIRE_EQ(first("/12/25"), std::string("2026年12月25日"));
    REQUIRE_EQ(first("2024//25"), std::string("2024年8月25日"));
    REQUIRE_EQ(first("//25"), std::string("2026年8月25日"));
    REQUIRE_EQ(first("/12"), std::string("2026年12月"));
    REQUIRE_EQ(first(":30"), std::string("00:30"));
    REQUIRE_EQ(first(":30:15"), std::string("00:30:15"));
    REQUIRE_EQ(first("14::05"), std::string("14:00:05"));
    REQUIRE_EQ(first("::05"), std::string("00:00:05"));
    REQUIRE_EQ(first("2024122514::05"), std::string("2024-12-25 14:00:05"));
    REQUIRE_EQ(metasequoia::local_modes::query_date_time("/12/25", &now).size(), static_cast<size_t>(16));
    for (const char *input :
         std::array<const char *, 9>{"12/", "14:", "//", "/", ":", "/25", "20241225:", "14::", "2024//"})
    {
        REQUIRE(first(input).empty());
        REQUIRE(!metasequoia::local_modes::is_date_time_query(input, &now));
    }
}

// 配置 setter 会落盘，所以把配置目录重定向到一次性目录；析构时还原环境变量并重算配置路径，不写开发机的用户配置。
// 顺序同 test_collocation_model：环境变量先于 InitImeConfig() 还原，g_config_path 才能回到真实位置。
class ScopedConfigDirectory
{
  public:
    ScopedConfigDirectory()
        : root_(test::TempRoot() / (L"msime-date-time-payload-" + std::to_wstring(GetCurrentProcessId())))
    {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(root_, ec);
        std::filesystem::copy_file(MSIME_DEFAULT_CONFIG_PATH, root_ / L"config.default.toml",
                                   std::filesystem::copy_options::overwrite_existing, ec);
        REQUIRE(!ec);
        const wchar_t *previous = _wgetenv(L"METASEQUOIA_IME_CONFIG_DIR");
        had_previous_ = previous != nullptr;
        if (had_previous_)
            previous_ = previous;
        _wputenv_s(L"METASEQUOIA_IME_CONFIG_DIR", root_.wstring().c_str());
        InitImeConfig();
    }
    ~ScopedConfigDirectory()
    {
        _wputenv_s(L"METASEQUOIA_IME_CONFIG_DIR", had_previous_ ? previous_.c_str() : L"");
        InitImeConfig();
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    ScopedConfigDirectory(const ScopedConfigDirectory &) = delete;
    ScopedConfigDirectory &operator=(const ScopedConfigDirectory &) = delete;

  private:
    std::filesystem::path root_;
    std::wstring previous_;
    bool had_previous_ = false;
};

// DateTimeModeChanged 的载荷是开关与方案合成的一位：全拼、双拼、五笔开着才是 "1"；关着、日语模式或其余方案都是 "0"。
TEST_CASE(date_time_mode_worker_payload_follows_the_switch_and_the_scheme)
{
    ScopedConfigDirectory config_directory;
    REQUIRE(SetConfiguredBool(BoolConfig::DateTimeMode, true));
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"1");
    REQUIRE(SetConfiguredInputScheme("shuangpin"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"1");
    REQUIRE(SetConfiguredInputScheme("wubi"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"1");
    REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
    REQUIRE(SetActiveInputMode("japanese"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"0");
    REQUIRE(SetActiveInputMode("chinese"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"1");
    REQUIRE(SetConfiguredBool(BoolConfig::DateTimeMode, false));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"0");
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE(FormatDateTimeModeWorkerPayload() == L"0");
}

// 编码键的开关从配置读，调用方只给输入串、光标和字符。关着时开头的 / 和 : 与中间留空的段都不收，和改前一样；
// 开着时收。数字只看形状，不受开关影响。
TEST_CASE(date_time_input_key_reads_the_switch_for_leading_slash_and_empty_middle)
{
    ScopedConfigDirectory config_directory;
    REQUIRE(SetConfiguredInputScheme("quanpin"));
    REQUIRE(SetConfiguredBool(BoolConfig::DateTimeMode, false));
    REQUIRE(!IsDateTimeInputCharAt("T", 1, L'/'));
    REQUIRE(!IsDateTimeInputCharAt("T", 1, L':'));
    REQUIRE(!IsDateTimeInputCharAt("T14:", 4, L':'));
    REQUIRE(!IsDateTimeInputCharAt("T2024/", 6, L'/'));
    REQUIRE(!IsDateTimeInputCharAt("T2024122514:", 12, L':'));
    REQUIRE(IsDateTimeInputCharAt("T2024", 5, L'/'));
    REQUIRE(IsDateTimeInputCharAt("T2024/", 6, L'1'));
    REQUIRE(SetConfiguredBool(BoolConfig::DateTimeMode, true));
    REQUIRE(IsDateTimeInputCharAt("T", 1, L'/'));
    REQUIRE(IsDateTimeInputCharAt("T", 1, L':'));
    REQUIRE(IsDateTimeInputCharAt("T14:", 4, L':'));
    REQUIRE(IsDateTimeInputCharAt("T2024/", 6, L'/'));
    REQUIRE(IsDateTimeInputCharAt("T2024122514:", 12, L':'));
    REQUIRE(!IsDateTimeInputCharAt("T", 1, L'a'));
}

// 日语模式下方案不在全拼、双拼、五笔里，开关开着也不收开头的 / 和 :，切回中文后又收。
TEST_CASE(date_time_input_key_is_off_for_leading_slash_in_japanese_mode)
{
    ScopedConfigDirectory config_directory;
    REQUIRE(SetConfiguredInputScheme("wubi"));
    REQUIRE(SetConfiguredBool(BoolConfig::DateTimeMode, true));
    REQUIRE(SetConfiguredLanguageSwitchTarget(FanyImeMultilingualInput::Target::ChineseJapanese));
    REQUIRE(SetActiveInputMode("japanese"));
    REQUIRE(!IsDateTimeInputCharAt("T", 1, L'/'));
    REQUIRE(!IsDateTimeInputCharAt("T", 1, L':'));
    REQUIRE(SetActiveInputMode("chinese"));
    REQUIRE(IsDateTimeInputCharAt("T", 1, L'/'));
}

TEST_CASE(date_time_query_formats_combined_date_and_time_words)
{
    const LocalDateTime afternoon = {2026, 11, 27, 5, 16, 36, 20};
    const LocalDateTime just_after_midnight = {2026, 8, 9, 0, 0, 5, 9};
    const std::array<const char *, 5> keywords = {"rqsj", "sjrq", "riqishijian", "shijianriqi", "datetime"};
    const std::array<const char *, 7> expected_afternoon = {
        "2026年11月27日16:36:20", "2026-11-27 16:36:20",    "2026年11月27日16:36", "2026-11-27 16:36",
        "2026/11/27 16:36:20",    "2026年11月27日下午4:36", "2026-11-27T16:36:20",
    };
    const std::array<const char *, 7> expected_midnight = {
        "2026年8月9日00:05:09", "2026-08-09 00:05:09",   "2026年8月9日00:05",   "2026-08-09 00:05",
        "2026/08/09 00:05:09",  "2026年8月9日上午12:05", "2026-08-09T00:05:09",
    };
    for (const char *keyword : keywords)
    {
        const auto afternoon_results = metasequoia::local_modes::query_date_time(keyword, &afternoon);
        REQUIRE_EQ(afternoon_results.size(), expected_afternoon.size());
        for (size_t index = 0; index < expected_afternoon.size(); ++index)
        {
            REQUIRE_EQ(afternoon_results[index].word, std::string(expected_afternoon[index]));
            REQUIRE(afternoon_results[index].source == CandidateSource::Generated);
        }
        const auto midnight_results = metasequoia::local_modes::query_date_time(keyword, &just_after_midnight);
        REQUIRE_EQ(midnight_results.size(), expected_midnight.size());
        for (size_t index = 0; index < expected_midnight.size(); ++index)
            REQUIRE_EQ(midnight_results[index].word, std::string(expected_midnight[index]));
    }
    for (const char *keyword : std::array<const char *, 2>{"datetim", "datetimes"})
    {
        REQUIRE(!metasequoia::local_modes::is_date_time_keyword(keyword));
        REQUIRE(!metasequoia::local_modes::is_date_time_query(keyword, &afternoon));
        REQUIRE(metasequoia::local_modes::query_date_time(keyword, &afternoon).empty());
    }
}

TEST_CASE(date_time_keyword_for_format_maps_datetime_ids_to_rqsj)
{
    const auto ids = metasequoia::local_modes::date_time_format_ids("rqsj");
    REQUIRE_EQ(ids.size(), static_cast<size_t>(7));
    for (const std::string &id : ids)
        REQUIRE_EQ(DateTimeKeywordForFormat(id), std::string("rqsj"));
    REQUIRE_EQ(DateTimeKeywordForFormat("datetime:iso8601"), std::string("rqsj"));
    REQUIRE_EQ(DateTimeKeywordForFormat("date:ymd_dash"), std::string("rq"));
    REQUIRE_EQ(DateTimeKeywordForFormat("time:hm"), std::string("sj"));
    REQUIRE_EQ(DateTimeKeywordForFormat("week:cn"), std::string("xq"));
    REQUIRE(DateTimeKeywordForFormat("datetim:iso8601").empty());
    REQUIRE(DateTimeKeywordForFormat("datetime").empty());
    REQUIRE(DateTimeKeywordForFormat("dt:ymd_dash").empty());
}

TEST_CASE(date_time_menu_label_names_the_datetime_group)
{
    const auto menu = metasequoia::local_modes::date_time_menu_item("rqsj");
    REQUIRE_EQ(menu.word, std::string("\xF0\x9F\x93\x85日期时间"));
    REQUIRE(metasequoia::local_modes::is_date_time_menu_item(menu));
    REQUIRE_EQ(metasequoia::local_modes::date_time_menu_keyword(menu), std::string("rqsj"));
    REQUIRE_EQ(metasequoia::local_modes::date_time_menu_item("rq").word, std::string("\xF0\x9F\x93\x85日期"));
}

TEST_CASE(date_time_mixed_candidates_keep_learned_order_until_a_format_is_chosen)
{
    ScopedConfigDirectory config_directory;
    for (const char *keyword : {"rq", "sj"})
    {
        const std::string category = metasequoia::local_modes::date_time_category(keyword);
        const auto ids = metasequoia::local_modes::date_time_format_ids(keyword);
        REQUIRE(user_dictionary::pin_date_time_format(user_dictionary::default_user_db_path(), category, ids, ids[3]));
        const auto ordered = OrderedDateTimeCandidates(keyword);
        REQUIRE_EQ(ordered.front().pinyin, ids[3]);

        const auto unset = MixedDateTimeCandidates(keyword, ConfiguredDateTimeFormat(keyword), 3);
        REQUIRE_EQ(unset.size(), static_cast<size_t>(3));
        for (size_t index = 0; index < unset.size(); ++index)
        {
            REQUIRE_EQ(unset[index].pinyin, ordered[index].pinyin);
            REQUIRE_EQ(unset[index].fixed_position, 0);
            REQUIRE(unset[index].source == CandidateSource::DateTime);
        }
    }

    REQUIRE(SetConfiguredDateTimeDateFormat("'d'YYYY/M/D"));
    REQUIRE(SetConfiguredDateTimeTimeFormat("H'h'mm"));
    for (const char *keyword : {"rq", "riqi", "date"})
        REQUIRE_EQ(ConfiguredDateTimeFormat(keyword), std::string("'d'YYYY/M/D"));
    for (const char *keyword : {"sj", "shijian", "time"})
        REQUIRE_EQ(ConfiguredDateTimeFormat(keyword), std::string("H'h'mm"));
    for (const char *keyword : {"xq", "rqsj"})
        REQUIRE(ConfiguredDateTimeFormat(keyword).empty());

    const auto ordered = OrderedDateTimeCandidates("rq");
    const auto chosen = MixedDateTimeCandidates("rq", ConfiguredDateTimeFormat("rq"), 3);
    const auto now = metasequoia::local_modes::current_local_date_time();
    REQUIRE_EQ(chosen.size(), static_cast<size_t>(3));
    REQUIRE_EQ(chosen[0].word, metasequoia::local_modes::render_date_time_format("'d'YYYY/M/D", now));
    REQUIRE(chosen[0].source == CandidateSource::DateTime);
    REQUIRE_EQ(chosen[1].pinyin, ordered[0].pinyin);
    REQUIRE_EQ(chosen[2].pinyin, ordered[1].pinyin);
    REQUIRE(DateTimeKeywordForFormat(chosen[0].pinyin).empty());

    REQUIRE(SetConfiguredDateTimeDateFormat("YYYY.MM.DD"));
    const auto same = MixedDateTimeCandidates("rq", ConfiguredDateTimeFormat("rq"), 3);
    REQUIRE_EQ(same.size(), static_cast<size_t>(3));
    REQUIRE_EQ(std::count_if(same.begin(), same.end(), [&](const WordItem &item) { return item.word == same[0].word; }),
               static_cast<ptrdiff_t>(1));
}

TEST_CASE(date_time_format_setting_round_trips_and_ignores_invalid_values)
{
    ScopedConfigDirectory config_directory;
    REQUIRE(GetConfiguredDateTimeDateFormat().empty());
    REQUIRE(GetConfiguredDateTimeTimeFormat().empty());
    REQUIRE(SetConfiguredDateTimeDateFormat("YYYy年'\"'Mm月"));
    REQUIRE(SetConfiguredDateTimeTimeFormat("Aph:mm"));
    REQUIRE(!SetConfiguredDateTimeTimeFormat("'HH"));
    InitImeConfig();
    REQUIRE_EQ(GetConfiguredDateTimeDateFormat(), std::string("YYYy年'\"'Mm月"));
    REQUIRE_EQ(GetConfiguredDateTimeTimeFormat(), std::string("Aph:mm"));
    REQUIRE(SetConfiguredDateTimeTimeFormat(""));
    InitImeConfig();
    REQUIRE(GetConfiguredDateTimeTimeFormat().empty());

    const std::filesystem::path path = GetImeConfigPath();
    std::string text;
    {
        std::ifstream input(path, std::ios::binary);
        text.assign(std::istreambuf_iterator<char>(input), {});
    }
    const std::string key = "date_time_time_format = \"\"";
    REQUIRE(text.find(key) != std::string::npos);
    text.replace(text.find(key), key.size(), "date_time_time_format = \"'HH\"");
    {
        std::ofstream output(path, std::ios::binary | std::ios::trunc);
        output << text;
    }
    InitImeConfig();
    REQUIRE(GetConfiguredDateTimeTimeFormat().empty());
    std::ifstream input(path, std::ios::binary);
    REQUIRE_EQ(std::string(std::istreambuf_iterator<char>(input), {}), text);

    std::ifstream installed_file(MSIME_DEFAULT_CONFIG_PATH, std::ios::binary);
    const std::string installed(std::istreambuf_iterator<char>(installed_file), {});
    const std::string old = "[utility]\ndate_time_date_format = \"YY\"\ndate_time_time_format = \"H\"\n";
    const auto merged = toml::parse(MergeConfigIntoTemplate(installed, old, installed));
    REQUIRE_EQ(merged["utility"]["date_time_date_format"].value_or(std::string()), std::string("YY"));
    REQUIRE_EQ(merged["utility"]["date_time_time_format"].value_or(std::string()), std::string("H"));
}
