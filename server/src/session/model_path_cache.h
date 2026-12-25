#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

// 盯住 <DataDir>/models 子树的文件名变化（新建、删除、改名，含子目录）。模型落位是原子 rename，
// 删除标记、手动放置和删除也都是名字变化，文件系统在这些操作完成时就置位通知，所以下一次按键
// 一定看得到。目录不存在时改盯父目录里的子目录增删（没下载过模型就是这个状态）。监视建不起来或者
// 句柄出错时一律报告「可能变了」，调用方照旧去盘上找。
class ModelDirectoryWatch
{
  public:
    ModelDirectoryWatch() = default;
    ~ModelDirectoryWatch();
    ModelDirectoryWatch(const ModelDirectoryWatch &) = delete;
    ModelDirectoryWatch &operator=(const ModelDirectoryWatch &) = delete;

    // 自上一次调用以来 directory 子树确定没有名字变化时返回 true。换了目录、第一次调用、
    // 通知已置位或监视不可用时返回 false；返回 false 之前监视已经重新挂好，此后的变化不会漏掉。
    bool Unchanged(const std::filesystem::path &directory);

  private:
    void Close();
    void Watch(const std::filesystem::path &directory);

    std::filesystem::path directory_;
    void *handle_ = nullptr;
    bool watching_parent_ = false;
};

// ApplyConfiguration 每键都要解析三个模型路径（各一次 stat，生产环境还要读注册表拿数据目录）。
// 结果只取决于数据目录、模型 id 和 models 子树里有哪些文件，所以按 ModelDirectoryWatch 缓存：
// 子树没变就复用上一次的解析，变了（或判断不了）就照原样重新解析。解析函数本身不变。
class ModelPathCache
{
  public:
    // 每轮配置应用开始时调用一次：判断缓存还能不能用。
    void Revalidate();

    std::string Collocation(const std::string &model_id);
    // 上一次 Collocation 解析到的那个文件的 gram::gram_file_revision。
    std::uint64_t CollocationRevision() const;
    std::string NeuralDesktop();
    std::string LatticeLanguageModel();

  private:
    ModelDirectoryWatch watch_;
    struct ResolvedModel
    {
        std::string id;
        std::string path;
        std::uint64_t revision = 0;
    };
    std::optional<ResolvedModel> collocation_;
    std::optional<std::string> neural_desktop_;
    std::optional<std::string> lattice_language_model_;
};
