#include "engine/ngram/octagram/octagram_gram.h"

#include <Windows.h>
#include <iostream>
#include <string>

int wmain(int argc, wchar_t **argv)
{
    if (argc != 3)
        return 2;
    const std::filesystem::path file = argv[1];
    if (std::wstring(argv[2]) == L"exclusive")
    {
        const HANDLE handle = CreateFileW(file.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                                          FILE_ATTRIBUTE_NORMAL, nullptr);
        std::cout << (handle != INVALID_HANDLE_VALUE ? "held" : "failed") << std::endl;
        std::string line;
        std::getline(std::cin, line);
        return 0;
    }
    const auto first = gram::shared_gram_db(file);
    std::cout << (first->valid() ? "held" : "failed") << std::endl;
    std::string line;
    while (std::getline(std::cin, line) && line == "reload")
    {
        const auto current = gram::shared_gram_db(file);
        first->query("ni", "hao", true, gram::GrammarConfig{});
        std::cout << (current == first ? "same" : current->valid() ? "new" : "invalid") << std::endl;
    }
    return 0;
}
