// 逐键延迟基准：用真实词库和一份配置，按句子逐个字母敲进 EngineInputSession，量每一键
// handle_key（含候选重算）的耗时，报告 p50 / p95 / p99 / max，并按输入长度分桶。
//
// 用法：MetasequoiaImeServerTests.exe --benchmark-keystroke [--rounds N] [--aux]
// 方案按配置；--aux 给双拼再加一组音节后插了辅码字母的输入，用来压直接辅助码解析器。
// 数据根目录与配置照常由 METASEQUOIA_IME_DATA_DIR / METASEQUOIA_IME_CONFIG_DIR 决定；
// 基准会改写 msime.db 的 WAL 状态，不要直接指向正在使用的安装目录，先拷一份。
#include "config/ime_config.h"
#include "engine/shuangpin/shuangpin_profile.h"
#include "session/engine_input_session.h"
#include "session/session_factory.h"

#include <Windows.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <map>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <vector>

namespace
{
using Clock = std::chrono::steady_clock;

// 常用句子，按全拼音节空格分隔；双拼方案下按当前方案编码。
const char *const kSentences[] = {
    "wo men jin tian qu gong si kai hui",
    "zhe ge wen ti xu yao zai yan jiu yi xia",
    "shu ru fa de xiang ying su du",
    "zhong hua ren min gong he guo",
    "ji suan ji ke xue yu ji shu",
    "ta shuo ming tian hui xia yu",
    "wo xiang he ni yi qi qu kan dian ying",
    "jing ji fa zhan de su du hen kuai",
    "qing ni bang wo cha yi xia zhe ge wen jian",
    "da jia hao huan ying lai dao zhi bo jian",
    "ruan jian kai fa xu yao chi xu ce shi",
    "jin tian tian qi zhen bu cuo",
    "xue xi yi men xin de yu yan",
    "wo men yao jia kuai bu fa",
    "zhe shi yi ge fei chang zhong yao de jue ding",
    "ni hao",
    "xie xie",
    "mei you wen ti",
    "suo yi wo jue de",
    "ke yi kao lv yi xia",
};

std::vector<std::string> SplitSyllables(const std::string &sentence)
{
    std::vector<std::string> syllables;
    std::istringstream stream(sentence);
    std::string syllable;
    while (stream >> syllable)
        syllables.push_back(syllable);
    return syllables;
}

std::optional<std::string> EncodeShuangpin(const ShuangpinProfile &profile, const std::string &syllable)
{
    if (const auto zero = profile.zero_initials.find(syllable); zero != profile.zero_initials.end())
        return zero->second;
    for (const std::size_t initial_length : {std::size_t{2}, std::size_t{1}})
    {
        if (syllable.size() <= initial_length)
            continue;
        const std::string initial = syllable.substr(0, initial_length);
        const std::string final_part = syllable.substr(initial_length);
        const auto initial_code = profile.initials.find(initial);
        const auto final_code = profile.finals.find(final_part);
        if (initial_code != profile.initials.end() && final_code != profile.finals.end())
            return initial_code->second + final_code->second;
    }
    // 单字母声母本身就是键位的方案（如小鹤的 b/p/m），初始表里可能不收录。
    if (syllable.size() > 1)
    {
        const std::string initial = syllable.substr(0, 1);
        const auto final_code = profile.finals.find(syllable.substr(1));
        if (initial.find_first_of("aeiou") == std::string::npos && final_code != profile.finals.end())
            return initial + final_code->second;
    }
    return std::nullopt;
}

// aux_seed 非零时在双拼音节后按确定的伪随机序列插 0–2 个字母，模拟直接辅助码（字母不一定是对的
// 辅码，正好把解析器的各种切法都走一遍）。
std::optional<std::string> EncodeSentence(const std::string &sentence, bool shuangpin, const ShuangpinProfile &profile,
                                          unsigned aux_seed = 0)
{
    std::string keys;
    unsigned state = aux_seed;
    for (const auto &syllable : SplitSyllables(sentence))
    {
        if (!shuangpin)
        {
            keys += syllable;
            continue;
        }
        const auto code = EncodeShuangpin(profile, syllable);
        if (!code)
            return std::nullopt;
        keys += *code;
        if (aux_seed == 0)
            continue;
        state = state * 1103515245u + 12345u;
        const unsigned count = (state >> 16) % 4 == 0 ? 2 : (state >> 16) % 4 == 1 ? 1 : 0;
        for (unsigned k = 0; k < count; ++k)
        {
            state = state * 1103515245u + 12345u;
            keys.push_back(static_cast<char>('a' + (state >> 16) % 26));
        }
    }
    return keys;
}

void PressLetter(IInputSession &session, char ch)
{
    const char upper = static_cast<char>(ch - ('a' - 'A'));
    session.handle_key(static_cast<UINT>(upper), 0, static_cast<WCHAR>(ch));
}

double Percentile(std::vector<double> values, double fraction)
{
    if (values.empty())
        return 0.0;
    std::sort(values.begin(), values.end());
    const auto index = static_cast<std::size_t>(fraction * static_cast<double>(values.size() - 1) + 0.5);
    return values[std::min(index, values.size() - 1)];
}

void PrintStats(const char *label, const std::vector<double> &values)
{
    if (values.empty())
        return;
    double total = 0.0;
    for (const double value : values)
        total += value;
    std::printf("%-14s n=%-6zu mean=%7.3f p50=%7.3f p95=%7.3f p99=%7.3f max=%8.3f ms\n", label, values.size(),
                total / static_cast<double>(values.size()), Percentile(values, 0.50), Percentile(values, 0.95),
                Percentile(values, 0.99), *std::max_element(values.begin(), values.end()));
}
} // namespace

