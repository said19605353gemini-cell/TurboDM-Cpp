#pragma once

#include <string>
#include <vector>

namespace turbodm::batch {

std::vector<std::string> ExpandPattern(const std::string& pattern);
std::vector<std::string> ParseUrlList(const std::string& rawText);

} // namespace turbodm::batch
