#include "../../core/data_path.h"
#include "../../core/input_session.h"
#include "test_directory_cleanup.h"

#include <sqlite3.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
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

class Database
{
  public:
    explicit Database(const std::filesystem::path &path)
    {
        require(sqlite3_open(metasequoia::path_to_utf8(path).c_str(), &database_) == SQLITE_OK,
                "Failed to open the candidate-learning test dictionary.");
    }

    ~Database()
    {
        sqlite3_close(database_);
    }

    void execute(const char *sql)
    {
        require(sqlite3_exec(database_, sql, nullptr, nullptr, nullptr) == SQLITE_OK,
                "Failed to prepare the candidate-learning test dictionary.");
    }

    std::string snapshot()
    {
        std::string rows;
        const auto append = [](void *output, int count, char **values, char **) {
            for (int index = 0; index < count; ++index)
                *static_cast<std::string *>(output) += std::string(values[index] ? values[index] : "") + "|";
            return 0;
        };
        for (const char *table : {"tbl_1_n", "tbl_1_h", "tbl_2_n"})
        {
            const std::string sql = std::string("SELECT key,value,weight FROM ") + table + " ORDER BY key,value";
            require(sqlite3_exec(database_, sql.c_str(), append, &rows, nullptr) == SQLITE_OK,
                    "Failed to read the candidate-learning test dictionary.");
        }
        return rows;
    }

  private:
    sqlite3 *database_ = nullptr;
};

void set_data_directory(const std::filesystem::path &directory)
{
#ifdef _WIN32
    require(_wputenv_s(L"METASEQUOIA_IME_DATA_DIR", directory.c_str()) == 0,
            "Failed to set the candidate-learning test data directory.");
#else
    require(setenv("METASEQUOIA_IME_DATA_DIR", metasequoia::path_to_utf8(directory).c_str(), 1) == 0,
            "Failed to set the candidate-learning test data directory.");
#endif
}

void type(metasequoia::InputSession &session, const std::string &text)
{
    for (const char character : text)
        require(session.handle_character(character).handled, "A candidate-learning character was not handled.");
}

std::size_t index_of(const metasequoia::InputSession &session, const std::string &word, CandidateSource source)
{
    const auto &candidates = session.candidates();
    for (std::size_t index = 0; index < candidates.size(); ++index)
    {
        if (candidates[index].word == word && candidates[index].source == source)
            return index;
    }
    throw std::runtime_error("The expected candidate is missing: " + word);
}
} // namespace

int main()
{
    try
    {
        const auto suffix = std::to_string(std::chrono::high_resolution_clock::now().time_since_epoch().count());
        const std::filesystem::path root =
            std::filesystem::temp_directory_path() / ("metasequoia-candidate-learning-" + suffix);
        metasequoia::test::ScopedDataDirectoryCleanup cleanup(root);
        std::filesystem::create_directories(root);
        Database database(root / "msime.db");
        database.execute("BEGIN;"
                         "CREATE TABLE tbl_1_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                         "INSERT INTO tbl_1_n VALUES('ni','n','\xe4\xbd\xa0',200);"
                         "INSERT INTO tbl_1_n VALUES('ni','n','\xe6\xb3\xa5',100);"
                         "CREATE TABLE tbl_1_h(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                         "INSERT INTO tbl_1_h VALUES('huai','h','\xe5\x9d\x8f',100);"
                         "CREATE TABLE tbl_2_n(key TEXT,jp TEXT,value TEXT,weight INTEGER);"
                         "COMMIT;");
        set_data_directory(root);

        {
            metasequoia::InputSession session(SchemeType::Quanpin);
            type(session, "ni");
            const auto query = session.online_query();
            require(query && session.apply_online_candidate(*query, "\xe6\x8b\x9f", CandidateSource::CloudSuggestion),
                    "The cloud candidate was rejected.");
            const auto before = database.snapshot();
            const auto index = index_of(session, "\xe6\x8b\x9f", CandidateSource::CloudSuggestion);
            require(session.select_candidate(index).commit == "\xe6\x8b\x9f", "The cloud candidate was not committed.");
            require(database.snapshot() == before, "Selecting a cloud candidate wrote the dictionary from the engine.");
        }
        {
            metasequoia::InputSession session(SchemeType::Quanpin);
            type(session, "ni");
            const auto before = database.snapshot();
            const auto index = index_of(session, "\xe6\xb3\xa5", CandidateSource::Database);
            require(session.select_candidate(index).commit == "\xe6\xb3\xa5", "The dictionary row was not committed.");
            require(database.snapshot() != before, "Selecting a dictionary row did not adjust its weight.");
        }
        {
            metasequoia::InputSession session(SchemeType::Quanpin);
            SentenceAssociationOptions association;
            association.word_lattice = true;
            session.set_sentence_association(association);
            type(session, "nihuai");
            const std::string sentence = "\xe6\xb3\xa5\xe5\x9d\x8f";
            const auto index = index_of(session, sentence, CandidateSource::Generated);
            require(database.snapshot().find(sentence) == std::string::npos,
                    "The sentence was stored before selection.");
            require(session.select_candidate(index).commit == sentence, "The guessed sentence was not committed.");
            require(database.snapshot().find("ni'huai|" + sentence) != std::string::npos,
                    "Selecting a guessed sentence did not store it as a phrase.");
        }
    }
    catch (const std::exception &error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
    return 0;
}
