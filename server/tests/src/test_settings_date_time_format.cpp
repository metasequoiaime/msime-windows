#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"

#include "engine/local_modes/date_time_format.h"
#include "msimeui/Fonts.h"
#include "settings/native/native_page_model_combo.h"
#include "settings/native/native_settings_controls.h"
#include "settings/native/native_settings_model.h"
#include "settings/native/native_settings_pages.h"

#include <algorithm>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

using native_settings::Json;
using native_settings::voice_fields::ModelCombo;
using native_settings::voice_fields::ModelList;

namespace
{
constexpr float kWidth = 800.0f;
constexpr float kHeight = 4000.0f;

class NullHost : public native_settings::HostServices
{
  public:
    explicit NullHost(msimeui::Window &window) : window_(window)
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
    void ShowToast(const std::wstring &, bool) override
    {
    }
    void Confirm(const std::wstring &, std::function<void(bool)>, const std::wstring &, const std::wstring &,
                 const std::wstring &) override
    {
    }
    void ShowModal(native_settings::VisualPtr, std::function<void()>) override
    {
    }
    void CloseModal() override
    {
    }
    void NavigateTo(const std::string &) override
    {
    }
    void ScrollIntoView(const msimeui::Visual &) override
    {
    }

  private:
    msimeui::Window &window_;
};

class ScopedDisplayTransform
{
  public:
    ScopedDisplayTransform()
    {
        msimeui::SetDisplayTextTransform(+[](const std::wstring &text) {
            std::wstring converted = text;
            std::replace(converted.begin(), converted.end(), L'随', L'隨');
            std::replace(converted.begin(), converted.end(), L'点', L'點');
            return converted;
        });
    }
    ~ScopedDisplayTransform()
    {
        msimeui::SetDisplayTextTransform(nullptr);
    }
    ScopedDisplayTransform(const ScopedDisplayTransform &) = delete;
    ScopedDisplayTransform &operator=(const ScopedDisplayTransform &) = delete;
};

std::wstring Rendered(const std::string &pattern)
{
    return native_settings::Widen(metasequoia::local_modes::render_date_time_format(
        pattern, metasequoia::local_modes::current_local_date_time()));
}

class ToolsPageScene
{
  public:
    static ToolsPageScene &Open(const char *date, const char *time, bool mixed_date_time = true)
    {
        auto *scene = new ToolsPageScene();
        scene->Receive(date, time, mixed_date_time);
        for (auto *toggle : scene->Visible<native_settings::ToggleSwitch>())
        {
            if (++scene->togglesSeen_ == 2)
            {
                const auto rect = toggle->GetBounds();
                scene->harness.Click(30.0f, rect.y + rect.height * 0.5f);
                break;
            }
        }
        scene->harness.PumpFor(400);
        return *scene;
    }

    void Receive(const char *date, const char *time, bool mixed_date_time = true)
    {
        model.Receive(Json{{"type", "configSnapshot"},
                           {"data",
                            {{"utility",
                              {{"mixed_candidates", true},
                               {"date_time_candidates", mixed_date_time},
                               {"date_time_date_format", date},
                               {"date_time_time_format", time}}}}}}
                          .dump());
        harness.Layout();
    }

    template <class T> std::vector<T *> Visible()
    {
        std::vector<T *> found;
        std::set<T *> seen;
        for (float y = 0; y < kHeight; y += 6)
            for (float x = 0; x < kWidth; x += 6)
                for (auto *visual = harness.VisualAt(x, y); visual; visual = visual->GetParentVisual())
                    if (auto *match = dynamic_cast<T *>(visual); match && seen.insert(match).second)
                        found.push_back(match);
        std::stable_sort(found.begin(), found.end(),
                         [](const T *a, const T *b) { return a->GetBounds().y < b->GetBounds().y; });
        return found;
    }

    ModelCombo &Combo(size_t index)
    {
        const auto combos = Visible<ModelCombo>();
        if (combos.size() != 2)
            throw std::runtime_error("Expected the date and time format boxes");
        return *combos[index];
    }

    bool Shows(const std::wstring &text)
    {
        for (auto *label : Visible<native_settings::Label>())
            if (label->GetText() == text)
                return true;
        return false;
    }

    void ClickInput(ModelCombo &combo)
    {
        const auto rect = combo.GetBounds();
        harness.Click(rect.x + 14.0f, rect.y + rect.height * 0.5f);
        harness.GiveWindowKeyboardFocus();
    }

    void Retype(const std::wstring &text)
    {
        // 测试窗口从不绘制，End 键找不到行尾；从光标两侧删空。
        for (int count = 0; count < 80; ++count)
        {
            harness.Key(VK_BACK);
            harness.Key(VK_DELETE);
        }
        for (const wchar_t ch : text)
            harness.Type(ch);
    }

    void Blur()
    {
        harness.Click(kWidth - 1.0f, kHeight - 1.0f);
    }

    void PickPreset(ModelCombo &combo, size_t row)
    {
        const auto rect = combo.GetBounds();
        harness.Click(rect.x + rect.width - 20.0f, rect.y + rect.height * 0.5f);
        auto *list = dynamic_cast<ModelList *>(harness.VisualAt(rect.x + 30.0f, rect.y + rect.height + 17.0f));
        if (!list)
            throw std::runtime_error("Expected the preset list");
        const auto bounds = list->GetBounds();
        harness.Click(bounds.x + 20.0f, bounds.y + 16.0f + 30.0f * static_cast<float>(row));
    }

