#pragma once

#include "input_session.h"
#include <memory>
#include <string>

std::shared_ptr<IInputSession> CreateInputSessionFromConfig();
std::shared_ptr<IInputSession> CreateTemporaryInputSession(SchemeType scheme);
std::string DescribeConfiguredInputSessionBackendFromConfig();
std::string DescribeEffectiveInputSessionBackendFromConfig();
