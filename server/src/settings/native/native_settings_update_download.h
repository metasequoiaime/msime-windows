#pragma once

// 更新安装包的下载与校验。关于页点「检查更新」发现新版本后，先取清单里的
// installerSha256，再按下面的通道顺序把安装包拉到临时目录，校验通过才交给调用方
// 去问用户装不装。
//
// 通道顺序固定为 GitHub 官方在前、国内镜像在后。镜像只是加速与兜底，不保证新版本
// 一发就缓存到（它按需回源），所以 404 单独处理：直接换下一条，不占重试次数。
//
// 安装包下载只在正式版上开放。nightly 与 dev 构建不下载：nightly 的清单不由官网提供
// （msime-web 只认 MAJOR.MINOR.PATCH 的 tag，固定 tag「nightly」解析不出可比版本），
// dev 构建的版本号每天变，比较结果没有意义。见 IsReleaseVersion。
//
// 每条通道每轮最多试 3 次，最多两轮。失败后从已经落盘的字节继续，用 Range 续传；
// 服务器不认 Range 时退回整包重下。第一轮按剩余可用通道分配时间预算，第二轮用剩下
// 的预算回到同一个临时文件续传，慢通道不会被一次预算切断。摘要最后统一整文件核对。
//
// 「慢」的判定是首段测速：连接建立后观察 30 秒（或收满 2 MB，先到为准），低于
// 8 KB/s 就认为这条通道不顶用，关掉换下一条。10 秒 50 KB/s 的旧门槛会把「先卡
// 半分钟再飙」的线路误判成死线，真正死掉的连接还有下面那条停滞判定兜住。
//
// 另有两条兜底：连续 20 秒收不到任何字节当作这次尝试失败；任何状态码不是 200
// 或 206 的响应都算失败，404 与 416 单独处理，换通道或从零重来。

#include <Windows.h>

