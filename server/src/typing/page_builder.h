#pragma once

#include "global/globals.h"
#include "typing/annotations.h"
#include "typing/candidate_list.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace typing
{
struct GlossDisplay
{
    bool enabled = false;
    bool show_pos = true;
    bool single_sense = false;
    std::string target_language = "en";
};

// 组一页要看的全部设置与引擎侧事实。六个回调都必须给，组页时不判空。
struct PageSettings
{
    SchemeType scheme = SchemeType::Quanpin;
    std::string typed_pinyin;
    std::string configured_character_set = "simplified";
    bool radical_composition = false;
    bool ui_less = false;

    bool helpcode_hints = false;
    bool wubi_mixed_pinyin = false;
    bool wubi_code_hint = false;
    std::string ai_badge;
    bool show_sentence_source_badge = false;
    std::string collocation_badge;
    bool show_autocorrect_marker = false;
    bool show_fuzzy_pinyin_hint = false;

    GlossDisplay chinese_gloss;
    GlossDisplay english_gloss{false, true, false, "zh"};
    bool english_phonetics = false;
    bool chinese_phonetics = false;

    bool v_mode_composition = false;
    bool expand_panel_open = false;

    std::function<std::string(const std::string &)> to_traditional;
    std::function<std::string(const std::string &)> to_simplified;
    std::function<std::string(const std::string &word, bool uppercase_all)> helpcode_annotation;
    std::function<std::string(const std::string &word)> wubi_annotation;
    std::function<bool()> can_expand_candidates;
    std::function<std::string(const WordItem &)> dock_word;
};

struct PageBuild
{
    std::shared_ptr<Global::CandidatePageSnapshot> snapshot;
    std::vector<std::string> phonetic_terms;
    int max_word_length = 2;
};

PageBuild BuildPage(CandidateList &list, const Annotations &annotations, const PageSettings &settings);
} // namespace typing