int RunKeystrokeBenchmark(int argc, char **argv)
{
    int rounds = 5;
    for (int i = 1; i + 1 < argc; ++i)
    {
        if (std::string(argv[i]) == "--rounds")
            rounds = std::max(1, std::atoi(argv[i + 1]));
    }

    InitImeConfig();
    const auto load_started = Clock::now();
    std::shared_ptr<IInputSession> session = CreateInputSessionFromConfig();
    const double load_ms = std::chrono::duration<double, std::milli>(Clock::now() - load_started).count();
    const bool shuangpin = session->current_scheme_type() == SchemeType::Shuangpin;
    const ShuangpinProfile &profile = GetShuangpinProfile(GetConfiguredShuangpinSchema());
    std::printf("backend=%s schema=%s session_create_ms=%.1f rounds=%d\n",
                DescribeEffectiveInputSessionBackendFromConfig().c_str(),
                shuangpin ? GetConfiguredShuangpinSchema().c_str() : "quanpin", load_ms, rounds);

    std::vector<std::string> inputs;
    for (const char *sentence : kSentences)
    {
        if (auto keys = EncodeSentence(sentence, shuangpin, profile))
            inputs.push_back(*keys);
        else
            std::printf("skip (cannot encode): %s\n", sentence);
    }
    // 带辅码字母的变体只对双拼有意义；--aux 打开，默认只测普通输入。
    bool with_aux = false;
    for (int i = 1; i < argc; ++i)
        with_aux = with_aux || std::string(argv[i]) == "--aux";
    if (shuangpin && with_aux)
    {
        unsigned seed = 1;
        for (const char *sentence : kSentences)
        {
            if (auto keys = EncodeSentence(sentence, shuangpin, profile, seed++))
                inputs.push_back(*keys);
        }
    }

    // 第一轮当作预热（冷缓存、页面载入），单独报告。之后每轮敲句子前先 reset_cache()：真实打字
    // 里同一串输入很少原样重来，按整串做键的缓存不该在基准里命中。最后一轮不清缓存，单独报告
    // 「重复输入」的成本作对照。机器噪声很大，每个键取各轮里的最小值作为它的成本，按它出分布。
    std::vector<double> cold;
    std::vector<double> fresh;
    std::vector<double> repeat;
    std::vector<std::vector<double>> best(inputs.size());
    for (std::size_t s = 0; s < inputs.size(); ++s)
        best[s].assign(inputs[s].size(), 1e300);
    std::size_t candidate_sink = 0;
    // 全部候选（文字 + 来源）的 FNV-1a 摘要：优化前后必须逐位相同。
    unsigned long long digest = 1469598103934665603ull;
    for (int round = 0; round <= rounds + 1; ++round)
    {
        const bool is_repeat_round = round == rounds + 1;
        for (std::size_t s = 0; s < inputs.size(); ++s)
        {
            const auto &keys = inputs[s];
            session->reset_state();
            if (round > 0 && !is_repeat_round)
                session->reset_cache();
            for (std::size_t i = 0; i < keys.size(); ++i)
            {
                const auto started = Clock::now();
                PressLetter(*session, keys[i]);
                const auto &candidates = session->get_candidates();
                const double elapsed = std::chrono::duration<double, std::milli>(Clock::now() - started).count();
                // 预热轮里神经模型还在后台加载，候选随时机变化，不进摘要。
                if (round > 0)
                {
                    for (const auto &item : candidates)
                    {
                        for (const char ch : item.word)
                            digest = (digest ^ static_cast<unsigned char>(ch)) * 1099511628211ull;
                        digest = (digest ^ static_cast<unsigned>(item.source)) * 1099511628211ull;
                        ++candidate_sink;
                    }
                }
                if (round == 0)
                    cold.push_back(elapsed);
                else if (is_repeat_round)
                    repeat.push_back(elapsed);
                else
                {
                    fresh.push_back(elapsed);
                    best[s][i] = std::min(best[s][i], elapsed);
                }
            }
        }
    }
    session->reset_state();

    std::vector<double> fresh_min;
    std::map<std::size_t, std::vector<double>> by_length;
    for (std::size_t s = 0; s < inputs.size(); ++s)
    {
        for (std::size_t i = 0; i < best[s].size(); ++i)
        {
            fresh_min.push_back(best[s][i]);
            by_length[std::min<std::size_t>((i + 1 + 1) / 2 * 2, 24)].push_back(best[s][i]);
        }
    }
    PrintStats("cold", cold);
    PrintStats("repeat", repeat);
    PrintStats("fresh(all)", fresh);
    PrintStats("fresh(min)", fresh_min);
    for (const auto &[length, values] : by_length)
    {
        char label[32];
        std::snprintf(label, sizeof(label), "len<=%zu%s", length, length == 24 ? "+" : "");
        PrintStats(label, values);
    }
    std::printf("candidates_seen=%zu digest=%016llx\n", candidate_sink, digest);
    return 0;
}