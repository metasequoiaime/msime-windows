#include "settings/native/native_page_dictionary_panel.h"
#include "msimeui/Layout.h"
#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"
#include "tests/includes/test_utf8_path.h"

#include <cmath>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace
{
using Json = native_settings::Json;
using native_settings::Column;
using native_settings::DictionaryPanel;
using native_settings::HostServices;
using native_settings::PageContext;
using native_settings::SettingsModel;
using native_settings::VisualPtr;

class StubHost : public HostServices
{
  public:
    explicit StubHost(msimeui::Window &window) : window_(window)
    {
    }
    HWND Hwnd() const override
    {
        return nullptr;
    }
    msimeui::Window *Window() const override
    {
        return &window_;
    }
    // 壳对话框在测试里起不来：按测试排好的顺序交出一组路径，排空了就是用户取消了对话框。
    native_settings::PickedFiles PickFiles(const std::wstring &title, const wchar_t *filterName,
                                           const wchar_t *filterPattern) override
    {
        picked_titles.push_back(title);
        filters.emplace_back(filterName ? filterName : L"", filterPattern ? filterPattern : L"");
        if (picked.empty())
            return {};
        native_settings::PickedFiles files = std::move(picked.front());
        picked.erase(picked.begin());
        return files;
    }
    void ShowToast(const std::wstring &message, bool success) override
    {
        toasts.emplace_back(message, success);
    }
    void Confirm(const std::wstring &message, std::function<void(bool)> done, const std::wstring &,
                 const std::wstring &, const std::wstring &) override
    {
        confirmations.push_back(message);
        if (done)
            done(confirm);
    }
    void ShowModal(VisualPtr, std::function<void()>) override
    {
        ++modalOpens;
    }
    void CloseModal() override
    {
        ++modalCloses;
    }
    void NavigateTo(const std::string &) override
    {
    }
    void ScrollIntoView(const msimeui::Visual &) override
    {
    }

    std::vector<std::pair<std::wstring, bool>> toasts;
    std::vector<std::wstring> confirmations;
    // 每次 PickFiles 交出的文件组，按点击顺序消费；消费完的空组等于取消。
    std::vector<native_settings::PickedFiles> picked;
    std::vector<std::wstring> picked_titles;
    std::vector<std::pair<std::wstring, std::wstring>> filters;
    // 真实宿主弹框等用户点确认；这里直接给答案。
    bool confirm = true;
    // 模态框的开关次数：导入失败不能把用户正在编辑的弹窗关掉。
    size_t modalOpens = 0;
    size_t modalCloses = 0;

  private:
    msimeui::Window &window_;
};

// 一个面板与它跟宿主之间的全部往返：面板发出的消息在这里被捕获，宿主本该回的消息由 Respond 注入。
// 测试只经由这两个方向观察面板，不碰它的内部字段。
class PanelHarness
{
  public:
    explicit PanelHarness(DictionaryPanel::Kind kind, float viewportWidth = 800.0f)
        : window_(96.0f, {viewportWidth, 1600.0f}), host_(window_.Window()),
          model_([this](const std::string &text) { sent_.push_back(Json::parse(text)); }), context_(model_, host_),
          panel_(std::make_shared<DictionaryPanel>(context_, kind))
    {
    }

    Column &Root()
    {
        return *column_;
    }

    DictionaryPanel &Panel()
    {
        return *panel_;
    }

    SettingsWindowHarness &Window()
    {
        return window_;
    }

    StubHost &Host()
    {
        return host_;
    }

    // 导入用例的临时文件：写进 TempRoot()，路径记下来，析构时删掉，不给下一个用例留垃圾。
    std::filesystem::path WriteImportFile(const std::wstring &name, const std::string &bytes)
    {
        static size_t sequence = 0;
        // TempRoot() 是可写的公共临时目录，别的测试也在用：文件名带序号，免得重跑时踩着别人。
        const std::filesystem::path path =
            test::TempRoot() / (L"msime-import-" + std::to_wstring(++sequence) + L"-" + name);
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        importFiles_.push_back(path);
        return path;
    }

    // 下一次点导入时宿主「选中」这组文件；不排队就是用户关掉了对话框。
    // unresolved：对话框里选中了、却取不到文件系统路径的项数。
    void QueuePick(std::vector<std::filesystem::path> files, size_t unresolved = 0)
    {
        native_settings::PickedFiles group;
        for (const std::filesystem::path &path : files)
        {
            group.paths.push_back(path.wstring());
            importFiles_.push_back(path);
        }
        group.unresolved = unresolved;
        host_.picked.push_back(std::move(group));
    }

    ~PanelHarness()
    {
        std::error_code ignored;
        for (const std::filesystem::path &path : importFiles_)
            std::filesystem::remove(path, ignored);
    }

    void Build()
    {
        // 生产里页面视觉由 pageCache_ 持有；这里也要让 column 活过整个用例，
        // 否则控件内部的 parent_ 会指向已析构的容器。
        column_ = std::make_shared<Column>();
        panel_->AddTo(*column_);
    }

    // 页面真正显示时窗口会把页面视觉挂进场景，Panel::Attach 再递归到每一个控件。
    // 测试走同一条链，而不是直接叫面板去加载。
    void Show()
    {
        window_.SetRoot(column_);
    }

    // 面板发给宿主的 dictionaryRequest 的 data 部分，按发送顺序。
    std::vector<Json> Queries() const
    {
        std::vector<Json> queries;
        for (const Json &message : sent_)
        {
            if (message.value("type", std::string()) == "dictionaryRequest")
                queries.push_back(message.at("data"));
        }
        return queries;
    }

    native_settings::Button *FindButton(const std::wstring &text)
    {
        for (float y = 0; y < 1600; y += 6)
            for (float x = 0; x < 800; x += 6)
                if (auto *button = dynamic_cast<native_settings::Button *>(window_.VisualAt(x, y));
                    button && button->Text() == text)
                    return button;
        return nullptr;
    }

    void Click(native_settings::Button *button)
    {
        const auto rect = button->GetBounds();
        window_.Click(rect.x + rect.width * 0.5f, rect.y + rect.height * 0.5f);
    }

    bool HasLabel(const std::wstring &text)
    {
        for (float y = 0; y < 1600; y += 6)
            for (float x = 0; x < 800; x += 6)
                if (auto *label = dynamic_cast<native_settings::Label *>(window_.VisualAt(x, y));
                    label && label->GetText() == text)
                    return true;
        return false;
    }

    void Respond(const Json &request, Json fields)
    {
        Json message = {{"type", "dictionaryResponse"},
                        {"protocolVersion", 1},
                        {"requestId", request.at("requestId")},
                        {"action", request.at("action")},
                        {"dictionary", request.at("dictionary")}};
        message.update(fields);
        model_.Receive(message.dump());
        window_.Layout();
    }

  private:
    SettingsWindowHarness window_;
    StubHost host_;
    std::vector<Json> sent_;
    SettingsModel model_;
    PageContext context_;
    std::shared_ptr<DictionaryPanel> panel_;
    std::shared_ptr<Column> column_;
    std::vector<std::filesystem::path> importFiles_;
};

Json QueryPage(size_t offset, size_t rows, bool has_more, size_t total)
{
    Json rows_json = Json::array();
    for (size_t i = 0; i < rows; ++i)
        rows_json.push_back({{"code", "ci" + std::to_string(i)}, {"word", "词" + std::to_string(i)}, {"weight", 10}});
    return {{"ok", true},       {"message", "查询成功"}, {"rows", std::move(rows_json)},
            {"offset", offset}, {"hasMore", has_more},   {"total", total}};
}
} // namespace

