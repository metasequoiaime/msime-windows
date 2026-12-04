#include "settings/native/native_page_voice_fields.h"
#include "msime_i18n/i18n.h"
#include "settings/native/native_page_model_combo.h"
#include "settings/native/native_settings_pill.h"

#include "ai/jev_client.h"
#include "config/ai_provider.h"
#include "voice-input/voice_providers.h"

#include "msimeui/DeviceResources.h"
#include "msimeui/Scene.h"
#include "msimeui/Window.h"

#include <algorithm>
#include <map>

// 移植自旧网页设置页的 partials/ai-settings.html 与 modules/ai-settings.ts、
// ai-assistant-state.ts、model-fetch.ts、credential-test.ts，结构已按三块重排：
// 状态、联想模式与提供商、提示词。
namespace native_settings
{
using namespace voice_fields;

namespace
{
// An input in the 40px `.ai-grid` look.
std::shared_ptr<InputBox> GridInput(bool token = false)
{
    InputBox::Options options;
    options.height = 40.0f;
    if (token)
    {
        options.font = MonospaceStyle();
        options.letterSpacing = MonospaceTokenSpacing();
        options.password = true;
        options.reveal = true;
    }
    return std::make_shared<InputBox>(options);
}

std::shared_ptr<Dropdown> GridDropdown(std::vector<DropdownOption> options)
{
    // `.ai-grid .dropdown-toggle`: full width and 40px tall; the menu stays right-aligned
    // and shrink-to-fit.
    Dropdown::Options settings;
    // Inside an `.ai-field`, whose font-weight: 500 the button and menu inherit.
    settings.weight = DWRITE_FONT_WEIGHT_MEDIUM;
    auto dropdown = std::make_shared<Dropdown>(std::move(options), settings);
    dropdown->SetHeight(40.0f);
    return dropdown;
}

std::string Trimmed(const std::string &text)
{
    return Narrow(Trim(Widen(text)));
}

// 注册表里某个服务商的字段；找不到返回 nullptr。
const Json *FindProviderEntry(const Json *providers, const std::string &id, const char *field)
{
    if (!providers || !providers->is_array())
        return nullptr;
    for (const Json &entry : *providers)
    {
        if (!entry.is_object() || entry.value("id", std::string()) != id)
            continue;
        const auto found = entry.find(field);
        return found == entry.end() || !found->is_string() ? nullptr : &*found;
    }
    return nullptr;
}

struct AiPage : std::enable_shared_from_this<AiPage>
{
    explicit AiPage(PageContext &context) : context(context)
    {
    }

    PageContext &context;
    int localWrites = 0;

    std::string mode = "generate";
    std::string provider = "deepseek";
    std::string promptId = "custom_1";
    std::map<std::string, std::string> customPrompts = {{"custom_1", ""}, {"custom_2", ""}, {"custom_3", ""}};

    std::shared_ptr<RadioGroup> modeGroup;
    std::shared_ptr<StatusPill> pill;
    std::shared_ptr<Label> statusText;
    std::shared_ptr<Dropdown> providerDropdown;
    std::shared_ptr<ModelCombo> model;
    std::shared_ptr<InputBox> token;
    std::shared_ptr<Hideable> tokenField;
    std::shared_ptr<InputBox> limit;
    std::shared_ptr<InputBox> endpoint;
    std::shared_ptr<Hideable> providerField;
    std::shared_ptr<Dimmable> limitDimmable;
    std::shared_ptr<Dimmable> thinkingDimmable;
    std::shared_ptr<Hideable> promptSection;
    std::shared_ptr<Dropdown> promptSlot;
    std::shared_ptr<InputBox> prompt;
    std::shared_ptr<PlainButton> fetchButton;
    std::shared_ptr<StatusText> testStatus;
    std::shared_ptr<StatusText> fetchStatus;
    std::unique_ptr<CredentialTest> test;
    std::string pendingFetch;
    Json feedbackConfig;
    // 切换模式或服务商后，配置要等宿主写盘并推回快照才算落地。这期间状态栏说「保存中」，
    // 免得「界面已经切好、后端还是旧服务商」的那几百毫秒被当成已经可用。
    bool saving = false;

