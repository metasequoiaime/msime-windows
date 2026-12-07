// Usage: eval_japanese_candidates dict_japanese.dat cases.tsv > ranks.tsv
// The optional SQLite dictionary is empty in both builds, isolating the released sentence model.
#include "../../providers/japanese_candidate_provider.h"
#include "../../japanese/japanese_matrix_search.h"
#include "../../schemes/japanese_romaji_scheme.h"
#include <chrono>
#include <fstream>
#include <iostream>
#include <sstream>

int main(int argc, char **argv)
{
    const bool replay = argc == 4 && std::string(argv[3]) == "--replay";
    const bool list = argc == 4 && std::string(argv[3]) == "--list";
    const bool ending_pairs = argc == 4 && std::string(argv[3]) == "--ending-pairs";
    if (argc != 3 && !replay && !list && !ending_pairs)
        return 1;
    auto decoder = std::make_unique<japanese::JapaneseSentenceDecoder>(argv[1]);
    if (!decoder->ready())
        return 1;
    if (!ending_pairs)
        decoder.reset();
    std::ifstream input(argv[2]);
    if (!input)
        return 1;
    JapaneseCandidateProvider provider(":memory:", argv[1]);
    JapaneseRomajiScheme scheme;
    std::string line;
    while (std::getline(input, line))
    {
        std::istringstream fields(line);
        std::string kind, raw, gold;
        if (!std::getline(fields, kind, '\t') || !std::getline(fields, raw, '\t') || !std::getline(fields, gold))
            return 1;
        if (ending_pairs)
        {
            std::vector<japanese::SentenceCandidate> endings;
            std::unordered_map<size_t, std::string> prefixes;
            const auto literal =
                japanese::JapaneseMatrixSearch(*decoder).SearchReading(raw, {}, 4, &prefixes, &endings);
            if (!literal.empty() && !endings.empty())
                std::cout << kind << '\t' << literal.front().single_lemma << '\t' << literal.front().final_pos_group
                          << '\t' << endings.front().cost - literal.front().cost << '\t'
                          << (gold == literal.front().text) << '\t' << (gold == endings.front().text) << '\n';
            continue;
        }
        auto evaluate = [&](const std::string &label, const std::string &prefix) {
            const auto begin = std::chrono::steady_clock::now();
            const auto words = provider.query(scheme.build_request());
            const auto elapsed =
                std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - begin);
            size_t rank = 0;
            for (size_t i = 0; i < words.size(); ++i)
                if (words[i].word == gold && words[i].pinyin.size() == prefix.size())
                {
                    rank = i + 1;
                    break;
                }
            std::cout << label << '\t' << prefix << '\t' << gold << '\t' << rank << '\t'
                      << (words.empty() ? "" : words.front().word) << '\t' << elapsed.count();
            if (list)
                for (size_t i = 0; i < words.size() && i < 9; ++i)
                    std::cout << '\t' << words[i].word;
            std::cout << '\n';
        };
        if (replay)
        {
            scheme.set_raw_input({}, {});
            for (size_t i = 0; i < raw.size(); ++i)
            {
                const char ch = raw[i];
                const int key = ch >= 'a' && ch <= 'z' ? ch - 'a' + 'A' : ch == '-' ? 0xbd : 0xde;
                scheme.handle_key(key, 0, static_cast<char16_t>(ch));
                const auto prefix = raw.substr(0, i + 1);
                if (scheme.build_request().raw_input != prefix)
                    return 2;
                evaluate(kind + (i + 1 == raw.size() ? "/full" : "/prefix"), prefix);
            }
        }
        else
        {
            scheme.set_raw_input(raw, raw);
            evaluate(kind, raw);
        }
    }
}
