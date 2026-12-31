#include "tests/includes/test_framework.h"

#include "window/candidate_layout_limits.h"
#include "window/candidate_skin_scene.h"

#include "msimeui/Controls.h"
#include "msimeui/Layout.h"
#include "msimeui/Scene.h"

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace
{
constexpr size_t kPageSize = 6;
constexpr float kMaxWidthDip = 900.0f;
// 候选窗的高度上限是屏幕高度的一半，这里取一块 1080 高、100% 缩放的屏幕。
constexpr float kMaxHeightDip = 540.0f;

void LayoutScene(CandidateSkinScene &scene)
{
    const auto &root = scene.Root();
    root->InvalidateMeasure();
    const msimeui::SizeF measured = root->MeasureInLayout({kMaxWidthDip, kMaxHeightDip});
    root->InvalidateArrange();
    root->ArrangeInLayout({0.0f, 0.0f, measured.width, measured.height});
}

// 场景在 Build 里注册的回调捕获了 this，所以由调用方持有、按引用填。
void FillLargeFontScene(CandidateSkinScene &scene, float fontSize)
{
    CandidateSkinScene::Settings settings;
    settings.skinId = "fluent";
    settings.fontSize = fontSize;
    settings.preeditFontSize = 16.0f;
    settings.pageSize = static_cast<int>(kPageSize);
    scene.Apply(settings);
    scene.Preedit()->SetText(L"yz'wf'ti");
    std::vector<msimeui::CandidateList::Item> items;
    const wchar_t *words[kPageSize] = {L"有问题", L"有问", L"又问", L"尤文", L"油温", L"诱蚊"};
    for (size_t i = 0; i < kPageSize; ++i)
    {
        msimeui::CandidateList::Item item;
        item.label = std::to_wstring(i + 1);
        item.text = words[i];
        item.annotation = L"(oU)";
        items.push_back(std::move(item));
    }
    scene.List()->SetItems(std::move(items));
}

float ItemBottom(const CandidateSkinScene &scene, size_t index)
{
    const msimeui::RectF item = scene.List()->GetItemBounds(index);
    return item.y + item.height;
}
} // namespace

TEST_CASE(CandidateSceneCountsRowsPushedPastTheCappedCardByThePreedit)
{
    // 72 号字的 6 个候选高过半屏：卡片被截在上限以内，列表却排在预编辑行下面、按完整高度往下排。
    CandidateSkinScene scene;
    FillLargeFontScene(scene, 72.0f);
    LayoutScene(scene);

    const msimeui::RectF card = scene.CardVisual()->GetBounds();
    const float visibleBottom = scene.ListVisibleBottom();
    REQUIRE(visibleBottom <= card.y + card.height + 0.5f);
    // 列表自己的 bounds 伸出了卡片，只看它是看不出最后一行越界的。
    const msimeui::RectF list = scene.List()->GetBounds();
    REQUIRE(list.y + list.height > card.y + card.height);
    REQUIRE(ItemBottom(scene, kPageSize - 1) > visibleBottom);

    const size_t fit = scene.List()->CountItemsEndingAbove(visibleBottom);
    REQUIRE(fit >= 1);
    REQUIRE(fit < kPageSize);

    // 截到放得下的个数后，最后一行落在卡片内容区以内。
    scene.List()->TruncateItems(fit);
    LayoutScene(scene);
    REQUIRE_EQ(scene.List()->CountItemsEndingAbove(scene.ListVisibleBottom()), fit);
    REQUIRE(ItemBottom(scene, fit - 1) <= scene.ListVisibleBottom() + 0.5f);
    const msimeui::RectF truncatedCard = scene.CardVisual()->GetBounds();
    REQUIRE(ItemBottom(scene, fit - 1) <= truncatedCard.y + truncatedCard.height);
}