    void Write(const std::string &path, Json value)
    {
        ++localWrites;
        context.model.Update(path, std::move(value));
        --localWrites;
    }

    // endpoint/model 按服务商写槽位键：设置宿主据此判断单值键要不要跟着改，页面不必知道
    // 后端此刻的活动服务商是哪一家。
    void WriteProviderValue(const std::string &field, const std::string &value)
    {
        ++localWrites;
        context.model.Update("ai_assistant." + field + "@" + provider, value);
        --localWrites;
    }

    // Credential test and model list share one request config; empty values fall back to
    // the provider defaults.
    Json CurrentConfig() const
    {
        const std::string endpointValue = Trimmed(Narrow(endpoint->GetText()));
        const std::string modelValue = Trimmed(Narrow(model->Input()->GetText()));
        std::string jsonMode = "auto";
        if (const Json *stored = context.model.Find("ai_assistant.json_mode"); stored && stored->is_string())
            jsonMode = stored->get<std::string>();
        // 探测复用真实联想的请求构造器，thinking、提示词和候选数都会进请求体。
        // 少传任何一项，探测就会按结构体默认值发请求，测的便不是用户眼前这份配置。
        // 提示词取页面本地持有的 promptId 与 customPrompts，而不是宿主镜像里已经 resolve 过的
        // ai_assistant.prompt：刚改完就点测试时镜像还是旧值，会测到改之前的提示词。
        const auto custom = customPrompts.find(promptId);
        const std::string promptValue = custom != customPrompts.end() && !custom->second.empty()
                                            ? custom->second
                                            : context.model.GetString("ai_assistant.prompt");
        return Json{{"provider", provider},
                    {"token", Trimmed(Narrow(token->GetText()))},
                    {"endpoint", endpointValue},
                    {"model", modelValue},
                    {"json_mode", jsonMode},
                    {"thinking", context.model.GetString("ai_assistant.thinking")},
                    {"prompt", promptValue},
                    // 兜底与 Sync() 保持一致：快照尚未到达时 GetInt 会回 0，
                    // 那样探测和 CredentialTest 的配置快照比对会误报「配置已变更」。
                    {"candidate_limit", std::to_string(context.model.GetInt("ai_assistant.candidate_limit", 3))}};
    }

    void RefreshChoices()
    {
        const auto choices = AiProviderChoices(context.model.Find("ai_assistant.providers"), mode);
        std::vector<DropdownOption> options;
        options.reserve(choices.size());
        for (const auto &[id, name] : choices)
            options.push_back({name, id});
        providerDropdown->SetOptions(options);
    }

    void ApplyProviderFields()
    {
        const Json *providers = context.model.Find("ai_assistant.providers");
        const Json *endpoints = context.model.Find("ai_assistant.endpoints");
        const Json *models = context.model.Find("ai_assistant.models");
        const auto slot = [this, providers](const Json *map, const char *field) {
            std::string value;
            if (map && map->is_object())
            {
                const auto found = map->find(provider);
                if (found != map->end() && found->is_string())
                    value = Trimmed(found->get<std::string>());
            }
            if (value.empty())
            {
                // 用户自建的服务商把地址与模型放在注册表里。
                if (const Json *entry = FindProviderEntry(providers, provider, field); entry)
                    value = Trimmed(entry->get<std::string>());
            }
            return value;
        };
        endpoint->SetText(Widen(slot(endpoints, "endpoint")));
        endpoint->SetPlaceholder(Widen(DefaultEndpoint()));
        model->Input()->SetText(Widen(slot(models, "model")));
        model->Input()->SetPlaceholder(Widen(DefaultModel()));
        if (tokenField)
            tokenField->SetVisible(AiAssistant::ProviderUsesToken(provider));

        std::string tokenValue;
        if (const Json *tokens = context.model.Find("ai_assistant.tokens"); tokens && tokens->is_object())
        {
            const auto found = tokens->find(provider);
            if (found != tokens->end() && found->is_string())
                tokenValue = Trimmed(found->get<std::string>());
        }
        // 与 ReadActiveAiConfig 同一顺序：注册表、最后才是给当前服务商兜底的单值 token。
        if (tokenValue.empty())
        {
            if (const Json *entry = FindProviderEntry(providers, provider, "token"); entry && entry->is_string())
                tokenValue = Trimmed(entry->get<std::string>());
        }
        if (tokenValue.empty() && context.model.GetString("ai_assistant.provider") == provider)
            tokenValue = Trimmed(context.model.GetString("ai_assistant.token"));
        token->SetText(Widen(tokenValue));
    }

