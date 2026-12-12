#pragma once

#include "models.hpp"
#include <atomic>
#include <functional>
#include <string>
#include <vector>

namespace turbodm {

enum class GrabberFilterPreset {
    All = 0,
    Video,
    Audio,
    Images,
    Archives,
    Documents,
    Programs,
    CustomExtensions
};

struct GrabbedLinkItem {
    bool isSelected = true;
    std::string url;
    std::string fileName;
    DownloadCategory category = DownloadCategory::Other;
    std::string extension;
    int64_t sizeBytes = -1;
    std::string sourceTag = "link";
};

class SiteGrabberService {
public:
    static std::vector<std::pair<std::string, std::string>> ExtractUrlsFromHtml(
        const std::string& html,
        const std::string& baseUrl);

    static std::vector<GrabbedLinkItem> FilterLinks(
        const std::vector<std::string>& rawUrls,
        GrabberFilterPreset preset,
        const std::string& customExtensionsCsv = "");

    static std::vector<GrabbedLinkItem> Grab(
        const std::string& startUrl,
        const AppSettings& settings,
        GrabberFilterPreset preset = GrabberFilterPreset::All,
        const std::string& customExtensionsCsv = "",
        int maxDepth = 0,
        bool sameDomainOnly = true,
        bool probeSizes = false,
        const std::function<void(const std::string&)>& progress = nullptr,
        const std::atomic<bool>* cancel = nullptr);
};

} // namespace turbodm
