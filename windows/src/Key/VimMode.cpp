#include "VimMode.h"
#include "../../../engine/contracts/vim_mode_apps.h"

bool VimMode::EnabledForProcess(const std::string &configToml, const std::string &processName)
{
    return FanyImeVimModeApps::Lists(FanyImeVimModeApps::Parse(configToml), processName);
}