    // 出厂默认值只用于占位符：空槽位在界面上显示灰色提示，保存时仍写空串。
    std::string DefaultEndpoint() const
    {
        return Narrow(AiDefaultEndpoint(provider));
    }

    std::string DefaultModel() const
    {
        return Narrow(AiDefaultModel(provider));
    }

    // 思考强度是否生效由端点域名决定，不看服务商标签。
    bool ThinkingAvailable() const
    {
        if (!endpoint)
            return false;
        const std::string current = Trimmed(Narrow(endpoint->GetText()));
        return VoiceInput::VendorForRequest(provider, current) == VoiceInput::ChatVendor::DeepSeek;
    }

    // 页首摘要与各字段的可用状态都从这里推，避免两处各写一遍条件。
    void SyncLayout()
    {
        // 控件在 Build 末尾才全部就绪；OnConfig 注册时会立刻跑一次 Sync，这里统一做空指针保护。
        const bool select = mode == "select";
        if (providerField)
            providerField->SetVisible(!select);
        // Jev 只吃 Token、模型与接口地址；候选数量与思考强度对它没有意义，置灰并挡住输入。
        for (const auto &dim : {limitDimmable, thinkingDimmable})
        {
            if (dim)
                dim->SetDisabled(select || (dim == thinkingDimmable && !ThinkingAvailable()));
        }
        if (promptSection)
            promptSection->SetVisible(!select && context.model.GetBool("ai_assistant.enabled"));
        // 选择器不自带模型清单：官方 TypeSafe 只认内置模型名，自建实现的模型名由用户填。
        // 这个按钮在 select 模式下只会返回一句「不提供模型列表」，不如直接关掉。
        if (fetchButton)
            fetchButton->SetDisabled(select || !pendingFetch.empty());
        RefreshStatus();
    }

