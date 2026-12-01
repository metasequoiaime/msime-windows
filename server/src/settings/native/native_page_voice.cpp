#include "settings/native/native_page_voice_fields.h"
#include "msime_i18n/i18n.h"
#include "settings/native/native_page_model_combo.h"

#include <algorithm>
#include <iterator>
#include <map>
#include <utility>

// partials/voice.html + modules/voice.ts + modules/credential-test.ts
namespace native_settings
{
using namespace voice_fields;

namespace
{
struct ProviderDefaults
{
    const char *endpoint;
    const char *model;
};

const std::map<std::string, ProviderDefaults> &AsrDefaults()
{
    static const std::map<std::string, ProviderDefaults> defaults = {
        {"doubao", {"wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async", ""}},
        {"openai", {"https://api.openai.com/v1/audio/transcriptions", "whisper-1"}},
        {"siliconflow", {"https://api.siliconflow.cn/v1/audio/transcriptions", "FunAudioLLM/SenseVoiceSmall"}},
        {"groq", {"https://api.groq.com/openai/v1/audio/transcriptions", "whisper-large-v3-turbo"}},
    };
    return defaults;
}

const std::map<std::string, ProviderDefaults> &PolishDefaults()
{
    static const std::map<std::string, ProviderDefaults> defaults = {
        {"siliconflow", {"https://api.siliconflow.cn/v1/chat/completions", "Qwen/Qwen3-8B"}},
        {"openai", {"https://api.openai.com/v1/chat/completions", "gpt-4o-mini"}},
        {"deepseek", {"https://api.deepseek.com/chat/completions", "deepseek-v4-flash"}},
        {"groq", {"https://api.groq.com/openai/v1/chat/completions", "llama-3.3-70b-versatile"}},
    };
    return defaults;
}

const std::vector<std::string> kAsrProviders = {"doubao", "openai", "siliconflow", "groq"};
const std::vector<std::string> kPolishProviders = {"siliconflow", "openai", "deepseek", "groq"};
// The Server rejects an empty Resource ID, so a cleared field falls back to the hourly 2.0 resource.
constexpr char kDoubaoDefaultResourceId[] = "volc.seedasr.sauc.duration";

// FALLBACK_PRESETS: used until the snapshot brings the Server's built-in prompts.
struct Preset
{
    std::string id;
    std::wstring name;
    std::string prompt;
};

std::vector<Preset> FallbackPresets()
{
    return {
        {"cleanup", msime::i18n::trw(msime::i18n::StringId::voice_s_879f033d),
         msime::i18n::tr(msime::i18n::StringId::settings_voice_s_7171a773)},
        {"faithful", msime::i18n::trw(msime::i18n::StringId::voice_s_d1fc81f6),
         msime::i18n::tr(msime::i18n::StringId::settings_voice_s_58697510)},
        {"zh2en", msime::i18n::trw(msime::i18n::StringId::voice_s_8d3a9608),
         msime::i18n::tr(msime::i18n::StringId::settings_voice_s_3ab41d1b)},
        {"casual", msime::i18n::trw(msime::i18n::StringId::voice_s_98c20a29),
         msime::i18n::tr(msime::i18n::StringId::settings_voice_s_ca3ff87f)},
    };
}

bool IsCustomPrompt(const std::string &id)
{
    return id == "custom_1" || id == "custom_2" || id == "custom_3";
}

std::string Value(const std::shared_ptr<InputBox> &input)
{
    return Narrow(Trim(input->GetText()));
}

// `.voice-basic-row`: flex, space-between, centered, min-height 44px, padding 5px 0.
VisualPtr BasicRow(VisualPtr left, VisualPtr right, float minHeight = 44.0f, float paddingY = 5.0f)
{
    auto row = std::make_shared<Row>(0.0f);
    row->SetJustify(Row::Justify::SpaceBetween);
    row->Add(std::move(left));
    if (right)
        row->Add(std::move(right));
    return std::make_shared<MinHeight>(row, minHeight, Thickness{0.0f, paddingY, 0.0f, paddingY});
}

// A row's title; indexed for search like MakeTitle.
std::shared_ptr<Label> RowText(std::wstring text, std::wstring searchDescription = {})
{
    auto label = std::make_shared<Label>(text, BodyStyle());
    IndexSettingTitle(label, std::move(text), std::move(searchDescription));
    return label;
}

// `.voice-section > .voice-description { margin: -6px 0 16px }`
std::shared_ptr<Label> SectionDescription(std::wstring text)
{
    auto label = MakeDescription(std::move(text));
    label->SetMargin({0.0f, -6.0f, 0.0f, 16.0f});
    return label;
}

// `.voice-description` inside a `.voice-field`: inherits the field's font-weight: 500.
std::shared_ptr<Label> FieldDescription(std::wstring text)
{
    TextStyle style = FieldTextStyle(kFontCaption);
    style.lineHeight = kLineHeightCaption;
    style.wrap = true;
    auto label = std::make_shared<Label>(std::move(text), style, TextRole::Muted);
    label->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
    return label;
}

std::shared_ptr<Label> Heading(std::wstring text)
{
    auto title = MakeTitle(std::move(text));
    title->SetMargin({0.0f, 0.0f, 0.0f, 12.0f});
    return title;
}

// `.voice-grid .dropdown-toggle`: full width, min-height 40px, padding 8px 12px.
Dropdown::Options GridDropdown()
{
    Dropdown::Options options;
    options.matchToggleWidth = true;
    options.minWidth = 0.0f;
    options.paddingRight = 12.0f;
    // Inside a `.voice-field`, whose font-weight: 500 the button and menu inherit.
    options.weight = DWRITE_FONT_WEIGHT_MEDIUM;
    return options;
}

std::shared_ptr<Dropdown> MakeGridDropdown(std::vector<DropdownOption> options)
{
    auto dropdown = std::make_shared<Dropdown>(std::move(options), GridDropdown());
    dropdown->SetHeight(40.0f);
    return dropdown;
}

struct VoicePage : std::enable_shared_from_this<VoicePage>
{
    explicit VoicePage(PageContext &context) : context(context)
    {
    }

    PageContext &context;
    int localWrites = 0;

    std::map<std::string, std::string> asrTokens;
    std::map<std::string, std::string> polishTokens;
    std::string asrProvider = "doubao";
    std::string authMode = "api_key";
    std::string polishProvider = "siliconflow";
    std::vector<Preset> presets = FallbackPresets();
    std::string promptId = "cleanup";
    std::map<std::string, std::string> customPrompts = {{"custom_1", ""}, {"custom_2", ""}, {"custom_3", ""}};

    std::shared_ptr<ToggleSwitch> enabled;
    std::shared_ptr<ToggleSwitch> soundMaster;
    std::shared_ptr<ToggleSwitch> startSound;
    std::shared_ptr<ToggleSwitch> endSound;
    std::shared_ptr<Hideable> soundDetails;

