#include "model_path_cache.h"
#include "engine_input_session.h"
#include "engine/core/data_path.h"
#include "settings/lattice_model.h"
#include "settings/model_download.h"

#include <Windows.h>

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
        if (state == WAIT_OBJECT_0 && FindNextChangeNotification(static_cast<HANDLE>(handle_)))
        {
            return false;
        }
        // 目录被删掉或句柄失效：放掉句柄（不拖住目录的删除），下一次再试着重建。
        Close();
        return false;
    }

    Close();
    const HANDLE handle = FindFirstChangeNotificationW(directory.c_str(), TRUE,
                                                       FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME);
    if (handle != INVALID_HANDLE_VALUE)
    {
        handle_ = handle;
        directory_ = directory;
    }
    return false;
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
    if (!collocation_ || collocation_->first != model_id)
    {
        collocation_.emplace(model_id, ResolveCollocationModelPath(model_id));
    }
    return collocation_->second;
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
