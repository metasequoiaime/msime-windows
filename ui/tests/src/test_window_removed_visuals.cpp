#include "tests/includes/test_framework.h"

#include "msimeui/Controls.h"
#include "msimeui/Layout.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"

#include <functional>
#include <memory>
#include <new>
#include <string>

using namespace msimeui;

namespace
{
struct Log
{
    int focus = 0;
    int blur = 0;
    int enter = 0;
    int leave = 0;
    int down = 0;
    int up = 0;
    int move = 0;
    int key = 0;
    int chars = 0;
    int timer = 0;
    int arranged = 0;

    int Total() const
    {
        return focus + blur + enter + leave + down + up + move + key + chars + timer;
    }
};

class Probe : public Visual
{
  public:
    explicit Probe(Log &log) : log_(log)
    {
    }
    SizeF Measure(const SizeF &) override
    {
        return {80.0f, 30.0f};
    }
    void Arrange(const RectF &rect) override
    {
        bounds_ = rect;
        ++log_.arranged;
    }
    void Render(DeviceResources &) override
    {
    }
    bool IsFocusable() const override
    {
        return true;
    }
    void OnFocusChanged(bool focused) override
    {
        if (focused)
        {
            ++log_.focus;
            return;
        }
        ++log_.blur;
        if (onBlur)
            onBlur();
    }
    void OnMouseEnter() override
    {
        ++log_.enter;
    }
    void OnMouseLeave() override
    {
        ++log_.leave;
        if (onLeave)
            onLeave();
    }
    bool OnMouseDown(const POINT &, WPARAM) override
    {
        ++log_.down;
        return true;
    }
    bool OnMouseUp(const POINT &, WPARAM) override
    {
        ++log_.up;
        return true;
    }
    bool OnMouseMove(const POINT &, WPARAM) override
    {
        ++log_.move;
        return true;
    }
    bool OnKeyDown(WPARAM, LPARAM) override
    {
        ++log_.key;
        return true;
    }
    bool OnChar(wchar_t, LPARAM) override
    {
        ++log_.chars;
        return true;
    }
    bool OnTimer(UINT_PTR) override
    {
        ++log_.timer;
        return true;
    }

    std::function<void()> onBlur;
    std::function<void()> onLeave;

  private:
    Log &log_;
};

class Grave
{
  public:
    std::shared_ptr<Probe> Make(Log &log)
    {
        return std::shared_ptr<Probe>(new (storage_) Probe(log), [this](Probe *dead) {
            dead->~Probe();
            tombstone_ = new (storage_) Probe(calls);
        });
    }
    ~Grave()
    {
        if (tombstone_)
            tombstone_->~Probe();
    }
    bool Destroyed() const
    {
        return tombstone_ != nullptr;
    }

    Log calls;

  private:
    alignas(Probe) unsigned char storage_[sizeof(Probe)];
    Probe *tombstone_ = nullptr;
};

class ListPanel : public Panel
{
  public:
    SizeF Measure(const SizeF &available) override
    {
        return available;
    }
    void Arrange(const RectF &rect) override
    {
        bounds_ = rect;
    }
    void Render(DeviceResources &) override
    {
    }
    void Clear()
    {
        for (const auto &child : children_)
            ReleaseChild(child);
        children_.clear();
    }
    void DropWithoutRelease()
    {
        children_.clear();
    }
};

class TestWindow : public Window
{
  public:
    TestWindow() : Window(L"window-removed-visuals-test", L"", 400, 200)
    {
        REQUIRE(AdoptExistingHwnd(CreateWindowExW(0, L"STATIC", L"", WS_POPUP, 0, 0, 400, 200, nullptr, nullptr,
                                                  GetModuleHandleW(nullptr), nullptr)));
        SetDpiOverride(96.0f);
        SetStealFocusOnClick(false);
        auto scene = std::make_unique<Scene>();
        root = std::make_shared<ListPanel>();
        scene->SetRoot(root);
        SetScene(std::move(scene));
        root->Arrange({0.0f, 0.0f, 400.0f, 200.0f});
    }
    ~TestWindow()
    {
        if (GetCapture() == GetHandle())
            ReleaseCapture();
        DestroyWindow(GetHandle());
    }

