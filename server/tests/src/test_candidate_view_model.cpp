#include "window/candidate_view_model.h"
#include "tests/includes/test_framework.h"

namespace
{
std::vector<std::string> SplitAtApostrophes(const std::string &segmentation)
{
    std::vector<std::string> segments;
    std::string current;
    for (const char ch : segmentation)
    {
        if (ch == '\'')
        {
            segments.push_back(current);
            current.clear();
        }
        else
        {
            current += ch;
        }
    }
    if (!current.empty())
        segments.push_back(current);
    return segments;
}

std::string LveForLue(std::string syllable)
{
    if (syllable == "lue")
        syllable = "lve";
    return syllable;
}
} // namespace

TEST_CASE(fuzzy_pinyin_hint_uses_canonical_quanpin_instead_of_the_typed_code)
{
    WordItem quanpin("qin'dian", "亲电", 100, CandidateSource::Database, "qing'dian");
    CandidateViewItem quanpin_view;
    quanpin_view.text = quanpin.word;
    REQUIRE_EQ(FuzzyPinyinDisplayReading(quanpin), std::string("qing'dian"));
    REQUIRE(ApplyFuzzyPinyinHint(quanpin_view, true, {"qin", "dian"}, {"qing", "dian"}, nullptr));
    REQUIRE_EQ(quanpin_view.text, std::string("亲(qing)电"));

    WordItem shuangpin("qidi", "亲电", 100, CandidateSource::Database, "qing'dian");
    REQUIRE_EQ(FuzzyPinyinDisplayReading(shuangpin), std::string("qing'dian"));
}

TEST_CASE(fuzzy_pinyin_hint_marks_only_the_characters_with_changed_readings)
{
    CandidateViewItem item;
    item.text = "亲电";
    REQUIRE(ApplyFuzzyPinyinHint(item, true, {"qin", "dian"}, {"qing", "dian"}, nullptr));
    REQUIRE_EQ(item.text, std::string("亲(qing)电"));
    REQUIRE_EQ(CandidateViewHtml(item), std::string("亲(qing)电"));

    CandidateViewItem both;
    both.text = "中心";
    REQUIRE(ApplyFuzzyPinyinHint(both, true, {"zong", "xin"}, {"zhong", "xing"}, nullptr));
    REQUIRE_EQ(both.text, std::string("中(zhong)心(xing)"));

    CandidateViewItem hidden;
    hidden.text = "亲电";
    REQUIRE(!ApplyFuzzyPinyinHint(hidden, false, {"qin", "dian"}, {"qing", "dian"}, nullptr));
    REQUIRE_EQ(hidden.text, std::string("亲电"));

    CandidateViewItem no_difference;
    no_difference.text = "亲电";
    REQUIRE(!ApplyFuzzyPinyinHint(no_difference, true, {"qing", "dian"}, {"qing", "dian"}, nullptr));
    REQUIRE_EQ(no_difference.text, std::string("亲电"));

    CandidateViewItem mismatched;
    mismatched.text = "亲";
    REQUIRE(!ApplyFuzzyPinyinHint(mismatched, true, {"qin", "dian"}, {"qing", "dian"}, nullptr));
    REQUIRE_EQ(mismatched.text, std::string("亲"));
}

TEST_CASE(candidate_view_escapes_text_and_translation_without_turning_them_into_markup)
{
    CandidateViewItem item;
    item.text = "<&,\"";
    item.annotation = " AB";
    item.badge = " cloud";
    item.translation = "<gloss>,";
    item.fixed_position = true;
    REQUIRE_EQ(CandidateViewHtml(item), std::string("<span style=\"color:#379AD3\">&lt;&amp;,&quot; AB cloud</span>"
                                                    "<span class=\"cand-translation\">&lt;gloss&gt;,</span>"));
    REQUIRE_EQ(item.text, std::string("<&,\""));
}

TEST_CASE(candidate_view_keeps_commas_and_private_use_characters)
{
    CandidateViewItem item;
    item.text = "a,\xEF\x80\x80";
    item.translation = "b,\xEF\x80\x80";
    REQUIRE_EQ(CandidateViewHtml(item),
               std::string("a,\xEF\x80\x80<span class=\"cand-translation\">b,\xEF\x80\x80</span>"));
}

