#pragma once

#include "settings/native/native_settings_controls.h"
#include "settings/native/native_settings_model.h"

#include <windows.h>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Page builders of the Direct2D settings window, one per sidebar entry. They were ported
// one to one from the former WebView2 settings page, which was removed together with
// WebView2; the "partials/<id>.html + modules/<id>.ts" notes at the top of each
// native_page_*.cpp name its sources, still in git history under
// ui-html/webview2/settings/ime-settings/src/. A builder returns the page
// content once; afterwards the page keeps itself in sync through PageContext::OnConfig
// and the model's message listeners.
namespace native_settings
{
// 选文件对话框的结果。paths 与 unresolved 都为空表示用户取消了。
struct PickedFiles
{
    std::vector<std::wstring> paths;
    // 选中了但取不到文件系统路径的项：调用方要把它们算进失败，不能让它们悄悄从批次里消失。
    size_t unresolved = 0;
};

// Services the window offers to pages.
class HostServices
{
  public:
    virtual ~HostServices() = default;
    virtual HWND Hwnd() const = 0;
    virtual msimeui::Window *Window() const = 0;
    // 设置页唯一的选文件入口：词库导入要一次选多个。
    // 默认实现就是「取消」，测试宿主不必为了编译而实现一个永远用不上的对话框。
    virtual PickedFiles PickFiles(const std::wstring &title, const wchar_t *filterName, const wchar_t *filterPattern)
    {
        return {};
    }
    // `.dict-toast`: bottom-center of the content area, hides after a few seconds.
    virtual void ShowToast(const std::wstring &message, bool success = true) = 0;
    // `confirmDialog()`: modal with a cancel and a danger button.
    virtual void Confirm(const std::wstring &message, std::function<void(bool confirmed)> done,
                         const std::wstring &title = L"确认删除", const std::wstring &confirmText = L"删除",
                         const std::wstring &cancelText = L"取消") = 0;
    // `.dict-modal` + `.dict-dialog`: shows `dialog` centered over the content area on
    // the overlay; `onDismiss` runs when the overlay itself is clicked or Esc pressed.
    virtual void ShowModal(VisualPtr dialog, std::function<void()> onDismiss = {}) = 0;
    virtual void CloseModal() = 0;
    // Switches to another sidebar page, e.g. a link that points at the dictionary page.
    virtual void NavigateTo(const std::string &pageId) = 0;
    // Brings `visual` (already in the current page) into view.
    virtual void ScrollIntoView(const msimeui::Visual &visual) = 0;
};

class PageContext
{
  public:
    PageContext(SettingsModel &model, HostServices &host);

    SettingsModel &model;
    HostServices &host;

    // Credential test timeout. Production keeps 30 s; tests shorten it so the real
    // timer path is covered without a 30-second wait.
    unsigned credentialTestTimeoutMs = 30000;