// 设置窗口打开时，索引器会把还没被访问过的页面逐个建出来（native_settings_window.cpp 的
// IndexNextPage）。builder 因此不能自己去查词库——那是「打开页面」才该发生的事。
TEST_CASE(DictionaryPanelLoadsTheUserViewOnFirstShowNotOnBuild)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    REQUIRE(harness.Queries().empty());

    harness.Show();
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{1});
    REQUIRE_EQ(queries.at(0).at("scope").get<std::string>(), std::string("user"));
    REQUIRE(!queries.at(0).contains("code"));

    // 每次切回这一页都会重新 Attach，只该加载一次。
    harness.Show();
    REQUIRE_EQ(harness.Queries().size(), size_t{1});
}

TEST_CASE(QuickPhrasePanelLoadsEveryPhraseOnFirstShow)
{
    PanelHarness harness(DictionaryPanel::Kind::Quick);
    harness.Build();
    REQUIRE(harness.Queries().empty());

    harness.Show();
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{1});
    REQUIRE(!queries.at(0).contains("scope"));
    REQUIRE_EQ(queries.at(0).at("code").get<std::string>(), std::string());
}

// 快捷短语搜索框右端嵌着「前缀匹配 / 精确匹配」下拉（endSlot）：它在输入框里面、不压住文字区，
// 选了精确匹配之后立刻按框里的编码重查，并在请求里带上 match。
TEST_CASE(QuickPhraseSearchBoxSwitchesToExactMatch)
{
    PanelHarness harness(DictionaryPanel::Kind::Quick);
    harness.Build();
    harness.Show();
    REQUIRE_EQ(harness.Queries().size(), size_t{1});
    REQUIRE(!harness.Queries().at(0).contains("match"));

    // 工具栏那一行（margin-top 8，输入框高 32）上从左往右找：先是文本框，再是下拉。
    SettingsWindowHarness &window = harness.Window();
    const float row = 8.0f + 16.0f;
    native_settings::Dropdown *match = nullptr;
    msimeui::TextBox *text = nullptr;
    float matchLeft = 0.0f;
    float textRight = 0.0f;
    for (float x = 0.0f; x < 800.0f; x += 1.0f)
    {
        msimeui::Visual *visual = window.VisualAt(x, row);
        if (auto *box = dynamic_cast<msimeui::TextBox *>(visual); box && !match)
        {
            text = box;
            textRight = x;
        }
        if (auto *dropdown = dynamic_cast<native_settings::Dropdown *>(visual); dropdown && !match)
        {
            match = dropdown;
            matchLeft = x;
        }
    }
    REQUIRE(text != nullptr);
    REQUIRE(match != nullptr);
    REQUIRE_EQ(match->GetValue(), std::string("prefix"));
    // 文本区停在下拉之前：两者的命中区不重叠，中间留着间距。
    REQUIRE(matchLeft - textRight >= 2.0f);
    const msimeui::RectF toggle = match->GetBounds();
    REQUIRE(toggle.height < 32.0f);

    window.GiveWindowKeyboardFocus();
    window.Click(toggle.x + toggle.width * 0.5f, toggle.y + toggle.height * 0.5f);
    window.Key(VK_DOWN);
    window.Key(VK_DOWN);
    window.Key(VK_RETURN);
    REQUIRE_EQ(match->GetValue(), std::string("exact"));

    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    REQUIRE_EQ(queries.at(1).at("match").get<std::string>(), std::string("exact"));
    REQUIRE_EQ(queries.at(1).at("offset").get<size_t>(), size_t{0});
}

// 拼音用户词库按 updated_at 排序：新增和修改都会把该行顶到第一页，留在原页等于什么都没发生。
// 快捷短语按 weight 排序，新增的那条未必在第一页，硬跳回去反而把用户丢在原地的位置也丢了。
TEST_CASE(WritingTheUserListReturnsToTheFirstPage)
{
    using native_settings::ListOrder;
    REQUIRE_EQ(native_settings::OffsetAfterWrite("create", 200, ListOrder::ByUpdatedAt), size_t{0});
    REQUIRE_EQ(native_settings::OffsetAfterWrite("update", 200, ListOrder::ByUpdatedAt), size_t{0});
    REQUIRE_EQ(native_settings::OffsetAfterWrite("delete", 200, ListOrder::ByUpdatedAt), size_t{200});
    REQUIRE_EQ(native_settings::OffsetAfterWrite("create", 200, ListOrder::ByWeight), size_t{200});
    REQUIRE_EQ(native_settings::OffsetAfterWrite("update", 200, ListOrder::ByWeight), size_t{200});
}

TEST_CASE(DictionaryPagerShowsTheTotalAndCalculatesTheLastPage)
{
    REQUIRE_EQ(native_settings::PageStatus(0, 100, 205), L"第 1–100 条，共计 205 条");
    REQUIRE_EQ(native_settings::PageStatus(200, 5, 205), L"第 201–205 条，共计 205 条");
    REQUIRE_EQ(native_settings::PageStatus(0, 0, 0), L"没有结果，共计 0 条");
    REQUIRE_EQ(native_settings::LastPageOffset(0, 100), size_t{0});
    REQUIRE_EQ(native_settings::LastPageOffset(100, 100), size_t{0});
    REQUIRE_EQ(native_settings::LastPageOffset(101, 100), size_t{100});
    REQUIRE_EQ(native_settings::LastPageOffset(200, 100), size_t{100});
    REQUIRE_EQ(native_settings::LastPageOffset(205, 100), size_t{200});
}

TEST_CASE(DictionaryPagerClicksTheLastAndFirstPages)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 100, true, 205));

    native_settings::Button *first = harness.FindButton(L"首页");
    native_settings::Button *previous = harness.FindButton(L"上一页");
    native_settings::Button *next = harness.FindButton(L"下一页");
    native_settings::Button *last = harness.FindButton(L"末页");
    REQUIRE(first != nullptr);
    REQUIRE(previous != nullptr);
    REQUIRE(next != nullptr);
    REQUIRE(last != nullptr);
    REQUIRE(first->IsDisabled());
    REQUIRE(previous->IsDisabled());
    REQUIRE(!next->IsDisabled());
    REQUIRE(!last->IsDisabled());
    REQUIRE(harness.HasLabel(L"第 1–100 条，共计 205 条"));

    harness.Click(last);
    auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    REQUIRE_EQ(queries.at(1).at("offset").get<size_t>(), size_t{200});
    REQUIRE(last->IsDisabled());
    harness.Respond(queries.at(1), QueryPage(200, 5, false, 205));
    REQUIRE(!first->IsDisabled());
    REQUIRE(!previous->IsDisabled());
    REQUIRE(next->IsDisabled());
    REQUIRE(last->IsDisabled());
    REQUIRE(harness.HasLabel(L"第 201–205 条，共计 205 条"));

    harness.Click(first);
    queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{3});
    REQUIRE_EQ(queries.at(2).at("offset").get<size_t>(), size_t{0});
}

// 查询失败不能沿用上一次的总数：末页按钮会按旧总数跳到与失败查询无关的偏移。
TEST_CASE(DictionaryQueryFailureResetsThePager)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 100, true, 205));

    native_settings::Button *next = harness.FindButton(L"下一页");
    native_settings::Button *last = harness.FindButton(L"末页");
    native_settings::Button *search = harness.FindButton(L"查询");
    REQUIRE(next != nullptr);
    REQUIRE(last != nullptr);
    REQUIRE(search != nullptr);
    REQUIRE(!next->IsDisabled());
    REQUIRE(!last->IsDisabled());

    harness.Click(search);
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    harness.Respond(queries.at(1), {{"ok", false}, {"message", "查询失败"}});
    REQUIRE(next->IsDisabled());
    REQUIRE(last->IsDisabled());
    REQUIRE(harness.HasLabel(L"查询失败，请重试"));
}

