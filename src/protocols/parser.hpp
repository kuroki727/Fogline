#pragma once
#include "protocols/vless.hpp"

namespace fogline {
std::expected<Profile, QString> parseProfile(const QString &input);
}