    std::shared_ptr<Dropdown> asrProviderDropdown;
    std::shared_ptr<Dropdown> authModeDropdown;
    std::shared_ptr<Hideable> authModeField;
    std::shared_ptr<Hideable> appKeyField;
    std::shared_ptr<Hideable> asrModelField;
    std::shared_ptr<Hideable> resourceIdField;
    std::shared_ptr<Hideable> doubaoOptions;
    std::shared_ptr<Field> asrTokenField;
    std::shared_ptr<Hideable> asrTokenBox;
    std::shared_ptr<Hideable> asrEndpointBox;
    std::shared_ptr<Hideable> asrTestBox;

    // 本地模型（离线识别）
    std::shared_ptr<Hideable> localBlock;
    std::shared_ptr<Dropdown> localModelDropdown;
    std::shared_ptr<Label> localModelInfo;
    std::shared_ptr<Label> localStatus;
    std::shared_ptr<Button> localDownload;
    std::shared_ptr<Button> localImport;
    std::shared_ptr<Hideable> localImportBox;
    std::shared_ptr<Hideable> localDeleteBox;
    std::map<std::string, Json> localCatalog;
    std::vector<std::string> localOrder;
    std::string localModel;
    std::string localModelUrl;
    std::string localRuntimeUrl;
    std::string localVadUrl;
    std::shared_ptr<Hideable> localVadLinkBox;
    bool localPollPending = false;

    std::shared_ptr<InputBox> appKey;
    std::shared_ptr<InputBox> asrModel;
    std::shared_ptr<InputBox> asrToken;
    std::shared_ptr<InputBox> asrEndpoint;
    std::shared_ptr<InputBox> resourceId;
    std::shared_ptr<InputBox> boostingTableId;
    std::shared_ptr<Dropdown> doubaoEndpoint;

    std::shared_ptr<Dropdown> polishProviderDropdown;
    std::shared_ptr<ModelCombo> polishModel;
    std::shared_ptr<PlainButton> polishFetchButton;
    std::shared_ptr<StatusText> polishFetchStatus;
    std::shared_ptr<InputBox> polishToken;
    std::shared_ptr<InputBox> polishEndpoint;
    std::shared_ptr<Dropdown> promptDropdown;
    std::shared_ptr<InputBox> prompt;
    std::string pendingModelFetch;

    std::unique_ptr<CredentialTest> asrTest;
    std::unique_ptr<CredentialTest> polishTest;

    void Write(const std::string &path, Json value)
    {
        // The page applies host snapshots only; its own writes
        // do not loop back through Sync.
        ++localWrites;
        context.model.Update(path, std::move(value));
        --localWrites;
    }

    std::string BuiltinPrompt(const std::string &id) const
    {
        for (const auto &preset : presets)
        {
            if (preset.id == id)
                return preset.prompt;
        }
        return {};
    }

    void FillPrompt(const std::string &id, const std::string &stored = {})
    {
        if (IsCustomPrompt(id))
            prompt->SetText(Widen(customPrompts[id]));
        else
            prompt->SetText(Widen(stored.empty() ? BuiltinPrompt(id) : stored));
    }

    void FillIfDefault(const std::shared_ptr<InputBox> &input, const std::string &next,
                       const std::map<std::string, ProviderDefaults> &table, bool model, const std::string &path,
                       const std::vector<std::string> &extra = {})
    {
        const std::string current = Value(input);
        std::vector<std::string> known = extra;
        for (const auto &[name, defaults] : table)
        {
            const char *value = model ? defaults.model : defaults.endpoint;
            if (*value)
                known.emplace_back(value);
        }
        if (!current.empty() && std::find(known.begin(), known.end(), current) == known.end())
            return;
        input->SetText(Widen(next));
        Write(path, next);
    }

    void SyncAsrProviderUi()
    {
        const bool doubao = asrProvider == "doubao";
        const bool local = asrProvider == "local";
        authModeField->SetVisible(doubao);
        // The new console issues a single API Key, so App ID only applies to the legacy console.
        appKeyField->SetVisible(doubao && authMode == "legacy");
        resourceIdField->SetVisible(doubao);
        asrModelField->SetVisible(!doubao && !local);
        doubaoOptions->SetVisible(doubao);
        // 本地识别不联网：没有 Token、接口地址，也没有可测试的连接。
        asrTokenBox->SetVisible(!local);
        asrEndpointBox->SetVisible(!local);
        asrTestBox->SetVisible(!local);
        localBlock->SetVisible(local);
        const auto it = AsrDefaults().find(asrProvider);
        if (it != AsrDefaults().end() && *it->second.model)
            asrModel->SetPlaceholder(Widen(it->second.model));
        asrTokenField->SetLabel(doubao && authMode != "legacy" ? L"API Key" : L"Access Token / API Key");
    }

    void SwitchAsrProvider(const std::string &provider)
    {
        // 本地模型没有 Token 槽位，切进切出都不读写 asr_token_local。
        if (asrProvider != "local")
        {
            asrTokens[asrProvider] = Value(asrToken);
            Write("voice_input.asr_token_" + asrProvider, asrTokens[asrProvider]);
        }
        asrProvider = provider;
        if (provider != "local")
            asrToken->SetText(Widen(asrTokens[provider]));
        Write("voice_input.asr_provider", provider);
        // 第一次切到本地时还没选过模型：默认选目录首项，免得 Server 那边因为「未选择」拒绝录音。
        if (provider == "local" && localModel.empty() && !localOrder.empty())
        {
            localModel = localOrder.front();
            Write("voice_input.local_asr_model", localModel);
            localModelDropdown->SetValue(localModel);
            UpdateLocalRow();
        }
        SyncAsrProviderUi();
        const auto it = AsrDefaults().find(provider);
        if (it == AsrDefaults().end())
            return;
        FillIfDefault(asrEndpoint, it->second.endpoint, AsrDefaults(), false, "voice_input.asr_endpoint");
        FillIfDefault(asrModel, it->second.model, AsrDefaults(), true, "voice_input.asr_model",
                      {"TeleAI/TeleSpeechASR"});
    }

    void SwitchPolishProvider(const std::string &provider)
    {
        polishTokens[polishProvider] = Value(polishToken);
        Write("voice_input.polish_token_" + polishProvider, polishTokens[polishProvider]);
        polishProvider = provider;
        polishToken->SetText(Widen(polishTokens[provider]));
        Write("voice_input.polish_provider", provider);
        const auto it = PolishDefaults().find(provider);
        if (it == PolishDefaults().end())
            return;
        polishModel->Input()->SetPlaceholder(Widen(it->second.model));
        FillIfDefault(polishEndpoint, it->second.endpoint, PolishDefaults(), false, "voice_input.polish_endpoint");
        FillIfDefault(polishModel->Input(), it->second.model, PolishDefaults(), true, "voice_input.polish_model");
    }