// 删掉最后一页仅剩的条目后，那一页会查成空页；停在空页上会误报「还没有添加过词条」。
TEST_CASE(AnEmptiedPageStepsBackTowardsTheFirstPage)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    REQUIRE_EQ(harness.Queries().size(), size_t{1});

    harness.Respond(harness.Queries().front(), QueryPage(200, 0, false, 200));
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    REQUIRE_EQ(queries.at(1).at("offset").get<size_t>(), size_t{100});
}

namespace
{
template <class T> std::set<T *> Visible(SettingsWindowHarness &window, float bottom)
{
    std::set<T *> found;
    for (float y = 0.0f; y < bottom; y += 6.0f)
    {
        for (float x = 0.0f; x < 800.0f; x += 6.0f)
        {
            for (msimeui::Visual *visual = window.VisualAt(x, y); visual != nullptr; visual = visual->GetParentVisual())
            {
                if (auto *target = dynamic_cast<T *>(visual))
                {
                    found.insert(target);
                    break;
                }
            }
        }
    }
    return found;
}

native_settings::Button *FindToolbarButton(SettingsWindowHarness &window, const std::wstring &prefix)
{
    for (native_settings::Button *button : Visible<native_settings::Button>(window, 120.0f))
    {
        if (button->Text().rfind(prefix, 0) == 0)
            return button;
    }
    return nullptr;
}
} // namespace

// 勾选若干行之后，工具栏的「删除选中」从禁用变成带计数的可用按钮；点它先问一句总数，
// 确认后只发一条 deleteMany，把这一页选中的条目一起交给后端——不是逐条发 delete。
TEST_CASE(DictionaryRowsCanBeSelectedAndDeletedInOneRequest)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    REQUIRE_EQ(harness.Queries().size(), size_t{1});
    harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));

    SettingsWindowHarness &window = harness.Window();
    // 视口里的几何是上一次布局的结果，响应注入之后要重新排一次才能拿到行高。
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    const msimeui::RectF body = (*bodies.begin())->GetBounds();
    // 三行平分表体高度：勾选框在行左端 40px 的列里居中。
    const float rowHeight = body.height / 3.0f;
    const float checkX = body.x + 20.0f;

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    REQUIRE(remove->IsDisabled());

    window.Click(checkX, body.y + rowHeight * 0.5f);
    window.Click(checkX, body.y + rowHeight * 2.5f);
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中 (2)"));
    REQUIRE(!remove->IsDisabled());

    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);
    REQUIRE_EQ(harness.Host().confirmations.size(), size_t{1});
    REQUIRE(harness.Host().confirmations.front().find(L"2 条词条") != std::wstring::npos);

    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    const Json &request = queries.at(1);
    REQUIRE_EQ(request.at("action").get<std::string>(), std::string("deleteMany"));
    REQUIRE_EQ(request.at("dictionary").get<std::string>(), std::string("quanpin"));
    const auto &entries = request.at("entries");
    REQUIRE_EQ(entries.size(), size_t{2});
    REQUIRE_EQ(entries.at(0).at("word").get<std::string>(), std::string("词0"));
    REQUIRE_EQ(entries.at(1).at("word").get<std::string>(), std::string("词2"));
    // 编码是后端定位词条的键（拼音表按 key+value 删，不是按词面删），必须原样带上。
    REQUIRE_EQ(entries.at(0).at("code").get<std::string>(), std::string("ci0"));
    REQUIRE_EQ(entries.at(1).at("code").get<std::string>(), std::string("ci2"));

    // 删完之后列表会重查，勾选不该跟着旧行号留下来：新的一页从干净状态开始。
    harness.Respond(request, Json{{"ok", true}, {"message", "已删除 2 条词条"}});
    REQUIRE_EQ(harness.Queries().size(), size_t{3});
    harness.Respond(harness.Queries().at(2), QueryPage(0, 1, false, 1));
    const auto refreshed = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(refreshed.size(), size_t{1});
    REQUIRE((*refreshed.begin())->Selection().empty());
    REQUIRE(remove->IsDisabled());
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中"));
}

// 删除同页的一条后保持原来的滚动位置，不跳回顶部；页码不变的写后重查要原位刷新。
TEST_CASE(DeletingADictionaryRowKeepsTheScrollPositionOnTheSamePage)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 100, true, 205));

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    native_settings::DictTableBody &body = **bodies.begin();
    const auto scrolls = Visible<msimeui::ScrollViewer>(window, 1600.0f);
    REQUIRE_EQ(scrolls.size(), size_t{1});
    msimeui::ScrollViewer &scroll = **scrolls.begin();
    REQUIRE(scroll.GetMaxScrollOffset() > 0.0f);

    const float scrolled = 300.0f;
    scroll.SetScrollOffset(scrolled);
    window.Layout();
    REQUIRE(std::fabs(scroll.GetScrollOffset() - scrolled) < 0.01f);

    // 在滚动后的可视区里找一行的「删除」并点击确认；那一行已经滚到可视区中段。
    const msimeui::RectF viewport = scroll.GetBounds();
    bool clicked = false;
    for (size_t row = 0; row < 100 && !clicked; ++row)
    {
        const msimeui::RectF action = body.ActionRect(row, true);
        const float x = action.x + action.width * 0.5f;
        const float y = action.y + action.height * 0.5f;
        if (action.width > 0.0f && y > viewport.y + 1.0f && y < viewport.y + viewport.height - 1.0f)
        {
            window.Click(x, y);
            clicked = true;
        }
    }
    REQUIRE(clicked);

    auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    const Json request = queries.back();
    REQUIRE_EQ(request.at("action").get<std::string>(), std::string("delete"));
    harness.Respond(request, Json{{"ok", true}, {"message", "词条删除成功"}});

    // 删除成功后从同一页重查；重查响应回来，滚动位置仍停在原地。
    queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{3});
    REQUIRE_EQ(queries.at(2).at("action").get<std::string>(), std::string("query"));
    REQUIRE_EQ(queries.at(2).at("offset").get<size_t>(), size_t{0});
    harness.Respond(queries.at(2), QueryPage(0, 99, true, 204));
    REQUIRE(std::fabs(scroll.GetScrollOffset() - scrolled) < 0.01f);
}

// 请求发出到响应回来这段时间里，按钮和表头全选框都得按住：再点一次会对同一批发第二个
// deleteMany，第二批注定全失败，用户还得自己收拾那条报错。
TEST_CASE(DictionaryDeleteIgnoresClicksWhileTheRequestIsInFlight)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    native_settings::DictTableBody &body = **bodies.begin();
    const msimeui::RectF bounds = body.GetBounds();
    const float rowHeight = bounds.height / 3.0f;
    window.Click(bounds.x + 20.0f, bounds.y + rowHeight * 0.5f);

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    REQUIRE(!remove->IsDisabled());
    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);

    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    REQUIRE_EQ(queries.at(1).at("action").get<std::string>(), std::string("deleteMany"));
    REQUIRE(remove->IsDisabled());

    // 再点按钮、再点全选框，都不该多发一条，也不该改掉已经发出去的那批勾选。
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);
    const auto headers = Visible<native_settings::DictTableHeader>(window, 1600.0f);
    REQUIRE_EQ(headers.size(), size_t{1});
    const msimeui::RectF header = (*headers.begin())->GetBounds();
    window.Click(header.x + 20.0f, header.y + header.height * 0.5f);
    REQUIRE_EQ(harness.Queries().size(), size_t{2});
    REQUIRE_EQ(body.Selection().size(), size_t{1});

    // 响应回来才解禁：这一批只有一条，重查之后勾选清空、按钮重新变灰。
    harness.Respond(queries.at(1), Json{{"ok", true}, {"failed", 0}, {"message", "已删除 1 条词条"}});
    REQUIRE_EQ(harness.Queries().size(), size_t{3});
    REQUIRE(remove->IsDisabled());
    REQUIRE(!harness.Host().toasts.empty());
    REQUIRE(harness.Host().toasts.back().second);
}

