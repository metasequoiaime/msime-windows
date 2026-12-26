// [sync] 段：用户数据同步的目标与开关。默认关闭；密码与密钥按 IsCredentialKey 走 DPAPI 加密。
#include "config/ime_config_internal.h"

#include <set>
#include <string>

using namespace ime_config_detail;

SyncConfig GetConfiguredSync()
{
    return CurrentImeSettings()->sync;
}

bool SetConfiguredSyncBool(const std::string &key, bool value)
{
    if (key != "enabled" && key != "include_models" && key != "s3_path_style")
        return false;
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("sync", key, value ? "true" : "false"))
            return false;
        if (key == "enabled")
            settings.sync.enabled = value;
        else if (key == "include_models")
            settings.sync.include_models = value;
        else
            settings.sync.s3_path_style = value;
        return true;
    });
}

bool SetConfiguredSyncInt(const std::string &key, int value)
{
    if (key == "auto_upload_minutes")
    {
        // 0 表示只在设置页手动触发；上限一天一次到每小时一次都算合理，超过 1440 按 1440 处理。
        if (value < 0 || value > 1440)
            return false;
    }
    else if (key == "keep_snapshots")
    {
        if (value < 1 || value > 20)
            return false;
    }
    else
    {
        return false;
    }
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("sync", key, std::to_string(value)))
            return false;
        if (key == "auto_upload_minutes")
            settings.sync.auto_upload_minutes = value;
        else
            settings.sync.keep_snapshots = value;
        return true;
    });
}

bool SetConfiguredSyncString(const std::string &key, const std::string &value)
{
    static const std::set<std::string> kKeys = {"backend",       "webdav_url",   "webdav_username", "webdav_password",
                                                "s3_endpoint",   "s3_region",    "s3_bucket",       "s3_prefix",
                                                "s3_access_key", "s3_secret_key"};
    if (kKeys.count(key) == 0)
        return false;
    if (key == "backend" && value != "off" && value != "webdav" && value != "s3")
        return false;
    // 地址必须是 http/https 的绝对地址，空串表示未填写。协议在这里就挡掉，免得
    // file:// 之类的值一路走到传输层才失败。
    if ((key == "webdav_url" || key == "s3_endpoint") && !value.empty())
    {
        if (value.rfind("https://", 0) != 0 && value.rfind("http://", 0) != 0)
            return false;
    }
    return EditImeSettings([&](ImeSettings &settings) {
        if (!WriteConfiguredValue("sync", key, EscapeTomlBasicString(value)))
            return false;
        if (key == "backend")
            settings.sync.backend = value;
        else if (key == "webdav_url")
            settings.sync.webdav_url = value;
        else if (key == "webdav_username")
            settings.sync.webdav_username = value;
        else if (key == "webdav_password")
            settings.sync.webdav_password = value;
        else if (key == "s3_endpoint")
            settings.sync.s3_endpoint = value;
        else if (key == "s3_region")
            settings.sync.s3_region = value.empty() ? "us-east-1" : value; // 与加载时的归一化一致，空 region 签不出名
        else if (key == "s3_bucket")
            settings.sync.s3_bucket = value;
        else if (key == "s3_prefix")
            settings.sync.s3_prefix = value;
        else if (key == "s3_access_key")
            settings.sync.s3_access_key = value;
        else if (key == "s3_secret_key")
            settings.sync.s3_secret_key = value;
        return true;
    });
}