    void RefreshStatus()
    {
        if (mode == "select")
        {
            const std::string text = Trimmed(Narrow(token->GetText()));
            const bool set = !text.empty() && text.front() != '<';
            const std::wstring picked = Trim(model->Input()->GetText());
            const std::wstring shown = picked.empty() ? Widen(DefaultModel()) : picked;
            pill->Set(
                std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b479f1f6)) +
                    (saving ? std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_a032e8fd)) : shown),
                saving ? "pending" : (set ? "success" : "pending"));
            statusText->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_09eb25f0));
            return;
        }
        const std::wstring name = AiProviderLabel(provider, context.model.Find("ai_assistant.providers"));
        const std::wstring modelText = Trim(model->Input()->GetText());
        const std::wstring shown = modelText.empty() ? Widen(DefaultModel()) : modelText;
        const bool ready = context.model.GetBool("ai_assistant.enabled");
        pill->Set(
            name + L" · " +
                (saving ? std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_a032e8fd))
                        : (shown.empty() ? std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_fbb8b240))
                                         : shown)),
            saving ? "pending" : (ready ? "success" : "pending"));
        statusText->SetText(ready ? msime::i18n::trw(msime::i18n::StringId::settings_ai_s_86e7758b)
                                  : msime::i18n::trw(msime::i18n::StringId::settings_ai_s_784d6120));
    }

    void RefreshFeedback()
    {
        const bool hasTest = !testStatus->GetText().empty();
        const bool hasModels = !fetchStatus->GetText().empty();
        // Each operation keeps its own record; identical messages stay on separate rows so the
        // attribution is never lost.
        const bool twoRows = hasTest && hasModels;
        testStatus->SetDisplayPrefix(twoRows ? msime::i18n::trw(msime::i18n::StringId::settings_ai_s_9592013f) : L"");
        fetchStatus->SetDisplayPrefix(twoRows ? msime::i18n::trw(msime::i18n::StringId::settings_ai_s_d7c48192) : L"");
        testStatus->SetVisible(hasTest);
        fetchStatus->SetVisible(hasModels);
        const float topPadding = twoRows ? 4.0f : 0.0f;
        if (testStatus->GetPadding().top != topPadding)
            testStatus->SetPadding({0.0f, topPadding, 0.0f, 0.0f});
    }

    void ClearModelMenu(bool clearModels = true)
    {
        pendingFetch.clear();
        fetchButton->SetDisabled(mode == "select");
        fetchButton->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_563188cd));
        if (clearModels)
            model->SetModels({});
        fetchStatus->Clear();
    }

    void ClearFeedback(bool clearModels = true)
    {
        test->Reset();
        ClearModelMenu(clearModels);
        feedbackConfig = CurrentConfig();
    }

    void SwitchProvider(const std::string &next)
    {
        if (next == provider)
            return;
        provider = next;
        Write("ai_assistant.provider", provider);
        saving = true;
        providerDropdown->SetValue(provider);
        ApplyProviderFields();
        ClearFeedback();
        SyncLayout();
    }

    void SwitchMode(const std::string &next)
    {
        if (next == mode)
            return;
        mode = next;
        const std::string target = AiProviderForMode(mode, provider);
        if (target != provider)
        {
            // 配置层在 provider 变更时自动记下离开的那家，页面不需要单独写 generate_provider。
            provider = target;
            Write("ai_assistant.provider", provider);
            saving = true;
        }
        RefreshChoices();
        providerDropdown->SetValue(provider);
        ApplyProviderFields();
        ClearFeedback();
        SyncLayout();
    }

    void SwitchPrompt(const std::string &id)
    {
        customPrompts[promptId] = Narrow(prompt->GetText());
        Write("ai_assistant.prompt_" + promptId, customPrompts[promptId]);
        promptId = id;
        prompt->SetText(Widen(customPrompts[id]));
        ClearFeedback(false);
    }

    void Fetch()
    {
        if (!pendingFetch.empty())
            return;
        pendingFetch = context.model.NewRequestId("models");
        fetchButton->SetDisabled(true);
        fetchButton->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_08af00df));
        fetchStatus->Set(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_507ed8dc), "pending");
        context.model.Post("apiModelList",
                           Json{{"requestId", pendingFetch}, {"service", "ai.assistant"}, {"config", CurrentConfig()}});
    }

    void OnModels(const Json &message)
    {
        if (pendingFetch.empty() || message.value("requestId", std::string()) != pendingFetch)
            return;
        pendingFetch.clear();
        fetchButton->SetDisabled(mode == "select");
        fetchButton->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_563188cd));
        if (!message.value("ok", false))
        {
            fetchStatus->Set(Widen(message.value("message", std::string())), "error");
            return;
        }
        std::vector<std::wstring> names;
        if (message.contains("models") && message["models"].is_array())
        {
            for (const auto &item : message["models"])
            {
                if (item.is_string() && !Trim(Widen(item.get<std::string>())).empty())
                    names.push_back(Widen(item.get<std::string>()));
            }
        }
        model->SetModels(names);
        if (names.empty())
        {
            const std::string text = message.value("message", std::string());
            fetchStatus->Set(
                text.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_ai_s_587f7761) : Widen(text), "error");
            return;
        }
        fetchStatus->Set(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_3989f952)) +
                             std::to_wstring(names.size()) +
                             std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_0a9e5805)),
                         "success");
        model->Open();
    }

    void Sync()
    {
        if (localWrites > 0)
            return;
        // 首帧快照可能早于控件构建完成，和 SyncLayout 一样先确认控件已就绪。
        if (!modeGroup || !providerDropdown || !endpoint || !model || !token || !limit || !promptSlot || !prompt)
            return;
        const SettingsModel &m = context.model;
        // 快照回来了，说明上次的写入已经落地，状态栏可以显示最终结果。
        saving = false;
        const std::string stored = m.GetString("ai_assistant.provider", "deepseek");
        mode = AiModeOf(stored);
        modeGroup->SetValue(mode);
        RefreshChoices();
        // provider 是当前选择。generate_provider 记录进入 Jev 前的生成式服务商，普通生成式快照里
        // 它可能仍是旧值；优先读它会撤销刚完成的供应商切换，让用户必须再点一次。
        provider = AiProviderForMode(mode, stored);
        providerDropdown->SetValue(provider);
        ApplyProviderFields();
        limit->SetText(std::to_wstring(m.GetInt("ai_assistant.candidate_limit", 3)));
        promptId = m.GetString("ai_assistant.prompt_id", "custom_1");
        const Json *custom1 = m.Find("ai_assistant.prompt_custom_1");
        customPrompts["custom_1"] =
            custom1 && custom1->is_string() ? custom1->get<std::string>() : m.GetString("ai_assistant.prompt");
        customPrompts["custom_2"] = m.GetString("ai_assistant.prompt_custom_2");
        customPrompts["custom_3"] = m.GetString("ai_assistant.prompt_custom_3");
        promptSlot->SetValue(promptId);
        prompt->SetText(Widen(customPrompts[promptId]));
        const Json config = CurrentConfig();
        if (feedbackConfig != config)
            ClearFeedback();
        feedbackConfig = config;
        SyncLayout();
    }

    VisualPtr BuildProviderSection()
    {
        auto column = std::make_shared<Column>(0.0f);
        auto heading = MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_c08681d1));
        heading->SetMargin({0.0f, 0.0f, 0.0f, 18.0f});
        column->Add(heading);
        auto description = MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_d986cd20));
        description->SetMargin({0.0f, -10.0f, 0.0f, 16.0f});
        column->Add(description);

        auto grid = std::make_shared<FormGrid>();
        providerDropdown = GridDropdown({});
        providerDropdown->SetOnChanged([this](size_t, const DropdownOption &option) { SwitchProvider(option.value); });
        providerField = std::make_shared<Hideable>(
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_f73eee9e), providerDropdown));
        grid->Add(providerField);
        model = std::make_shared<ModelCombo>();
        model->SetOnPicked([this](const std::wstring &value) {
            WriteProviderValue("model", Narrow(value));
            ClearFeedback(false);
        });
        model->SetOnFetch([this]() { Fetch(); });
        model->Input()->SetOnEdited([this](const std::wstring &) { ClearFeedback(false); });
        model->Input()->SetOnCommit([this](const std::wstring &text) {
            // 空值表示回到默认模型：写空串让后端补默认值，界面上显示占位符。
            WriteProviderValue("model", Trimmed(Narrow(text)));
        });
        fetchButton = std::make_shared<PlainButton>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_563188cd),
                                                    ModelFetchButtonStyle());
        fetchButton->SetOnClick([this]() { Fetch(); });
        auto modelRow = std::make_shared<Row>(8.0f);
        modelRow->SetAlign(Row::Align::Stretch);
        modelRow->Add(model, 1.0f);
        modelRow->Add(fetchButton);
        auto testButton = std::make_shared<PlainButton>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_10b7d8ec),
                                                        CredentialButtonStyle());
        testStatus = std::make_shared<StatusText>();
        auto actions = std::make_shared<Row>(10.0f);
        actions->Add(testButton);
        fetchStatus = std::make_shared<StatusText>();
        testStatus->SetOnChanged([this]() { RefreshFeedback(); });
        fetchStatus->SetOnChanged([this]() { RefreshFeedback(); });
        auto modelField =
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_98fd0cbd), modelRow);
        auto tail = std::make_shared<Column>(0.0f);
        tail->Add(std::make_shared<MinHeight>(actions, 20.0f));
        auto feedbackRows = std::make_shared<Column>(0.0f);
        feedbackRows->Add(fetchStatus);
        feedbackRows->Add(testStatus);
        // Reserve one line; distinct records may expand the area to two labelled rows.
        auto feedback = std::make_shared<MinHeight>(feedbackRows, 20.0f);
        feedback->SetMargin({0.0f, 7.0f, 0.0f, 0.0f});
        tail->Add(feedback);
        modelField->Add(tail);
        grid->Add(modelField);
        test = std::make_unique<CredentialTest>(
            context, testButton, testStatus, []() { return std::string("ai.assistant"); },
            [this]() { return CurrentConfig(); });
        context.OnMessage("apiModelListResult", [weak = weak_from_this()](const Json &message) {
            if (auto page = weak.lock())
                page->OnModels(message);
        });

        token = GridInput(true);
        token->SetOnEdited([this](const std::wstring &) { ClearFeedback(); });
        token->SetOnCommit([this](const std::wstring &text) {
            // 不用 Token 的服务商不落盘，免得留下一个谁都不读的空槽或旧值。
            if (!AiAssistant::ProviderUsesToken(provider))
                return;
            Write("ai_assistant.token_" + provider, Trimmed(Narrow(text)));
            RefreshStatus();
        });
        // Ollama 不鉴权，选它时整个输入框收起来，不留一个填了也没用的框。
        tokenField = std::make_shared<Hideable>(std::make_shared<Field>(L"API Token", token));
        grid->Add(tokenField);

        limit = GridInput();
        limit->SetPlaceholder(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_f8f5f077));
        limit->SetOnCommit([this](const std::wstring &text) {
            int value = 3;
            try
            {
                value = std::stoi(Trimmed(Narrow(text)));
            }
            catch (...)
            {
                value = 3;
            }
            value = std::clamp(value, 1, 10);
            limit->SetText(std::to_wstring(value));
            Write("ai_assistant.candidate_limit", value);
            ClearFeedback(false);
        });
        auto limitField =
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_a2bd274f), limit);
        limitField->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_921ea917)));
        limitDimmable = std::make_shared<Dimmable>(limitField);
        grid->Add(limitDimmable);
        auto thinking =
            BindDropdown(context, "ai_assistant.thinking",
                         Options({{"disabled", msime::i18n::trw(msime::i18n::StringId::common_close)},
                                  {"low", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b9ee259b)},
                                  {"high", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b096b3f5)},
                                  {"max", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_2cd489b0)}}));
        thinking->SetHeight(40.0f);
        auto thinkingColumn =
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_6164ce65), thinking);
        thinkingColumn->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_579f357d)));
        thinkingDimmable = std::make_shared<Dimmable>(thinkingColumn);
        grid->Add(thinkingDimmable);

        auto jsonMode =
            BindDropdown(context, "ai_assistant.json_mode",
                         Options({{"auto", msime::i18n::trw(msime::i18n::StringId::common_auto)},
                                  {"force", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_91316b8f)},
                                  {"off", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_8e45de6a)}}));
        jsonMode->SetHeight(40.0f);
        auto jsonModeColumn =
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b0154099), jsonMode);
        jsonModeColumn->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_c5b2d157)));
        grid->Add(jsonModeColumn);

        endpoint = GridInput();
        endpoint->SetOnEdited([this](const std::wstring &) { ClearFeedback(); });
        endpoint->SetOnCommit([this](const std::wstring &text) {
            WriteProviderValue("endpoint", Trimmed(Narrow(text)));
            // 端点变了，思考强度是否生效也跟着变（后端按域名判定）。
            SyncLayout();
        });
        auto endpointField =
            std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_29f5babe), endpoint);
        endpointField->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_14a3811d)));
        grid->Add(endpointField, true);

        column->Add(grid);
        return column;
    }

    VisualPtr Build()
    {
        PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_ai));

        // 整句模型与云候选在前：都是本地或无需配置就能用的候选来源，AI 联想要填服务商才能用，放在后面。
        AddSentenceSection(page, context);

        // 状态区：总开关、当前配置摘要、数据去向。
        {
            auto column = std::make_shared<Column>(0.0f);
            pill = std::make_shared<StatusPill>();
            std::weak_ptr<AiPage> weakPage = weak_from_this();
            auto toggle = BindToggle(context, "ai_assistant.enabled", [weakPage](bool) {
                if (auto page = weakPage.lock())
                    page->SyncLayout();
            });
            auto header = MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_0741327b),
                                  msime::i18n::trw(msime::i18n::StringId::settings_ai_s_ef8d3805), toggle);
            header->SetMargin({0.0f, 0.0f, 0.0f, 14.0f});
            column->Add(header);
            auto pillRow = std::make_shared<Row>(10.0f);
            pillRow->SetAlign(Row::Align::Center);
            pillRow->Add(pill);
            column->Add(pillRow);

            TextStyle caption;
            caption.size = kFontCaption;
            statusText = std::make_shared<Label>(L"", caption, TextRole::Muted);
            statusText->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
            column->Add(statusText);

            auto privacy = MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_4196fdb8));
            privacy->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
            column->Add(privacy);
            page.AddSection(column);
        }

        // 联想模式：生成式与从候选里挑是两种接入方式，属于同一个页面的两个层次。
        {
            auto column = std::make_shared<Column>(0.0f);
            auto heading = MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_9b3a0d92));
            heading->SetMargin({0.0f, 0.0f, 0.0f, 16.0f});
            column->Add(heading);
            modeGroup = std::make_shared<RadioGroup>();
            auto generate = modeGroup->Add(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_c21503c4), "generate");
            generate->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
            auto select = modeGroup->Add(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_bc730f57), "select");
            select->SetInnerPadding({4.0f, 8.0f, 4.0f, 8.0f});
            modeGroup->SetValue("generate");
            modeGroup->SetOnChanged([this](const std::string &value) { SwitchMode(value); });
            auto group = std::make_shared<Column>(2.0f);
            group->Add(generate);
            group->Add(select);
            auto row = MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_9b3a0d92),
                               msime::i18n::trw(msime::i18n::StringId::settings_ai_s_0562c616), group);
            column->Add(row);
            page.AddSection(column);
        }

        page.AddSection(BuildProviderSection());

        // 提示词：跟服务商配置分开，只在生成式且已启用时才有意义。
        {
            auto column = std::make_shared<Column>(0.0f);
            auto heading = MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b6714f38));
            heading->SetMargin({0.0f, 0.0f, 0.0f, 16.0f});
            column->Add(heading);
            Dropdown::Options slotOptions;
            slotOptions.fixedWidth = 168.0f;
            slotOptions.weight = DWRITE_FONT_WEIGHT_MEDIUM;
            promptSlot = std::make_shared<Dropdown>(
                Options({{"custom_1", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_d0deaf13)},
                         {"custom_2", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_2ca0b7d0)},
                         {"custom_3", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_e692d072)}}),
                slotOptions);
            promptSlot->SetOnChanged([this](size_t, const DropdownOption &option) {
                Write("ai_assistant.prompt_id", option.value);
                SwitchPrompt(option.value);
            });
            auto header =
                std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_48b6b5a3), promptSlot);
            header->SetWidth(168.0f);
            header->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            header->SetMargin({0.0f, 0.0f, 0.0f, 16.0f});
            column->Add(header);
            InputBox::Options promptOptions;
            TextStyle font = BodyStyle();
            font.size = kFontDefault;
            promptOptions.font = font;
            promptOptions.multiline = true;
            promptOptions.height = 280.0f;
            promptOptions.lineHeight = 1.65f;
            promptOptions.scrollbar = InputBox::Options::Scrollbar::Thin;
            prompt = std::make_shared<InputBox>(promptOptions);
            prompt->SetMargin({0.0f, 0.0f, 0.0f, 4.5f});
            prompt->SetOnCommit([this](const std::wstring &text) {
                customPrompts[promptId] = Narrow(text);
                Write("ai_assistant.prompt_" + promptId, customPrompts[promptId]);
                ClearFeedback(false);
            });
            column->Add(prompt);
            auto hint = MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_ebaa17db));
            hint->SetMargin({0.0f, 6.0f, 0.0f, 0.0f});
            column->Add(hint);
            promptSection = std::make_shared<Hideable>(column);
        }
        page.AddRaw(promptSection, 18.0f);

        SyncLayout();
        feedbackConfig = CurrentConfig();
        context.OnConfig([weak = weak_from_this()]() {
            if (auto page = weak.lock())
                page->Sync();
        });
        return page.Build();
    }
};

std::vector<std::shared_ptr<AiPage>> &KeepAlive()
{
    static std::vector<std::shared_ptr<AiPage>> pages;
    return pages;
}
} // namespace

VisualPtr BuildAiPage(PageContext &context)
{
    auto page = std::make_shared<AiPage>(context);
    KeepAlive().push_back(page);
    return page->Build();
}
} // namespace native_settings