// 一部分删不掉时，后端仍然算「成功」（删掉的要留下、列表要刷新），但提示不能是绿的：
// 绿勾会让用户以为整批都删了。
TEST_CASE(DictionaryPartialDeleteShowsAWarningToast)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    native_settings::DictTableBody &body = **bodies.begin();
    const msimeui::RectF bounds = body.GetBounds();
    const float rowHeight = bounds.height / 3.0f;
    window.Click(bounds.x + 20.0f, bounds.y + rowHeight * 0.5f);

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);

    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    harness.Respond(
        queries.at(1),
        Json{{"ok", true}, {"failed", 1}, {"message", "已删除 0 条词条，1 条未删除：原词条不存在或已被删除"}});

    REQUIRE(!harness.Host().toasts.empty());
    REQUIRE(!harness.Host().toasts.back().second);
    REQUIRE(harness.Host().toasts.back().first.find(L"1 条未删除") != std::wstring::npos);
    // 列表照样刷新，删掉的那部分用户能立刻看到。
    REQUIRE_EQ(harness.Queries().size(), size_t{3});
}

// 换词库前发出的批量删除，响应回来时已经不在那一页上了：不能拿旧批次的「删完清勾选」
// 去抹掉新页面上用户刚勾的行。
TEST_CASE(DictionaryStaleDeleteResponseKeepsTheNewSelection)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    native_settings::DictTableBody &body = **bodies.begin();
    const msimeui::RectF bounds = body.GetBounds();
    window.Click(bounds.x + 20.0f, bounds.y + bounds.height / 3.0f * 0.5f);

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    const Json stale = queries.at(1);

    // 请求还在路上就换了词库：新页面自己会重查一次。
    harness.Panel().SetDictionary("english");
    REQUIRE_EQ(harness.Queries().size(), size_t{3});
    harness.Respond(harness.Queries().at(2), QueryPage(0, 2, false, 2));
    window.Layout();

    const auto refreshed = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(refreshed.size(), size_t{1});
    native_settings::DictTableBody &english = **refreshed.begin();
    const msimeui::RectF englishBounds = english.GetBounds();
    window.Click(englishBounds.x + 20.0f, englishBounds.y + englishBounds.height / 2.0f * 0.5f);
    REQUIRE_EQ(english.Selection().size(), size_t{1});

    // 旧的响应现在才回来：不属于当前词库，勾选不能跟着清。
    harness.Respond(stale, Json{{"ok", true}, {"failed", 0}, {"message", "已删除 1 条词条"}});
    REQUIRE_EQ(english.Selection().size(), size_t{1});
    // 提示仍然要带词库名前缀，让用户知道这条说的是哪个词库。
    REQUIRE(!harness.Host().toasts.empty());
    REQUIRE(harness.Host().toasts.back().first.find(L"：") != std::wstring::npos);
}

// 窄表把操作列压到只剩勾选列之后那点余量时，「编辑」「删除」也必须留在表里：
// 越界的那截会被滚动区裁掉，看得见一半、点不到另一半。
TEST_CASE(DictionaryActionButtonsStayInsideANarrowTable)
{
    for (const float width : {340.0f, 240.0f, 200.0f})
    {
        PanelHarness harness(DictionaryPanel::Kind::Dictionary, width);
        harness.Build();
        harness.Show();
        harness.Respond(harness.Queries().front(), QueryPage(0, 2, false, 2));
        harness.Window().Layout();
        const auto bodies = Visible<native_settings::DictTableBody>(harness.Window(), 1600.0f);
        REQUIRE_EQ(bodies.size(), size_t{1});
        native_settings::DictTableBody &body = **bodies.begin();
        const msimeui::RectF bounds = body.GetBounds();
        for (size_t row = 0; row < 2; ++row)
        {
            for (const bool remove : {false, true})
            {
                const msimeui::RectF rect = body.ActionRect(row, remove);
                REQUIRE(rect.x >= bounds.x - 0.01f);
                REQUIRE(rect.x + rect.width <= bounds.x + bounds.width + 0.01f);
            }
        }
        // 再直接摆一张 120 DIP 宽的窄表：操作列只剩 80 DIP，两枚按钮必须一起挤进表内。
        body.Arrange({bounds.x, bounds.y, 120.0f, bounds.height});
        for (const bool remove : {false, true})
        {
            const msimeui::RectF rect = body.ActionRect(0, remove);
            REQUIRE(rect.x >= bounds.x - 0.01f);
            REQUIRE(rect.x + rect.width <= bounds.x + 120.0f + 0.01f);
        }
    }
}

// 「编辑」「删除」是一对紧凑的小幽灵按钮：词库和快捷短语都一样，22 高、按钮之间只隔 2，
// 两组字之间是 5 + 2 + 5 = 12 DIP，和 msime-design 参考稿的 `.row-action` 一致。
TEST_CASE(DictionaryRowActionsArePackedTightly)
{
    for (const auto kind : {DictionaryPanel::Kind::Dictionary, DictionaryPanel::Kind::Quick})
    {
        PanelHarness harness(kind);
        harness.Build();
        harness.Show();
        harness.Respond(harness.Queries().front(), QueryPage(0, 1, false, 1));
        harness.Window().Layout();
        const auto bodies = Visible<native_settings::DictTableBody>(harness.Window(), 1600.0f);
        REQUIRE_EQ(bodies.size(), size_t{1});
        native_settings::DictTableBody &body = **bodies.begin();
        const msimeui::RectF edit = body.ActionRect(0, false);
        const msimeui::RectF remove = body.ActionRect(0, true);
        REQUIRE(std::fabs(edit.height - 22.0f) < 0.01f && std::fabs(remove.height - 22.0f) < 0.01f);
        REQUIRE(std::fabs(remove.x - (edit.x + edit.width) - 2.0f) < 0.01f);
        REQUIRE(std::fabs(edit.y - remove.y) < 0.01f);
    }
}

// 表头的全选框勾上当前页全部行，再点一次全取消；勾选本身不产生请求。
TEST_CASE(DictionaryHeaderSelectsEveryRowOnThePage)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));

    SettingsWindowHarness &window = harness.Window();
    const auto headers = Visible<native_settings::DictTableHeader>(window, 1600.0f);
    REQUIRE_EQ(headers.size(), size_t{1});
    const msimeui::RectF header = (*headers.begin())->GetBounds();
    const float x = header.x + 20.0f;
    const float y = header.y + header.height * 0.5f;

    window.Click(x, y);
    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中 (3)"));

    window.Click(x, y);
    REQUIRE(remove->IsDisabled());
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中"));
    REQUIRE_EQ(harness.Queries().size(), size_t{1});
}