    void OnPromptSelected(const std::string &id)
    {
        if (IsCustomPrompt(promptId))
        {
            customPrompts[promptId] = Narrow(prompt->GetText());
            Write("voice_input.polish_prompt_" + promptId, customPrompts[promptId]);
        }
        Write("voice_input.polish_prompt_id", id);
        promptId = id;
        FillPrompt(id);
        if (!IsCustomPrompt(id))
            Write("voice_input.polish_prompt", "");
    }

    void SavePromptText(const std::wstring &text)
    {
        const std::string value = Narrow(text);
        if (IsCustomPrompt(promptId))
        {
            customPrompts[promptId] = value;
            Write("voice_input.polish_prompt_" + promptId, value);
        }
        else
        {
            Write("voice_input.polish_prompt", value);
        }
    }

    void ResetPrompt()
    {
        const std::string id = IsCustomPrompt(promptId) ? "cleanup" : promptId;
        if (IsCustomPrompt(promptId))
        {
            promptId = "cleanup";
            promptDropdown->SetValue("cleanup");
            Write("voice_input.polish_prompt_id", "cleanup");
        }
        FillPrompt(id);
        Write("voice_input.polish_prompt", "");
    }

    Json AsrTestConfig() const
    {
        const auto it = AsrDefaults().find(asrProvider);
        const std::string endpoint = Value(asrEndpoint);
        const std::string model = Value(asrModel);
        const std::string resource = Value(resourceId);
        return Json{{"provider", asrProvider},
                    {"authMode", authMode},
                    {"appId", Value(appKey)},
                    {"token", Value(asrToken)},
                    {"endpoint", !endpoint.empty() ? endpoint : (it != AsrDefaults().end() ? it->second.endpoint : "")},
                    {"model", !model.empty() ? model : (it != AsrDefaults().end() ? it->second.model : "")},
                    {"resourceId", !resource.empty() ? resource : std::string(kDoubaoDefaultResourceId)}};
    }

    Json PolishTestConfig() const
    {
        const auto it = PolishDefaults().find(polishProvider);
        const std::string endpoint = Value(polishEndpoint);
        const std::string model = Value(polishModel->Input());
        const SettingsModel &config = context.model;
        // 提示词相关字段一并带上：润色探测按用户当前选中的预设或自定义提示词发请求，
        // 少了这些就只能在探测里用默认提示词，测的不是用户配的那一份。
        return Json{
            {"provider", polishProvider},
            {"token", Value(polishToken)},
            {"endpoint", !endpoint.empty() ? endpoint : (it != PolishDefaults().end() ? it->second.endpoint : "")},
            {"model", !model.empty() ? model : (it != PolishDefaults().end() ? it->second.model : "")},
            {"polish_thinking", config.GetString("voice_input.polish_thinking")},
            {"polish_prompt_id", config.GetString("voice_input.polish_prompt_id")},
            {"polish_prompt", config.GetString("voice_input.polish_prompt")},
            {"polish_prompt_custom_1", config.GetString("voice_input.polish_prompt_custom_1")},
            {"polish_prompt_custom_2", config.GetString("voice_input.polish_prompt_custom_2")},
            {"polish_prompt_custom_3", config.GetString("voice_input.polish_prompt_custom_3")}};
    }

