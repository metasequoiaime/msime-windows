#include "settings/native/native_page_date_time_format.h"

#include "engine/local_modes/date_time_format.h"
#include "msimeui/Fonts.h"
#include "settings/native/native_page_model_combo.h"

#include <algorithm>
#include <vector>

namespace native_settings
{
namespace
{
using metasequoia::local_modes::DateTimeFormatError;
using voice_fields::ModelCombo;
using voice_fields::StatusText;

constexpr float kFieldWidth = 220.0f;
const wchar_t *const kFollowHabit = L"跟随使用习惯";

std::wstring ErrorText(DateTimeFormatError error)
{
    switch (error)
    {
    case DateTimeFormatError::Empty:
        return L"格式不能为空，要恢复默认请选「跟随使用习惯」";
    case DateTimeFormatError::TooLong:
        return L"格式最长 " + std::to_wstring(metasequoia::local_modes::kMaxDateTimeFormatLength) + L" 个字符";
    case DateTimeFormatError::UnbalancedQuote:
        return L"单引号不成对";
    case DateTimeFormatError::NoToken:
        return L"没有格式记号，例如 YYYY、M、D、HH、mm";
    case DateTimeFormatError::None:
        break;
    }
    return {};
}

class DateTimeFormatField : public Column
{
  public:
    DateTimeFormatField(SettingsModel &model, std::string path, const std::string &category)
        : Column(4.0f), model_(model), path_(std::move(path)), combo_(std::make_shared<ModelCombo>()),
          status_(std::make_shared<StatusText>())
    {
        std::vector<std::wstring> choices = {kFollowHabit};
        for (const std::string &preset : metasequoia::local_modes::date_time_format_presets(category))
            choices.push_back(Widen(preset));
        combo_->SetModels(std::move(choices));
        combo_->Input()->SetPlaceholder(category == "date" ? L"例如 YYYY/M/D" : L"例如 HH:mm:ss");
        combo_->SetOnPicked([this](const std::wstring &choice) {
            Save(choice);
            Show(combo_->Input()->IsFocused());
        });
        combo_->Input()->SetOnCommit([this](const std::wstring &text) { Save(text); });
        combo_->Input()->SetOnFocusChanged([this](bool focused) {
            if (!rejected_)
                Show(focused);
        });
        Add(combo_);
        Add(status_);
    }

    SizeF Measure(const SizeF &availableSize) override
    {
        return Column::Measure({std::min(kFieldWidth, availableSize.width), availableSize.height});
    }

    void Sync()
    {
        const std::string value = model_.GetString(path_);
        const bool changed = !synced_ || value != saved_;
        synced_ = true;
        saved_ = value;
        if (changed)
        {
            rejected_ = false;
            status_->Clear();
        }
        if (changed || (!rejected_ && !combo_->Input()->IsFocused()))
            Show(combo_->Input()->IsFocused());
    }

  private:
    void Save(const std::wstring &text)
    {
        const std::string pattern = text == kFollowHabit ? std::string() : Narrow(text);
        const DateTimeFormatError error = text == kFollowHabit
                                              ? DateTimeFormatError::None
                                              : metasequoia::local_modes::check_date_time_format(pattern);
        rejected_ = error != DateTimeFormatError::None;
        if (rejected_)
        {
            status_->Set(ErrorText(error), "error");
            return;
        }
        status_->Clear();
        saved_ = pattern;
        model_.Update(path_, pattern);
    }

    void Show(bool editing)
    {
        if (editing)
        {
            combo_->Input()->ReplaceText(Widen(saved_));
            return;
        }
        const std::string example = metasequoia::local_modes::render_date_time_format(
            saved_, metasequoia::local_modes::current_local_date_time());
        combo_->Input()->ReplaceText(example.empty() ? msimeui::DisplayText(kFollowHabit) : Widen(example));
    }

    SettingsModel &model_;
    std::string path_;
    std::shared_ptr<ModelCombo> combo_;
    std::shared_ptr<StatusText> status_;
    std::string saved_;
    bool synced_ = false;
    bool rejected_ = false;
};
} // namespace

VisualPtr MakeDateTimeFormatField(PageContext &context, const std::string &path, const std::string &category)
{
    auto field = std::make_shared<DateTimeFormatField>(context.model, path, category);
    std::weak_ptr<DateTimeFormatField> weak = field;
    context.OnConfig([weak]() {
        if (auto control = weak.lock())
            control->Sync();
    });
    return field;
}
} // namespace native_settings
