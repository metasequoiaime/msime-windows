#pragma once

#include "settings/native/native_settings_pages.h"

#include <memory>
#include <string>

namespace native_settings
{
VisualPtr MakeDateTimeFormatField(PageContext &context, const std::string &path, const std::string &category);
} // namespace native_settings
