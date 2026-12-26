#pragma once

#include "engine/core/input_session.h"
#include "engine/shuangpin/shuangpin_dictionary.h"
#include <Windows.h>
#include <string>
#include <vector>
#include <optional>

class IInputSession
{
  public:
    using WordItem = DictionaryUlPb::WordItem;

    using SelectionTransition = metasequoia::InputSession::SelectionTransition;
    using CloudQueryState = metasequoia::InputSession::CloudQueryState;
    using CreatingWordProgress = metasequoia::InputSession::CreatingWordProgress;
    using ShuangpinPreeditForms = metasequoia::InputSession::ShuangpinPreeditForms;

    virtual ~IInputSession() = default;

    virtual void handle_key(UINT vk, UINT modifiers_down, WCHAR wch) = 0;
    virtual void recompute_candidates() = 0;
    // 只把当前配置重新下发给引擎（幂等，不重算候选）。打字闸门收尾那次重查被守卫跳过时，
    // 用它把效果档放回来，否则这条组合剩下的展开/翻页查询都按打字中的配置走。
    virtual void refresh_configuration()
    {
    }
    virtual SchemeType current_scheme_type() const = 0;
    virtual void switch_scheme(SchemeType scheme_type) = 0;

    virtual void reset_state() = 0;
    virtual void reset_cache() = 0;
    // 只失效整句排序（神经重排结果到达时用），不重算候选。
    virtual void reset_sentence_cache() = 0;

    virtual const std::vector<WordItem> &get_candidates() const = 0;
    // 只判断还能不能展开首字母候选，不改候选；候选窗据此决定满页末页的下一页箭头。
    virtual bool can_expand_initial_candidates() const = 0;
    virtual bool expand_initial_candidates() = 0;
    virtual std::string get_helpcode_annotation(const std::string &word, bool uppercase_all) const = 0;
    // 五笔会话里按词反查当前版本的全码，返回带括号的显示串（"(khk)"）。只在候选注解上用，
    // 不参与查询与上屏；非五笔会话、词不在码表时为空。非 const：反查要懒准备查询语句，同 find_candidate。
    virtual std::string get_wubi_code_annotation(const std::string &)
    {
        return {};
    }
    virtual std::optional<WordItem> find_candidate(const std::string &, const std::string &)
    {
        return std::nullopt;
    }
    // U 模式拆字反查：code 是唤醒键 U 之后的部件拼音连写（双拼下是部件的双拼码），拆字表按本会话
    // 捕获的资源布局解析，语义见 engine local_modes::query_radical。双拼方案由调用方按配置传入，
    // 和 emoji、超级简拼一样不靠默认的小鹤。默认没有候选。
    virtual std::vector<WordItem> query_radical(const std::string &, SchemeType, const ShuangpinProfile &) const
    {
        return {};
    }

    virtual const std::string &get_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_sequence_with_cases() const = 0;
    virtual const std::string &get_pure_pinyin_sequence() const = 0;
    virtual const std::string &get_pinyin_segmentation() const = 0;
    virtual std::string get_pinyin_segmentation_with_cases() const = 0;
    // 双拼的原串切分与转换后的全拼切分，语义见 engine 同名方法。默认（非双拼会话）为空。
    virtual ShuangpinPreeditForms get_shuangpin_preedit_forms() const
    {
        return {};
    }
    // Raw offsets where one input unit starts, for segment deletion. Empty when
    // the scheme or mode has no unit model.
    virtual std::vector<std::size_t> segment_raw_boundaries() const = 0;
    virtual std::string get_quanpin() const = 0;
    virtual bool is_all_complete_pure_pinyin() const = 0;
    // 整串能否读成拼音（允许简拼声母和打到一半的音节），语义见 engine 同名方法。
    virtual bool reads_as_pinyin() const = 0;
    // Engine fact for wubi auto-commit: the composition is a complete four-letter wubi code the
    // table answered with exactly one candidate. The Server decides whether the setting makes that
    // commit immediately; the engine only reports it.
    virtual bool wubi_unique_four_code() const = 0;
    // Engine fact for wubi top-word commit: a complete four-letter code the table answered, no
    // uniqueness required. The Server commits the first candidate when the user types past it.
    virtual bool wubi_four_code_is_complete() const = 0;
    virtual bool zhuyin_list_open() const
    {
        return false;
    }
    virtual std::string zhuyin_converted_text() const
    {
        return {};
    }
    virtual std::string take_zhuyin_committed()
    {
        return {};
    }
    virtual bool select_zhuyin_candidate(std::size_t)
    {
        return false;
    }
    virtual bool has_active_helpcode() const = 0;
    // 光标停在 caret 处时反引号能否作为句中辅助码插进编码串，语义见 engine
    // accepts_mid_sentence_helpcode_marker_at。默认不能。
    virtual bool accepts_mid_sentence_helpcode_marker(std::size_t) const
    {
        return false;
    }
    // 光标停在 caret 处时能否开一段双拼末尾辅助码（间接），语义见 engine accepts_end_helpcode_marker_at。
    // 默认不能。
    virtual bool accepts_end_helpcode_marker(std::size_t) const
    {
        return false;
    }
    // 光标停在 caret 处时 / 能否作为直接辅助码四码后的终止键插进编码串，语义见 engine
    // accepts_direct_helpcode_slash_at。默认不能。
    virtual bool accepts_direct_helpcode_slash(std::size_t) const
    {
        return false;
    }
    // 直接辅助码下用 ; 进入末尾辅助码时，typed（光标在末尾）去掉各音节辅码后的纯双拼；不能这样改写时为空。
    // 语义见 engine direct_helpcode_end_trigger_prefix。默认不能。
    virtual std::optional<std::string> direct_helpcode_end_trigger_prefix(const std::string &)
    {
        return std::nullopt;
    }
    // 翻页键触发辅助码：翻页后敲的字母要接在哪个串后面（以末尾段开头结尾）；不能进辅助码时为空。
    // 语义见 engine paging_helpcode_prefix。默认不能。
    virtual std::optional<std::string> paging_helpcode_prefix(const std::string &)
    {
        return std::nullopt;
    }
    // 当前输入带着生效的句中辅助码约束（候选是筛过的）。默认没有。
    virtual bool has_mid_sentence_helpcode() const
    {
        return false;
    }
    // 去掉句中辅助码约束后的候选，调频拿它当排位参照，语义见 engine 同名方法。默认空。
    virtual std::vector<WordItem> candidates_without_mid_sentence_helpcode()
    {
        return {};
    }

