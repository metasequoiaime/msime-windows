#include "engine/contracts/webview/validator.h"
#include "settings/native/native_page_skin_common.h"
#include "settings/native/native_settings_pages.h"
#include "tests/includes/settings_window_harness.h"
#include "tests/includes/test_framework.h"

#include <boost/json.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace
{
using native_settings::Dropdown;
using native_settings::Json;

class NullHost : public native_settings::HostServices
{
  public:
    explicit NullHost(msimeui::Window &window) : window_(window)
    {
    }
    HWND Hwnd() const override
    {
        return window_.GetHandle();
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

class AppearanceScene
{
  public:
    AppearanceScene()
        : harness(96.0f, {800.0f, 4000.0f}), model([this](const std::string &message) { sent.push_back(message); }),
          host(harness.Window()), context(model, host)
    {
        harness.SetRoot(native_settings::BuildAppearancePage(context));
    }

    void Snapshot(const Json &fallbacks)
    {
        model.Receive(Json{
            {"type", "configSnapshot"},
            {"data",
             {{"appearance",
               {{"fallback_fonts", fallbacks}, {"system_fonts", Json::array({"Noto Sans SC", "SimSun", "KaiTi"})}}}}}}
                          .dump());
        Settle();
    }

    void Settle()
    {
        harness.Layout();
        harness.PumpFor(60);
    }

    std::vector<Dropdown *> FallbackDropdowns()
    {
        Dropdown *first = nullptr;
        std::set<Dropdown *> all;
        for (float y = 0; y < 4000; y += 8)
            for (float x = 0; x < 800; x += 8)
                if (auto *dropdown = dynamic_cast<Dropdown *>(harness.VisualAt(x, y)))
                {
                    all.insert(dropdown);
                    const auto &options = dropdown->GetOptions();
                    const bool filled = !options.empty() && options[0].label == L"移除此字体";
                    const bool blank =
                        dropdown->GetValue().empty() && !options.empty() && options[0].label == L"Noto Sans SC";
                    if (filled || (blank && !first))
                        first = dropdown;
                }
        std::vector<Dropdown *> found;
        if (!first)
            return found;
        for (Dropdown *dropdown : all)
            if (dropdown->GetBounds().y == first->GetBounds().y)
                found.push_back(dropdown);
        std::sort(found.begin(), found.end(),
                  [](Dropdown *a, Dropdown *b) { return a->GetBounds().x < b->GetBounds().x; });
        return found;
    }

    void Choose(Dropdown *dropdown, const std::string &value)
    {
        size_t row = 0;
        while (row < dropdown->GetOptions().size() && dropdown->GetOptions()[row].value != value)
            ++row;
        REQUIRE(row < dropdown->GetOptions().size());
        const msimeui::RectF toggle = dropdown->GetBounds();
        harness.Click(toggle.x + 20.0f, toggle.y + toggle.height * 0.5f);
        harness.GiveWindowKeyboardFocus();
        msimeui::Visual *menu = harness.VisualAt(toggle.x + toggle.width * 0.5f, toggle.y + toggle.height + 20.0f);
        REQUIRE(menu != nullptr);
        const msimeui::RectF bounds = menu->GetBounds();
        harness.Click(bounds.x + bounds.width * 0.5f, bounds.y + 2.0f + static_cast<float>(row) * 30.0f + 14.0f);
    }

    void ClickAdd()
    {
        const msimeui::RectF last = FallbackDropdowns().back()->GetBounds();
        harness.Click(last.x + last.width + 8.0f + 50.0f, last.y + last.height * 0.5f);
        Settle();
    }

    Json LastSentFallbacks()
    {
        REQUIRE(!sent.empty());
        REQUIRE(metasequoia::webview::Validate(boost::json::parse(sent.back()), "client", "settings"));
        const Json update = Json::parse(sent.back());
        REQUIRE(update["type"] == "configUpdate");
        REQUIRE(update["data"]["path"] == "appearance.fallback_fonts");
        REQUIRE(update["data"]["value"].is_string());
        return Json::parse(update["data"]["value"].get<std::string>());
    }

    void RequireList(const std::vector<std::string> &fonts)
    {
        const Json *local = model.Find("appearance.fallback_fonts");
        REQUIRE(local != nullptr);
        REQUIRE(*local == Json(fonts));
        REQUIRE(LastSentFallbacks() == Json(fonts));
        Settle();
        const auto dropdowns = FallbackDropdowns();
        REQUIRE(dropdowns.size() == (std::max)(fonts.size(), size_t{1}));
        for (size_t i = 0; i < fonts.size(); ++i)
            REQUIRE(dropdowns[i]->GetValue() == fonts[i]);
    }

    SettingsWindowHarness harness;
    std::vector<std::string> sent;
    native_settings::SettingsModel model;
    NullHost host;
    native_settings::PageContext context;
};
} // namespace

TEST_CASE(fallback_fonts_can_be_added_one_after_another)
{
    AppearanceScene scene;
    scene.Snapshot(Json::array({"Noto Sans SC"}));

    scene.ClickAdd();
    REQUIRE(scene.FallbackDropdowns().size() == 2);
    scene.Choose(scene.FallbackDropdowns()[1], "SimSun");
    scene.RequireList({"Noto Sans SC", "SimSun"});

    scene.ClickAdd();
    REQUIRE(scene.FallbackDropdowns().size() == 3);
    scene.Choose(scene.FallbackDropdowns()[2], "KaiTi");
    scene.RequireList({"Noto Sans SC", "SimSun", "KaiTi"});
}

TEST_CASE(candidate_preview_uses_the_font_of_the_selected_input_language)
{
    std::vector<std::string> sent;
    native_settings::SettingsModel model([&sent](const std::string &message) { sent.push_back(message); });
    const auto snapshot = [&model](const char *mode) {
        model.Receive(Json{{"type", "configSnapshot"},
                           {"data",
                            {{"input", {{"mode", mode}}},
                             {"appearance",
                              {{"english_font_css_family", "Segoe UI"},
                               {"font_css_family", "Noto Sans SC"},
                               {"japanese_font_css_family", "Noto Sans JP"},
                               {"fallback_font_css_families", Json::array({"Microsoft YaHei", "Noto Sans JP"})}}}}}}
                          .dump());
    };
    snapshot("chinese");
    auto font = native_settings::skinpreview::ReadCandidateFont(model);
    REQUIRE(font.primary == L"Segoe UI");
    REQUIRE(font.languageFont == L"Noto Sans SC");
    const std::vector<std::wstring> chineseFallbacks{L"Noto Sans SC", L"Microsoft YaHei", L"Noto Sans JP"};
    REQUIRE(font.fallbacks == chineseFallbacks);

    snapshot("japanese");
    font = native_settings::skinpreview::ReadCandidateFont(model);
    REQUIRE(font.primary == L"Segoe UI");
    REQUIRE(font.languageFont == L"Noto Sans JP");
    const std::vector<std::wstring> japaneseFallbacks{L"Noto Sans JP", L"Microsoft YaHei"};
    REQUIRE(font.fallbacks == japaneseFallbacks);
}