// 设置窗口能缩到 600 DIP 宽，表格过窄时左右两侧的固定列（勾选、序号、操作）不能被挤出右边界：
// 被挤出去的部分会被滚动区裁掉，删除链接既看不见也点不到。百分比列先让出空间，
// 让不动了就整列收起——留下的文字列必须还放得下内容，不能压成 0 宽的空白列。
TEST_CASE(DictionaryColumnsKeepTheActionColumnInsideANarrowTable)
{
    native_settings::DictColumns columns;
    for (const float width : {900.0f, 650.0f, 590.0f, 518.0f, 458.0f, 380.0f, 300.0f, 248.0f})
    {
        const auto edges = columns.Edges(width);
        REQUIRE(edges[1] >= native_settings::kDictCheckColumn - 0.01f);
        REQUIRE(edges[2] >= edges[1]);
        REQUIRE(edges[3] >= edges[2]);
        REQUIRE(edges[4] >= edges[3]);
        REQUIRE(edges[5] >= edges[4]);
        // 操作列固定 124px，它的右边界必须留在表内（正常宽度下还要加上剩余空白）。
        REQUIRE(edges[5] + native_settings::kDictActionWidth <= width + 0.01f);

        float widest = 0.0f;
        for (size_t i = 0; i < 3; ++i)
        {
            const float cell = edges[i + 3] - edges[i + 2];
            REQUIRE(cell >= 0.0f);
            widest = (std::max)(widest, cell);
        }
        // 至少有一列文字撑得下 76px 内容和左右各 18px 的内边距。
        REQUIRE(widest >= native_settings::kDictMinTextColumn);
    }

    // 极端窄表（比勾选列加操作列还窄）：操作列只能跟着缩，绝不能伸到表外去。
    for (const float width : {200.0f, 164.0f, 160.0f, 100.0f})
    {
        const auto edges = columns.Edges(width);
        for (size_t i = 1; i < edges.size(); ++i)
            REQUIRE(edges[i] >= edges[i - 1] - 0.01f);
        REQUIRE(edges[6] <= width + 0.01f);
    }
}

// 收起顺序是有语义的：词条列最能说明一行是什么，留到最后；权重最先走，其次是编码。
// 只断言「有一列够宽」抓不到顺序被改反，这里逐宽度锁住留下的是哪几列。
TEST_CASE(DictionaryColumnsDropWeightThenCodeThenIndex)
{
    native_settings::DictColumns columns;
    // {序号, 编码, 词条, 权重}
    const std::array<bool, 4> all = {true, true, true, true};
    const std::array<bool, 4> withoutWeight = {true, true, true, false};
    const std::array<bool, 4> onlyWord = {false, false, true, false};

    const auto roomy = columns.VisibleColumns(900.0f);
    REQUIRE(roomy == all);

    // 权重先让位，编码和词条都还在。
    const auto medium = columns.VisibleColumns(458.0f);
    REQUIRE(medium == withoutWeight);

    // 再窄下去连编码也走，只剩词条；序号在最后一步才走。
    const auto narrow = columns.VisibleColumns(300.0f);
    REQUIRE(narrow == onlyWord);
    const auto narrowEdges = columns.Edges(300.0f);
    REQUIRE(narrowEdges[4] - narrowEdges[3] >= native_settings::kDictMinTextColumn);

    // 可见列只会随宽度收窄越来越少：一个宽度下已经收起的列，更窄时不可能再回来。
    std::array<bool, 4> previous = roomy;
    for (const float width : {900.0f, 700.0f, 600.0f, 520.0f, 460.0f, 400.0f, 340.0f, 280.0f, 240.0f})
    {
        const auto current = columns.VisibleColumns(width);
        for (size_t i = 0; i < current.size(); ++i)
            REQUIRE(!current[i] || previous[i]);
        previous = current;
        // 词条列永远留着：全空白的表没人看得懂自己在删什么。
        REQUIRE(current[2]);
    }
}

// 表体和表头是两块分开的视觉：表格出现滚动条时表体让出 8px，表头必须跟着让，
// 否则同一列的起点差半个滚动条，勾选框和文字都会错位。
TEST_CASE(DictionaryHeaderReservesTheScrollbarTheBodyGives)
{
    {
        PanelHarness harness(DictionaryPanel::Kind::Dictionary);
        harness.Build();
        harness.Show();
        // 三行时表体比可视高度矮，滚动条不出现，表头也不用让。
        harness.Respond(harness.Queries().front(), QueryPage(0, 3, false, 3));
        SettingsWindowHarness &window = harness.Window();
        window.Layout();
        const auto headers = Visible<native_settings::DictTableHeader>(window, 1600.0f);
        REQUIRE_EQ(headers.size(), size_t{1});
        REQUIRE_EQ((*headers.begin())->ScrollbarReserve(), 0.0f);
    }

    {
        PanelHarness harness(DictionaryPanel::Kind::Dictionary);
        harness.Build();
        harness.Show();
        // 行多到超出最大高度，表体开始滚动，表头要占住同样的 8px。
        harness.Respond(harness.Queries().front(), QueryPage(0, 12, false, 12));
        SettingsWindowHarness &window = harness.Window();
        window.Layout();
        const auto headers = Visible<native_settings::DictTableHeader>(window, 1600.0f);
        REQUIRE_EQ(headers.size(), size_t{1});
        REQUIRE_EQ((*headers.begin())->ScrollbarReserve(), 8.0f);
    }
}

// 设置窗口最小 600 DIP，扣掉侧栏和两层留白后卡片只剩 300 出头：工具栏里五个控件排不进一行，
// 而 Row 不裁剪，末尾按钮会越过卡片边框。工具栏因此分成两行，操作那一行还能继续换行。
TEST_CASE(DictionaryToolbarFitsTheNarrowestSettingsWindow)
{
    for (const auto kind : {DictionaryPanel::Kind::Dictionary, DictionaryPanel::Kind::Quick})
    {
        PanelHarness harness(kind, 340.0f);
        harness.Build();
        harness.Show();
        harness.Respond(harness.Queries().front(), QueryPage(0, 2, false, 2));

        SettingsWindowHarness &window = harness.Window();
        window.Layout();
        const msimeui::RectF root = harness.Root().GetBounds();

        // 搜索框也是被挤扁的那个：它必须还留得下可输入的宽度。
        const auto inputs = Visible<native_settings::DictInput>(window, 400.0f);
        REQUIRE_EQ(inputs.size(), size_t{1});
        REQUIRE((*inputs.begin())->GetBounds().width > 100.0f);

        const std::vector<std::wstring> labels = {L"查询", L"批量导入", L"删除选中",
                                                  kind == DictionaryPanel::Kind::Quick ? L"新增短语" : L"新增词条"};
        const auto buttons = Visible<native_settings::Button>(window, 400.0f);
        for (const std::wstring &label : labels)
        {
            bool found = false;
            for (native_settings::Button *button : buttons)
            {
                if (button->Text() != label)
                    continue;
                found = true;
                const msimeui::RectF bounds = button->GetBounds();
                // 每个按钮都要有可见宽度，且右缘留在页面内。
                REQUIRE(bounds.width > 20.0f);
                REQUIRE(bounds.x + bounds.width <= root.x + root.width + 0.01f);
            }
            REQUIRE(found);
        }
    }
}