TEST_CASE(CandidateSceneFixedHeightPastHalfScreenStaysTruncatedWhenRelaidForPaint)
{
    // 竖排固定高度 5/8 屏（3840×2160 工作区、150%）：卡片 900 DIP，比半屏的 720 DIP 高。
    // 候选窗先按 ComputeCandidateLayoutLimits 的上限量版式、截掉放不下的行，Present 绘制前再按量出的尺寸
    // 用 msimeui::Scene 重新排一次版。两次必须是同一张卡片，截过的行才都留在卡片里。
    CandidateLayoutInputs in;
    in.workAreaWidthPx = 3840.0;
    in.workAreaHeightPx = 2160.0;
    in.scale = 1.5f;
    in.fixedHeight = true;
    in.fixedHeightRatio = 0.625;
    in.cardMinWidthDip = 160.0f;
    in.framePadHorizontalDip = 64.0f;
    in.framePadVerticalDip = 60.0f;
    const CandidateLayoutLimits limits = ComputeCandidateLayoutLimits(in);
    REQUIRE(limits.FixedHeight());

    CandidateSkinScene skin;
    FillLargeFontScene(skin, 72.0f);
    // 截图里越界的是带音标和翻译的英文候选，放在最后一行。
    std::vector<msimeui::CandidateList::Item> items;
    for (size_t i = 0; i < kPageSize; ++i)
    {
        msimeui::CandidateList::Item item = *skin.List()->GetItem(i);
        items.push_back(std::move(item));
    }
    items.back().text = L"night";
    items.back().annotation = L"/naɪt/";
    items.back().translation = L"晚上";
    skin.List()->SetItems(std::move(items));
    msimeui::CandidateList::Appearance appearance = skin.List()->GetAppearance();
    appearance.uniformRowHeight = true;
    skin.List()->SetAppearance(std::move(appearance));
    skin.CardVisual()->SetMinHeight(limits.fixedCardHeightDip);

    const auto &root = skin.Root();
    auto layoutAt = [&](float width, float height) {
        root->InvalidateMeasure();
        const msimeui::SizeF measured = root->MeasureInLayout({width, height});
        root->InvalidateArrange();
        root->ArrangeInLayout({0.0f, 0.0f, measured.width, measured.height});
        return measured;
    };
    layoutAt(limits.maxWidthDip, limits.maxHeightDip);
    REQUIRE(skin.CardVisual()->GetBounds().height > 720.0f);
    // 900 DIP 的卡片放得下几行就留几行（截图那一页 6 行全放得下，不用截）。
    const size_t fit = skin.List()->CountItemsEndingAbove(skin.ListVisibleBottom());
    REQUIRE(fit >= 1);
    skin.List()->TruncateItems(fit);
    const msimeui::SizeF placed = layoutAt(limits.maxWidthDip, limits.maxHeightDip);
    const msimeui::RectF placedCard = skin.CardVisual()->GetBounds();

    // Present：按 PlaceAndShow 记下的尺寸（同一份上限截过）重新排版。
    msimeui::Scene paint;
    paint.SetRoot(root);
    paint.EnsureLayout({(std::min)(placed.width, limits.maxWidthDip), (std::min)(placed.height, limits.maxHeightDip)});
    const msimeui::RectF paintedCard = skin.CardVisual()->GetBounds();
    REQUIRE(std::abs(paintedCard.height - placedCard.height) < 0.5f);
    REQUIRE_EQ(skin.List()->CountItemsEndingAbove(skin.ListVisibleBottom()), fit);
    REQUIRE(ItemBottom(skin, fit - 1) <= paintedCard.y + paintedCard.height);

    // 修复前 PlaceAndShow 另按半屏截高度：绘制时卡片只要比截断时矮到放不下最后一行，它就越界。
    // 半屏能不能放下这几行取决于机器上的字体度量，这里按量出的空白算：让卡片底边比最后一行高 1 DIP。
    // （固定高度的卡片在最后一行下面留空，那段空白不能算进去。）
    const float slack = placedCard.y + placedCard.height - ItemBottom(skin, fit - 1);
    paint.EnsureLayout({placed.width, placed.height - slack - 1.0f});
    REQUIRE(skin.List()->CountItemsEndingAbove(skin.ListVisibleBottom()) < fit);
}

TEST_CASE(CandidateSceneKeepsEveryRowWhenThePageFits)
{
    CandidateSkinScene scene;
    FillLargeFontScene(scene, 16.0f);
    LayoutScene(scene);
    REQUIRE_EQ(scene.List()->CountItemsEndingAbove(scene.ListVisibleBottom()), kPageSize);
}

TEST_CASE(candidate_scene_names_the_rows_and_preedit_lines_that_reach_past_the_card)
{
    CandidateSkinScene fits;
    FillLargeFontScene(fits, 18.0f);
    LayoutScene(fits);
    REQUIRE(fits.PartsPastCard().empty());

    CandidateSkinScene rows;
    FillLargeFontScene(rows, 72.0f);
    LayoutScene(rows);
    const msimeui::RectF card = rows.CardVisual()->GetBounds();
    const std::vector<msimeui::RectF> parts = rows.PartsPastCard();
    const auto covered = [&parts](float y) {
        return std::any_of(parts.begin(), parts.end(),
                           [y](const msimeui::RectF &part) { return y >= part.y && y <= part.y + part.height; });
    };
    for (size_t index = 0; index < kPageSize; ++index)
    {
        if (ItemBottom(rows, index) > card.y + card.height)
        {
            REQUIRE(covered(ItemBottom(rows, index) - 1.0f));
        }
    }
    for (const msimeui::RectF &part : parts)
    {
        REQUIRE(part.x <= card.x);
        REQUIRE(part.x + part.width >= card.x + card.width);
    }

    CandidateSkinScene preedit;
    FillLargeFontScene(preedit, 18.0f);
    std::wstring typed;
    for (int i = 0; i < 400; ++i)
    {
        typed += L"zhuang'";
    }
    preedit.Preedit()->SetText(typed);
    LayoutScene(preedit);
    const msimeui::RectF capped = preedit.CardVisual()->GetBounds();
    const float textBottom = preedit.Preedit()->GetBounds().y + preedit.Preedit()->TextHeight();
    REQUIRE(textBottom > capped.y + capped.height);
    const std::vector<msimeui::RectF> tall = preedit.PartsPastCard();
    REQUIRE(std::any_of(tall.begin(), tall.end(),
                        [textBottom](const msimeui::RectF &part) { return part.y + part.height >= textBottom; }));
}
