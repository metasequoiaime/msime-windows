#include "lattice_model.h"
#include "msime_i18n/i18n.h"

namespace lattice_model
{

namespace
{

// 与 language-model/lock.json 的 output 一致。
const model_download::ModelSpec kSpec{
    kModelDirectoryName,
    metasequoia::assets::language_model,
    L"github.com",
    L"/metasequoiaime/chinese-ime-lm/releases/download/language-model-libime-20260629/sc.lm",
    34736327,
    "3588b3942c8fd62e1a6bd3bae8c7cadc0faf928c175b245224ed475862218387",
    "chinese-ime-lm language-model-libime-20260629",
    msime::i18n::tr(msime::i18n::StringId::backend_model_s_9de1baf7),
    "LGPL-2.1-or-later（Copyright (C) 2022~2026 CSSlayer）",
    msime::i18n::tr(msime::i18n::StringId::backend_model_s_7bcd49d2),
    msime::i18n::trw(msime::i18n::StringId::backend_model_s_853a145f),
    L"*.lm",
    msime::i18n::trw(msime::i18n::StringId::backend_model_s_1470cac4),
    true,
};

model_download::ModelDownloader &Downloader()
{
    static model_download::ModelDownloader downloader(kSpec);
    return downloader;
}

} // namespace

std::string SourceUrl()
{
    return Downloader().SourceUrl();
}

model_download::ModelStatus GetModelStatus()
{
    return Downloader().GetStatus();
}

bool VerifyModelFile(const std::filesystem::path &file, std::string &error)
{
    return Downloader().Verify(file, error);
}

bool StartDownload()
{
    return Downloader().StartDownload();
}

bool ImportModel(const std::filesystem::path &source)
{
    return Downloader().Import(source);
}

std::filesystem::path PromptForModelFile(HWND owner)
{
    return Downloader().PromptForFile(owner);
}

bool DeleteModel()
{
    return Downloader().Delete();
}

} // namespace lattice_model