    // 查询模型清单。端点只认 Token 与接口地址，所以直接复用 PolishTestConfig 里那几项，
    // 与「测试连接」拿到的是同一份配置。
    void FetchPolishModels()
    {
        if (!pendingModelFetch.empty())
            return;
        pendingModelFetch = context.model.NewRequestId("models");
        polishFetchButton->SetDisabled(true);
        polishFetchButton->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_08af00df));
        polishFetchStatus->Set(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_507ed8dc), "pending");
        context.model.Post(
            "apiModelList",
            Json{{"requestId", pendingModelFetch}, {"service", "voice.polish"}, {"config", PolishTestConfig()}});
    }

    void OnPolishModels(const Json &message)
    {
        if (pendingModelFetch.empty() || message.value("requestId", std::string()) != pendingModelFetch)
            return;
        pendingModelFetch.clear();
        polishFetchButton->SetDisabled(false);
        polishFetchButton->SetText(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_563188cd));
        if (!message.value("ok", false))
        {
            polishFetchStatus->Set(Widen(message.value("message", std::string())), "error");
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
        polishModel->SetModels(names);
        if (names.empty())
        {
            const std::string text = message.value("message", std::string());
            polishFetchStatus->Set(
                text.empty() ? msime::i18n::trw(msime::i18n::StringId::settings_ai_s_587f7761) : Widen(text), "error");
            return;
        }
        polishFetchStatus->Set(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_3989f952)) +
                                   std::to_wstring(names.size()) +
                                   std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_0a9e5805)),
                               "success");
        polishModel->Open();
    }

    static bool IsLocalBusy(const std::string &state)
    {
        return state == "downloading" || state == "extracting" || state == "importing";
    }

    const Json *LocalStatusOf(const std::string &id) const
    {
        const Json *statuses = context.model.Find("voice_input.local_asr_status");
        if (!statuses || !statuses->is_object() || !statuses->contains(id))
            return nullptr;
        return &(*statuses)[id];
    }

    static std::wstring LocalStatusText(const Json *status)
    {
        const std::string state = status && status->is_object() ? status->value("state", std::string()) : "";
        if (state == "ready")
            return msime::i18n::trw(msime::i18n::StringId::settings_voice_s_6daed55a);
        if (state == "downloading")
            return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_1982152e)) +
                   std::to_wstring(status->value("progress", 0)) + L"%";
        if (state == "extracting")
            return msime::i18n::trw(msime::i18n::StringId::settings_voice_s_8db034d5);
        if (state == "importing")
            return msime::i18n::trw(msime::i18n::StringId::settings_input_s_5f8da80b);
        if (state == "error")
        {
            const std::string error = status->value("error", std::string());
            return std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_8703d7ba)) +
                   (error.empty() ? std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_input_s_b98c9d9d))
                                  : Widen(error));
        }
        const std::string detail = status && status->is_object() ? status->value("detail", std::string()) : "";
        return detail.empty()
                   ? msime::i18n::trw(msime::i18n::StringId::settings_input_s_01984cff)
                   : std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_dd8bf4c9)) + Widen(detail) +
                         std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_7dbcf443));
    }

    // 只按当前快照刷新所选模型那一行；忙碌时每 2 秒要一次新快照。
    void UpdateLocalRow()
    {
        const auto found = localCatalog.find(localModel);
        if (found == localCatalog.end())
        {
            localModelInfo->SetText(L"");
            localStatus->SetText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_a75749a8));
            localDownload->SetDisabled(true);
            localImport->SetDisabled(true);
            localDeleteBox->SetVisible(false);
            return;
        }
        const Json &entry = found->second;
        std::wstring info = Widen(entry.value("description", std::string()));
        static constexpr std::pair<const char *, const wchar_t *> kMeta[] = {
            {"sizeHint", L"下载 "}, {"memoryHint", L"运行时内存 "}, {"license", L"许可 "}};
        for (const auto &[key, label] : kMeta)
        {
            const std::string part = entry.value(key, std::string());
            if (!part.empty())
                info += L"；" + std::wstring(label) + Widen(part);
        }
        localModelInfo->SetText(info);
        localModelUrl = entry.value("url", std::string());
        localVadLinkBox->SetVisible(entry.value("needsVad", false));

        bool anyBusy = false;
        if (const Json *statuses = context.model.Find("voice_input.local_asr_status");
            statuses && statuses->is_object())
        {
            for (const auto &item : statuses->items())
                anyBusy = anyBusy || IsLocalBusy(item.value().value("state", std::string()));
        }
        const Json *status = LocalStatusOf(localModel);
        const std::string state = status && status->is_object() ? status->value("state", std::string()) : "";
        const bool installed = status && status->is_object() && status->value("modelInstalled", false);
        localStatus->SetText(LocalStatusText(status));
        localDownload->SetDisabled(state == "ready" || anyBusy);
        localImport->SetDisabled(anyBusy);
        localImportBox->SetVisible(state != "ready");
        localDeleteBox->SetVisible(installed && !IsLocalBusy(state));
        if (anyBusy && !localPollPending)
        {
            localPollPending = true;
            std::weak_ptr<VoicePage> weak = weak_from_this();
            SetTimeout(2000, [weak]() {
                if (auto page = weak.lock())
                {
                    page->localPollPending = false;
                    page->context.model.Post("localAsrModelStatusRequest");
                    // 宿主只在快照有变化时才推送：进度没动的那几轮收不到快照，不能指望回包来续约，
                    // 否则轮询在第一次「进度不变」时就断了，界面会一直停在下载中。按手上的快照自己续，
                    // 回到空闲（就绪、出错）的那份快照必然与忙碌态不同，一定会推来，届时这里不再续。
                    page->UpdateLocalRow();
                }
            });
        }
    }

    void SyncLocal()
    {
        const SettingsModel &model = context.model;
        if (localOrder.empty())
        {
            if (const Json *catalog = model.Find("voice_input.local_asr_catalog"); catalog && catalog->is_array())
            {
                std::vector<DropdownOption> options;
                for (const Json &entry : *catalog)
                {
                    if (!entry.is_object() || !entry.contains("id") || !entry["id"].is_string())
                        continue;
                    const std::string id = entry["id"].get<std::string>();
                    localCatalog[id] = entry;
                    localOrder.push_back(id);
                    options.push_back({Widen(entry.value("title", id)), id, false, {}});
                }
                if (!options.empty())
                    localModelDropdown->SetOptions(std::move(options));
            }
        }
        localRuntimeUrl = model.GetString("voice_input.local_asr_runtime_url");
        localVadUrl = model.GetString("voice_input.local_asr_vad_url");
        localModel = model.GetString("voice_input.local_asr_model");
        if (localCatalog.count(localModel))
            localModelDropdown->SetValue(localModel);
        else if (!localOrder.empty())
            localModelDropdown->SetValue(localOrder.front());
        // 配置里还没选（或选了目录里没有的 id）时，界面上显示首项，操作也针对它。
        if (!localCatalog.count(localModel) && !localOrder.empty())
            localModel = localOrder.front();
        UpdateLocalRow();
    }

    // 下载、导入前确保配置里记着这个模型：用户点了哪个就用哪个，不必再去下拉框里确认一次。
    void PersistLocalModel()
    {
        if (context.model.GetString("voice_input.local_asr_model") != localModel)
            Write("voice_input.local_asr_model", localModel);
    }

    VisualPtr BuildLocalBlock()
    {
        auto column = std::make_shared<Column>(0.0f);
        column->SetMargin({0.0f, 4.0f, 0.0f, 0.0f});
        column->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_2c0e6d1d)));

        auto grid = std::make_shared<FormGrid>();
        localModelDropdown = MakeGridDropdown({});
        localModelDropdown->SetOnChanged([this](size_t, const DropdownOption &option) {
            localModel = option.value;
            Write("voice_input.local_asr_model", option.value);
            UpdateLocalRow();
        });
        grid->Add(std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_b0253cd0),
                                          localModelDropdown));
        grid->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        column->Add(grid);

        localModelInfo = MakeDescription(L"");
        localModelInfo->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        column->Add(localModelInfo);

        SettingsModel *model = &context.model;
        localStatus =
            std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_01984cff), BodyStyle());
        localDownload = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_2b9d0131),
                                                 ButtonKind::Secondary);
        localDownload->SetOnClick([this, model]() {
            PersistLocalModel();
            model->Post("localAsrModelDownload", Json{{"modelId", localModel}});
        });
        localImport = std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_60e2bcad),
                                               ButtonKind::Secondary);
        localImport->SetOnClick([this, model]() {
            PersistLocalModel();
            model->Post("localAsrModelImport", Json{{"modelId", localModel}});
        });
        localImportBox = std::make_shared<Hideable>(localImport, true);
        auto remove =
            std::make_shared<Button>(msime::i18n::trw(msime::i18n::StringId::common_delete), ButtonKind::Secondary);
        remove->SetOnClick([this, model]() {
            const std::string id = localModel;
            const auto found = localCatalog.find(id);
            const std::wstring title =
                found != localCatalog.end() ? Widen(found->second.value("title", id)) : Widen(id);
            context.host.Confirm(std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_a5efae05)) +
                                     title +
                                     std::wstring(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_fe174745)),
                                 [model, id](bool confirmed) {
                                     if (confirmed)
                                         model->Post("localAsrModelDelete", Json{{"modelId", id}});
                                 });
        });
        localDeleteBox = std::make_shared<Hideable>(remove, false);
        auto actions = std::make_shared<Row>(8.0f);
        actions->Add(localDownload);
        actions->Add(localImportBox);
        actions->Add(localDeleteBox);
        auto statusRow = std::make_shared<Row>(12.0f);
        statusRow->SetMargin({0.0f, 12.0f, 0.0f, 0.0f});
        statusRow->Add(localStatus, 1.0f);
        statusRow->Add(actions);
        column->Add(statusRow);

        // 浏览器下载的备用通道：三个组件各一个直链。
        auto link = [model](const wchar_t *text, std::string *url) {
            auto label = std::make_shared<Label>(text, CaptionStyle(), TextRole::Accent);
            label->SetOnClick([model, url]() {
                if (!url->empty())
                    model->Post("openExternalUrl", *url);
            });
            return label;
        };
        auto links = std::make_shared<Row>(14.0f);
        links->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
        links->Add(std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_4da64978),
                                           CaptionStyle(), TextRole::Muted));
        links->Add(link(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_14b76df7), &localModelUrl));
        links->Add(link(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_d9ed1e7b), &localRuntimeUrl));
        localVadLinkBox = std::make_shared<Hideable>(link(L"silero_vad.onnx", &localVadUrl), true);
        links->Add(localVadLinkBox);
        column->Add(links);

        localBlock = std::make_shared<Hideable>(column, false);
        return localBlock;
    }

    // applyVoiceConfig
    void Sync()
    {
        if (localWrites > 0)
            return;
        const SettingsModel &model = context.model;
        enabled->SetChecked(model.GetBool("voice_input.enabled"));
        appKey->SetText(Widen(model.GetString("voice_input.asr_app_key")));
        asrEndpoint->SetText(Widen(model.GetString("voice_input.asr_endpoint")));
        asrModel->SetText(Widen(model.GetString("voice_input.asr_model")));
        boostingTableId->SetText(Widen(model.GetString("voice_input.doubao_boosting_table_id")));
        polishEndpoint->SetText(Widen(model.GetString("voice_input.polish_endpoint")));
        polishModel->Input()->SetText(Widen(model.GetString("voice_input.polish_model")));
        // A missing Resource ID must not leave a stale value from an earlier load.
        const std::string resource = model.GetString("voice_input.asr_resource_id");
        resourceId->SetText(Widen(Narrow(Trim(Widen(resource))).empty() ? kDoubaoDefaultResourceId : resource));

        if (const Json *raw = model.Find("voice_input.polish_presets"); raw && raw->is_array())
        {
            std::vector<Preset> next;
            for (const auto &item : *raw)
            {
                if (item.is_object() && item.contains("id") && item["id"].is_string() && item.contains("name") &&
                    item["name"].is_string() && item.contains("prompt") && item["prompt"].is_string())
                    next.push_back({item["id"].get<std::string>(), Widen(item["name"].get<std::string>()),
                                    item["prompt"].get<std::string>()});
            }
            if (!next.empty())
                presets = std::move(next);
        }

        asrProvider = model.GetString("voice_input.asr_provider", "doubao");
        asrTokens = ReadProviderMap(model, "voice_input", "asr_token", asrProvider, kAsrProviders, true);
        asrProviderDropdown->SetValue(asrProvider);
        authMode = model.GetString("voice_input.doubao_auth_mode") == "legacy" ? "legacy" : "api_key";
        authModeDropdown->SetValue(authMode);
        // The endpoint stays free text, so mirror whatever it holds onto the picker.
        if (!Value(asrEndpoint).empty())
            doubaoEndpoint->SetValue(Value(asrEndpoint));
        SyncLocal();
        SyncAsrProviderUi();

        polishProvider = model.GetString("voice_input.polish_provider", "siliconflow");
        polishProviderDropdown->SetValue(polishProvider);
        polishTokens = ReadProviderMap(model, "voice_input", "polish_token", polishProvider, kPolishProviders, true);
        asrToken->SetText(Widen(asrTokens[asrProvider]));
        polishToken->SetText(Widen(polishTokens[polishProvider]));
        if (const auto it = PolishDefaults().find(polishProvider); it != PolishDefaults().end())
            polishModel->Input()->SetPlaceholder(Widen(it->second.model));

        promptId = model.GetString("voice_input.polish_prompt_id", "cleanup");
        if (promptId == "custom")
            promptId = "custom_1";
        const Json *custom1 = model.Find("voice_input.polish_prompt_custom_1");
        customPrompts["custom_1"] = custom1 && custom1->is_string() ? custom1->get<std::string>()
                                                                    : model.GetString("voice_input.polish_prompt");
        customPrompts["custom_2"] = model.GetString("voice_input.polish_prompt_custom_2");
        customPrompts["custom_3"] = model.GetString("voice_input.polish_prompt_custom_3");
        promptDropdown->SetValue(promptId);
        FillPrompt(promptId, model.GetString("voice_input.polish_prompt"));

        const Json *start = model.Find("voice_input.start_sound");
        const Json *end = model.Find("voice_input.end_sound");
        const Json *legacy = model.Find("voice_input.notification_sound");
        auto boolOf = [legacy](const Json *value, std::shared_ptr<ToggleSwitch> &toggle) {
            if (value && value->is_boolean())
                toggle->SetChecked(value->get<bool>());
            else if (legacy && legacy->is_boolean())
                toggle->SetChecked(legacy->get<bool>());
        };
        boolOf(start, startSound);
        boolOf(end, endSound);
        soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
    }

    VisualPtr Build()
    {
        PageBuilder page(msime::i18n::trw(msime::i18n::StringId::settings_nav_voice));
        auto self = shared_from_this();
        std::weak_ptr<VoicePage> weak = self;

        context.OnMessage("apiModelListResult", [weak](const Json &message) {
            if (auto page = weak.lock())
                page->OnPolishModels(message);
        });

        // 启用语音输入. The snapshot reports `enabled`; the setter takes `voice_input`.
        enabled = std::make_shared<ToggleSwitch>(false);
        enabled->SetOnChanged([this](bool on) { Write("voice_input.voice_input", on); });
        page.AddSection(
            MakeRows({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_9efba9ef),
                              msime::i18n::trw(msime::i18n::StringId::settings_voice_s_e99b796e), enabled)}));

        // 录音提示音
        {
            auto expander = std::make_shared<PlainExpander>(
                msime::i18n::trw(msime::i18n::StringId::settings_voice_s_07e4e0f7), BodyStyle());
            IndexSettingTitle(expander, msime::i18n::trw(msime::i18n::StringId::settings_voice_s_07e4e0f7));
            soundMaster = std::make_shared<ToggleSwitch>(true);
            startSound = std::make_shared<ToggleSwitch>(true);
            endSound = std::make_shared<ToggleSwitch>(true);
            soundMaster->SetOnChanged([this](bool on) {
                startSound->SetChecked(on);
                endSound->SetChecked(on);
                Write("voice_input.start_sound", on);
                Write("voice_input.end_sound", on);
            });
            startSound->SetOnChanged([this](bool on) {
                Write("voice_input.start_sound", on);
                soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
            });
            endSound->SetOnChanged([this](bool on) {
                Write("voice_input.end_sound", on);
                soundMaster->SetChecked(startSound->IsChecked() || endSound->IsChecked());
            });
            auto details = std::make_shared<Column>(0.0f);
            details->Add(BasicRow(RowText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_26b14af9)),
                                  startSound, 38.0f, 2.0f));
            details->Add(BasicRow(RowText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_f6768dea)), endSound,
                                  38.0f, 2.0f));
            details->SetMargin({18.0f, 4.0f, 0.0f, 0.0f});
            soundDetails = std::make_shared<Hideable>(details, false);
            expander->SetOnToggled([this](bool expanded) { soundDetails->SetVisible(expanded); });
            auto column = std::make_shared<Column>(0.0f);
            column->Add(BasicRow(expander, soundMaster));
            column->Add(soundDetails);
            page.AddSection(column);
        }

        page.AddSection(MakeRows({MakeRow(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_f7dc00f4),
                                          msime::i18n::trw(msime::i18n::StringId::settings_voice_s_4b0cf95c),
                                          BindToggle(context, "voice_input.mute_system_audio"))}));

        // 语音输入快捷键: `.shortcut-section` has no padding of its own.
        {
            auto column = std::make_shared<Column>(0.0f);
            column->SetMargin({-24.0f, -20.0f, -24.0f, -20.0f});
            auto heading = std::make_shared<Column>(0.0f);
            heading->SetPadding({22.0f, 18.0f, 22.0f, 18.0f});
            heading->Add(MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_13c05552)));
            heading->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_cbf150b9)));
            column->Add(heading);
            auto options = std::make_shared<Column>(0.0f);
            options->SetPadding({24.0f, 0.0f, 24.0f, 4.0f});
            options->SetMargin({0.0f, 8.0f, 0.0f, 0.0f});
            const std::pair<const wchar_t *, const char *> hotkeys[] = {
                {msime::i18n::trw(msime::i18n::StringId::settings_voice_s_6aaade61), "voice_input.hotkey_ralt"},
                {msime::i18n::trw(msime::i18n::StringId::settings_voice_s_7404084b), "voice_input.hotkey_ctrl_win"},
                {msime::i18n::trw(msime::i18n::StringId::settings_voice_s_137475ef), "voice_input.hotkey_rctrl_ralt"},
                {msime::i18n::trw(msime::i18n::StringId::settings_voice_s_bed34ead),
                 "voice_input.hotkey_hold_space_lock"},
                {msime::i18n::trw(msime::i18n::StringId::settings_voice_s_2ffe1050), "voice_input.hotkey_ctrl_f9"},
            };
            for (size_t i = 0; i < std::size(hotkeys); ++i)
            {
                if (i > 0)
                    options->Add(std::make_shared<Divider>(Divider::Kind::Option));
                options->Add(BindCheck(context, hotkeys[i].first, hotkeys[i].second));
            }
            column->Add(options);
            page.AddSection(column);
        }

        // ASR API
        {
            auto column = std::make_shared<Column>(0.0f);
            column->Add(Heading(L"ASR API"));
            column->Add(SectionDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_8144a276)));
            auto grid = std::make_shared<FormGrid>();
            asrProviderDropdown = MakeGridDropdown(
                Options({{"doubao", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_0e00b819)},
                         {"openai", L"OpenAI"},
                         {"siliconflow", L"SiliconFlow"},
                         {"groq", L"Groq"},
                         {"local", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_6b827c8c)}}));
            asrProviderDropdown->SetOnChanged(
                [this](size_t, const DropdownOption &option) { SwitchAsrProvider(option.value); });
            grid->Add(std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_f73eee9e),
                                              asrProviderDropdown));

            authModeDropdown = MakeGridDropdown(
                Options({{"api_key", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_28124fed)},
                         {"legacy", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_463fd363)}}));
            authModeDropdown->SetOnChanged([this](size_t, const DropdownOption &option) {
                Write("voice_input.doubao_auth_mode", option.value);
                authMode = option.value == "legacy" ? "legacy" : "api_key";
                SyncAsrProviderUi();
            });
            authModeField = std::make_shared<Hideable>(std::make_shared<Field>(
                msime::i18n::trw(msime::i18n::StringId::settings_voice_s_0778fc01), authModeDropdown));
            grid->Add(authModeField);

            auto commit = [this](const char *path) {
                return [this, path](const std::wstring &text) { Write(path, Narrow(Trim(text))); };
            };
            appKey = std::make_shared<InputBox>(InputBox::Options{});
            appKey->SetOnCommit(commit("voice_input.asr_app_key"));
            appKeyField = std::make_shared<Hideable>(std::make_shared<Field>(L"App ID / App Key", appKey));
            grid->Add(appKeyField);

            InputBox::Options modelOptions;
            modelOptions.placeholder = L"whisper-1";
            asrModel = std::make_shared<InputBox>(modelOptions);
            asrModel->SetOnCommit(commit("voice_input.asr_model"));
            asrModelField = std::make_shared<Hideable>(
                std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_98fd0cbd), asrModel));
            grid->Add(asrModelField);

            InputBox::Options tokenOptions;
            tokenOptions.font = MonospaceStyle();
            tokenOptions.letterSpacing = MonospaceTokenSpacing();
            tokenOptions.password = true;
            tokenOptions.reveal = true;
            asrToken = std::make_shared<InputBox>(tokenOptions);
            asrToken->SetOnCommit([this](const std::wstring &text) {
                asrTokens[asrProvider] = Narrow(Trim(text));
                Write("voice_input.asr_token_" + asrProvider, asrTokens[asrProvider]);
            });
            asrTokenField = std::make_shared<Field>(L"Access Token / API Key", asrToken);
            asrTokenBox = std::make_shared<Hideable>(asrTokenField);
            grid->Add(asrTokenBox, true);

            asrEndpoint = std::make_shared<InputBox>(InputBox::Options{});
            asrEndpoint->SetOnCommit([this](const std::wstring &text) {
                Write("voice_input.asr_endpoint", Narrow(Trim(text)));
                if (!Value(asrEndpoint).empty())
                    doubaoEndpoint->SetValue(Value(asrEndpoint));
            });
            asrEndpointBox = std::make_shared<Hideable>(std::make_shared<Field>(
                msime::i18n::trw(msime::i18n::StringId::settings_input_s_29f5babe), asrEndpoint));
            grid->Add(asrEndpointBox, true);

            InputBox::Options resourceOptions;
            resourceOptions.placeholder = Widen(kDoubaoDefaultResourceId);
            resourceId = std::make_shared<InputBox>(resourceOptions);
            resourceId->SetText(Widen(kDoubaoDefaultResourceId));
            resourceId->SetOnCommit([this](const std::wstring &text) {
                std::string value = Narrow(Trim(text));
                if (value.empty())
                {
                    value = kDoubaoDefaultResourceId;
                    resourceId->SetText(Widen(value));
                }
                Write("voice_input.asr_resource_id", value);
            });
            auto resourceField =
                std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_7f915a9d), resourceId);
            resourceField->Add(FieldDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_bac19510)));
            resourceIdField = std::make_shared<Hideable>(resourceField);
            grid->Add(resourceIdField, true);
            column->Add(grid);
            column->Add(BuildLocalBlock());

            auto button = std::make_shared<PlainButton>(
                msime::i18n::trw(msime::i18n::StringId::settings_input_s_42f67e46), CredentialButtonStyle());
            auto status = std::make_shared<StatusText>();
            auto testRow = std::make_shared<Row>(12.0f);
            testRow->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
            testRow->Add(button);
            testRow->Add(status, 1.0f);
            asrTestBox = std::make_shared<Hideable>(testRow);
            column->Add(asrTestBox);
            asrTest = std::make_unique<CredentialTest>(
                context, button, status, []() { return std::string("voice.asr"); },
                [this]() { return AsrTestConfig(); });

            // 豆包识别选项
            auto options = std::make_shared<Column>(0.0f);
            options->SetMargin({0.0f, 20.0f, 0.0f, 0.0f});
            auto optionsTitle = MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_b8f21b62));
            optionsTitle->SetMargin({0.0f, 0.0f, 0.0f, 4.0f});
            options->Add(optionsTitle);
            doubaoEndpoint = std::make_shared<Dropdown>(
                Options({{"wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_nostream",
                          msime::i18n::trw(msime::i18n::StringId::settings_voice_s_ead50414)},
                         {"wss://openspeech.bytedance.com/api/v3/sauc/bigmodel_async",
                          msime::i18n::trw(msime::i18n::StringId::settings_voice_s_ba0e69c1)}}));
            doubaoEndpoint->SetOnChanged([this](size_t, const DropdownOption &option) {
                asrEndpoint->SetText(Widen(option.value));
                Write("voice_input.asr_endpoint", option.value);
            });
            // A plain `.voice-field` outside the grid: 16px label inline with the dropdown.
            auto endpointRow = std::make_shared<Row>(4.0f);
            TextStyle inherited = BodyStyle();
            inherited.size = kFontDefault;
            auto endpointLabel =
                std::make_shared<Label>(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_fc81746c), inherited);
            IndexSettingTitle(endpointLabel, msime::i18n::trw(msime::i18n::StringId::settings_voice_s_fc81746c));
            endpointRow->Add(endpointLabel);
            endpointRow->Add(doubaoEndpoint);
            options->Add(endpointRow);
            options->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_1c5d939a)));
            auto optionRow = [this](const wchar_t *title, const wchar_t *description, const char *path) {
                auto left = std::make_shared<Column>(0.0f);
                left->Add(RowText(title, description));
                auto desc = MakeDescription(description);
                desc->SetMargin({0.0f, 2.0f, 0.0f, 0.0f});
                left->Add(desc);
                return BasicRow(left, BindToggle(context, path), 50.0f);
            };
            options->Add(optionRow(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_3570dc70),
                                   msime::i18n::trw(msime::i18n::StringId::settings_voice_s_440b527b),
                                   "voice_input.doubao_enable_itn"));
            options->Add(optionRow(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_03cbc74b),
                                   msime::i18n::trw(msime::i18n::StringId::settings_voice_s_91f30223),
                                   "voice_input.doubao_enable_punc"));
            options->Add(optionRow(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_3c308039),
                                   msime::i18n::trw(msime::i18n::StringId::settings_voice_s_ffd31769),
                                   "voice_input.doubao_enable_ddc"));
            InputBox::Options hotwordOptions;
            hotwordOptions.placeholder = msime::i18n::trw(msime::i18n::StringId::settings_voice_s_171dc159);
            boostingTableId = std::make_shared<InputBox>(hotwordOptions);
            boostingTableId->SetOnCommit(commit("voice_input.doubao_boosting_table_id"));
            auto hotword = std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_b72a015d),
                                                   boostingTableId);
            hotword->SetMargin({0.0f, 10.0f, 0.0f, 0.0f});
            options->Add(hotword);
            options->Add(MakeDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_d3841a92)));
            doubaoOptions = std::make_shared<Hideable>(options);
            column->Add(doubaoOptions);
            page.AddSection(column);
        }

        // 文本润色 API
        {
            auto column = std::make_shared<Column>(0.0f);
            auto header = std::make_shared<SettingRow>(
                MakeTitle(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_cc1a0001)),
                BindToggle(context, "voice_input.polish_text"));
            header->SetMargin({0.0f, 0.0f, 0.0f, 12.0f});
            column->Add(header);
            column->Add(SectionDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_d6e8e94e)));
            auto grid = std::make_shared<FormGrid>();
            polishProviderDropdown = MakeGridDropdown(Options({{"siliconflow", L"SiliconFlow"},
                                                               {"openai", L"OpenAI"},
                                                               {"deepseek", L"DeepSeek"},
                                                               {"groq", L"Groq"}}));
            polishProviderDropdown->SetOnChanged(
                [this](size_t, const DropdownOption &option) { SwitchPolishProvider(option.value); });
            grid->Add(std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_f73eee9e),
                                              polishProviderDropdown));

            // 模型下拉复用 AI 联想页的同一个控件：模型清单端点只依赖 Token 与地址，
            // 这里的差别只是选中后写 voice_input.polish_model。
            polishModel = std::make_shared<ModelCombo>();
            polishModel->SetOnPicked(
                [this](const std::wstring &value) { Write("voice_input.polish_model", Narrow(Trim(value))); });
            polishModel->SetOnFetch([this]() { FetchPolishModels(); });
            if (const auto it = PolishDefaults().find(polishProvider); it != PolishDefaults().end())
                polishModel->Input()->SetPlaceholder(Widen(it->second.model));
            polishModel->Input()->SetOnCommit([this](const std::wstring &text) {
                // 空值表示回到默认模型：写空串让后端补默认值，界面上显示占位符。
                Write("voice_input.polish_model", Narrow(Trim(text)));
            });
            polishFetchButton = std::make_shared<PlainButton>(
                msime::i18n::trw(msime::i18n::StringId::settings_ai_s_563188cd), ModelFetchButtonStyle());
            polishFetchButton->SetOnClick([this]() { FetchPolishModels(); });
            auto polishModelRow = std::make_shared<Row>(8.0f);
            polishModelRow->SetAlign(Row::Align::Stretch);
            polishModelRow->Add(polishModel, 1.0f);
            polishModelRow->Add(polishFetchButton);
            polishFetchStatus = std::make_shared<StatusText>();
            polishFetchStatus->SetMargin({0.0f, 7.0f, 0.0f, 0.0f});
            auto polishModelField = std::make_shared<Field>(
                msime::i18n::trw(msime::i18n::StringId::settings_ai_s_98fd0cbd), polishModelRow);
            polishModelField->Add(polishFetchStatus);
            grid->Add(polishModelField);

            auto thinking =
                BindDropdown(context, "voice_input.polish_thinking",
                             Options({{"disabled", msime::i18n::trw(msime::i18n::StringId::common_close)},
                                      {"low", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b9ee259b)},
                                      {"high", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_b096b3f5)},
                                      {"max", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_2cd489b0)}}),
                             GridDropdown());
            thinking->SetHeight(40.0f);
            auto thinkingField =
                std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_ai_s_6164ce65), thinking);
            thinkingField->Add(FieldDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_5f7a7f5c)));
            grid->Add(thinkingField);

            InputBox::Options tokenOptions;
            tokenOptions.font = MonospaceStyle();
            tokenOptions.letterSpacing = MonospaceTokenSpacing();
            tokenOptions.password = true;
            tokenOptions.reveal = true;
            polishToken = std::make_shared<InputBox>(tokenOptions);
            polishToken->SetOnCommit([this](const std::wstring &text) {
                polishTokens[polishProvider] = Narrow(Trim(text));
                Write("voice_input.polish_token_" + polishProvider, polishTokens[polishProvider]);
            });
            grid->Add(std::make_shared<Field>(L"API Token", polishToken), true);

            polishEndpoint = std::make_shared<InputBox>(InputBox::Options{});
            polishEndpoint->SetOnCommit(
                [this](const std::wstring &text) { Write("voice_input.polish_endpoint", Narrow(Trim(text))); });
            grid->Add(std::make_shared<Field>(msime::i18n::trw(msime::i18n::StringId::settings_input_s_29f5babe),
                                              polishEndpoint),
                      true);
            column->Add(grid);

            auto button = std::make_shared<PlainButton>(
                msime::i18n::trw(msime::i18n::StringId::settings_input_s_42f67e46), CredentialButtonStyle());
            auto status = std::make_shared<StatusText>();
            auto testRow = std::make_shared<Row>(12.0f);
            testRow->SetMargin({0.0f, 14.0f, 0.0f, 0.0f});
            testRow->Add(button);
            testRow->Add(status, 1.0f);
            column->Add(testRow);
            polishTest = std::make_unique<CredentialTest>(
                context, button, status, []() { return std::string("voice.polish"); },
                [this]() { return PolishTestConfig(); });

            // .voice-prompt-header: margin 18px 0 10px, items at the bottom.
            Dropdown::Options promptOptions = GridDropdown();
            promptOptions.matchToggleWidth = false;
            promptOptions.fixedWidth = 220.0f;
            promptDropdown = std::make_shared<Dropdown>(
                Options({{"cleanup", msime::i18n::trw(msime::i18n::StringId::voice_s_879f033d)},
                         {"faithful", msime::i18n::trw(msime::i18n::StringId::voice_s_d1fc81f6)},
                         {"zh2en", msime::i18n::trw(msime::i18n::StringId::voice_s_8d3a9608)},
                         {"casual", msime::i18n::trw(msime::i18n::StringId::voice_s_98c20a29)},
                         {"custom_1", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_d0deaf13)},
                         {"custom_2", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_2ca0b7d0)},
                         {"custom_3", msime::i18n::trw(msime::i18n::StringId::settings_ai_s_e692d072)}}),
                promptOptions);
            promptDropdown->SetHeight(40.0f);
            promptDropdown->SetHorizontalAlignment(msimeui::HorizontalAlignment::Leading);
            promptDropdown->SetOnChanged(
                [this](size_t, const DropdownOption &option) { OnPromptSelected(option.value); });
            auto reset = std::make_shared<PlainButton>(
                msime::i18n::trw(msime::i18n::StringId::settings_shortcut_s_a191935b), PromptResetButtonStyle());
            reset->SetMargin({0.0f, 0.0f, 0.0f, 1.0f});
            reset->SetOnClick([this]() { ResetPrompt(); });
            auto promptHeader = std::make_shared<Row>(16.0f);
            promptHeader->SetAlign(Row::Align::End);
            promptHeader->SetMargin({0.0f, 18.0f, 0.0f, 10.0f});
            promptHeader->Add(std::make_shared<Field>(
                                  msime::i18n::trw(msime::i18n::StringId::settings_voice_s_d1077cd9), promptDropdown),
                              1.0f);
            promptHeader->Add(reset);
            column->Add(promptHeader);

            InputBox::Options promptBoxOptions;
            TextStyle promptFont = BodyStyle();
            promptFont.size = kFontDefault;
            promptBoxOptions.font = promptFont;
            promptBoxOptions.multiline = true;
            promptBoxOptions.height = 220.0f;
            // `.voice-prompt`: line-height 1.65, resize: vertical, Chrome's own scrollbar.
            promptBoxOptions.lineHeight = 1.65f;
            promptBoxOptions.resizable = true;
            promptBoxOptions.placeholder = msime::i18n::trw(msime::i18n::StringId::settings_voice_s_f033549f);
            prompt = std::make_shared<InputBox>(promptBoxOptions);
            prompt->SetOnCommit([this](const std::wstring &text) { SavePromptText(text); });
            // The <textarea> is inline-block: its line box adds the strut's descent below it.
            prompt->SetMargin({0.0f, 0.0f, 0.0f, 4.5f});
            column->Add(prompt);
            page.AddSection(column);
        }

        // 基础设置
        {
            auto column = std::make_shared<Column>(0.0f);
            column->Add(Heading(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_35ff7705)));
            Dropdown::Options narrow;
            narrow.minWidth = 132.0f;
            narrow.matchToggleWidth = true;
            column->Add(BasicRow(
                RowText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_8385b75b)),
                BindDropdown(
                    context, "voice_input.language",
                    Options({{"zh-cn", msime::i18n::trw(msime::i18n::StringId::settings_language_option_zh_cn)},
                             {"en", L"English"},
                             {"auto", msime::i18n::trw(msime::i18n::StringId::common_auto)}}),
                    narrow)));
            column->Add(BasicRow(
                RowText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_16d90e10)),
                BindDropdown(context, "voice_input.commit_mode",
                             Options({{"tsf", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_f753346c)},
                                      {"sendinput", L"SendInput"},
                                      {"ctrl_v", msime::i18n::trw(msime::i18n::StringId::settings_voice_s_5eabbe9b)}}),
                             narrow)));
            column->Add(BasicRow(RowText(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_f9b0af23)),
                                 BindToggle(context, "voice_input.stream_inline_preedit")));
            column->Add(SectionDescription(msime::i18n::trw(msime::i18n::StringId::settings_voice_s_d2e5ed54)));
            page.AddSection(column);
        }

        SyncAsrProviderUi();
        context.OnConfig([weak]() {
            if (auto page = weak.lock())
                page->Sync();
        });
        return page.Build();
    }
};

// Pages live as long as the window; their state with them.
std::vector<std::shared_ptr<VoicePage>> &KeepAlive()
{
    static std::vector<std::shared_ptr<VoicePage>> pages;
    return pages;
}
} // namespace

VisualPtr BuildVoicePage(PageContext &context)
{
    auto page = std::make_shared<VoicePage>(context);
    KeepAlive().push_back(page);
    return page->Build();
}
} // namespace native_settings
