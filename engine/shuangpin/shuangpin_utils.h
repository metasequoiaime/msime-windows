#pragma once

#include "../core/data_path.h"
#include "../core/fuzzy_pinyin_options.h"
#include "shuangpin_profile.h"
#include <filesystem>
#include <string>
#include <unordered_set>

namespace shuangpin
{
std::string get_local_appdata_path();
std::string get_app_name();
std::filesystem::path get_data_file_path(const std::filesystem::path &relative_path);
} // namespace shuangpin

class ShuangpinUtil
{
  public:
    static std::string get_local_appdata_path();
    static const std::string app_name;

    static std::string cvt_single_sp_to_pinyin(std::string sp_str,
                                               const ShuangpinProfile &profile = GetXiaoheShuangpinProfile());
    static std::string pinyin_segmentation(std::string sp_str,
                                           const ShuangpinProfile &profile = GetXiaoheShuangpinProfile());
    // True when a delimiter-free chunk decodes to a syllable the shuangpin
    // segmentation accepts. pinyin_segmentation and the raw unit boundaries
    // (shuangpin::segment_raw_boundaries) both decide with this predicate so a
    // deleted unit can never disagree with the displayed segmentation.
    static bool is_accepted_syllable_code(const std::string &sp_str,
                                          const ShuangpinProfile &profile = GetXiaoheShuangpinProfile());
    // 两键解不成合法音节、但拼出的串（小鹤 sl 的 suang）按模糊音规则能翻成合法读音时返回那个串，
    // 否则返回空。
    static std::string fuzzy_only_spelling(const std::string &sp_str, const ShuangpinProfile &profile,
                                           metasequoia::FuzzyPinyinOptions fuzzy);
    // Every syllable cvt_single_sp_to_pinyin can produce, whatever the profile.
    static const std::unordered_set<std::string> &decodable_syllables();
    static std::string::size_type get_first_char_size(std::string words);
    static std::string::size_type count_utf8_chars(const std::string &str);
    static std::string extract_preview(std::string candidate);
    static bool is_all_complete_pinyin(std::string pure_pinyin, std::string seg_pinyin);
    static std::string convert_seg_shuangpin_to_seg_complete_pinyin(
        std::string seg_shangpin, const ShuangpinProfile &profile = GetXiaoheShuangpinProfile());

    static bool IsFullHelpMode(std::string pinyin, const ShuangpinProfile &profile = GetXiaoheShuangpinProfile());
    static std::string GetFullHelpCodes(std::string pinyin);
};
