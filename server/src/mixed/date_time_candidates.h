#pragma once

#include "config/ime_config.h"
#include "engine/core/word_item.h"
#include "engine/local_modes/date_time_format.h"
#include "engine/local_modes/date_time_query.h"
#include "engine/user_dictionary/user_dictionary_journal.h"
#include <algorithm>
#include <cstddef>
#include <string>
#include <vector>

// Shift+T 模式、混输和展开的日期页共用这一份：按唤醒词查整组日期时间候选，套上学到的顺序和固定位置。
// 没有另选格式时，混输取的就是这里排第一的，所以 T 模式里调到第一的格式，混输里也跟着换。来源一律记 DateTime，
// 选词、置顶、固定位置靠它认出这是按格式 ID 记的候选。调频关闭时不用学到的顺序，和英文槽位一样。
inline std::vector<WordItem> OrderedDateTimeCandidates(const std::string &keyword,
                                                       const metasequoia::local_modes::LocalDateTime *now = nullptr)
{
    auto items = metasequoia::local_modes::query_date_time(keyword, now);
    for (auto &item : items)
        item.source = CandidateSource::DateTime;
    user_dictionary::apply_date_time_order(user_dictionary::default_user_db_path(),
                                           metasequoia::local_modes::date_time_category(keyword), items,
                                           GetConfiguredFrequencyAdjustment().mode != "disabled");
    return items;
}

inline std::string ConfiguredDateTimeFormat(const std::string &keyword)
{
    const std::string category = metasequoia::local_modes::date_time_category(keyword);
    if (category == "date")
        return GetConfiguredDateTimeDateFormat();
    if (category == "time")
        return GetConfiguredDateTimeTimeFormat();
    return {};
}

inline std::vector<WordItem> MixedDateTimeCandidates(const std::string &keyword, const std::string &pattern,
                                                     std::size_t limit)
{
    const auto now = metasequoia::local_modes::current_local_date_time();
    auto items = OrderedDateTimeCandidates(keyword, &now);
    const std::string text = metasequoia::local_modes::render_date_time_format(pattern, now);
    if (!text.empty())
    {
        items.erase(std::remove_if(items.begin(), items.end(), [&](const WordItem &item) { return item.word == text; }),
                    items.end());
        items.insert(items.begin(), WordItem(metasequoia::local_modes::date_time_category(keyword) + ":custom", text, 0,
                                             CandidateSource::DateTime));
    }
    if (items.size() > limit)
        items.resize(limit);
    // 固定位置说的是日期页里的位置，在普通候选里不作数，所以清掉，免得混输里的日期也被标成固定候选。
    for (auto &item : items)
        item.fixed_position = 0;
    return items;
}

// 格式 ID 以分组名开头（"date:ymd_dash"），由它反查出这组的唤醒词，调频时要拿整组的出厂顺序。
// datetime 组的五个唤醒词共用一份顺序，反查统一回 rqsj；"datetime:" 不以 "date:" 开头，两个前缀判断互不误认。
inline std::string DateTimeKeywordForFormat(const std::string &format_id)
{
    if (format_id == "date:custom" || format_id == "time:custom")
        return {};
    if (format_id.rfind("date:", 0) == 0)
        return "rq";
    if (format_id.rfind("time:", 0) == 0)
        return "sj";
    if (format_id.rfind("week:", 0) == 0)
        return "xq";
    if (format_id.rfind("datetime:", 0) == 0)
        return "rqsj";
    return {};
}
