// 词库缺失时的退化行为（#1593）：msime.db 不在时引擎不能崩，也不能替它建一个空库。
// 空库会让「词库缺失」看起来像「词库在」，还会被一直占着，之后重新生成的词库替换不进去。

#include "../../core/data_path.h"
#include "../../core/runtime_paths.h"
#include "../../quanpin/quanpin_dictionary.h"
#include "../../shuangpin/shuangpin_dictionary.h"
#include "../../shuangpin/shuangpin_profile.h"
#include "test_directory_cleanup.h"

#include <chrono>
#include <cstdio>
#include <exception>
#include <filesystem>
#include <stdexcept>
#include <string>

namespace
{
void require(bool condition, const char *message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void run(const std::filesystem::path &directory)
{
    std::filesystem::create_directories(directory);
    std::filesystem::copy_file(std::filesystem::u8path(METASEQUOIA_TEST_PINYIN_MODEL), directory / "dict_pinyin.dat");
    metasequoia::RuntimePaths paths;
    paths.resources = directory;
    paths.user_data = directory;
    paths.cache = directory;
    paths.dictionaries = directory;

    {
        QuanpinDictionary dictionary({}, paths);
        SentenceAssociationOptions association;
        association.google = true; // 出厂配置 sentence_google = true
        dictionary.set_sentence_association(association);
        const auto candidates = dictionary.query("houxuanci");
        for (const auto &item : candidates)
            std::printf("houxuanci -> %s\n", item.word.c_str());
        // 只剩随包的谷歌拼音整句兜底这一条，正是 #1593 截图里的样子。
        require(candidates.size() == 1 && candidates.front().source == CandidateSource::Fallback,
                "Without the dictionary only the sentence fallback is left.");
        require(!std::filesystem::exists(directory / "msime.db"), "Quanpin created an empty dictionary.");
    }
    {
        ShuangpinDictionary dictionary(GetShuangpinProfile("xiaohe"), paths);
        require(!std::filesystem::exists(directory / "msime.db"), "Shuangpin created an empty dictionary.");
    }
}
} // namespace

int main()
{
    const auto directory =
        std::filesystem::temp_directory_path() /
        ("msime-missing-dictionary-" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    int result = 0;
    try
    {
        run(directory);
    }
    catch (const std::exception &exception)
    {
        std::fprintf(stderr, "%s\n", exception.what());
        result = 1;
    }
    std::error_code ignored;
    std::filesystem::remove_all(directory, ignored);
    return result;
}