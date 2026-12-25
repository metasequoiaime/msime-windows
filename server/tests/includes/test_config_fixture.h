#pragma once

#include "tests/includes/test_utf8_path.h"

#include "config/ime_config.h"
#include "config/ime_config_internal.h"

#include <windows.h>

#include <toml++/toml.h>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <system_error>

namespace test
{
inline void Check(bool ok, const std::string &what)
{
    if (!ok)
        throw std::runtime_error(what);
}

class ScopedEnv
{
  public:
    ScopedEnv(const wchar_t *name, const std::wstring &value) : name_(name)
    {
        wchar_t buffer[32768];
        const DWORD length = GetEnvironmentVariableW(name, buffer, 32768);
        had_previous_ = length != 0 || GetLastError() != ERROR_ENVVAR_NOT_FOUND;
        previous_.assign(buffer, length);
        SetEnvironmentVariableW(name, value.c_str());
    }
    ~ScopedEnv()
    {
        SetEnvironmentVariableW(name_.c_str(), had_previous_ ? previous_.c_str() : nullptr);
    }

    ScopedEnv(const ScopedEnv &) = delete;
    ScopedEnv &operator=(const ScopedEnv &) = delete;

  private:
    std::wstring name_;
    std::wstring previous_;
    bool had_previous_ = false;
};

class IsolatedConfig
{
  public:
    explicit IsolatedConfig(const std::wstring &name)
        : root_(TempRoot() / (L"msime-config-" + name + L"-" + std::to_wstring(GetCurrentProcessId()))),
          local_app_data_(L"LOCALAPPDATA", root_.wstring()),
          config_dir_(L"METASEQUOIA_IME_CONFIG_DIR", DataDir().wstring()),
          data_dir_(L"METASEQUOIA_IME_DATA_DIR", DataDir().wstring())
    {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
        std::filesystem::create_directories(DataDir(), ec);
        Check(!ec, "cannot create the isolated config directory");
    }
    ~IsolatedConfig()
    {
        std::error_code ec;
        std::filesystem::remove_all(root_, ec);
    }

    IsolatedConfig(const IsolatedConfig &) = delete;
    IsolatedConfig &operator=(const IsolatedConfig &) = delete;

    std::filesystem::path DataDir() const
    {
        return root_ / L"metasequoiaime";
    }

    std::filesystem::path File() const
    {
        return DataDir() / L"config.toml";
    }

    void Load(const std::string &text) const
    {
        {
            std::ofstream output(File(), std::ios::binary | std::ios::trunc);
            Check(static_cast<bool>(output), "cannot write config.toml");
            output.write(text.data(), static_cast<std::streamsize>(text.size()));
        }
        Reload();
    }

    void Reload() const
    {
        const auto reads = ime_config_detail::ConfigLoadReadsForTesting();
        InitImeConfig();
        Check(ime_config_detail::ConfigLoadReadsForTesting() > reads,
              "InitImeConfig kept the previous values: config.toml was not read (config lock timeout or open failure)");
        Check(GetImeConfigPath() == File(), "InitImeConfig did not pick the isolated config");
    }

    std::string Text() const
    {
        std::ifstream input(File(), std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(input)), std::istreambuf_iterator<char>());
    }

  private:
    std::filesystem::path root_;
    ScopedEnv local_app_data_;
    ScopedEnv config_dir_;
    ScopedEnv data_dir_;
};

class UnwritableFile
{
  public:
    explicit UnwritableFile(const std::filesystem::path &path)
        : handle_(CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr))
    {
        Check(handle_ != INVALID_HANDLE_VALUE, "cannot lock config.toml");
    }
    ~UnwritableFile()
    {
        CloseHandle(handle_);
    }

    UnwritableFile(const UnwritableFile &) = delete;
    UnwritableFile &operator=(const UnwritableFile &) = delete;

  private:
    HANDLE handle_;
};
} // namespace test