    void Send(UINT message, WPARAM wParam = 0, LPARAM lParam = 0)
    {
        DispatchImportedMessage(message, wParam, lParam);
    }
    void Press(int x, int y = 10)
    {
        Send(WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(x, y));
    }
    void Release(int x, int y = 10)
    {
        Send(WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    }
    void Move(int x, int y = 10)
    {
        Send(WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
    }
    void SendEverything(int x)
    {
        Send(WM_CHAR, L'a');
        Send(WM_KEYDOWN, VK_LEFT);
        Send(WM_SETFOCUS);
        Send(WM_KILLFOCUS);
        Send(WM_TIMER, 7);
        Move(x);
        Send(WM_MOUSELEAVE);
        Release(x);
        Send(WM_CAPTURECHANGED);
        Press(390, 190);
        Release(390, 190);
    }

    std::shared_ptr<ListPanel> root;
};

std::shared_ptr<Probe> Place(const std::shared_ptr<ListPanel> &panel, std::shared_ptr<Probe> probe, float x)
{
    panel->AddChild(probe);
    probe->Arrange({x, 0.0f, 80.0f, 30.0f});
    return probe;
}

void Engage(TestWindow &window, int x)
{
    window.Move(x);
    window.Press(x);
    REQUIRE(GetCapture() == window.GetHandle());
}

std::shared_ptr<Container> Host(TestWindow &window, std::shared_ptr<Visual> child)
{
    auto host = std::make_shared<Container>(std::move(child));
    window.root->AddChild(host);
    host->Arrange({0.0f, 0.0f, 80.0f, 30.0f});
    return host;
}
} // namespace

TEST_CASE(window_forgets_a_child_replaced_in_its_container)
{
    Log log;
    TestWindow window;
    auto probe = std::make_shared<Probe>(log);
    auto host = Host(window, probe);
    probe->Arrange({0.0f, 0.0f, 80.0f, 30.0f});
    Engage(window, 10);

    host->SetChild(nullptr);
    REQUIRE(GetCapture() != window.GetHandle());
    REQUIRE(log.blur == 1);
    REQUIRE(log.leave == 1);
    const int settled = log.Total();
    window.SendEverything(10);
    REQUIRE(log.Total() == settled);
}

TEST_CASE(window_forgets_children_a_panel_releases_without_calling_them)
{
    Log log;
    TestWindow window;
    auto list = std::make_shared<ListPanel>();
    window.root->AddChild(list);
    list->Arrange({0.0f, 0.0f, 400.0f, 200.0f});
    auto probe = Place(list, std::make_shared<Probe>(log), 0.0f);
    Engage(window, 10);

    const int before = log.Total();
    list->Clear();
    REQUIRE(GetCapture() != window.GetHandle());
    window.SendEverything(10);
    REQUIRE(log.Total() == before);
}

TEST_CASE(window_forgets_a_child_destroyed_without_being_released)
{
    Grave grave;
    Log log;
    TestWindow window;
    Place(window.root, grave.Make(log), 0.0f);
    Engage(window, 10);

    window.root->DropWithoutRelease();
    REQUIRE(grave.Destroyed());
    REQUIRE(GetCapture() != window.GetHandle());
    window.SendEverything(10);
    REQUIRE(grave.calls.Total() == 0);
}

TEST_CASE(window_forgets_a_surviving_child_of_a_destroyed_container)
{
    Log log;
    TestWindow window;
    auto probe = std::make_shared<Probe>(log);
    {
        auto host = Host(window, probe);
    }
    probe->Arrange({0.0f, 0.0f, 80.0f, 30.0f});
    Engage(window, 10);

    window.root->DropWithoutRelease();
    REQUIRE(probe->GetParentVisual() == nullptr);
    REQUIRE(GetCapture() != window.GetHandle());
    const int settled = log.Total();
    window.SendEverything(10);
    REQUIRE(log.Total() == settled);
}

TEST_CASE(window_forgets_a_removed_or_cleared_popup)
{
    for (const bool clear : {false, true})
    {
        Log log;
        TestWindow window;
        auto probe = std::make_shared<Probe>(log);
        window.GetScene()->AddPopup(probe);
        probe->Arrange({0.0f, 0.0f, 80.0f, 30.0f});
        Engage(window, 10);

        if (clear)
            window.GetScene()->ClearPopups(true);
        else
            window.GetScene()->RemovePopup(probe.get(), true);
        REQUIRE(GetCapture() != window.GetHandle());
        REQUIRE(log.blur == 1);
        REQUIRE(log.leave == 1);
        const int settled = log.Total();
        window.SendEverything(10);
        REQUIRE(log.Total() == settled);
    }
}

TEST_CASE(window_forgets_the_replaced_scene_root)
{
    Log log;
    TestWindow window;
    auto probe = Place(window.root, std::make_shared<Probe>(log), 0.0f);
    Engage(window, 10);

    window.GetScene()->SetRoot(std::make_shared<ListPanel>());
    REQUIRE(GetCapture() != window.GetHandle());
    const int settled = log.Total();
    window.SendEverything(10);
    REQUIRE(log.Total() == settled);
}

TEST_CASE(window_keeps_focus_hover_and_capture_of_controls_that_stay)
{
    Log stays;
    Log goes;
    TestWindow window;
    auto kept = Place(window.root, std::make_shared<Probe>(stays), 0.0f);
    auto list = std::make_shared<ListPanel>();
    window.root->AddChild(list);
    list->Arrange({100.0f, 0.0f, 80.0f, 30.0f});
    Place(list, std::make_shared<Probe>(goes), 100.0f);
    Engage(window, 10);

    list->Clear();
    REQUIRE(GetCapture() == window.GetHandle());
    window.Send(WM_CHAR, L'a');
    window.Move(10);
    window.Send(WM_MOUSELEAVE);
    window.Release(10);
    REQUIRE(stays.chars == 1);
    REQUIRE(stays.move == 2);
    REQUIRE(stays.leave == 1);
    REQUIRE(stays.up == 1);
    REQUIRE(stays.blur == 0);
}

TEST_CASE(window_keeps_focus_of_a_control_adopted_by_a_new_parent_before_release)
{
    Log log;
    TestWindow window;
    auto probe = std::make_shared<Probe>(log);
    auto host = Host(window, probe);
    window.FocusVisual(probe.get());

    host->SetChild(probe);
    window.Send(WM_CHAR, L'a');
    REQUIRE(log.blur == 0);

    window.root->AddChild(probe);
    host->SetChild(nullptr);
    window.Send(WM_CHAR, L'a');
    REQUIRE(log.blur == 0);
    REQUIRE(log.chars == 2);
}

TEST_CASE(window_survives_handlers_that_remove_their_own_popup)
{
    Log log;
    TestWindow window;
    auto probe = std::make_shared<Probe>(log);
    window.GetScene()->AddPopup(probe);
    probe->Arrange({0.0f, 0.0f, 80.0f, 30.0f});
    Scene *scene = window.GetScene();
    probe->onLeave = [&]() { scene->RemovePopup(probe.get(), true); };
    probe->onBlur = probe->onLeave;
    Engage(window, 10);

    window.Send(WM_MOUSELEAVE);
    REQUIRE(log.leave == 1);
    REQUIRE(log.blur == 1);
    const int settled = log.Total();
    window.SendEverything(10);
    REQUIRE(log.Total() == settled);
}

TEST_CASE(window_does_not_focus_a_target_the_blur_handler_destroyed)
{
    Grave grave;
    Log first;
    Log second;
    TestWindow window;
    auto from = Place(window.root, std::make_shared<Probe>(first), 0.0f);
    auto list = std::make_shared<ListPanel>();
    window.root->AddChild(list);
    list->Arrange({100.0f, 0.0f, 80.0f, 30.0f});
    Place(list, grave.Make(second), 100.0f);
    from->onBlur = [&]() { list->Clear(); };
    window.FocusVisual(from.get());

    window.Press(110);
    REQUIRE(grave.Destroyed());
    REQUIRE(GetCapture() != window.GetHandle());
    window.SendEverything(110);
    REQUIRE(grave.calls.Total() == 0);
}

TEST_CASE(window_does_not_enter_a_target_the_leave_handler_destroyed)
{
    Grave grave;
    Log first;
    Log second;
    TestWindow window;
    auto from = Place(window.root, std::make_shared<Probe>(first), 0.0f);
    auto list = std::make_shared<ListPanel>();
    window.root->AddChild(list);
    list->Arrange({100.0f, 0.0f, 80.0f, 30.0f});
    Place(list, grave.Make(second), 100.0f);
    from->onLeave = [&]() { list->Clear(); };
    window.Move(10);

    window.Move(110);
    REQUIRE(grave.Destroyed());
    window.SendEverything(110);
    REQUIRE(grave.calls.Total() == 0);
}

TEST_CASE(window_keeps_focus_and_hover_when_unrelated_popups_and_children_leave)
{
    Log stays;
    Log popup;
    Log neighbour;
    TestWindow window;
    auto kept = Place(window.root, std::make_shared<Probe>(stays), 0.0f);
    auto host = std::make_shared<Container>(std::make_shared<Probe>(neighbour));
    window.root->AddChild(host);
    host->Arrange({100.0f, 0.0f, 80.0f, 30.0f});
    auto removed = std::make_shared<Probe>(popup);
    auto cleared = std::make_shared<Probe>(popup);
    window.Move(10);
    window.FocusVisual(kept.get());

    window.GetScene()->AddPopup(removed);
    window.GetScene()->RemovePopup(removed.get(), true);
    window.GetScene()->AddPopup(cleared);
    window.GetScene()->ClearPopups(true);
    host->SetChild(nullptr);

    window.Send(WM_CHAR, L'a');
    REQUIRE(stays.blur == 0);
    REQUIRE(stays.leave == 0);
    REQUIRE(stays.chars == 1);
    window.Send(WM_MOUSELEAVE);
    REQUIRE(stays.leave == 1);
}

TEST_CASE(scene_arranges_the_tree_after_a_leaving_popup_invalidated_itself)
{
    Log kept;
    Log leaving;
    TestWindow window;
    auto root = std::make_shared<OverlayPanel>();
    auto stays = std::make_shared<Probe>(kept);
    root->AddChildAt(stays, 0.0f, 0.0f);
    window.GetScene()->SetRoot(root);
    auto popup = std::make_shared<Probe>(leaving);
    window.GetScene()->AddPopup(popup);
    popup->ArrangeInLayout({100.0f, 0.0f, 80.0f, 30.0f});
    window.GetScene()->Layout({400.0f, 200.0f});
    popup->onBlur = [&]() { window.InvalidateArrange(popup.get()); };
    window.FocusVisual(popup.get());

    window.GetScene()->RemovePopup(popup.get(), true);
    const int before = kept.arranged;
    stays->InvalidateArrange();
    window.GetScene()->Layout({400.0f, 200.0f});
    REQUIRE(kept.arranged == before + 1);
}