// 英文词库的行没有编码（后端查询只产出 word/display），删除靠「单词 + 显示内容」定位，
// 所以请求里的每一条都要带上 display，显示内容为空时用单词本身。
TEST_CASE(EnglishRowsCarryTheDisplayInABatchDelete)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Panel().SetDictionary("english");
    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    harness.Respond(queries.at(1),
                    Json{{"ok", true},
                         {"message", "查询成功"},
                         {"rows", Json::array({{{"word", "hello"}, {"display", "哈喽"}, {"weight", 10}},
                                               {{"word", "world"}, {"display", "世界"}, {"weight", 10}}})},
                         {"offset", 0},
                         {"hasMore", false}});

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto headers = Visible<native_settings::DictTableHeader>(window, 1600.0f);
    REQUIRE_EQ(headers.size(), size_t{1});
    const msimeui::RectF header = (*headers.begin())->GetBounds();
    window.Click(header.x + 20.0f, header.y + header.height * 0.5f);

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中 (2)"));
    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);

    const auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{3});
    const Json &request = sent.at(2);
    REQUIRE_EQ(request.at("dictionary").get<std::string>(), std::string("english"));
    const auto &entries = request.at("entries");
    REQUIRE_EQ(entries.size(), size_t{2});
    REQUIRE_EQ(entries.at(0).at("word").get<std::string>(), std::string("hello"));
    REQUIRE_EQ(entries.at(0).at("display").get<std::string>(), std::string("哈喽"));
    REQUIRE_EQ(entries.at(1).at("display").get<std::string>(), std::string("世界"));
}

// 整批都失败时后端回 ok=false：勾选要原地留着，让用户能直接重试，而不是清空重选一遍。
TEST_CASE(FailedBatchDeleteKeepsTheSelection)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 2, false, 2));

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    const msimeui::RectF body = (*bodies.begin())->GetBounds();
    window.Click(body.x + 20.0f, body.y + body.height * 0.25f);

    native_settings::Button *remove = FindToolbarButton(window, L"删除选中");
    REQUIRE(remove != nullptr);
    const msimeui::RectF area = remove->GetBounds();
    window.Click(area.x + area.width * 0.5f, area.y + area.height * 0.5f);

    const auto queries = harness.Queries();
    REQUIRE_EQ(queries.size(), size_t{2});
    harness.Respond(queries.at(1), Json{{"ok", false}, {"message", "原词条不存在或已被删除"}});

    const auto after = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(after.size(), size_t{1});
    REQUIRE_EQ((*after.begin())->Selection().size(), size_t{1});
    REQUIRE(!remove->IsDisabled());
    REQUIRE_EQ(remove->Text(), std::wstring(L"删除选中 (1)"));
    REQUIRE_EQ(harness.Host().toasts.size(), size_t{1});
    REQUIRE(!harness.Host().toasts.front().second);
}

// 一次多选多个文件：每个文件各发一个 import 请求，内容各自独立，一次只在飞一个，
// 全部结束后只刷新一次列表。
TEST_CASE(ImportPicksEveryFileAndSubmitsThemInOrder)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    const auto first = harness.WriteImportFile(L"a.txt", "词甲 100\n");
    const auto second = harness.WriteImportFile(L"b.txt", "词乙 200\n");
    const auto third = harness.WriteImportFile(L"c.txt", "词丙 300\n");
    harness.QueuePick({first, second, third});

    harness.Click(harness.FindButton(L"批量导入"));
    REQUIRE_EQ(harness.Host().picked_titles.size(), size_t{1});
    REQUIRE_EQ(harness.Host().picked_titles.front(), std::wstring(L"选择词库文件"));
    // 整库导入仍然只收文本/词库文件，与改动前的对话框同一组过滤器。
    REQUIRE_EQ(harness.Host().filters.front().first, std::wstring(L"词库文件 (*.txt;*.yaml;*.yml)"));
    REQUIRE_EQ(harness.Host().filters.front().second, std::wstring(L"*.txt;*.yaml;*.yml"));

    auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{2});
    REQUIRE_EQ(sent.at(1).at("action").get<std::string>(), std::string("import"));
    REQUIRE_EQ(sent.at(1).at("content").get<std::string>(), std::string("词甲 100\n"));

    harness.Respond(sent.at(1), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{3});
    REQUIRE_EQ(sent.at(2).at("action").get<std::string>(), std::string("import"));
    REQUIRE_EQ(sent.at(2).at("content").get<std::string>(), std::string("词乙 200\n"));

    harness.Respond(sent.at(2), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{4});
    REQUIRE_EQ(sent.at(3).at("content").get<std::string>(), std::string("词丙 300\n"));

    harness.Respond(sent.at(3), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    sent = harness.Queries();
    // 三个文件只补一次查询：逐文件刷新会把用户刚翻到的页反复拉回第一页。
    REQUIRE_EQ(sent.size(), size_t{5});
    REQUIRE_EQ(sent.at(4).at("action").get<std::string>(), std::string("query"));
    REQUIRE_EQ(sent.at(4).at("dictionary").get<std::string>(), std::string("quanpin"));
}

// 中间一个文件失败不能把后面的文件停在半路：跳过它，接着下一个。
TEST_CASE(ImportKeepsGoingWhenAFileFails)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n"), harness.WriteImportFile(L"b.txt", "词乙 200\n"),
                       harness.WriteImportFile(L"c.txt", "词丙 300\n")});
    harness.Click(harness.FindButton(L"批量导入"));

    auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{2});
    harness.Respond(sent.at(1), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{3});
    REQUIRE_EQ(sent.at(2).at("content").get<std::string>(), std::string("词乙 200\n"));
    // 第二个文件的响应带 ok=false：它自己记一笔失败，但不能停掉第三个文件。
    harness.Respond(sent.at(2), Json{{"ok", false}, {"message", "全拼不合法"}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{4});
    REQUIRE_EQ(sent.at(3).at("content").get<std::string>(), std::string("词丙 300\n"));

    harness.Respond(sent.at(3), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    // 失败原因要点名是哪个文件，否则三个文件一起选完根本不知道哪个没进去。
    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"b.txt") != std::wstring::npos);
    REQUIRE(summary.find(L"1 个文件失败") != std::wstring::npos);
    REQUIRE(!harness.Host().toasts.back().second);
}

// 整批导入只留一条收尾 toast：每个文件的响应各自弹一条会把用户埋掉。
TEST_CASE(ImportReportsOneToastForTheWholeBatch)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n"), harness.WriteImportFile(L"b.txt", "词乙 200\n"),
                       harness.WriteImportFile(L"c.txt", "词丙 300\n")});
    harness.Click(harness.FindButton(L"批量导入"));
    // 开批那条「正在导入词库」也是这一批的，之后三条响应只该再涨一条汇总。
    const size_t toasts = harness.Host().toasts.size();
    for (int file = 0; file < 3; ++file)
        harness.Respond(harness.Queries().back(), Json{{"ok", true}, {"inserted", 2}, {"skipped", 0}, {"failed", 0}});

    REQUIRE_EQ(harness.Host().toasts.size(), toasts + 1);
    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"3 个文件导入完成") != std::wstring::npos);
    REQUIRE(summary.find(L"共导入 6 条") != std::wstring::npos);
    REQUIRE(harness.Host().toasts.back().second);
}

// 批次进行中再点导入只该提醒一句：第二个批次会跟第一个抢同一个词库。
TEST_CASE(ImportingAgainDuringABatchOnlyWarns)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick(
        {harness.WriteImportFile(L"a.txt", "词甲 100\n"), harness.WriteImportFile(L"b.txt", "词乙 200\n")});
    harness.Click(harness.FindButton(L"批量导入"));
    const size_t requests = harness.Queries().size();
    const size_t toasts = harness.Host().toasts.size();

    harness.Click(harness.FindButton(L"批量导入"));
    REQUIRE_EQ(harness.Queries().size(), requests);
    REQUIRE_EQ(harness.Host().toasts.size(), toasts + 1);
    REQUIRE_EQ(harness.Host().toasts.back().first, std::wstring(L"正在导入词库，请稍候"));
    // 忙检在选文件之前，不该把用户再弹一次对话框。
    REQUIRE_EQ(harness.Host().picked_titles.size(), size_t{1});
}

