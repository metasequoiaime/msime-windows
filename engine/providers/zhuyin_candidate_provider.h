#pragma once

#include "candidate_provider.h"
#include "../common/cache.h"
#include "../zhuyin/zhuyin_conversion.h"
#include "../zhuyin/zhuyin_dictionary.h"

#include <cstddef>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

class ZhuyinCandidateProvider : public ICandidateProvider
{
  public:
    explicit ZhuyinCandidateProvider(std::string db_path = {});
    ~ZhuyinCandidateProvider() override = default;

    ZhuyinCandidateProvider(const ZhuyinCandidateProvider &) = delete;
    ZhuyinCandidateProvider &operator=(const ZhuyinCandidateProvider &) = delete;

    std::vector<WordItem> query(const QueryRequest &request) override;
    std::optional<WordItem> find_candidate(SchemeType scheme, const std::string &key,
                                           const std::string &value) override;
    void reset_cache() override;
    int create_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int update_weight_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int delete_by_pinyin_and_word(SchemeType scheme, std::string pinyin, std::string word) override;
    int cache_dynamic_candidate(SchemeType scheme, const std::string &pinyin, const std::string &word,
                                CandidateSource source) override;
    int cache_dynamic_candidate_for_request(const QueryRequest &request, const std::string &word,
                                            CandidateSource source) override;

    // Direct Zhuyin helpers shared with upcoming ZhuyinScheme (PR3) and tests.
    bool ready();
    bool has_syllable(std::string_view syllable);
    std::vector<metasequoia::zhuyin::Span> convert(const std::vector<std::string> &syllables,
                                                   const std::vector<metasequoia::zhuyin::Span> &pins = {});
    // Lists suffix spans longest-first (0..n, 1..n, ..., n-1..n), mirroring upstream `open_list`.
    std::vector<WordItem> query_suffix_candidates(const std::vector<std::string> &syllables,
                                                  std::size_t limit_per_span = 256);

  private:
    bool ensure_dictionary();

    std::string db_path_;
    bool open_failed_ = false;
    metasequoia::zhuyin::ZhuyinDictionary dictionary_;
    metasequoia::zhuyin::BestCache best_cache_;
    CircularBuffer<std::string, std::vector<WordItem>> dynamic_candidates_{128};
};