    std::vector<Json> Updates()
    {
        std::vector<Json> updates;
        for (const auto &text : sent)
        {
            const Json message = Json::parse(text, nullptr, false);
            if (message.is_object() && message.value("type", std::string()) == "configUpdate")
                updates.push_back(message["data"]);
        }
        return updates;
    }

    SettingsWindowHarness harness;
    std::vector<std::string> sent;
    native_settings::SettingsModel model;
    NullHost host;
    native_settings::PageContext context;

  private:
    ToolsPageScene()
        : harness(96.0f, {kWidth, kHeight}), model([this](const std::string &message) { sent.push_back(message); }),
          host(harness.Window()), context(model, host)
    {
        harness.SetRoot(native_settings::BuildToolsPage(context));
    }

    int togglesSeen_ = 0;
};
} // namespace

TEST_CASE(date_time_format_box_shows_the_example_until_edited_and_saves_valid_formats)
{
    auto &scene = ToolsPageScene::Open("", "'t'HH");
    auto &date = scene.Combo(0);
    auto &time = scene.Combo(1);
    REQUIRE(date.Input()->GetText() == L"跟随使用习惯");
    REQUIRE(time.Input()->GetText() == Rendered("'t'HH"));

    scene.ClickInput(time);
    REQUIRE(time.Input()->GetText() == L"'t'HH");
    scene.Blur();
    REQUIRE(time.Input()->GetText() == Rendered("'t'HH"));
    REQUIRE(scene.Updates().empty());

    scene.ClickInput(date);
    REQUIRE(date.Input()->GetText().empty());
    scene.Retype(L"'d'YYYY/M/D");
    scene.Blur();
    REQUIRE(date.Input()->GetText() == Rendered("'d'YYYY/M/D"));
    REQUIRE_EQ(scene.Updates().size(), static_cast<size_t>(1));
    REQUIRE(scene.Updates().back()["path"] == "utility.date_time_date_format");
    REQUIRE(scene.Updates().back()["value"] == "'d'YYYY/M/D");

    scene.PickPreset(date, 1);
    REQUIRE_EQ(scene.Updates().size(), static_cast<size_t>(2));
    REQUIRE(scene.Updates().back()["value"] == "YYYY年M月D日");
    REQUIRE(date.Input()->GetText() == Rendered("YYYY年M月D日"));
    scene.PickPreset(date, 0);
    REQUIRE(scene.Updates().back()["value"] == "");
    REQUIRE(date.Input()->GetText() == L"跟随使用习惯");
}

TEST_CASE(date_time_format_box_does_not_save_an_invalid_format_and_says_why)
{
    auto &scene = ToolsPageScene::Open("YYYY/M/D", "HH:mm");
    auto &date = scene.Combo(0);
    scene.ClickInput(date);
    scene.Retype(L"'abc");
    scene.Blur();
    REQUIRE(scene.Updates().empty());
    REQUIRE(scene.Shows(L"单引号不成对"));
    REQUIRE(date.Input()->GetText() == L"'abc");

    scene.Receive("YYYY/M/D", "HH:mm");
    REQUIRE(scene.Combo(0).Input()->GetText() == L"'abc");

    scene.ClickInput(date);
    scene.Retype(L"");
    scene.Blur();
    REQUIRE(scene.Updates().empty());
    REQUIRE(scene.Shows(L"格式不能为空，要恢复默认请选「跟随使用习惯」"));

    scene.ClickInput(date);
    scene.Retype(L"YY");
    scene.Blur();
    REQUIRE(scene.Updates().back()["value"] == "YY");
    REQUIRE(!scene.Shows(L"格式不能为空，要恢复默认请选「跟随使用习惯」"));
}

TEST_CASE(date_time_format_boxes_are_locked_while_date_time_mixing_is_off)
{
    auto &scene = ToolsPageScene::Open("YYYY/M/D", "HH:mm", false);
    REQUIRE(scene.Visible<ModelCombo>().empty());
    scene.Receive("YYYY/M/D", "HH:mm", true);
    REQUIRE_EQ(scene.Visible<ModelCombo>().size(), static_cast<size_t>(2));
}

TEST_CASE(date_time_format_box_converts_its_label_but_not_its_example_for_traditional_display)
{
    ScopedDisplayTransform traditional;
    auto &scene = ToolsPageScene::Open("", "H'点'");
    auto &date = scene.Combo(0);
    auto &time = scene.Combo(1);
    REQUIRE(date.Input()->GetText() == L"跟隨使用习惯");
    REQUIRE(time.Input()->GetText() == Rendered("H'点'"));

    scene.ClickInput(time);
    REQUIRE(time.Input()->GetText() == L"H'点'");
    scene.Blur();
    scene.ClickInput(date);
    REQUIRE(date.Input()->GetText().empty());
    scene.Blur();
    REQUIRE(date.Input()->GetText() == L"跟隨使用习惯");
    REQUIRE(scene.Updates().empty());
}