// 多个外国词库文件放进同一个词库里，「这一个来源叫什么」没有答案：丢掉输入框的名称，
// 让每个文件用自己的文件名；只选一个时行为与改动前一致。
TEST_CASE(ForeignImportDropsTheNameWhenSeveralFilesArePicked)
{
    PanelHarness harness(DictionaryPanel::Kind::Seed);
    harness.Build();
    harness.Show();

    const auto first = harness.WriteImportFile(L"rime-a.txt", "");
    const auto second = harness.WriteImportFile(L"rime-b.txt", "");
    const auto third = harness.WriteImportFile(L"rime-c.txt", "");
    harness.QueuePick({first, second, third});
    // 种子页没有选中来源时首屏不发查询，所以只数「这次导入新增了几条请求」。
    const size_t before = harness.Queries().size();
    harness.Panel().ImportForeign("rime", "文学");

    // 外国词库按格式过滤，页面只给主过滤器，兜底项由壳统一补。
    REQUIRE_EQ(harness.Host().filters.back().first, std::wstring(L"Rime 词库 (*.txt;*.yaml)"));
    REQUIRE_EQ(harness.Host().filters.back().second, std::wstring(L"*.txt;*.yaml;*.yml"));

    auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), before + 1);
    REQUIRE_EQ(sent.back().at("action").get<std::string>(), std::string("importForeign"));
    REQUIRE_EQ(sent.back().at("format").get<std::string>(), std::string("rime"));
    REQUIRE_EQ(sent.back().at("path").get<std::string>(), test::Utf8(first));
    REQUIRE(!sent.back().contains("name"));

    harness.Respond(sent.back(),
                    Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}, {"sourceName", "rime-a"}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), before + 2);
    REQUIRE_EQ(sent.back().at("path").get<std::string>(), test::Utf8(second));
    REQUIRE(!sent.back().contains("name"));

    harness.Respond(sent.back(),
                    Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}, {"sourceName", "rime-b"}});
    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), before + 3);
    REQUIRE_EQ(sent.back().at("path").get<std::string>(), test::Utf8(third));

    harness.Respond(sent.back(),
                    Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}, {"sourceName", "rime-c"}});
    // 结束提示得列出这一批新建的三个来源，否则用户不知道多选换来了哪几个词库。
    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"新建词库：rime-a、rime-b、rime-c") != std::wstring::npos);
    REQUIRE(harness.Host().toasts.back().second);

    // 单选时名称还在：用户填的来源名要跟着这个文件一起进库。
    PanelHarness single(DictionaryPanel::Kind::Seed);
    single.Build();
    single.Show();
    single.QueuePick({single.WriteImportFile(L"rime-d.txt", "")});
    single.Panel().ImportForeign("rime", "文学");
    const auto singleSent = single.Queries();
    REQUIRE_EQ(singleSent.size(), size_t{1});
    REQUIRE_EQ(singleSent.back().at("name").get<std::string>(), std::string("文学"));
}

// 空文件在前端就判掉，不占一次往返：它只记一笔失败，后面的文件照常提交。
TEST_CASE(EmptyFileIsSkippedWithoutARequest)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"empty.txt", ""), harness.WriteImportFile(L"ok.txt", "词戊 500\n")});
    harness.Click(harness.FindButton(L"批量导入"));

    auto sent = harness.Queries();
    // 首屏 query 之后第一个请求就是第二个文件：空文件没发请求。
    REQUIRE_EQ(sent.size(), size_t{2});
    REQUIRE_EQ(sent.at(1).at("content").get<std::string>(), std::string("词戊 500\n"));

    harness.Respond(sent.at(1), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"empty.txt") != std::wstring::npos);
    REQUIRE(summary.find(L"1 个文件失败") != std::wstring::npos);
    REQUIRE(!harness.Host().toasts.back().second);
}

// 批次进行中用户切了词库：收尾提示得点名是哪个词库，否则「全拼不合法」不知道说的是谁。
TEST_CASE(ImportBatchNamesTheDictionaryWhenTheUserSwitched)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n")});
    harness.Click(harness.FindButton(L"批量导入"));
    const auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{2});

    harness.Panel().SetDictionary("wubi");
    harness.Respond(sent.at(1), Json{{"ok", false}, {"message", "全拼不合法"}});
    REQUIRE_EQ(harness.Host().toasts.back().first, std::wstring(L"全拼词库：全拼不合法"));
    REQUIRE(!harness.Host().toasts.back().second);
}

// 带坏行的文件已经入库了词条：服务端回 ok:true、failed:1。这仍算「文件导入完成」，
// 要按改动前的口径刷新列表，不能报成整份文件失败；只是 toast 不绿。
TEST_CASE(ImportWithBadLinesCountsTheFileAndRefreshes)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick(
        {harness.WriteImportFile(L"a.txt", "词甲 100\n"), harness.WriteImportFile(L"b.txt", "词乙 200\n")});
    harness.Click(harness.FindButton(L"批量导入"));

    auto sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{2});
    harness.Respond(sent.back(), Json{{"ok", true},
                                      {"inserted", 3},
                                      {"skipped", 0},
                                      {"failed", 1},
                                      {"message", "成功导入 3 条，失败 1 条。第 2 条：全拼不合法"}});

    sent = harness.Queries();
    REQUIRE_EQ(sent.size(), size_t{3});
    harness.Respond(sent.back(), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});

    // 两个文件都算完成，收尾补一条刷新。
    REQUIRE_EQ(harness.Queries().size(), size_t{4});
    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"2 个文件导入完成") != std::wstring::npos);
    REQUIRE(summary.find(L"共导入 4 条") != std::wstring::npos);
    REQUIRE(summary.find(L"失败 1 条") != std::wstring::npos);
    REQUIRE(summary.find(L"个文件失败") == std::wstring::npos);
    REQUIRE(!harness.Host().toasts.back().second);
}

// 快捷短语用模态框编辑：整批导入失败时弹窗得留着，否则用户写了一半的短语就丢了。
TEST_CASE(QuickImportFailureKeepsTheEditDialog)
{
    PanelHarness harness(DictionaryPanel::Kind::Quick);
    harness.Build();
    harness.Show();
    harness.Respond(harness.Queries().front(), QueryPage(0, 1, false, 1));

    harness.Click(harness.FindButton(L"新增短语"));
    REQUIRE_EQ(harness.Host().modalOpens, size_t{1});

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "")});
    harness.Panel().Import("import");
    REQUIRE(!harness.Host().toasts.back().second);
    REQUIRE_EQ(harness.Host().modalCloses, size_t{0});

    // 导入成功后照旧关掉弹窗。
    harness.QueuePick({harness.WriteImportFile(L"b.txt", "abc 短语\n")});
    harness.Panel().Import("import");
    harness.Respond(harness.Queries().back(), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});
    REQUIRE_EQ(harness.Host().modalCloses, size_t{1});
}

