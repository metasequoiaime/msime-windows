#include "local_asr.h"

#include "local_asr_catalog.h"

#include "engine/voice/third_party/sherpa-onnx/c-api.h"
#include "engine/voice/third_party/tinyasr/tinyasr.h"

#include <Windows.h>
#include <bcrypt.h>

#include <nlohmann/json.hpp>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string_view>
#include <thread>
#include <utility>

#pragma comment(lib, "bcrypt.lib")

namespace local_asr
{
namespace
{

namespace fs = std::filesystem;

constexpr int kSampleRate = 16000;
constexpr int32_t kVadWindow = 512;
// 段首往前补（VadSegmentStart）：10 ms 一帧判断能量，最多往前 3 秒，低能量间隙不超过 0.25 秒，找到的起音前再留 0.3 秒。
constexpr long long kOnsetFrame = kSampleRate / 100;
constexpr long long kOnsetLookback = kSampleRate * 3;
constexpr long long kOnsetGap = kSampleRate / 4;
constexpr long long kOnsetPreRoll = kSampleRate * 3 / 10;
// 帧能量高出噪声底 4 倍（12 dB）算作语音；噪声底不低于 -100 dBFS。
constexpr float kOnsetRise = 4.0f;
constexpr float kOnsetFloor = 1e-5f;
// 闲置这么久的模型由后台线程释放；一个模型占几百 MB 到 1 GB 以上。
constexpr auto kIdleRelease = std::chrono::minutes(3);

// ---- runtime ----

#define MSIME_SHERPA_FUNCTIONS(X)                                                                                      \
    X(SherpaOnnxCreateOnlineRecognizer)                                                                                \
    X(SherpaOnnxDestroyOnlineRecognizer)                                                                               \
    X(SherpaOnnxCreateOnlineStream)                                                                                    \
    X(SherpaOnnxDestroyOnlineStream)                                                                                   \
    X(SherpaOnnxOnlineStreamAcceptWaveform)                                                                            \
    X(SherpaOnnxIsOnlineStreamReady)                                                                                   \
    X(SherpaOnnxDecodeOnlineStream)                                                                                    \
    X(SherpaOnnxGetOnlineStreamResult)                                                                                 \
    X(SherpaOnnxDestroyOnlineRecognizerResult)                                                                         \
    X(SherpaOnnxOnlineStreamReset)                                                                                     \
    X(SherpaOnnxOnlineStreamInputFinished)                                                                             \
    X(SherpaOnnxOnlineStreamIsEndpoint)                                                                                \
    X(SherpaOnnxCreateOfflineRecognizer)                                                                               \
    X(SherpaOnnxDestroyOfflineRecognizer)                                                                              \
    X(SherpaOnnxCreateOfflineStream)                                                                                   \
    X(SherpaOnnxDestroyOfflineStream)                                                                                  \
    X(SherpaOnnxAcceptWaveformOffline)                                                                                 \
    X(SherpaOnnxDecodeOfflineStream)                                                                                   \
    X(SherpaOnnxGetOfflineStreamResult)                                                                                \
    X(SherpaOnnxDestroyOfflineRecognizerResult)                                                                        \
    X(SherpaOnnxCreateVoiceActivityDetector)                                                                           \
    X(SherpaOnnxDestroyVoiceActivityDetector)                                                                          \
    X(SherpaOnnxVoiceActivityDetectorAcceptWaveform)                                                                   \
    X(SherpaOnnxVoiceActivityDetectorEmpty)                                                                            \
    X(SherpaOnnxVoiceActivityDetectorDetected)                                                                         \
    X(SherpaOnnxVoiceActivityDetectorPop)                                                                              \
    X(SherpaOnnxVoiceActivityDetectorFront)                                                                            \
    X(SherpaOnnxDestroySpeechSegment)                                                                                  \
    X(SherpaOnnxVoiceActivityDetectorFlush)

#define MSIME_ASR_POINTER(name) decltype(&::name) name = nullptr;

struct SherpaApi
{
    MSIME_SHERPA_FUNCTIONS(MSIME_ASR_POINTER)
};

#define MSIME_TINYASR_FUNCTIONS(X)                                                                                     \
    X(tinyasr_load_file)                                                                                               \
    X(tinyasr_free)                                                                                                    \
    X(tinyasr_set_threads)                                                                                             \
    X(tinyasr_session_new)                                                                                             \
    X(tinyasr_session_push)                                                                                            \
    X(tinyasr_session_finish)                                                                                          \
    X(tinyasr_session_free)                                                                                            \
    X(tinyasr_file_new)                                                                                                \
    X(tinyasr_file_push)                                                                                               \
    X(tinyasr_file_finish)                                                                                             \
    X(tinyasr_file_next)                                                                                               \
    X(tinyasr_file_free)

struct TinyAsrApi
{
    MSIME_TINYASR_FUNCTIONS(MSIME_ASR_POINTER)
};

// 所选模型用到的那一套运行库，另一个为空。
struct RuntimeApi
{
    const SherpaApi *sherpa = nullptr;
    const TinyAsrApi *tiny = nullptr;
};

std::mutex g_runtime_mutex;
SherpaApi g_api;
bool g_runtime_loaded = false;
TinyAsrApi g_tiny_api;
bool g_tiny_runtime_loaded = false;

std::string Sha256Hex(HANDLE file)
{
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0)
        return {};
    BCRYPT_HASH_HANDLE hash = nullptr;
    std::string hex;
    if (BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) == 0)
    {
        bool ok = true;
        std::vector<unsigned char> buffer(1 << 20);
        for (;;)
        {
            DWORD read = 0;
            if (!ReadFile(file, buffer.data(), static_cast<DWORD>(buffer.size()), &read, nullptr))
            {
                ok = false;
                break;
            }
            if (read == 0)
                break;
            if (BCryptHashData(hash, buffer.data(), read, 0) != 0)
            {
                ok = false;
                break;
            }
        }
        unsigned char digest[32] = {};
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0)
        {
            static constexpr char kDigits[] = "0123456789abcdef";
            for (const unsigned char byte : digest)
            {
                hex.push_back(kDigits[byte >> 4]);
                hex.push_back(kDigits[byte & 0x0f]);
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(algorithm, 0);
    return hex;
}

class HandleGuard
{
  public:
    explicit HandleGuard(HANDLE handle) : handle_(handle)
    {
    }
    ~HandleGuard()
    {
        if (handle_ != INVALID_HANDLE_VALUE)
            CloseHandle(handle_);
    }
    HandleGuard(const HandleGuard &) = delete;
    HandleGuard &operator=(const HandleGuard &) = delete;
    HandleGuard(HandleGuard &&other) noexcept : handle_(std::exchange(other.handle_, INVALID_HANDLE_VALUE))
    {
    }
    HANDLE get() const
    {
        return handle_;
    }

  private:
    HANDLE handle_;
};

bool QueryFinalPath(HANDLE handle, std::wstring &out)
{
    const DWORD needed = GetFinalPathNameByHandleW(handle, nullptr, 0, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (needed == 0)
        return false;
    std::wstring buffer(needed, L'\0');
    const DWORD written =
        GetFinalPathNameByHandleW(handle, buffer.data(), needed, FILE_NAME_NORMALIZED | VOLUME_NAME_DOS);
    if (written == 0 || written >= needed)
        return false;
    buffer.resize(written);
    out = std::move(buffer);
    return true;
}

bool HandleIsReparsePoint(HANDLE handle)
{
    BY_HANDLE_FILE_INFORMATION info{};
    if (!GetFileInformationByHandle(handle, &info))
        return true;
    return (info.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

std::wstring WideFromAscii(const char *name)
{
    std::wstring wide;
    for (const char *p = name; p && *p != '\0'; ++p)
        wide.push_back(static_cast<wchar_t>(static_cast<unsigned char>(*p)));
    return wide;
}

std::wstring StripExtendedPrefix(const std::wstring &final_path)
{
    if (final_path.rfind(L"\\\\?\\UNC\\", 0) == 0)
        return L"\\\\" + final_path.substr(8);
    if (final_path.rfind(L"\\\\?\\", 0) == 0 && final_path.size() - 4 < MAX_PATH)
        return final_path.substr(4);
    return final_path;
}

// 校验并载入一套运行库的全部 DLL，module 是最后载入的那个（导出识别接口）。失败返回中文原因。
// 调用方持有 g_runtime_mutex。
std::string LoadLibrariesLocked(const RuntimePackage &runtime, HMODULE &module)
{
    if (!RuntimeInstalled(runtime))
        return "本地识别运行库尚未下载，请在设置的“语音输入”里下载模型";
    const fs::path directory = RuntimeDirectory(runtime).lexically_normal().make_preferred();

    // 从卷根以下逐级锁住全部祖先目录，拒绝整条路径上的任何符号链接/目录联接：
    // 只锁文件句柄或末段目录挡不住在校验和 LoadLibraryExW 之间切换上级目录联接。
    std::vector<fs::path> ancestors;
    const fs::path root = directory.root_path();
    for (fs::path cur = directory; !cur.empty() && cur != root; cur = cur.parent_path())
    {
        ancestors.push_back(cur);
        if (cur == cur.parent_path())
            break;
    }
    std::reverse(ancestors.begin(), ancestors.end());
    if (ancestors.empty())
        return "本地识别运行库目录异常，请在设置里删除后重新下载";

    std::vector<HandleGuard> dir_locks;
    for (const fs::path &dir : ancestors)
    {
        HandleGuard handle(CreateFileW(dir.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                       OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT,
                                       nullptr));
        if (handle.get() == INVALID_HANDLE_VALUE || HandleIsReparsePoint(handle.get()))
            return "本地识别运行库目录异常，请在设置里删除后重新下载";
        dir_locks.push_back(std::move(handle));
    }
    std::wstring runtime_final_dir;
    if (!QueryFinalPath(dir_locks.back().get(), runtime_final_dir))
        return "本地识别运行库目录异常，请在设置里删除后重新下载";

    // 先把每个 DLL 以拒绝写入、删除、跟踪重解析点的方式打开并校验，句柄一直留到全部载入之后：
    // 这期间文件和整条目录链都换不掉，载入的就是校验过的那一份。
    std::vector<HandleGuard> locks;
    std::vector<std::wstring> load_paths;
    for (const RuntimeLibrary &library : runtime.libraries)
    {
        const fs::path path = (directory / library.name).lexically_normal().make_preferred();
        HandleGuard file(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                     FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN | FILE_FLAG_OPEN_REPARSE_POINT,
                                     nullptr));
        if (file.get() == INVALID_HANDLE_VALUE)
            return std::string("本地识别运行库缺少 ") + library.name + "，请在设置里重新下载";
        std::wstring file_final_path;
        if (HandleIsReparsePoint(file.get()) || !QueryFinalPath(file.get(), file_final_path))
            return std::string("本地识别运行库 ") + library.name + " 校验失败，请在设置里删除后重新下载";
        const std::wstring expected_final = runtime_final_dir + L"\\" + WideFromAscii(library.name);
        if (_wcsicmp(file_final_path.c_str(), expected_final.c_str()) != 0)
            return std::string("本地识别运行库 ") + library.name + " 校验失败，请在设置里删除后重新下载";
        LARGE_INTEGER size{};
        if (!GetFileSizeEx(file.get(), &size) || size.QuadPart != library.size ||
            Sha256Hex(file.get()) != library.sha256)
            return std::string("本地识别运行库 ") + library.name + " 校验失败，请在设置里删除后重新下载";
        locks.push_back(std::move(file));
        load_paths.push_back(StripExtendedPrefix(file_final_path));
    }
    for (std::size_t i = 0; i < runtime.libraries.size(); ++i)
    {
        const RuntimeLibrary &library = runtime.libraries[i];
        // 不传 LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR：runtime 位于用户可写目录，避免从那里解析
        // 未校验的传递依赖（如 CRT/系统 DLL）。已校验的库按依赖顺序载入，后续导入直接命中内存模块。
        module = LoadLibraryExW(load_paths[i].c_str(), nullptr,
                                LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_APPLICATION_DIR);
        if (!module)
            return std::string("无法载入本地识别运行库 ") + library.name + "（错误 " + std::to_string(GetLastError()) +
                   "）";
    }
    return {};
}

#define MSIME_ASR_BIND(name)                                                                                           \
    api.name = reinterpret_cast<decltype(api.name)>(GetProcAddress(module, #name));                                    \
    if (!api.name)                                                                                                     \
        return std::string("本地识别运行库缺少接口 ") + #name;

// 失败返回中文原因；成功时 g_api 可用。调用方持有 g_runtime_mutex。
std::string LoadSherpaLocked()
{
    if (g_runtime_loaded)
        return {};
    HMODULE module = nullptr;
    if (std::string error = LoadLibrariesLocked(SherpaRuntime(), module); !error.empty())
        return error;
    SherpaApi api;
    MSIME_SHERPA_FUNCTIONS(MSIME_ASR_BIND)
    g_api = api;
    g_runtime_loaded = true;
    return {};
}

// 失败返回中文原因；成功时 g_tiny_api 可用。调用方持有 g_runtime_mutex。
std::string LoadTinyAsrLocked()
{
    if (g_tiny_runtime_loaded)
        return {};
    HMODULE module = nullptr;
    if (std::string error = LoadLibrariesLocked(TinyAsrRuntime(), module); !error.empty())
        return error;
    TinyAsrApi api;
    MSIME_TINYASR_FUNCTIONS(MSIME_ASR_BIND)
    g_tiny_api = api;
    g_tiny_runtime_loaded = true;
    return {};
}
#undef MSIME_ASR_BIND
#undef MSIME_ASR_POINTER

// 载入 model 用的运行库。失败时 error 是中文原因。
RuntimeApi LoadRuntime(const ModelEntry &model, std::string &error)
{
    std::lock_guard<std::mutex> lock(g_runtime_mutex);
    RuntimeApi api;
    if (model.kind == ModelKind::TinyAsr)
    {
        error = LoadTinyAsrLocked();
        if (error.empty())
            api.tiny = &g_tiny_api;
    }
    else
    {
        error = LoadSherpaLocked();
        if (error.empty())
            api.sherpa = &g_api;
    }
    return api;
}

// ---- recognizer cache ----

int ThreadCount()
{
    const unsigned hardware = (std::max)(1u, std::thread::hardware_concurrency());
    return static_cast<int>(std::clamp(hardware / 2u, 1u, 4u));
}

// SenseVoice 自己判断语言，普通话夹英文时这样最好；只有明确选了英文才钉住。
std::string SenseVoiceLanguage(const std::string &language)
{
    std::string value = language;
    std::transform(value.begin(), value.end(), value.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return value == "en" ? "en" : "auto";
}

struct LoadedRecognizer
{
    const SherpaApi *api = nullptr;
    const TinyAsrApi *tiny_api = nullptr;
    tinyasr_models *tiny = nullptr;
    const ModelEntry *model = nullptr;
    const SherpaOnnxOnlineRecognizer *online = nullptr;
    const SherpaOnnxOfflineRecognizer *offline = nullptr;
    std::string vad_model;
    std::atomic<std::chrono::steady_clock::rep> last_used{std::chrono::steady_clock::now().time_since_epoch().count()};

    ~LoadedRecognizer()
    {
        if (online)
            api->SherpaOnnxDestroyOnlineRecognizer(online);
        if (offline)
            api->SherpaOnnxDestroyOfflineRecognizer(offline);
        if (tiny)
            tiny_api->tinyasr_free(tiny);
    }

    void Touch()
    {
        last_used.store(std::chrono::steady_clock::now().time_since_epoch().count(), std::memory_order_relaxed);
    }
};

std::string FilePath(const ModelEntry &model, const char *key)
{
    for (const ModelFileEntry &file : model.files)
    {
        if (std::string_view(file.key) == key)
            return (ModelDirectory(model) / file.path).u8string();
    }
    return {};
}

std::shared_ptr<LoadedRecognizer> CreateRecognizer(const RuntimeApi &runtime, const ModelEntry &model,
                                                   const std::string &language, std::string &error)
{
    auto loaded = std::make_shared<LoadedRecognizer>();
    loaded->api = runtime.sherpa;
    loaded->tiny_api = runtime.tiny;
    loaded->model = &model;
    const int threads = ThreadCount();
    if (model.kind == ModelKind::TinyAsr)
    {
        const std::string path = FilePath(model, "model");
        const std::string vad = FilePath(model, "vad");
        loaded->tiny = runtime.tiny->tinyasr_load_file(path.c_str(), vad.c_str(), nullptr, 0);
        if (!loaded->tiny)
        {
            error = "本地语音模型载入失败，模型文件可能已损坏，请删除后重新下载";
            return nullptr;
        }
        runtime.tiny->tinyasr_set_threads(loaded->tiny, static_cast<uint32_t>(threads));
        return loaded;
    }
    const SherpaApi &api = *runtime.sherpa;
    if (model.kind == ModelKind::OnlineTransducer)
    {
        const std::string encoder = FilePath(model, "encoder");
        const std::string decoder = FilePath(model, "decoder");
        const std::string joiner = FilePath(model, "joiner");
        const std::string tokens = FilePath(model, "tokens");
        SherpaOnnxOnlineRecognizerConfig config{};
        config.feat_config.sample_rate = kSampleRate;
        config.feat_config.feature_dim = 80;
        config.model_config.transducer.encoder = encoder.c_str();
        config.model_config.transducer.decoder = decoder.c_str();
        config.model_config.transducer.joiner = joiner.c_str();
        config.model_config.tokens = tokens.c_str();
        config.model_config.num_threads = threads;
        config.model_config.provider = "cpu";
        if (*model.model_type)
            config.model_config.model_type = model.model_type;
        config.decoding_method = "greedy_search";
        config.max_active_paths = 4;
        config.enable_endpoint = 1;
        config.rule1_min_trailing_silence = 2.4f;
        config.rule2_min_trailing_silence = 1.0f;
        config.rule3_min_utterance_length = 20.0f;
        loaded->online = api.SherpaOnnxCreateOnlineRecognizer(&config);
        if (!loaded->online)
        {
            error = "本地语音模型载入失败，模型文件可能已损坏，请删除后重新下载";
            return nullptr;
        }
        return loaded;
    }

    loaded->vad_model = VadFile().u8string();
    SherpaOnnxOfflineRecognizerConfig config{};
    config.feat_config.sample_rate = kSampleRate;
    config.feat_config.feature_dim = 80;
    config.model_config.num_threads = threads;
    config.model_config.provider = "cpu";
    config.decoding_method = "greedy_search";
    if (*model.model_type)
        config.model_config.model_type = model.model_type;
    std::string tokens, sense_voice, sense_language, adaptor, llm, embedding, tokenizer, encoder, decoder, joiner;
    if (model.kind == ModelKind::OfflineTransducer)
    {
        encoder = FilePath(model, "encoder");
        decoder = FilePath(model, "decoder");
        joiner = FilePath(model, "joiner");
        tokens = FilePath(model, "tokens");
        config.model_config.transducer.encoder = encoder.c_str();
        config.model_config.transducer.decoder = decoder.c_str();
        config.model_config.transducer.joiner = joiner.c_str();
        config.model_config.tokens = tokens.c_str();
        // 整段解码时 encoder 只跑一遍，beam 的代价只落在 decoder/joiner 上，宽 beam 划算。
        config.decoding_method = "modified_beam_search";
        config.max_active_paths = 16;
    }
    else if (model.kind == ModelKind::OfflineSenseVoice)
    {
        tokens = FilePath(model, "tokens");
        sense_voice = FilePath(model, "model");
        sense_language = SenseVoiceLanguage(language);
        config.model_config.tokens = tokens.c_str();
        config.model_config.sense_voice.model = sense_voice.c_str();
        config.model_config.sense_voice.language = sense_language.c_str();
        config.model_config.sense_voice.use_itn = 1;
    }
    else
    {
        adaptor = FilePath(model, "encoder_adaptor");
        llm = FilePath(model, "llm");
        embedding = FilePath(model, "embedding");
        tokenizer = FilePath(model, "tokenizer");
        config.model_config.funasr_nano.encoder_adaptor = adaptor.c_str();
        config.model_config.funasr_nano.llm = llm.c_str();
        config.model_config.funasr_nano.embedding = embedding.c_str();
        config.model_config.funasr_nano.tokenizer = tokenizer.c_str();
        config.model_config.funasr_nano.itn = 1;
        config.model_config.funasr_nano.hotwords = "";
    }
    loaded->offline = api.SherpaOnnxCreateOfflineRecognizer(&config);
    if (!loaded->offline)
    {
        error = "本地语音模型载入失败，模型文件可能已损坏，请删除后重新下载";
        return nullptr;
    }
    return loaded;
}

std::mutex g_cache_mutex;
// 键：模型 id + SenseVoice 的语言（建识别器时就定了）。故意不析构：进程退出时 onnxruntime 自己的
// 静态对象可能已经没了，那时再销毁识别器会在死锁上崩溃，内存交给系统回收。
std::map<std::pair<std::string, std::string>, std::shared_ptr<LoadedRecognizer>> &g_cache =
    *new std::map<std::pair<std::string, std::string>, std::shared_ptr<LoadedRecognizer>>();
std::once_flag g_reaper_started;

void ReleaseIdle()
{
    const auto now = std::chrono::steady_clock::now().time_since_epoch().count();
    const auto idle = std::chrono::duration_cast<std::chrono::steady_clock::duration>(kIdleRelease).count();
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    for (auto it = g_cache.begin(); it != g_cache.end();)
    {
        if (it->second.use_count() == 1 && now - it->second->last_used.load(std::memory_order_relaxed) >= idle)
            it = g_cache.erase(it);
        else
            ++it;
    }
}

void StartReaper()
{
    std::call_once(g_reaper_started, [] {
        std::thread([] {
            for (;;)
            {
                std::this_thread::sleep_for(std::chrono::seconds(30));
                ReleaseIdle();
            }
        }).detach();
    });
}

std::shared_ptr<LoadedRecognizer> Acquire(const RuntimeApi &api, const ModelEntry &model, const std::string &language,
                                          std::string &error)
{
    const std::string language_key = model.kind == ModelKind::OfflineSenseVoice ? SenseVoiceLanguage(language) : "";
    const auto key = std::make_pair(std::string(model.id), language_key);
    std::lock_guard<std::mutex> lock(g_cache_mutex);
    auto found = g_cache.find(key);
    if (found == g_cache.end())
    {
        // 同时只驻留一个模型：两个常驻会让本来就是进程里最大的那块内存翻倍。
        for (auto it = g_cache.begin(); it != g_cache.end();)
        {
            if (it->second.use_count() == 1)
                it = g_cache.erase(it);
            else
                ++it;
        }
        auto created = CreateRecognizer(api, model, language, error);
        if (!created)
            return nullptr;
        found = g_cache.emplace(key, std::move(created)).first;
    }
    found->second->Touch();
    return found->second;
}

// ---- transcript ----

std::vector<std::string> Utf8Characters(std::string_view text)
{
    std::vector<std::string> characters;
    for (std::size_t i = 0; i < text.size();)
    {
        const auto lead = static_cast<unsigned char>(text[i]);
        const std::size_t width = lead < 0x80           ? 1
                                  : (lead >> 5) == 0x6  ? 2
                                  : (lead >> 4) == 0xE  ? 3
                                  : (lead >> 3) == 0x1E ? 4
                                                        : 1;
        characters.emplace_back(text.substr(i, width));
        i += width;
    }
    return characters;
}

bool IsCjkPunctuation(std::string_view character)
{
    static const std::set<std::string_view> marks = {"，", "。", "？", "！", "、", "：", "；", "“",
                                                     "”",  "‘",  "’",  "（", "）", "《", "》", "…"};
    return marks.count(character) > 0;
}

bool IsCjkIdeograph(std::string_view character)
{
    if (character.size() < 3)
        return false;
    const auto byte = [&](std::size_t i) { return static_cast<char32_t>(static_cast<unsigned char>(character[i])); };
    const char32_t code = character.size() == 3 ? ((byte(0) & 0x0F) << 12) | ((byte(1) & 0x3F) << 6) | (byte(2) & 0x3F)
                                                : ((byte(0) & 0x07) << 18) | ((byte(1) & 0x3F) << 12) |
                                                      ((byte(2) & 0x3F) << 6) | (byte(3) & 0x3F);
    return (code >= 0x3400 && code <= 0x9FFF) || (code >= 0xF900 && code <= 0xFAFF) ||
           (code >= 0x20000 && code <= 0x3FFFF);
}

bool IsSingleCapital(const std::vector<std::string> &characters, std::size_t index)
{
    if (index >= characters.size() || characters[index].size() != 1)
        return false;
    if (!std::isupper(static_cast<unsigned char>(characters[index][0])))
        return false;
    const bool left_ok = index == 0 || characters[index - 1] == " " || characters[index - 1].size() > 1;
    const bool right_ok =
        index + 1 >= characters.size() || characters[index + 1] == " " || characters[index + 1].size() > 1;
    return left_ok && right_ok;
}

bool IsAsciiAlnum(char c)
{
    return static_cast<unsigned char>(c) < 0x80 && std::isalnum(static_cast<unsigned char>(c));
}

std::string JoinSegments(const std::vector<std::string> &segments)
{
    std::string joined;
    for (const auto &segment : segments)
    {
        if (segment.empty())
            continue;
        if (!joined.empty() && IsAsciiAlnum(joined.back()) && IsAsciiAlnum(segment.front()))
            joined += ' ';
        joined += segment;
    }
    return joined;
}

// 每次重算草稿都按一整句收尾，末尾的句号、逗号会随着往下说跳来跳去；句子还没说完，先不显示。
void StripDraftMark(std::string &draft)
{
    for (const std::string_view mark : {"。", "，", ".", ","})
    {
        if (draft.size() >= mark.size() && draft.compare(draft.size() - mark.size(), mark.size(), mark) == 0)
        {
            draft.resize(draft.size() - mark.size());
            return;
        }
    }
}

std::string ResultText(const SherpaApi &api, const SherpaOnnxOnlineRecognizer *recognizer,
                       const SherpaOnnxOnlineStream *stream)
{
    const auto *result = api.SherpaOnnxGetOnlineStreamResult(recognizer, stream);
    std::string text = result && result->text ? result->text : "";
    if (result)
        api.SherpaOnnxDestroyOnlineRecognizerResult(result);
    return text;
}

// 一路流式解码：音频可以一次送完（批量），也可以录音时分批送（流式），两者结果一致。
class OnlineDecoder
{
  public:
    explicit OnlineDecoder(const LoadedRecognizer &recognizer)
        : api_(*recognizer.api), recognizer_(recognizer.online), stream_(api_.SherpaOnnxCreateOnlineStream(recognizer_))
    {
    }
    ~OnlineDecoder()
    {
        if (stream_)
            api_.SherpaOnnxDestroyOnlineStream(stream_);
    }
    OnlineDecoder(const OnlineDecoder &) = delete;
    OnlineDecoder &operator=(const OnlineDecoder &) = delete;

    bool Valid() const
    {
        return stream_ != nullptr;
    }

    void Accept(const float *samples, std::size_t count)
    {
        // 按音频里的绝对位置每 0.1 秒解码一次、判一次句末：判句末的时机决定了在哪里断句，断句又影响
        // 拼出来的文字。按固定位置判，结果就与音频怎么分块送进来无关，录完一次送入与边录边送完全一致。
        constexpr std::size_t kStep = kSampleRate / 10;
        for (std::size_t offset = 0; offset < count;)
        {
            const std::size_t piece = (std::min)(count - offset, kStep - accepted_ % kStep);
            api_.SherpaOnnxOnlineStreamAcceptWaveform(stream_, kSampleRate, samples + offset,
                                                      static_cast<int32_t>(piece));
            offset += piece;
            accepted_ += piece;
            if (accepted_ % kStep == 0)
                Decode();
        }
    }

    // 到目前为止识别出的全部文字（已断句的段加上正在识别的这一段）。
    std::string Text() const
    {
        std::vector<std::string> all = segments_;
        if (!current_.empty())
            all.push_back(current_);
        return JoinSegments(all);
    }

    std::string Finish()
    {
        // 尾部补 1.2 秒静音，让最后一块音频越过 encoder 的前瞻再结束输入；松手即停的按住说话没有句末停顿，
        // 补短了会丢最后一两个字。
        const std::vector<float> tail(kSampleRate * 12 / 10, 0.0f);
        api_.SherpaOnnxOnlineStreamAcceptWaveform(stream_, kSampleRate, tail.data(), static_cast<int32_t>(tail.size()));
        api_.SherpaOnnxOnlineStreamInputFinished(stream_);
        Decode();
        if (!current_.empty())
            segments_.push_back(std::move(current_));
        current_.clear();
        return JoinSegments(segments_);
    }

  private:
    void Decode()
    {
        while (api_.SherpaOnnxIsOnlineStreamReady(recognizer_, stream_))
            api_.SherpaOnnxDecodeOnlineStream(recognizer_, stream_);
        current_ = ResultText(api_, recognizer_, stream_);
        if (api_.SherpaOnnxOnlineStreamIsEndpoint(recognizer_, stream_))
        {
            if (!current_.empty())
                segments_.push_back(current_);
            current_.clear();
            api_.SherpaOnnxOnlineStreamReset(recognizer_, stream_);
        }
    }

    const SherpaApi &api_;
    const SherpaOnnxOnlineRecognizer *recognizer_;
    const SherpaOnnxOnlineStream *stream_;
    std::size_t accepted_ = 0;
    std::vector<std::string> segments_;
    std::string current_;
};

std::string RecognizeOnline(const LoadedRecognizer &recognizer, const std::vector<float> &samples)
{
    OnlineDecoder decoder(recognizer);
    if (!decoder.Valid())
        return {};
    decoder.Accept(samples.data(), samples.size());
    return decoder.Finish();
}

std::string DecodeOfflineSegment(const LoadedRecognizer &recognizer, const float *samples, int32_t count)
{
    const SherpaApi &api = *recognizer.api;
    const SherpaOnnxOfflineStream *stream = api.SherpaOnnxCreateOfflineStream(recognizer.offline);
    if (!stream)
        return {};
    api.SherpaOnnxAcceptWaveformOffline(stream, kSampleRate, samples, count);
    api.SherpaOnnxDecodeOfflineStream(recognizer.offline, stream);
    const auto *result = api.SherpaOnnxGetOfflineStreamResult(stream);
    std::string text = result && result->text ? result->text : "";
    if (result)
        api.SherpaOnnxDestroyOfflineRecognizerResult(result);
    api.SherpaOnnxDestroyOfflineStream(stream);
    return text;
}

// 整句模型的断句识别：VAD 切出一句就解码一句。录完一次送入（批量）与边录边送（伪流式）走同一份代码；
// 批量时整段录音在第一次断句之前就已到齐，结果与只做批量时完全一样。
class OfflineSegmenter
{
  public:
    explicit OfflineSegmenter(const LoadedRecognizer &recognizer) : recognizer_(recognizer), api_(*recognizer.api)
    {
        SherpaOnnxVadModelConfig vad{};
        vad.silero_vad.model = recognizer.vad_model.c_str();
        vad.silero_vad.threshold = 0.5f;
        vad.silero_vad.min_silence_duration = 0.5f;
        vad.silero_vad.min_speech_duration = 0.25f;
        vad.silero_vad.window_size = kVadWindow;
        // Fun-ASR-Nano 的音频与文本共用 512 token 的上下文，超过约 25 秒就什么都不出。
        vad.silero_vad.max_speech_duration = recognizer.model->kind == ModelKind::OfflineFunAsrNano ? 20.0f : 28.0f;
        vad.sample_rate = kSampleRate;
        vad.num_threads = 1;
        vad.provider = "cpu";
        detector_ = api_.SherpaOnnxCreateVoiceActivityDetector(&vad, 60.0f);
    }
    ~OfflineSegmenter()
    {
        if (detector_)
            api_.SherpaOnnxDestroyVoiceActivityDetector(detector_);
    }
    OfflineSegmenter(const OfflineSegmenter &) = delete;
    OfflineSegmenter &operator=(const OfflineSegmenter &) = delete;

    bool Valid() const
    {
        return detector_ != nullptr;
    }

    // 收一批音频，送进 VAD，已经断完的句子立刻解码定稿。不足一窗的尾巴留到下一批或 Finish。
    void Accept(const float *samples, std::size_t count)
    {
        audio_.insert(audio_.end(), samples, samples + count);
        // 检测器按每次调用整体判断，所以一窗一窗地送，长缓冲一次送入会把所有停顿并成一段。
        while (audio_.size() - fed_ >= static_cast<std::size_t>(kVadWindow))
            Feed(kVadWindow);
    }

    // 正在说的这一句的草稿：从这句的起音附近解码到当前为止。离上次草稿不足半秒的新音频就沿用上次的结果，
    // 免得每来一小块都整句重算。不在说话时为空。
    std::string Draft()
    {
        if (speech_from_ < 0)
        {
            draft_.clear();
            return draft_;
        }
        const auto end = static_cast<long long>(audio_.size());
        // 刚开口时音频太短，整句模型会猜出不相干的字；攒到 0.6 秒再出第一版草稿。
        if (end - speech_from_ < kSampleRate * 6 / 10)
            return draft_;
        if (draft_end_ >= speech_from_ && end - draft_end_ < kSampleRate / 2)
            return draft_;
        draft_end_ = end;
        draft_ =
            DecodeOfflineSegment(recognizer_, audio_.data() + speech_from_, static_cast<int32_t>(end - speech_from_));
        StripDraftMark(draft_);
        return draft_;
    }

    // 已定稿的句子加上草稿。
    std::string Text(const std::string &draft) const
    {
        std::vector<std::string> all = segments_;
        if (!draft.empty())
            all.push_back(draft);
        return JoinSegments(all);
    }

    std::string Finish()
    {
        if (audio_.size() > fed_)
            Feed(static_cast<int32_t>(audio_.size() - fed_));
        api_.SherpaOnnxVoiceActivityDetectorFlush(detector_);
        Drain();
        return JoinSegments(segments_);
    }

  private:
    void Feed(int32_t window)
    {
        api_.SherpaOnnxVoiceActivityDetectorAcceptWaveform(detector_, audio_.data() + fed_, window);
        fed_ += static_cast<std::size_t>(window);
        Drain();
        // 句子的起点在 VAD 断句之前拿不到：在它刚判定开始说话时记下位置，往前留一秒给起音和判定延迟。
        if (api_.SherpaOnnxVoiceActivityDetectorDetected(detector_))
        {
            if (speech_from_ < 0)
                speech_from_ = (std::max)(decoded_end_, static_cast<long long>(fed_) - kSampleRate);
        }
        else
        {
            speech_from_ = -1;
        }
    }

    void Drain()
    {
        while (!api_.SherpaOnnxVoiceActivityDetectorEmpty(detector_))
        {
            const SherpaOnnxSpeechSegment *segment = api_.SherpaOnnxVoiceActivityDetectorFront(detector_);
            if (segment && segment->n > 0)
            {
                // sherpa 的段首只比概率越过阈值的那一窗早约 26 ms，电平低时句首的字落在段外。录音都在手里，
                // 往前补回起音再解码，但不越过上一段的段尾，免得两段重复同一段音频里的字。
                const long long start = segment->start;
                const long long begin = VadSegmentStart(audio_.data(), audio_.size(), start, decoded_end_);
                decoded_end_ = start + segment->n;
                std::string text;
                if (begin >= start)
                {
                    text = DecodeOfflineSegment(recognizer_, segment->samples, segment->n);
                }
                else
                {
                    padded_.assign(audio_.begin() + static_cast<std::ptrdiff_t>(begin),
                                   audio_.begin() + static_cast<std::ptrdiff_t>(start));
                    padded_.insert(padded_.end(), segment->samples, segment->samples + segment->n);
                    text = DecodeOfflineSegment(recognizer_, padded_.data(), static_cast<int32_t>(padded_.size()));
                }
                if (!text.empty())
                    segments_.push_back(std::move(text));
                // 这句定稿了，草稿作废；下一句的起点由 Feed 重新记。
                speech_from_ = -1;
                draft_.clear();
            }
            if (segment)
                api_.SherpaOnnxDestroySpeechSegment(segment);
            api_.SherpaOnnxVoiceActivityDetectorPop(detector_);
        }
    }

    const LoadedRecognizer &recognizer_;
    const SherpaApi &api_;
    const SherpaOnnxVoiceActivityDetector *detector_ = nullptr;
    std::vector<float> audio_;
    std::size_t fed_ = 0;
    std::vector<std::string> segments_;
    long long decoded_end_ = 0;
    long long speech_from_ = -1;
    long long draft_end_ = -1;
    std::string draft_;
    std::vector<float> padded_;
};

std::string RecognizeOffline(const LoadedRecognizer &recognizer, const std::vector<float> &samples, std::string &error)
{
    OfflineSegmenter segmenter(recognizer);
    if (!segmenter.Valid())
    {
        error = "本地语音的断句模型载入失败，请在设置里删除模型后重新下载";
        return {};
    }
    segmenter.Accept(samples.data(), samples.size());
    return segmenter.Finish();
}

// TinyASR 的简体中文。同一个模型还有 zh-Hant，繁体输出由 Server 统一转换，这里固定出简体。
constexpr char kTinyAsrLanguage[] = "zh-Hans";

// 词数组拼成文字：带 join 的词（汉字）紧跟前一个，其余前面空一格；多余的空格由 TidyTranscript 收掉。
void AppendTinyAsrWords(const nlohmann::json &words, std::string &out)
{
    if (!words.is_array())
        return;
    for (const auto &word : words)
    {
        const auto text = word.find("text");
        if (text == word.end() || !text->is_string())
            continue;
        if (!word.contains("join"))
            out += ' ';
        out += text->get_ref<const std::string &>();
    }
}

// 话没说完就停时，TinyASR 会把句末标点换成「...」。输入法里那是用户没说过的内容，去掉。
void StripTinyAsrEllipsis(std::string &text)
{
    constexpr std::string_view kEllipsis = "...";
    if (text.size() >= kEllipsis.size() &&
        text.compare(text.size() - kEllipsis.size(), kEllipsis.size(), kEllipsis) == 0)
        text.resize(text.size() - kEllipsis.size());
}

// TinyASR 的边录边识别：断句、VAD 和重解码都在库里，这里只累计它发来的事件。
class TinyAsrDecoder
{
  public:
    explicit TinyAsrDecoder(const LoadedRecognizer &recognizer)
        : api_(*recognizer.tiny_api),
          session_(api_.tinyasr_session_new(recognizer.tiny, kTinyAsrLanguage, nullptr, 0, 0, nullptr, 0))
    {
    }
    ~TinyAsrDecoder()
    {
        api_.tinyasr_session_free(session_);
    }
    TinyAsrDecoder(const TinyAsrDecoder &) = delete;
    TinyAsrDecoder &operator=(const TinyAsrDecoder &) = delete;

    bool Valid() const
    {
        return session_ != nullptr;
    }

    void Accept(const float *samples, std::size_t count)
    {
        Apply(api_.tinyasr_session_push(session_, samples, count));
    }

    // 已定稿的文字加上还会变的草稿。
    std::string Text() const
    {
        std::string draft = draft_;
        StripTinyAsrEllipsis(draft);
        StripDraftMark(draft);
        return committed_ + draft;
    }

    std::string Finish()
    {
        Apply(api_.tinyasr_session_finish(session_));
        StripTinyAsrEllipsis(committed_);
        return committed_;
    }

  private:
    void Apply(const char *events)
    {
        const nlohmann::json parsed = nlohmann::json::parse(events ? events : "", nullptr, false);
        if (!parsed.is_array())
            return;
        for (const auto &event : parsed)
        {
            const auto type = event.find("type");
            if (type == event.end())
                continue;
            if (*type == "commit")
            {
                AppendTinyAsrWords(event.value("words", nlohmann::json()), committed_);
                draft_.clear();
            }
            else if (*type == "partial")
            {
                draft_.clear();
                AppendTinyAsrWords(event.value("open", nlohmann::json()), draft_);
                AppendTinyAsrWords(event.value("tail", nlohmann::json()), draft_);
            }
        }
    }

    const TinyAsrApi &api_;
    tinyasr_session *session_;
    std::string committed_;
    std::string draft_;
};

// 整段识别走库的文件接口：只做一遍带完整上下文的解码，比逐块送进会话快得多。
std::string RecognizeTinyAsr(const LoadedRecognizer &recognizer, const std::vector<float> &samples, std::string &error)
{
    const TinyAsrApi &api = *recognizer.tiny_api;
    const std::unique_ptr<tinyasr_file, decltype(api.tinyasr_file_free)> file(
        api.tinyasr_file_new(recognizer.tiny, kTinyAsrLanguage, 0, nullptr, 0), api.tinyasr_file_free);
    if (!file)
    {
        error = "本地语音识别失败";
        return {};
    }
    api.tinyasr_file_push(file.get(), samples.data(), samples.size());
    api.tinyasr_file_finish(file.get());
    std::string text;
    while (const char *words = api.tinyasr_file_next(file.get()))
        AppendTinyAsrWords(nlohmann::json::parse(words, nullptr, false), text);
    StripTinyAsrEllipsis(text);
    return text;
}

} // namespace

std::string ReadinessError(const std::string &model_id)
{
    const ModelEntry *model = FindModel(model_id);
    if (!model)
        return "请先在设置的“语音输入”里选择一个本地语音模型";
    if (!ModelFilesInstalled(*model))
        return std::string("本地语音模型“") + model->title + "”尚未下载，请在设置的“语音输入”里下载";
    if (!RuntimeInstalled(RuntimeFor(*model)))
        return "本地识别运行库尚未下载，请在设置的“语音输入”里重新点一次下载";
    if (NeedsVad(*model) && !VadInstalled())
        return "本地语音的断句模型（silero_vad）尚未下载，请在设置的“语音输入”里重新点一次下载";
    return {};
}

RecognitionResult Recognize(const std::vector<float> &samples, const std::string &model_id, const std::string &language)
{
    if (std::string error = ReadinessError(model_id); !error.empty())
        return {{}, error};
    const ModelEntry &model = *FindModel(model_id);
    std::string error;
    const RuntimeApi api = LoadRuntime(model, error);
    if (!error.empty())
        return {{}, error};
    StartReaper();
    std::shared_ptr<LoadedRecognizer> recognizer;
    try
    {
        recognizer = Acquire(api, model, language, error);
        if (!recognizer)
            return {{}, error};
        std::string text = model.kind == ModelKind::OnlineTransducer ? RecognizeOnline(*recognizer, samples)
                           : model.kind == ModelKind::TinyAsr        ? RecognizeTinyAsr(*recognizer, samples, error)
                                                                     : RecognizeOffline(*recognizer, samples, error);
        recognizer->Touch();
        if (!error.empty())
            return {{}, error};
        return {TidyTranscript(text), {}};
    }
    catch (const std::exception &)
    {
        return {{}, "本地语音识别失败"};
    }
}

bool SupportsStreaming(const std::string &model_id)
{
    const ModelEntry *model = FindModel(model_id);
    return model && (model->kind == ModelKind::OnlineTransducer || model->kind == ModelKind::OfflineSenseVoice ||
                     model->kind == ModelKind::OfflineTransducer || model->kind == ModelKind::TinyAsr);
}

StreamingSession::StreamingSession(std::string model_id, std::string language, PartialCallback on_partial)
    : model_id_(std::move(model_id)), language_(std::move(language)), on_partial_(std::move(on_partial))
{
}

StreamingSession::~StreamingSession()
{
    Stop(true);
}

bool StreamingSession::Start()
{
    if (!SupportsStreaming(model_id_))
        return false;
    if (std::string error = ReadinessError(model_id_); !error.empty())
    {
        error_ = std::move(error);
        return false;
    }
    worker_ = std::thread(&StreamingSession::Run, this);
    return true;
}

void StreamingSession::PushFloatSamples(const float *samples, std::size_t count)
{
    if (!samples || count == 0)
        return;
    {
        std::lock_guard<std::mutex> lock(mutex_);
        if (finishing_ || canceled_)
            return;
        pending_.insert(pending_.end(), samples, samples + count);
    }
    cv_.notify_one();
}

std::string StreamingSession::Finish()
{
    Stop(false);
    std::lock_guard<std::mutex> lock(mutex_);
    return result_;
}

std::string StreamingSession::LastError() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return error_;
}

void StreamingSession::Cancel()
{
    Stop(true);
}

void StreamingSession::Stop(bool cancel)
{
    {
        std::lock_guard<std::mutex> lock(mutex_);
        finishing_ = true;
        canceled_ = canceled_ || cancel;
    }
    cv_.notify_one();
    if (worker_.joinable())
        worker_.join();
}

bool StreamingSession::Take(std::vector<float> &chunk, bool &finishing)
{
    std::unique_lock<std::mutex> lock(mutex_);
    cv_.wait(lock, [this] { return !pending_.empty() || finishing_; });
    if (canceled_)
        return false;
    chunk.clear();
    chunk.swap(pending_);
    // finishing_ 之后不再收音频（PushFloatSamples 拒收），这批就是最后一批。
    finishing = finishing_;
    return true;
}

bool StreamingSession::HasPending() const
{
    std::lock_guard<std::mutex> lock(mutex_);
    return !pending_.empty() || finishing_;
}

void StreamingSession::Publish(const std::string &text, std::string &shown)
{
    const std::string tidy = TidyTranscript(text);
    if (tidy != shown && !tidy.empty() && on_partial_)
    {
        shown = tidy;
        on_partial_(tidy);
    }
}

void StreamingSession::Run()
{
    const auto fail = [this](std::string error) {
        std::lock_guard<std::mutex> lock(mutex_);
        error_ = std::move(error);
    };
    std::string error;
    const ModelEntry &model = *FindModel(model_id_);
    const RuntimeApi api = LoadRuntime(model, error);
    if (!error.empty())
        return fail(error);
    StartReaper();
    std::shared_ptr<LoadedRecognizer> recognizer;
    try
    {
        recognizer = Acquire(api, model, language_, error);
    }
    catch (const std::exception &)
    {
        error = "本地语音识别失败";
    }
    if (!recognizer)
        return fail(error.empty() ? "本地语音识别失败" : error);

    std::string shown;
    std::vector<float> chunk;
    bool finishing = false;
    // 自己会断句、每批音频都能给出当前文字的解码器。
    const auto run_decoder = [&](auto &&decoder) {
        if (!decoder.Valid())
            return fail("本地语音识别失败");
        while (Take(chunk, finishing))
        {
            if (!chunk.empty())
            {
                decoder.Accept(chunk.data(), chunk.size());
                Publish(decoder.Text(), shown);
            }
            if (finishing)
            {
                std::string text = TidyTranscript(decoder.Finish());
                std::lock_guard<std::mutex> lock(mutex_);
                result_ = std::move(text);
                break;
            }
        }
    };
    if (model.kind == ModelKind::OnlineTransducer)
    {
        run_decoder(OnlineDecoder(*recognizer));
    }
    else if (model.kind == ModelKind::TinyAsr)
    {
        run_decoder(TinyAsrDecoder(*recognizer));
    }
    else
    {
        OfflineSegmenter segmenter(*recognizer);
        if (!segmenter.Valid())
            return fail("本地语音的断句模型载入失败，请在设置里删除模型后重新下载");
        while (Take(chunk, finishing))
        {
            if (!chunk.empty())
                segmenter.Accept(chunk.data(), chunk.size());
            if (finishing)
            {
                std::string text = TidyTranscript(segmenter.Finish());
                std::lock_guard<std::mutex> lock(mutex_);
                result_ = std::move(text);
                break;
            }
            // 草稿要整句重算，比定稿贵；后面还有音频排着时先去切句定稿，追上了再算草稿。
            if (!HasPending())
                Publish(segmenter.Text(segmenter.Draft()), shown);
        }
    }
    recognizer->Touch();
}

std::string TidyTranscript(const std::string &text)
{
    const auto characters = Utf8Characters(text);
    std::string out;
    for (std::size_t i = 0; i < characters.size(); ++i)
    {
        const auto &character = characters[i];
        if (character == " ")
        {
            const bool after_mark = i > 0 && IsCjkPunctuation(characters[i - 1]);
            const bool before_mark = i + 1 < characters.size() && IsCjkPunctuation(characters[i + 1]);
            const bool after_cjk = i > 0 && IsCjkIdeograph(characters[i - 1]) && i + 1 < characters.size() &&
                                   IsCjkIdeograph(characters[i + 1]);
            const bool inside_initialism =
                i > 0 && IsSingleCapital(characters, i - 1) && IsSingleCapital(characters, i + 1);
            const bool leading = out.empty();
            const bool repeated = !out.empty() && out.back() == ' ';
            if (after_mark || before_mark || after_cjk || inside_initialism || leading || repeated)
                continue;
        }
        // X-ASR 离线模型在中文后面也会打半角句末标点（「是星期三.」），在英文句子之间不留空格（「monday.Today」）。
        if (character == "." || character == "?" || character == "!" || character == ",")
        {
            if (i > 0 && IsCjkIdeograph(characters[i - 1]))
            {
                out += character == "." ? "。" : character == "?" ? "？" : character == "!" ? "！" : "，";
                continue;
            }
            const bool between_sentences = i > 0 && characters[i - 1].size() == 1 &&
                                           std::islower(static_cast<unsigned char>(characters[i - 1][0])) &&
                                           i + 1 < characters.size() && characters[i + 1].size() == 1 &&
                                           std::isupper(static_cast<unsigned char>(characters[i + 1][0])) &&
                                           character != ",";
            if (between_sentences)
            {
                out += character;
                out += ' ';
                continue;
            }
        }
        out += character;
    }
    while (!out.empty() && out.back() == ' ')
        out.pop_back();
    return out;
}

long long VadSegmentStart(const float *audio, std::size_t count, long long vad_start, long long earliest)
{
    const auto audio_end = static_cast<long long>(count);
    const long long lower = (std::max)({earliest, 0LL, vad_start - kOnsetLookback});
    if (lower >= vad_start || vad_start > audio_end)
        return vad_start;
    const auto frame_rms = [&](long long at) {
        double energy = 0.0;
        for (long long i = at; i < at + kOnsetFrame; ++i)
        {
            const double sample = audio[static_cast<std::size_t>(i)];
            energy += sample * sample;
        }
        return static_cast<float>(std::sqrt(energy / static_cast<double>(kOnsetFrame)));
    };
    // 噪声底取整段录音帧能量的第 10 百分位：说话之间的停顿都在里面，比只看段首之前稳。
    std::vector<float> levels;
    levels.reserve(count / static_cast<std::size_t>(kOnsetFrame));
    for (long long at = 0; at + kOnsetFrame <= audio_end; at += kOnsetFrame)
        levels.push_back(frame_rms(at));
    float noise_floor = kOnsetFloor;
    if (!levels.empty())
    {
        const auto nth = levels.begin() + static_cast<std::ptrdiff_t>(levels.size() / 10);
        std::nth_element(levels.begin(), nth, levels.end());
        noise_floor = (std::max)(noise_floor, *nth);
    }
    const float speech = noise_floor * kOnsetRise;
    long long onset = vad_start;
    long long gap = 0;
    for (long long at = vad_start - kOnsetFrame; at >= lower; at -= kOnsetFrame)
    {
        if (frame_rms(at) > speech)
        {
            onset = at;
            gap = 0;
        }
        else if ((gap += kOnsetFrame) > kOnsetGap)
        {
            break;
        }
    }
    return (std::max)(lower, onset - kOnsetPreRoll);
}

} // namespace local_asr
