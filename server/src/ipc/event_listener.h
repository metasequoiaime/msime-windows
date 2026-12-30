#pragma once

#include "typing/typing_session.h"

#include "ipc/window_phase.h"
#include <memory>
#include <string>
#include <vector>
#include <mutex>
#include <condition_variable>
#include <queue>
#include <atomic>
#include <cstdint>
#include "session/input_session.h"
#include "english/english_ime.h"
#include "mixed/mixed_candidates.h"
#include "engine/contracts/temporary_japanese_input.h"

inline std::condition_variable pipe_queueCv;
inline std::atomic_bool pipe_running = true;
// Collapse bursty TSF show/move packets so the UI thread lays out once against
// the latest Global::caret_anchor instead of on every cloud refresh
// or layout notification.
inline std::atomic<bool> g_candidate_show_msg_pending{false};
// 最近一次投出显示请求的 GetTickCount64，只给诊断日志算耗时用。
inline std::atomic<unsigned long long> g_candidate_show_posted_tick{0};
inline std::atomic<bool> g_candidate_move_msg_pending{false};

namespace FanyNamedPipe
{
FanyImeTemporaryJapanese::Policy TemporaryJapanesePolicy();
std::wstring TemporaryJapanesePolicyPayload();
enum class CandidateUiAction
{
    Commit,
    Pin,
    Delete,
    FixPosition,
    ClearPosition,
    PageUp,
    PageDown,
};

void WorkerThread();
void EventListenerLoopThread();
void AuxPipeEventListenerLoopThread();
void TsfDiagnosticPipeEventListenerLoopThread();
void ToTsfPipeEventListenerLoopThread();
void ToTsfWorkerThreadPipeEventListenerLoopThread();
void LegacyPipeListenerThread();

// Delivers an activation that arrived before the candidate window existed. Call
// once the window is available; a no-op when nothing was deferred.
void ReplayDeferredClientActivation();

void PrepareCandidateList(uint64_t client_id, uint64_t activation_epoch);
void ClearState();
void RegisterStatusSnapshotWindow(HWND toolbar_window);
void EnqueueCloudCandidate(const std::string &candidate, const std::string &pinyin, uint64_t generation);
void EnqueueAiCandidate(const std::string &candidate, const std::string &identity, uint64_t generation);
// 神经整句重排的后台线程算完一批后调这个；见 event_listener_async_candidates.cpp 的 ApplyRescoredOrder。
void EnqueueRescoredCandidates();
void CancelCloudCandidateRequest();
void EnqueueEnglishCandidates(std::vector<WordItem> candidates, const std::string &input, uint64_t generation);
void EnqueueCandidateTranslations(std::vector<EnglishIme::TranslationResult> results, uint64_t generation,
                                  bool merge = false);
void EnqueueMixedCandidates(MixedCandidates::Result result, const std::string &input, uint64_t generation);
// 候选旁的音标（english.db）查完了。任意线程调用。
void EnqueueCandidatePhonetics(std::vector<EnglishIme::Phonetic> phonetics);
void EnqueueCandidateUiAction(CandidateUiAction action, int one_based_index, int fixed_position = 0,
                              uint64_t painted_generation = 0);
// 鼠标开始操作当前显示的候选页时，通知工作线程保持这批候选的顺序。界面线程调用，只记下页面
// 代次，由工作线程在处理下一个任务前认领（见 LatchCandidateUiInteraction）。
void NoteCandidateUiInteraction(uint64_t page_generation);
// 候选窗实际画出了哪一代页面：界面线程在绘制完成（含去重命中）后回显，选词以它为准。
// shown_count >= 0 表示只画出了前 shown_count 个（横排固定宽度一行放不下），后面的不能选。
void NoteCandidatePagePainted(uint64_t page_generation, int shown_count = -1);
// 横排固定宽度：候选窗量出 page_generation 那一版、从 page_start 起的当前页一行只放得下 count 个。
// 界面线程调用，工作线程据此重新划页并重发一版。
void EnqueueCandidatePageFitted(uint64_t page_generation, int page_start, int count);
// 候选窗的阶段变化：不在屏上后画出的页作废，选词也不再等一次不会到来的绘制。
void SetCandidateWindowPhase(FanyImeIpc::WindowPhase phase);
bool IsCandidateWindowOnScreen();
std::uint64_t LastPaintedCandidatePageGeneration();
// 当前候选与输入串，UTF-8 JSON，给实测工具读。任意线程调用，只读已发布的快照。
std::string DescribeCandidateState();
// Paging carries a step count rather than a candidate index. Steps coalesce
// into a page task already queued for the same client, so spinning the wheel
// cannot outrun the worker with a long run of engine-backed page moves.
void EnqueueCandidateUiPaging(CandidateUiAction action, int steps);
// 卷轴展开面板里点选了一个候选：absolute_index 是它在整份候选里的下标，expected_text 是界面上
// 显示的文字。工作线程先核对两者，顺序变了就按文字重新找，找不到就什么也不做。
void EnqueueCandidateUiCommitAt(int absolute_index, std::wstring expected_text);
// 卷轴展开面板打开或滚到底部：向会话再要一批候选，并重新发布带后续候选的候选页。
void EnqueueCandidateUiExpand();
// DR Dict 查预编辑（Ctrl+Alt+Enter）：键盘钩子在候选窗显示时调用，按当前候选页所属的客户端排进工作线程。
// 只投递任务，不碰输入状态，钩子回调里可以直接调。
void EnqueueDictionaryPreeditLookup();
// Ctrl+Alt+Space：键盘钩子认出后排进工作线程，由它让该客户端走自己的语言切换路径。只投递任务，钩子回调里可以直接调。
void EnqueueLanguageSwitchHotkey(uint64_t client_id, uint64_t activation_epoch);
void EnqueuePipeSessionInvalidatedTask(uint64_t client_id, uint64_t invalidation_epoch);
void EnqueueReloadInputSessionTask();
void EnqueueEnsureInputSessionMatchesConfigTask();
void EnqueueApplyCandidatePageSizeTask();
void EnqueueRefreshCandidatePageTask();
void EnqueueResetInputSessionCacheTask();
void EnqueueExitEnglishInputModeTask();
// from_ime_enabled: the clicked toolbar icon showed the IME open (中/日) rather than English.
void EnqueueToolbarLanguageToggleTask(bool from_ime_enabled);
// Finishes the learning writes still queued (frequency adjustments, entered English words) and
// stops their thread. Call after the worker thread has been joined, so nothing posts new writes.
void ShutdownDictionaryWriter();
void RequestShutdown();
} // namespace FanyNamedPipe
