#include "ipc/event_listener_internal.h"
#include "config/ime_config.h"
#include "defines/defines.h"
#include "engine/contracts/temporary_japanese_input.h"
#include "ipc/candidate_translation_policy.h"
#include "ipc/key_behaviors.h"
#include "utils/common_utils.h"
#include "utils/dr_dict_lookup_policy.h"

#include <new>

using namespace event_listener_detail;

namespace FanyNamedPipe
{
// Ctrl+Enter：上屏高亮候选右边的那条译文（副候选）。Ctrl+数字：上屏指定序号候选的那条译文
// （forced_index_in_page，0 起）。只有一条译义就直接上屏；有多条时把候选框整个换成这几条
// 译义，空格/数字键照常选一条上屏（见 ProcessSelectionKey 的译文分支）。
KeyOutcome Perform(const typing::CommitGloss &meaning, const typing::KeyRequest &, typing::TypingSession &session)
{
    const int forced_index_in_page = meaning.index_in_page;
    // 拿不到译文时回 NavigationIgnored：这颗键已经被 TSF 吃掉了，必须给一条回复，
    // 而且这条回复既不上屏也不给 wch 补标点。
    const Reply ignored{Global::DataFromServerMsgType::NavigationIgnored};
    const bool japanese = session.Engine() && session.Engine()->current_scheme_type() == SchemeType::JapaneseRomaji;
    if (IsCandidateSubPageActive() || IsUiLessMode() || japanese || !AnyCandidateTranslationsEnabled() ||
        session.candidate_list().ui.items.empty())
    {
        return ignored;
    }

    EnsureCandidatePageReady();
    // 取用户看着的那一页上的译文。
    const auto acting = ActingCandidatePage();

    const int highlighted_position = (std::max)(0, acting.selected);
    const int page_position = forced_index_in_page >= 0 ? forced_index_in_page : highlighted_position;
    const size_t index = static_cast<size_t>(page_position);
    if (index >= acting.glosses.size() || index >= acting.words.size())
    {
        return ignored;
    }
    const auto senses = FanyImeIpc::SplitTranslationGloss(wstring_to_string(acting.glosses[index]));
    if (senses.empty())
    {
        return ignored;
    }

    if (senses.size() == 1)
    {
        // Normal/CommitExactText/NormalVerbatim 的回复由 SendCurrentDataToClient 负责收尾（ClearState）。
        return Reply{Global::DataFromServerMsgType::CommitExactText,
                     string_to_wstring(CandidateTextForOutput(senses.front()))};
    }

    std::vector<WordItem> translation_items;
    translation_items.reserve(senses.size());
    for (const auto &sense : senses)
    {
        translation_items.emplace_back(std::string{}, sense, 0, CandidateSource::Fallback);
    }
    session.candidate_list().EnterTranslationPage(std::move(translation_items));
    RefreshCandidatePageUi(true);
    return ignored;
}

namespace
{
// 把查词交给候选窗的界面线程（WM_DR_DICT_LOOKUP）：隐藏候选窗和定位弹窗都在那里做。弹窗要开在候选窗本该在的
// 光标处，那个锚点（TSF 光标、UIA 兜底光标、会话锚点）只在界面线程上，而且得在隐藏把它清掉之前读——所以调用方
// 要先调这里，再 ClearState（它投递的隐藏消息排在这条后面）。没有可查的词或投递失败时返回 false。
bool PostDictionaryLookup(std::wstring word)
{
    word = DrDictLookup::NormalizeWord(word);
    if (word.empty() || !SessionOutlets().window.CandidateWindow() ||
        !SessionOutlets().window.IsWindow(SessionOutlets().window.CandidateWindow()))
        return false;
    auto *text = new (std::nothrow) std::wstring(std::move(word));
    if (!text)
        return false;
    if (!SessionOutlets().window.PostWindowMessage(SessionOutlets().window.CandidateWindow(), WM_DR_DICT_LOOKUP, 0,
                                                   reinterpret_cast<LPARAM>(text)))
    {
        delete text;
        return false;
    }
    return true;
}
} // namespace

// Ctrl+Shift+Enter：在 DR Dict 里查高亮候选。
// 查得到词时，效果等于先按 Esc 退出输入再打开词典：清掉组合、什么也不上屏。必须在弹窗抢走焦点之前清，
// 否则宿主失焦时会把还挂着的预编辑当成文字留下。清法与造词态 Esc 相同（HandleCreatingWordEscape）：
// ClearState，回空负载的 CompositionRestored，TSF 据此取消组合。
// 没有可查的词（开关关着时 TSF 读到的配置比这里新或旧的那一瞬、没有候选）就什么也不动，回 NavigationIgnored：
// TSF 已经吃了这颗键，必须给一条既不上屏也不补标点的回复，不能落进下面的普通回车分支把预编辑上屏。
// 查预编辑（Ctrl+Alt+Enter）不走这里，见 HandleDictionaryPreeditLookupFromHook。
KeyOutcome Perform(const typing::LookUpHighlighted &, const typing::KeyRequest &, const KeyOrigin &origin,
                   const typing::CandidateList &list)
{
    const uint64_t client_id = origin.client_id;
    std::wstring word;
    if (GetConfiguredDrDictLookupCandidateHotkey() && !list.ui.items.empty())
    {
        // 查的是用户看着的那一页上高亮的候选。
        EnsureCandidatePageReady();
        const auto acting = ActingCandidatePage();
        const size_t index = static_cast<size_t>((std::max)(0, acting.selected));
        if (index < acting.words.size())
        {
            word = acting.words[index];
        }
    }
    if (!PostDictionaryLookup(std::move(word)))
    {
        return Reply{Global::DataFromServerMsgType::NavigationIgnored};
    }
    // 不认 CompositionRestored 的旧 TSF 没法让它取消组合，只能保留组合、回空。
    if (SessionOutlets().reply.ClientNegotiatedCompositionRestore(client_id))
    {
        ClearState();
        return Reply{Global::DataFromServerMsgType::CompositionRestored, FanyImeCreatingWord::Format({{}, {}, {}, 0})};
    }
    return Reply{Global::DataFromServerMsgType::NavigationIgnored};
}

// Ctrl+Alt+Enter：在 DR Dict 里查当前预编辑。按键由 Server 的低级键盘钩子在候选窗显示时截下（Edge / Chrome
// 不把按着 Alt 的键交给 TSF），这里在工作线程上、按候选页所属的客户端执行。效果与上面相同：查得到词就先
// 打开词典，再像 Esc 一样清掉组合。TSF 没收到这颗键，没有回复可带，所以经 Worker 管道主动发 CancelComposition；
// 只对声明了 ServerCompositionCancel 的 TSF 这样做，旧 TSF 会忽略这条消息，两边就只查词、都不动组合。
void HandleDictionaryPreeditLookupFromHook(uint64_t client_id, uint64_t activation_epoch)
{
    if (!GetConfiguredDrDictLookupPreeditHotkey())
        return;
    const auto &composition = typing::Session().composition();
    std::wstring word = DrDictLookup::PreeditLookupText(
        string_to_wstring(composition.creating_word.prefix_text), string_to_wstring(composition.raw_input_with_cases),
        typing::Session().composition().InMode(typing::SpecialMode::TemporaryJapanese));
    if (!PostDictionaryLookup(std::move(word)))
        return;
    if (SessionOutlets().reply.ClientNegotiatedServerCompositionCancel(client_id) &&
        SessionOutlets().reply.SendToTsfWorkerThreadClientViaNamedpipe(
            client_id, activation_epoch, Global::DataFromServerMsgTypeToTsfWorkerThread::CancelComposition, L""))
    {
        ClearState();
    }
}
} // namespace FanyNamedPipe