// 单选一个文件做普通导入时与改动前一致：不先弹「正在导入」，只弹服务端那句结果。
TEST_CASE(SingleFileImportShowsOnlyTheResultToast)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n")});
    harness.Click(harness.FindButton(L"批量导入"));
    REQUIRE(harness.Host().toasts.empty());

    harness.Respond(harness.Queries().back(),
                    Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}, {"message", "成功导入 1 条"}});
    REQUIRE_EQ(harness.Host().toasts.size(), size_t{1});
    REQUIRE_EQ(harness.Host().toasts.back().first, std::wstring(L"成功导入 1 条"));

    // 单选读不出来的文件：只有「读取文件失败」一句，前面不闪一条「正在导入」。
    PanelHarness unreadable(DictionaryPanel::Kind::Dictionary);
    unreadable.Build();
    unreadable.Show();
    unreadable.QueuePick({test::TempRoot() / L"msime-import-missing-file.txt"});
    unreadable.Click(unreadable.FindButton(L"批量导入"));
    REQUIRE_EQ(unreadable.Host().toasts.size(), size_t{1});
    REQUIRE_EQ(unreadable.Host().toasts.back().first, std::wstring(L"读取文件失败"));
}

// 对话框里选中了、却取不到文件系统路径的项不能悄悄消失：它们算进文件数和失败数。
TEST_CASE(UnresolvedPickedItemsCountAsFailedFiles)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n")}, 1);
    harness.Click(harness.FindButton(L"批量导入"));
    harness.Respond(harness.Queries().back(), Json{{"ok", true}, {"inserted", 1}, {"skipped", 0}, {"failed", 0}});

    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"2 个文件中有 1 个导入完成") != std::wstring::npos);
    REQUIRE(summary.find(L"1 个所选项无法取得文件路径") != std::wstring::npos);
    REQUIRE(!harness.Host().toasts.back().second);

    // 只选了一个、它又取不到路径：不发请求，直接告诉用户，而不是像取消对话框一样什么都不说。
    PanelHarness only(DictionaryPanel::Kind::Dictionary);
    only.Build();
    only.Show();
    const size_t before = only.Queries().size();
    only.QueuePick({}, 1);
    only.Click(only.FindButton(L"批量导入"));
    REQUIRE_EQ(only.Queries().size(), before);
    REQUIRE_EQ(only.Host().toasts.size(), size_t{1});
    REQUIRE_EQ(only.Host().toasts.back().first, std::wstring(L"无法取得所选文件的路径"));
    REQUIRE(!only.Host().toasts.back().second);
}

// 部分文件失败时，进了库的文件的条目数也要报：文件里的坏行让 toast 变红，得说出来是哪几条。
TEST_CASE(PartialBatchFailureStillReportsEntryCounts)
{
    PanelHarness harness(DictionaryPanel::Kind::Dictionary);
    harness.Build();
    harness.Show();

    harness.QueuePick({harness.WriteImportFile(L"a.txt", "词甲 100\n"), harness.WriteImportFile(L"b.txt", "")});
    harness.Click(harness.FindButton(L"批量导入"));
    harness.Respond(harness.Queries().back(), Json{{"ok", true}, {"inserted", 100}, {"skipped", 3}, {"failed", 2}});

    const std::wstring summary = harness.Host().toasts.back().first;
    REQUIRE(summary.find(L"2 个文件中有 1 个导入完成") != std::wstring::npos);
    REQUIRE(summary.find(L"共导入 100 条，跳过 3 条，失败 2 条") != std::wstring::npos);
    REQUIRE(summary.find(L"b.txt：文件内容为空") != std::wstring::npos);
    REQUIRE(!harness.Host().toasts.back().second);
}

TEST_CASE(QuickPhraseToolTipTextKeepsTheWholePhrase)
{
    using native_settings::QuickPhraseToolTipText;
    REQUIRE(QuickPhraseToolTipText(L"第一行\r\n第二行") == L"第一行\n第二行");
    // 长短语不截断，整段放进可以滚动的 tips 里。
    const std::wstring longPhrase(4096, L'字');
    REQUIRE(QuickPhraseToolTipText(longPhrase) == longPhrase);
}

// 显示不全的快捷短语（多行只显示第一行、超长、单元格放不下）停 500ms 弹出完整内容；
// 显示得下的不弹。tips 是个小框，长内容在框里滚动；指针在框里时 tips 一直在，
// 离开单元格和 tips 之后才收起。
TEST_CASE(QuickPhraseCellShowsTheFullPhraseOnHover)
{
    PanelHarness harness(DictionaryPanel::Kind::Quick);
    harness.Build();
    harness.Show();
    const std::string multi = "第一行\n第二行";
    const std::string longPhrase(1500, 'a');
    Json rows = Json::array();
    rows.push_back({{"code", "a"}, {"word", "短"}, {"weight", 10}});
    rows.push_back({{"code", "b"}, {"word", multi}, {"weight", 10}});
    rows.push_back({{"code", "c"}, {"word", longPhrase}, {"weight", 10}});
    harness.Respond(
        harness.Queries().front(),
        Json{{"ok", true}, {"message", "查询成功"}, {"rows", rows}, {"offset", 0}, {"hasMore", false}, {"total", 3}});

    SettingsWindowHarness &window = harness.Window();
    window.Layout();
    const auto bodies = Visible<native_settings::DictTableBody>(window, 1600.0f);
    REQUIRE_EQ(bodies.size(), size_t{1});
    native_settings::DictTableBody &body = **bodies.begin();
    const auto centre = [&](size_t row) {
        const msimeui::RectF cell = body.TipCellRect(row);
        return msimeui::PointF{cell.x + cell.width * 0.5f, cell.y + cell.height * 0.5f};
    };
    const msimeui::PointF away = {centre(0).x, body.GetBounds().y + body.GetBounds().height + 300.0f};

    auto point = centre(1);
    window.Move(point.x, point.y);
    REQUIRE(body.ShownTip().empty());
    window.PumpFor(800);
    REQUIRE(body.ShownTip() == L"第一行\n第二行");

    // 换到另一条长短语：立即跟过去，内容完整不截断，框保持小巧、可以滚动。
    point = centre(2);
    window.Move(point.x, point.y);
    REQUIRE(body.ShownTip() == std::wstring(1500, L'a'));
    const native_settings::PhraseToolTip *tip = body.ShownTipView();
    REQUIRE(tip != nullptr);
    const msimeui::RectF box = tip->GetBounds();
    REQUIRE(box.width <= native_settings::PhraseToolTip::kMaxWidth + 0.01f);
    REQUIRE(box.height <= native_settings::PhraseToolTip::kMaxHeight + 0.01f);
    REQUIRE(tip->MaxScrollOffset() > 0.0f);

    // 移进 tips：表格收到离开，但 tips 留着；滚轮滚的是框里的内容。
    window.Move(box.x + box.width * 0.5f, box.y + box.height * 0.5f);
    window.PumpFor(500);
    REQUIRE(body.ShownTipView() == tip);
    window.Wheel(box.x + box.width * 0.5f, box.y + box.height * 0.5f, -WHEEL_DELTA);
    REQUIRE(tip->ScrollOffset() > 0.0f);
    REQUIRE(body.ShownTipView() == tip);

    // 移出 tips 到别处：宽限之后收起。
    window.Move(away.x, away.y);
    REQUIRE(body.ShownTipView() == tip);
    window.PumpFor(500);
    REQUIRE(body.ShownTip().empty());

    // 显示得下的短语不弹 tips。
    point = centre(0);
    window.Move(point.x, point.y);
    window.PumpFor(800);
    REQUIRE(body.ShownTip().empty());

    // 等待显示期间移出：计时取消，不会凭空弹出。
    point = centre(1);
    window.Move(point.x, point.y);
    window.Move(away.x, away.y);
    window.PumpFor(800);
    REQUIRE(body.ShownTip().empty());
}