    // Runs `sync` now (when a snapshot is already there) and after every snapshot.
    void OnConfig(std::function<void()> sync);
    // Message listener that lives as long as the window.
    void OnMessage(const std::string &type, std::function<void(const Json &)> listener);
};

// --------------------------------------------------------------------------------
// Bindings between controls and config paths, mirroring setupToggleButton,
// setupDropdownMenu and friends: user changes post configUpdate, snapshots update
// the control without calling back into it.
// --------------------------------------------------------------------------------
enum class ValueKind
{
    String,
    Integer,
    Number,
};

std::shared_ptr<ToggleSwitch> BindToggle(PageContext &context, std::string path,
                                         std::function<void(bool on)> afterChange = {});
std::shared_ptr<Dropdown> BindDropdown(PageContext &context, std::string path, std::vector<DropdownOption> options,
                                       Dropdown::Options settings = {}, ValueKind kind = ValueKind::String,
                                       std::function<void(const std::string &value)> afterChange = {});
std::shared_ptr<CheckOption> BindCheck(PageContext &context, std::wstring label, std::string path,
                                       std::function<void(bool checked)> afterChange = {});
// A group of (label, path) config checkboxes where the last checked one cannot be unchecked.
std::vector<std::shared_ptr<CheckOption>> AtLeastOneChecks(
    PageContext &context, const std::vector<std::pair<std::wstring, std::string>> &items);
// Writes on commit (blur / Enter), like the page's `change` listeners.
std::shared_ptr<TextField> BindText(PageContext &context, std::string path, TextField::Options options);
std::shared_ptr<NumberStepper> BindStepper(PageContext &context, std::string path, int minimum, int maximum,
                                           int step = 1);
// Options for a dropdown from (value, label) pairs.
std::vector<DropdownOption> Options(std::initializer_list<std::pair<const char *, const wchar_t *>> items);
// Numeric options from `first` to `last` labelled with the number itself.
std::vector<DropdownOption> NumberOptions(int first, int last, const wchar_t *suffix = L"");

// UTF-8 <-> UTF-16 for JSON strings.
std::wstring Widen(const std::string &text);
std::string Narrow(const std::wstring &text);

// 分号与双拼辅助码引导键（native_page_helpcode.cpp）。分号当生效的引导键时与二三候选的「; 与 '」互斥，宿主
// 同样维护这条规则（IsConfiguredSemicolonHelpcodeLeaderInUse），页面这边只是让本地快照立即跟上。
struct SemicolonLeaderUse
{
    bool end = false; // 末尾引导键在用且分给了分号
    bool mid = false; // 句中引导键式开着且分给了分号
    // 撤下分号后末尾一个引导键都不剩，末尾辅助码随之不生效。
    bool lastEndKey = false;
    bool Any() const
    {
        return end || mid;
    }
};
SemicolonLeaderUse SemicolonHelpcodeLeaderUse(const SettingsModel &model);
// 撤下分号的引导键用途（上面在用的那一边）。
void ReleaseSemicolonHelpcodeLeader(SettingsModel &model);

using PageFactory = VisualPtr (*)(PageContext &context);

struct PageInfo
{
    const char *id;        // page id, also what --about / --voice and NavigateTo name
    const wchar_t *title;  // sidebar label
    std::string_view icon; // sidebar icon markup (native_settings_icons.h)
    const wchar_t *group;  // sidebar group heading the page sits under
    PageFactory build;
};

// Sidebar order and grouping of the design reference (输入 / 个性化 / 工具 / 数据 / 支持 / 其他).
// The first entry is the page the window opens on.
const std::vector<PageInfo> &Pages();

VisualPtr BuildAppearancePage(PageContext &context);
VisualPtr BuildInputPage(PageContext &context);
VisualPtr BuildHelpcodePage(PageContext &context);
VisualPtr BuildShortcutPage(PageContext &context);
VisualPtr BuildDictionaryPage(PageContext &context);
VisualPtr BuildSkinPage(PageContext &context);
VisualPtr BuildVoicePage(PageContext &context);
VisualPtr BuildScreenKeyboardPage(PageContext &context);
VisualPtr BuildHandwritingPage(PageContext &context);
VisualPtr BuildToolsPage(PageContext &context);
// 「整句与云候选」页：整句模型与云候选分区（AddSentenceSection）在前，AI 联想在后。
VisualPtr BuildAiPage(PageContext &context);
VisualPtr BuildTranslationPage(PageContext &context);
// 整句模型（Trigram、神经网络、octagram……）与云候选分区，挂在 page 末尾。
void AddSentenceSection(PageBuilder &page, PageContext &context);
VisualPtr BuildFloatingToolbarPage(PageContext &context);
VisualPtr BuildStatsPage(PageContext &context);
VisualPtr BuildAdvancedPage(PageContext &context);
VisualPtr BuildHelpPage(PageContext &context);
VisualPtr BuildAboutPage(PageContext &context);
VisualPtr BuildFeedbackPage(PageContext &context);
VisualPtr BuildSyncPage(PageContext &context);
} // namespace native_settings