#include <cstdint>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace native_settings::update_download
{
// 一次尝试的结局。策略层只关心这几种，具体的错误文字在 message 里。
enum class Outcome
{
    Ok,
    // 服务器说没有这个包。镜像通常是还没缓存到新版本。
    NotFound,
    // 网络、超时、状态码异常。
    Failed,
    // 收到了完整文件但摘要不对。
    Checksum,
};

struct Attempt
{
    Outcome outcome = Outcome::Failed;
    std::string message;     // 给人看的中文说明，Ok 时为空
    std::uint64_t bytes = 0; // 这次尝试结束时磁盘上已有的字节数，含续传前缀
    std::uint64_t total = 0; // 服务端声明的整包长度，0 表示没声明
    std::uint64_t seconds = 0;
    std::string url;
    // 这次尝试是不是接在本地已有前缀后面续传的（服务器回了 206 且起点对上）。
    // 摘要不符时据此区分：续传拼出来的可以从零再来一次，从零下的整包不符就是结论。
    bool resumed = false;
};

// 安装包签名核对的结论。只有 Invalid 是关于这份文件本身的结论；Unverifiable 是
// 本机环境（根证书缺失、信任链联网失败等）造成的，不能据此把这个版本拉黑。
enum class SignatureCheck
{
    Valid,
    Invalid,
    Unverifiable,
};

struct Result
{
    Outcome outcome = Outcome::Failed;
    std::string message;
    std::filesystem::path path; // Ok 时是校验通过的安装包
    std::vector<Attempt> attempts;
};

struct Request
{
    // 本机版本号。只有正式版会下载安装包，nightly 与 dev 构建在这里被挡掉，
    // 见 IsReleaseVersion。
    std::string current_version;
    // 发布页地址，用来推资产的下载地址；安装包名与摘要来自清单。
    std::string release_url;
    std::string installer_name;
    std::string installer_sha256;
    // 落盘目录（会在这里建 installer_name 与临时文件）。
    std::filesystem::path directory;
    // 一份下载最多花多久。超时就按失败收尾，不无限挂在后台。
    std::uint64_t deadline_seconds = 900;
    // 测试用：把每个通道的地址换掉。空表示用真实地址。
    std::vector<std::string> override_channel_urls;
    // 下载进度：(磁盘上已有的字节, 服务端声明的总长，0 表示没声明)。在下载线程上
    // 同步调用，实现必须尽快返回；续传时报的是含前缀的累计值，不会回到 0。可以为空。
    std::function<void(std::uint64_t received, std::uint64_t total)> on_progress;
};

// 按通道顺序把安装包下载并校验到 request.directory。
//
// 这个函数会阻塞，调用方必须在后台线程上跑。返回的 Result 里带着每次尝试的
// 记录，方便调用方在日志里回看到底是哪条通道、因为什么失败。
//
// 线程安全：只依赖配置里的代理设置，不在内部保存任何跨调用的状态。
Result Download(const Request &request);

// 通道地址：GitHub 官方 → 国内镜像。release_url 不是本仓库的 releases/tag 形式
// 时返回空。
std::vector<std::string> ChannelUrls(const std::string &release_url, const std::string &installer_name);

// 清单里的 installerSha256 是否合法：64 个小写十六进制字符。
bool IsSha256Hex(const std::string &text);

// 解析 206 响应的 Content-Range：`bytes 123-456/789`。start 是这段数据的起点，
// total 是整包长度，`*` 表示未知时 total 为 0。格式不合法返回 false。
bool ParseContentRange(const std::wstring &value, std::uint64_t &start, std::uint64_t &total);

// 这个版本号能不能参与安装包下载。只有正式版可以：MAJOR.MINOR.PATCH，带 v/V 前缀
// 也行，不允许任何预发布标签。nightly 与 dev 构建一律返回 false。
//
// 判定只看版本号本身，不看配置，因为通道是编译进去的事实，不是用户选项。
bool IsReleaseVersion(const std::string &version);

// 安装包文件名合法性：MetasequoiaIME_Setup_v<版本>.exe，大小写不敏感。
bool IsInstallerName(const std::string &name);

// 下载目录：系统临时目录下按进程号命名的子目录。装机级的数据目录是中等完整性、
// 对所有用户可写的，从那里拉起的 exe 在「校验完成」到「用户点 UAC」之间可能被同机
// 其他进程替换，所以安装包落在临时目录，再套一层进程唯一的子目录。
std::filesystem::path DefaultDirectory();

// 清掉目录里除 keep 之外的旧安装包与临时文件。
void PruneOldInstallers(const std::filesystem::path &directory, const std::string &keep_name);

// 重新核对文件的 SHA-256。下载目录与启动安装程序之间隔着用户点 UAC 的时间，
// 这段时间里文件可能被同机的其他进程换掉，所以启动前再算一次。
bool FileMatchesDigest(const std::filesystem::path &path, const std::string &expected_hex);

// 打开一个只允许读共享的句柄，并在句柄上核对 SHA-256。成功后句柄交给调用方：
// 持有期间其他进程拿不到写权限，改不了也删不掉。Inno Setup 的 setup.tmp 会在
// 向导运行期间反复回读 setup.exe，所以要一直拿到安装程序进程退出，见
// HoldInstallerUntilExit。打开或校验失败时 file 保持 INVALID_HANDLE_VALUE。
bool OpenVerifiedInstaller(const std::filesystem::path &path, const std::string &expected_hex, HANDLE &file);

// 接管只读句柄与安装程序进程句柄，在后台等进程退出后一起关闭。process 为空时
// 立即关闭 file。两个句柄的所有权都转给这个函数。
void HoldInstallerUntilExit(HANDLE file, HANDLE process);

// 当前运行程序自身是否带有有效 Authenticode 签名。正式版签名安装返回 true，此时
// 更新流程强制校验安装包签名并核对发布者主题，不允许清单用 signed=false 跳过校验。
bool CurrentExecutableRequiresSignature();

// 安装包的签名者能不能接替当前程序的签名者：主题相同，或两边都是正式版用过、将要用的发布者。
bool IsTrustedPublisherChange(const std::wstring &self_subject, const std::wstring &installer_subject);

// 核对安装包的 Authenticode 签名、信任链和发布者主题（当当前程序已签名时）。
// 传入已加读锁的 locked_file 时直接验证该句柄，避免校验与启动之间的路径替换。
SignatureCheck VerifyAuthenticode(const std::filesystem::path &path, HANDLE locked_file = INVALID_HANDLE_VALUE);

// 本次进程独占的安装包文件名：MetasequoiaIME_Setup_v0.11.1.exe.<pid>-<计数>.part。
// 每个下载任务用自己的临时名，两个实例各写各的文件，互不覆盖；谁先完成谁把它改名成
// 正式名字，另一个即使稍后写完，校验与改名也只是多走一遍，不会把好东西冲掉。
std::string PartFileName(const std::string &installer_name);
} // namespace native_settings::update_download
