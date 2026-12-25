#pragma once

#include "word_item.h"

#ifdef _MSC_VER
#pragma warning(push)
#pragma warning(error : 4062)
#endif

constexpr bool is_dictionary_row_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
        return true;
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::DateTime:
    case CandidateSource::Collocation:
    case CandidateSource::Symbol:
        return false;
    }
    return false;
}

// 猜出来的整句来源：词格 Generated、Google 解码器 Fallback，神经整句
// NeuralDesktop / NeuralKeyboard，以及 octagram 语法模型重排的 Collocation。
// 它们都不是词库里已有的行，落库/学习判定同类处理。
constexpr bool is_guessed_sentence_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::Collocation:
        return true;
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::DateTime:
    case CandidateSource::Symbol:
        return false;
    }
    return false;
}

constexpr bool is_online_suggestion_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
        return true;
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::DateTime:
    case CandidateSource::Collocation:
    case CandidateSource::Symbol:
        return false;
    }
    return false;
}

// 普通候选的来源：混输各来源（云、AI、英文、emoji、颜文字、符号、日期时间）与快捷短语以外的本地候选。
// NormalizeMixedCandidateOrder 按来源分拣时把快捷短语算作本地候选（它的 default 分支），与这里不同：
// 那里决定谁按异步来源重摆，这里决定字母词与符号能占谁的位置。加新来源时两处都要看。
constexpr bool takes_ordinary_slot_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::Collocation:
        return true;
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::DateTime:
    case CandidateSource::Symbol:
        return false;
    }
    return false;
}

// 合成候选的 word 不是词库里的词：反查要么查不到，要么撞上一个同形的无关词。辅助码注解也靠
// 这条名单排除，两处共用一份，别各写一排。
constexpr bool is_synthesized_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::Generated:
    case CandidateSource::DateTime:
    case CandidateSource::Symbol:
        return true;
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::Collocation:
        return false;
    }
    return false;
}

constexpr bool is_mixed_insert_source(CandidateSource source) noexcept
{
    switch (source)
    {
    case CandidateSource::Emoji:
    case CandidateSource::Kaomoji:
    case CandidateSource::DateTime:
    case CandidateSource::Symbol:
        return true;
    case CandidateSource::Database:
    case CandidateSource::UserDatabase:
    case CandidateSource::CloudSuggestion:
    case CandidateSource::AiSuggestion:
    case CandidateSource::EnglishDictionary:
    case CandidateSource::QuickPhrase:
    case CandidateSource::Generated:
    case CandidateSource::Fallback:
    case CandidateSource::NeuralDesktop:
    case CandidateSource::NeuralKeyboard:
    case CandidateSource::Collocation:
        return false;
    }
    return false;
}

#ifdef _MSC_VER
#pragma warning(pop)
#endif