// 词性与分隔符各包一层 span，皮肤靠 .cand-pos / .cand-sep 给它们单独配色；分段里的文本同样要转义。
TEST_CASE(candidate_view_wraps_part_of_speech_and_separators_in_translation)
{
    CandidateViewItem item;
    item.text = "笑";
    item.translation = "adj. <spreading>; n. laugh";
    REQUIRE_EQ(CandidateViewHtml(item), std::string("笑<span class=\"cand-translation\">"
                                                    "<span class=\"cand-pos\">adj.</span> &lt;spreading&gt;"
                                                    "<span class=\"cand-sep\">;</span> "
                                                    "<span class=\"cand-pos\">n.</span> laugh</span>"));
}

TEST_CASE(candidate_view_pos_toggle_updates_display_and_refresh_signature)
{
    const std::string raw = "adj. <spreading>; n. laugh";
    CandidateViewItem item;
    item.text = "笑";
    item.translation = FanyImeIpc::FormatTranslationGlossForDisplay(raw, true);
    const auto shown_html = CandidateViewHtml(item);
    const auto shown_signature = CandidatePageSignature({item});
    const CandidateFramePageState page{2, 1, true, true};
    const auto shown_frame = CandidateFrameSignature(L"xiao", {item}, 10, 20, page);

    item.translation = FanyImeIpc::FormatTranslationGlossForDisplay(raw, false);
    REQUIRE_EQ(item.translation, std::string("<spreading>; laugh"));
    REQUIRE_EQ(CandidateViewHtml(item), std::string("笑<span class=\"cand-translation\">&lt;spreading&gt;"
                                                    "<span class=\"cand-sep\">;</span> laugh</span>"));
    REQUIRE(shown_signature != CandidatePageSignature({item}));
    REQUIRE(shown_frame != CandidateFrameSignature(L"xiao", {item}, 10, 20, page));

    item.translation = FanyImeIpc::FormatTranslationGlossForDisplay(raw, true);
    REQUIRE_EQ(CandidateViewHtml(item), shown_html);
    REQUIRE_EQ(CandidatePageSignature({item}), shown_signature);
    REQUIRE_EQ(CandidateFrameSignature(L"xiao", {item}, 10, 20, page), shown_frame);
}

TEST_CASE(candidate_page_signature_distinguishes_comma_split_between_items)
{
    CandidateViewItem ab, c, a, bc;
    ab.text = "a,b";
    c.text = "c";
    a.text = "a";
    bc.text = "b,c";
    REQUIRE(CandidatePageSignature({ab, c}) != CandidatePageSignature({a, bc}));
    REQUIRE_EQ(CandidatePageSignature({ab, c}), CandidatePageSignature({ab, c}));
}

TEST_CASE(candidate_frame_signature_includes_page_state)
{
    CandidateViewItem item;
    item.text = "candidate";
    const std::vector<CandidateViewItem> views{item};
    const CandidateFramePageState page{0, 1, false, true};
    const std::wstring original = CandidateFrameSignature(L"preedit", views, 10, 20, page);

    REQUIRE_EQ(original, CandidateFrameSignature(L"preedit", views, 10, 20, page));
    CandidateFramePageState changed = page;
    changed.page_index = 2;
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 10, 20, changed));
    changed = page;
    changed.has_previous_page = true;
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 10, 20, changed));
    changed = page;
    changed.has_next_page = false;
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 10, 20, changed));
}

TEST_CASE(candidate_frame_signature_keeps_preedit_selection_and_caret)
{
    CandidateViewItem first, second;
    first.text = "first";
    second.text = "second";
    const std::vector<CandidateViewItem> views{first, second};
    const CandidateFramePageState page{0, 1, false, true};
    const std::wstring original = CandidateFrameSignature(L"preedit", views, 10, 20, page);

    CandidateFramePageState changed = page;
    changed.selected_index = 1;
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 10, 20, changed));
    REQUIRE(original != CandidateFrameSignature(L"edited", views, 10, 20, page));
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 11, 20, page));
    REQUIRE(original != CandidateFrameSignature(L"preedit", views, 10, 21, page));
}

