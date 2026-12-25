#include "model_path_cache.h"
#include "engine_input_session.h"
#include "engine/core/data_path.h"
#include "engine/ngram/octagram/octagram_gram.h"
#include "settings/lattice_model.h"
#include "settings/model_download.h"

#include <Windows.h>

namespace
{
HANDLE WatchNames(const std::filesystem::path &directory, bool subtree, DWORD filter)
{
    return FindFirstChangeNotificationW(directory.c_str(), subtree, filter);
}
} // namespace

ModelDirectoryWatch::~ModelDirectoryWatch()
{
    Close();
}

void ModelDirectoryWatch::Close()
{
    if (handle_ != nullptr)
    {
        FindCloseChangeNotification(static_cast<HANDLE>(handle_));
        handle_ = nullptr;
    }
    directory_.clear();
    watching_parent_ = false;
}

bool ModelDirectoryWatch::Unchanged(const std::filesystem::path &directory)
{
    if (handle_ != nullptr && directory == directory_)
    {
        const DWORD state = WaitForSingleObject(static_cast<HANDLE>(handle_), 0);
        if (state == WAIT_TIMEOUT)
        {
            return true;
        }
        // 先重新挂上再让调用方去解析：解析期间发生的变化会落到这一次挂起的通知里。
        if (!watching_parent_ && state == WAIT_OBJECT_0 && FindNextChangeNotification(static_cast<HANDLE>(handle_)))
        {
            return false;
        }
    }

    // 目录被删掉、句柄失效，或父目录里有子目录增删：先放掉旧句柄（不拖住目录的删除），再重新挂。
    Close();
    Watch(directory);
    return false;
}

void ModelDirectoryWatch::Watch(const std::filesystem::path &directory)
{
    constexpr DWORD kNames = FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME;
    HANDLE handle = WatchNames(directory, true, kNames);
    bool parent = false;
    std::error_code error;
    // 只有确实不存在才改盯父目录。指向暂时不可用位置的联接点父目录看不到它恢复，仍逐次解析。
    if (handle == INVALID_HANDLE_VALUE &&
        std::filesystem::symlink_status(directory, error).type() == std::filesystem::file_type::not_found)
    {
        handle = WatchNames(directory.parent_path(), false, FILE_NOTIFY_CHANGE_DIR_NAME);
        parent = true;
        // 挂上父目录之后再试一次：两次之间建出来的目录不会再有父目录通知。
        const HANDLE created = WatchNames(directory, true, kNames);
        if (created != INVALID_HANDLE_VALUE)
        {
            if (handle != INVALID_HANDLE_VALUE)
            {
                FindCloseChangeNotification(handle);
            }
            handle = created;
            parent = false;
        }
    }
    if (handle != INVALID_HANDLE_VALUE)
    {
        handle_ = handle;
        directory_ = directory;
        watching_parent_ = parent;
    }
}

void ModelPathCache::Revalidate()
{
    if (watch_.Unchanged(metasequoia::data_directory() / "models"))
    {
        return;
    }
    collocation_.reset();
    neural_desktop_.reset();
    lattice_language_model_.reset();
}

std::string ModelPathCache::Collocation(const std::string &model_id)
{
    if (!collocation_ || collocation_->id != model_id)
    {
        const std::string path = ResolveCollocationModelPath(model_id);
        collocation_ = ResolvedModel{model_id, path, gram::gram_file_revision(std::filesystem::u8path(path))};
    }
    return collocation_->path;
}

std::uint64_t ModelPathCache::CollocationRevision() const
{
    return collocation_ ? collocation_->revision : 0;
}

std::string ModelPathCache::NeuralDesktop()
{
    if (!neural_desktop_)
    {
        neural_desktop_ = ResolveNeuralDesktopModelPath();
    }
    return *neural_desktop_;
}

std::string ModelPathCache::LatticeLanguageModel()
{
    if (lattice_language_model_)
    {
        return *lattice_language_model_;
    }
    std::string path = ResolveLatticeLanguageModelPath();
    // 有删除标记时解析每次都会再试着删掉模型（文件可能还被映射着，删不掉）。这种状态不缓存，
    // 保留逐键重试清理的原行为；结果本身在标记存在期间总是空串。
    std::error_code error;
    if (!std::filesystem::exists(lattice_model::ModelFile().parent_path() / model_download::kPendingDeleteMarker,
                                 error))
    {
        lattice_language_model_ = path;
    }
    return path;
}
