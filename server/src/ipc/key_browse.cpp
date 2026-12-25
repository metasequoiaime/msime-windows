#include "ipc/event_listener_internal.h"
#include "ipc/key_behaviors.h"
#include "mixed/date_time_candidates.h"

using namespace event_listener_detail;

namespace FanyNamedPipe
{
// 把候选框换回 Ctrl+Enter 或选中「📅日期」之前的那一屏。子页期间输入串一个字都没动，session
// 里的候选还是原来那批，所以这里直接把存下来的 items / 页码 / 高亮位放回去。子页期间切过字形时，
// 放回的列表还是按旧字形展开的写法，要按当前字形换写法，显示与上屏才跟得上切换。随后这颗按键
// 继续走它本来的流程，就像子页从来没出现过一样。
void ExitCandidateSubPage()
{
    if (!typing::Session().candidate_list().ExitSubPage())
    {
        return;
    }
    RefreshCandidatePageUi(false);
    if (typing::Session().candidate_list().CharacterSet() != GetConfiguredCharacterSet())
        RespellCandidatesForCharacterSetChange();
}

// 混输里的「📅日期」入口：把候选框换成这组的全部格式（顺序与 Shift+T 模式同一份），空格/数字键
// 照常选一条上屏，其它键先换回原来那一屏（见 HandleImeKey）。
bool EnterDateTimeCandidatePage(const std::string &keyword)
{
    if (IsCandidateSubPageActive())
    {
        return false;
    }
    auto items = OrderedDateTimeCandidates(keyword);
    if (items.empty())
    {
        return false;
    }
    typing::Session().candidate_list().EnterDateTimePage(keyword, std::move(items));
    RefreshCandidatePageUi(true);
    PushUiLessCandidatesToOwner();
    return true;
}

void RebuildDateTimeCandidatePage()
{
    auto &list = typing::Session().candidate_list();
    if (!list.DateTimePageActive())
    {
        return;
    }
    list.RebuildDateTimePage(OrderedDateTimeCandidates(list.DateTimeKeyword()));
    RefreshCandidatePageUi(true);
}

void LeaveSubPage(SettleScope &)
{
    ExitCandidateSubPage();
}

void PrepareJapaneseCandidatePage(SettleScope &scope)
{
    scope.progress.japanese_page_ready =
        EnsureCandidatePageForComposition(scope.origin.client_id, scope.origin.activation_epoch);
}
} // namespace FanyNamedPipe