TEST_CASE(candidate_frame_signature_keeps_length_prefixed_candidate_identity)
{
    CandidateViewItem ab, c, a, bc;
    ab.text = "a,b";
    c.text = "c";
    a.text = "a";
    bc.text = "b,c";

    const CandidateFramePageState page{0, 0, false, true};
    REQUIRE(CandidateFrameSignature(L"", {ab, c}, 10, 20, page) != CandidateFrameSignature(L"", {a, bc}, 10, 20, page));
}

TEST_CASE(fixed_position_candidates_get_pin_badge_visible_in_both_backends)
{
    CandidateViewItem item;
    item.text = "你好";
    item.badge = " cloud";
    item.fixed_position = true;
    ApplyFixedPositionBadge(item, true, "paperclip");
    // 追加而非覆盖：徽标并存时顺序稳定；候选串里固定词条整体落在蓝色 span 内。
    REQUIRE_EQ(item.badge, std::string(" cloud \xF0\x9F\x93\x8E"));
    REQUIRE_EQ(CandidateViewHtml(item),
               std::string("<span style=\"color:#379AD3\">你好 cloud \xF0\x9F\x93\x8E</span>"));

    // 样式枚举逐个映射，存储的是名字而不是字面 emoji
    CandidateViewItem pinned;
    pinned.text = "钉";
    pinned.fixed_position = true;
    ApplyFixedPositionBadge(pinned, true, "pushpin");
    REQUIRE_EQ(pinned.badge, std::string(" \xF0\x9F\x93\x8C"));
    CandidateViewItem dotted;
    dotted.text = "点";
    dotted.fixed_position = true;
    ApplyFixedPositionBadge(dotted, true, "dot");
    REQUIRE_EQ(dotted.badge, std::string(" \xE2\x97\x8F"));

    // 开关关闭：不加徽标，但整条仍走蓝色 span（固定状态本身还有颜色提示）
    CandidateViewItem hidden;
    hidden.text = "你好";
    hidden.fixed_position = true;
    ApplyFixedPositionBadge(hidden, false, "paperclip");
    REQUIRE(hidden.badge.empty());
    REQUIRE_EQ(CandidateViewHtml(hidden), std::string("<span style=\"color:#379AD3\">你好</span>"));

    // 未列入白名单的样式不加徽标，手改 TOML 写错也不会渲染出畸形标记
    CandidateViewItem bogus;
    bogus.text = "你好";
    bogus.fixed_position = true;
    ApplyFixedPositionBadge(bogus, true, "smiley");
    REQUIRE(bogus.badge.empty());

    // 未固定的词条不加徽标。
    CandidateViewItem plain;
    plain.text = "世界";
    ApplyFixedPositionBadge(plain, true, "paperclip");
    REQUIRE(plain.badge.empty());
    REQUIRE_EQ(CandidateViewHtml(plain), std::string("世界"));
}

TEST_CASE(ai_suggestion_badge_switches_between_robot_and_whale)
{
    // 出厂默认是 🤖：与改动前的硬编码值逐字节一致，升级不改变默认观感。
    REQUIRE_EQ(AiSuggestionBadge("robot"), std::string(" \xF0\x9F\xA4\x96"));
    REQUIRE_EQ(AiSuggestionBadge("whale"), std::string(" \xF0\x9F\x90\xB3"));

    // 映射表同时是配置层白名单：已知样式有各自的字形，未知样式没有。
    REQUIRE(AiSuggestionBadgeGlyph("robot") != nullptr);
    REQUIRE(AiSuggestionBadgeGlyph("whale") != nullptr);
    REQUIRE(AiSuggestionBadgeGlyph("") == nullptr);
    REQUIRE(AiSuggestionBadgeGlyph("smiley") == nullptr);

    // 未列入白名单的样式按出厂默认处理，手改 TOML 写错也不会让 AI 候选失去来源标识。
    REQUIRE_EQ(AiSuggestionBadge(""), AiSuggestionBadge("robot"));
    REQUIRE_EQ(AiSuggestionBadge("smiley"), AiSuggestionBadge("robot"));

    // 徽标经既有 badge 通道渲染进词条文本，两种样式在两个后端都可见。
    CandidateViewItem whale;
    whale.text = "联想";
    whale.badge = AiSuggestionBadge("whale");
    REQUIRE_EQ(whale.badge, std::string(" \xF0\x9F\x90\xB3"));
    REQUIRE_EQ(CandidateViewHtml(whale), std::string("联想 \xF0\x9F\x90\xB3"));

    CandidateViewItem robot;
    robot.text = "联想";
    robot.badge = AiSuggestionBadge("robot");
    REQUIRE_EQ(robot.badge, std::string(" \xF0\x9F\xA4\x96"));
    REQUIRE_EQ(CandidateViewHtml(robot), std::string("联想 \xF0\x9F\xA4\x96"));

    // AI 徽标是覆盖而非追加：同一词条既固定又是 AI 候选时，两个徽标并存且各占一段。
    CandidateViewItem both;
    both.text = "联想";
    both.fixed_position = true;
    both.badge = AiSuggestionBadge("whale");
    ApplyFixedPositionBadge(both, true, "paperclip");
    REQUIRE_EQ(both.badge, std::string(" \xF0\x9F\x90\xB3 \xF0\x9F\x93\x8E"));
}