    // 本会话最近上屏的文本，给神经整句重排当前文。空实现：除引擎会话外没人需要前文。
    virtual void set_rescoring_context(std::string)
    {
    }

    virtual void set_pinyin_sequence(const std::string &pinyin_sequence) = 0;
    virtual void set_pinyin_sequence_with_cases(const std::string &pinyin_sequence) = 0;
    // 随上面两个调用一起设：这一串是五笔会话里特殊模式（T/V）的字面输入，语义见 engine
    // InputSession::set_wubi_literal_input。默认什么也不做。
    virtual void set_wubi_literal_input(bool)
    {
    }

    // R2 光标前缀重算：把组合态光标喂给会话，nullopt = 串尾（整串解码，默认）。
    // 语义与 engine/core/input_session.h 的同名方法一致；只更新状态，候选在下一次
    // recompute_candidates() 时按新边界重解。
    virtual void set_caret(std::optional<std::size_t> caret) = 0;
    // 当前解码消费的 raw 长度：光标 floor 到最后一个完整单元边界；未设光标或方案无
    // 单元模型时等于 raw 长度（整串解码）。
    virtual std::size_t prefix_end() const = 0;
    // raw[prefix_end, size)：本次解码未消费的原始后缀，前缀覆盖整串时为空。
    virtual std::string pending_suffix() const = 0;

    virtual int store_user_phrase(std::string pinyin, std::string word) = 0;
    // permanent：造词模式里亲手造的词，直接正式入库、不参与临时新词过期。
    // 见 metasequoia::InputSession::deferred_user_phrase_write。
    virtual std::function<bool()> deferred_user_phrase_write(std::string pinyin, std::string word, bool canonical,
                                                             bool permanent) = 0;
    // remove_candidate 没有出错时的返回值（引擎各词库的 OK）：拼音、五笔词库删除成功时返回它。日语方案不支持删词，
    // 什么都不做也返回它，要确认真的删了词的调用方得自己排除日语候选。单字母输入不删、词库删除失败都返回 -1。
    static constexpr int kRemoveCandidateSucceeded = 0;
    // 混输组合里五笔与拼音候选共存，删除必须带上候选自己的方案。
    virtual int remove_candidate(std::string pinyin, std::string word, SchemeType scheme) = 0;
    virtual int cache_dynamic_candidate(const std::string &pinyin, const std::string &word, CandidateSource source) = 0;
    // SchemeType 标明被选中候选由哪个方案产出，五笔与拼音混输时上屏推进按它分流。
    virtual SelectionTransition advance_composition_after_selection(
        const std::string &selected_pinyin, const std::string &selected_word,
        const std::string &selected_canonical_pinyin, SchemeType selected_scheme = SchemeType::Quanpin) = 0;
    virtual CloudQueryState get_cloud_query_state() const = 0;
    virtual std::optional<metasequoia::OnlineQuery> online_query() const = 0;
    virtual bool apply_online_candidate(const metasequoia::OnlineQuery &query, std::string candidate,
                                        CandidateSource source) = 0;
    virtual CreatingWordProgress update_creating_word_progress(
        const std::string &current_pinyin, const std::string &current_word, const std::string &selected_word,
        const SelectionTransition &selection_transition) const = 0;
};
