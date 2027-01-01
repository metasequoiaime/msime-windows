#pragma once

#include <windows.h>

#include <string>

inline constexpr WCHAR szWindowClass[] = L"metasequoiaime_windows";

/* 候选窗口 */
inline constexpr WCHAR lpWindowNameCand[] = L"metaseuqoiaimecandwnd";
/* 菜单窗口 */
inline constexpr WCHAR lpWindowNameMenu[] = L"metaseuqoiaimemenuwnd";
/* floating toolbar 窗口 */
inline constexpr WCHAR lpWindowNameFtb[] = L"metaseuqoiaimeftbwnd";
inline constexpr WCHAR lpWindowNameCaretState[] = L"metasequoiaimecaretstatewnd";

LRESULT RegisterIMEWindowsClass(WNDCLASSEX &, HINSTANCE);
int CreateCandidateWindow(HINSTANCE);
LRESULT CALLBACK WndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WndProcCandWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WndProcMenuWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
// Last language-bar icon rectangle, retained for menu remeasurement and DPI changes
RECT GetTrayMenuAnchorRect();
LRESULT CALLBACK WndProcFtbWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
LRESULT CALLBACK WndProcCaretStateWindow(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam);
void SetCandidateHostCloaked(bool cloaked);
// reason identifies the trigger in the floating-toolbar diagnostic trace. The
// whole class of bugs here is "nothing ever called this", so the caller has to
// be recoverable from the log.
void ApplyConfiguredFloatingToolbarVisibility(const wchar_t *reason = L"unspecified");
// Re-decide toolbar visibility once the new foreground window has settled.
// Needed because "use a different input method for each app window" never sends a
// terminal deactivation when focus moves to a window that uses another IME.
void ScheduleFloatingToolbarForegroundReconcile();
// Subscribes to what only an enabled toolbar (or caret badge) needs. UI thread only.
void SyncFloatingToolbarListeners();
// Queues one pass of applying the loaded config to the running windows. Safe from any thread.
void RequestConfiguredStateSync();
// Use instead of ShowWindow(SW_HIDE) on the toolbar host: a toolbar whose
// presenter never came up is only cloaked, never hidden.
void HideFloatingToolbarHost();
// Hides the toolbar while the foreground window looks fullscreen, and brings it back afterwards.
void HideOrRestoreFloatingToolbarForFullscreen(HWND foreground);
// Auto-hide settings (or the toolbar switch) changed: drop any auto-hidden or
// mid-fade state, re-apply visibility and start the countdown from scratch.
void RestartFloatingToolbarAutoHide(const wchar_t *reason);
// An input state shown on the toolbar (CN/EN, width, punctuation, Caps Lock...)
// changed: bring an auto-hidden toolbar back and restart its countdown.
void RevealAutoHiddenFloatingToolbar(const wchar_t *reason);
// One-line snapshot of the tray menu host for the diagnostic trace. A menu that
// is invisible yet still routes clicks to the right item looks identical from
// the outside whether it was never uncloaked or lost its layered alpha, and only
// these fields tell the two apart.
std::wstring DescribeTrayMenuHostState();
void ApplyConfiguredFloatingToolbarSize();
// Re-evaluate whether the toolbar is docked at the right work-area edge and
// apply the collapsed/pinned presentation (config change, display change, ...).
void RefreshFloatingToolbarDock(const wchar_t *reason);
void ApplyConfiguredInputScheme();
void ApplyConfiguredShuangpinSchema();