TEST_CASE(candidate_phonetic_is_drawn_before_the_translation)
{
    CandidateViewItem view;
    view.text = "apple";
    view.translation = "n. 苹果";
    view.phonetic = "ˈæpl";
    REQUIRE(CandidateViewHtml(view).find("<span class=\"cand-pos\">/ˈæpl/</span>  <span class=\"cand-translation\">") !=
            std::string::npos);
    // 只有音标、没有译文（英文候选的音标不依赖翻译开关）。
    view.translation.clear();
    REQUIRE_EQ(CandidateViewHtml(view), std::string("apple<span class=\"cand-pos\">/ˈæpl/</span>"));
}

TEST_CASE(fuzzy_hint_basis_uses_the_row_own_reading_for_a_resegmented_full_pinyin_row)
{
    WordItem item("suang'fang", "双方", 500634, CandidateSource::Database, "shuang'fang");
    item.fuzzy = true;
    const auto basis = FuzzyPinyinTypedSegments(item, false, {"su", "ang", "fang"}, 2, SplitAtApostrophes);
    REQUIRE(basis == (std::vector<std::string>{"suang", "fang"}));
    CandidateViewItem view;
    view.text = item.word;
    REQUIRE(ApplyFuzzyPinyinHint(view, true, basis, SplitAtApostrophes(FuzzyPinyinDisplayReading(item)), nullptr));
    REQUIRE_EQ(view.text, std::string("双(shuang)方"));
}

TEST_CASE(fuzzy_hint_basis_falls_back_to_the_scheme_segmentation_for_an_undelimited_row_reading)
{
    // 整句一类候选的 pinyin 是不带分隔的原串，切不出逐字音节时退回方案层切分，提示照旧出现。
    std::vector<WordItem> items{WordItem("linyibian", "另一边", 100, CandidateSource::Generated, "ling'yi'bian")};
    items[0].fuzzy = true;
    std::vector<CandidateViewItem> views(1);
    views[0].text = items[0].word;
    ApplyFuzzyPinyinHintsToPage(items.begin(), items.end(), views, SchemeType::Quanpin, "lin'yi'bian",
                                SplitAtApostrophes, nullptr);
    REQUIRE_EQ(views[0].text, std::string("另(ling)一边"));
}

TEST_CASE(fuzzy_pinyin_hint_page_marks_only_the_first_changed_fuzzy_candidate)
{
    std::vector<WordItem> items{
        WordItem("qin'dian", "亲电", 100, CandidateSource::Database, "qin'dian"),
        WordItem("zan'lue", "战略", 90, CandidateSource::Database, "zhan'lve"),
        WordItem("zan'lan", "展览", 80, CandidateSource::Database, "zhan'lan"),
    };
    items[1].fuzzy = true;
    items[2].fuzzy = true;
    std::vector<CandidateViewItem> views(items.size());
    for (std::size_t i = 0; i < items.size(); ++i)
    {
        views[i].text = items[i].word;
    }
    ApplyFuzzyPinyinHintsToPage(items.begin(), items.end(), views, SchemeType::Quanpin, "", SplitAtApostrophes,
                                LveForLue);
    REQUIRE_EQ(views[0].text, std::string("亲电"));
    REQUIRE_EQ(views[1].text, std::string("战(zhan)略"));
    REQUIRE_EQ(views[2].text, std::string("展览"));
}