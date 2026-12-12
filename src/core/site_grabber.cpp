#include "site_grabber.hpp"
#include "category_classifier.hpp"
#include "http_client.hpp"
#include "str_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <deque>
#include <unordered_map>
#include <unordered_set>

namespace turbodm {

namespace {

std::unordered_set<std::string> ParseCustomExts(const std::string& csv) {
    std::unordered_set<std::string> out;
    for (auto part : str::Split(csv, ',', true)) {
        part = str::ToLowerAscii(str::Trim(part));
        if (part.empty()) continue;
        if (part[0] != '.') part.insert(part.begin(), '.');
        out.insert(part);
    }
    return out;
}

bool MatchesPreset(const std::string& ext, const std::string& tag, GrabberFilterPreset preset, const std::unordered_set<std::string>& custom) {
    if (preset == GrabberFilterPreset::All) return true;
    if (preset == GrabberFilterPreset::CustomExtensions)
        return !ext.empty() && custom.count(ext) > 0;

    static const std::unordered_set<std::string> kVideo = { ".mp4",".mkv",".webm",".avi",".mov",".flv",".wmv",".m3u8",".ts" };
    static const std::unordered_set<std::string> kAudio = { ".mp3",".flac",".wav",".aac",".ogg",".m4a",".opus" };
    static const std::unordered_set<std::string> kImages = { ".jpg",".jpeg",".png",".webp",".gif",".bmp",".svg" };
    static const std::unordered_set<std::string> kArchives = { ".zip",".rar",".7z",".tar",".gz",".xz",".iso" };
    static const std::unordered_set<std::string> kDocs = { ".pdf",".doc",".docx",".xls",".xlsx",".ppt",".pptx",".txt",".epub",".csv" };
    static const std::unordered_set<std::string> kProg = { ".exe",".msi",".msix",".apk",".dmg",".deb",".rpm" };

    if (preset == GrabberFilterPreset::Video && ext.empty() && (tag == "video" || tag == "source" || tag == "media")) return true;
    if (preset == GrabberFilterPreset::Audio && ext.empty() && tag == "audio") return true;

    const std::unordered_set<std::string>* target = nullptr;
    switch (preset) {
    case GrabberFilterPreset::Video: target = &kVideo; break;
    case GrabberFilterPreset::Audio: target = &kAudio; break;
    case GrabberFilterPreset::Images: target = &kImages; break;
    case GrabberFilterPreset::Archives: target = &kArchives; break;
    case GrabberFilterPreset::Documents: target = &kDocs; break;
    case GrabberFilterPreset::Programs: target = &kProg; break;
    default: break;
    }
    return target && !ext.empty() && target->count(ext) > 0;
}

void AddCandidate(
    const std::string& url,
    const std::string& tag,
    std::vector<GrabbedLinkItem>& list,
    std::unordered_set<std::string>& seenUrls,
    GrabberFilterPreset preset,
    const std::unordered_set<std::string>& custom) {

    std::string lowerUrl = str::ToLowerAscii(url);
    if (seenUrls.count(lowerUrl)) return;
    auto parsed = str::ParseHttpUrl(url);
    if (!parsed.valid) return;

    auto parts = str::Split(parsed.pathOnly, '/', true);
    std::string seg = parts.empty() ? "" : str::UrlDecode(parts.back());
    std::string ext = str::GetExtensionLower(seg);

    if (!MatchesPreset(ext, tag, preset, custom)) return;

    seenUrls.insert(lowerUrl);
    GrabbedLinkItem item;
    item.url = url;
    item.fileName = seg.empty() ? "index.html" : classify::SanitizeFileName(seg);
    item.extension = ext;
    item.category = classify::Classify(item.fileName);
    item.sourceTag = tag;
    item.isSelected = !ext.empty() || tag == "video" || tag == "audio" || tag == "source" || tag == "media";
    list.push_back(std::move(item));
}

bool LooksLikeHtmlPage(const std::string& url) {
    auto p = str::ParseHttpUrl(url);
    if (!p.valid) return false;
    std::string ext = str::GetExtensionLower(p.pathOnly);
    return ext.empty() || ext == ".html" || ext == ".htm" || ext == ".php" || ext == ".asp" || ext == ".aspx";
}

} // namespace

std::vector<std::pair<std::string, std::string>> SiteGrabberService::ExtractUrlsFromHtml(
    const std::string& html,
    const std::string& baseUrl) {

    std::vector<std::pair<std::string, std::string>> results;
    std::unordered_set<std::string> seen;

    auto tryAdd = [&](std::string raw, const std::string& tag) {
        raw = str::Trim(str::HtmlEntityDecode(raw));
        if (raw.empty() || raw[0] == '#') return;
        if (str::StartsWithIgnoreCase(raw, "javascript:") ||
            str::StartsWithIgnoreCase(raw, "mailto:") ||
            str::StartsWithIgnoreCase(raw, "data:"))
            return;

        std::string resolved = str::ResolveRelativeUrl(baseUrl, raw);
        auto p = str::ParseHttpUrl(resolved);
        if (!p.valid) return;

        // Strip fragment, keep query trimmed cleanly or path? Keep full URL without fragment!
        auto q = resolved.find('#');
        if (q != std::string::npos) resolved.resize(q);
        std::string key = str::ToLowerAscii(resolved);
        if (seen.insert(key).second) {
            results.emplace_back(std::move(resolved), tag);
        }
    };

    std::string lowerHtml = str::ToLowerAscii(html);
    static const char* kAttrs[] = { "href=", "src=", "data-src=", "poster=" };
    for (const char* attr : kAttrs) {
        size_t pos = 0;
        size_t attrLen = std::strlen(attr);
        while ((pos = lowerHtml.find(attr, pos)) != std::string::npos) {
            // Find enclosing tag name backwards
            std::string tag = "link";
            size_t lt = lowerHtml.rfind('<', pos);
            if (lt != std::string::npos && pos - lt < 512) {
                size_t tstart = lt + 1;
                while (tstart < pos && std::isspace(static_cast<unsigned char>(lowerHtml[tstart]))) ++tstart;
                size_t tend = tstart;
                while (tend < pos && (std::isalnum(static_cast<unsigned char>(lowerHtml[tend])) || lowerHtml[tend] == '-')) ++tend;
                if (tend > tstart) tag = lowerHtml.substr(tstart, tend - tstart);
            }

            size_t vstart = pos + attrLen;
            while (vstart < html.size() && std::isspace(static_cast<unsigned char>(html[vstart]))) ++vstart;
            if (vstart >= html.size()) break;

            char quote = html[vstart];
            std::string val;
            if (quote == '"' || quote == '\'') {
                size_t vend = html.find(quote, vstart + 1);
                if (vend != std::string::npos) {
                    val = html.substr(vstart + 1, vend - vstart - 1);
                    pos = vend + 1;
                } else {
                    pos = vstart + 1;
                }
            } else {
                size_t vend = vstart;
                while (vend < html.size() && !std::isspace(static_cast<unsigned char>(html[vend])) && html[vend] != '>')
                    ++vend;
                val = html.substr(vstart, vend - vstart);
                pos = vend;
            }
            tryAdd(val, tag);
        }
    }

    // Parse srcset="url1 1x, url2 2x"
    size_t pos = 0;
    while ((pos = lowerHtml.find("srcset=", pos)) != std::string::npos) {
        size_t vstart = pos + 7;
        if (vstart < html.size() && (html[vstart] == '"' || html[vstart] == '\'')) {
            char q = html[vstart];
            size_t vend = html.find(q, vstart + 1);
            if (vend != std::string::npos) {
                std::string block = html.substr(vstart + 1, vend - vstart - 1);
                for (const auto& entry : str::Split(block, ',', true)) {
                    auto tokens = str::Split(str::Trim(entry), ' ', true);
                    if (!tokens.empty()) tryAdd(tokens[0], "img");
                }
                pos = vend + 1;
                continue;
            }
        }
        ++pos;
    }

    // Raw media URLs in scripts/JSON
    pos = 0;
    while ((pos = lowerHtml.find("http", pos)) != std::string::npos) {
        if (lowerHtml.compare(pos, 7, "http://") == 0 || lowerHtml.compare(pos, 8, "https://") == 0) {
            size_t end = pos + 7;
            while (end < html.size()) {
                unsigned char c = static_cast<unsigned char>(html[end]);
                if (c <= ' ' || c == '"' || c == '\'' || c == '<' || c == '>' || c == '\\' || c == ')' || c == ']')
                    break;
                ++end;
            }
            std::string cand = html.substr(pos, end - pos);
            std::string ext = str::GetExtensionLower(str::ParseHttpUrl(cand).pathOnly);
            if (ext == ".mp4" || ext == ".m3u8" || ext == ".mp3" || ext == ".mkv" ||
                ext == ".webm" || ext == ".zip" || ext == ".pdf") {
                tryAdd(cand, "media");
            }
            pos = end;
        } else {
            ++pos;
        }
    }

    return results;
}

std::vector<GrabbedLinkItem> SiteGrabberService::FilterLinks(
    const std::vector<std::string>& rawUrls,
    GrabberFilterPreset preset,
    const std::string& customExtensionsCsv) {

    auto custom = ParseCustomExts(customExtensionsCsv);
    std::vector<GrabbedLinkItem> list;
    std::unordered_set<std::string> seen;
    for (const auto& u : rawUrls)
        AddCandidate(u, "browser", list, seen, preset, custom);
    return list;
}

std::vector<GrabbedLinkItem> SiteGrabberService::Grab(
    const std::string& startUrl,
    const AppSettings& settings,
    GrabberFilterPreset preset,
    const std::string& customExtensionsCsv,
    int maxDepth,
    bool sameDomainOnly,
    bool probeSizes,
    const std::function<void(const std::string&)>& progress,
    const std::atomic<bool>* cancelPtr) {

    std::atomic<bool> dummy{ false };
    const auto& cancel = cancelPtr ? *cancelPtr : dummy;
    auto rootParsed = str::ParseHttpUrl(startUrl);
    if (!rootParsed.valid) return {};

    maxDepth = std::clamp(maxDepth, 0, 2);
    auto custom = ParseCustomExts(customExtensionsCsv);

    std::unordered_set<std::string> visitedPages;
    std::vector<GrabbedLinkItem> discovered;
    std::unordered_set<std::string> seenUrls;
    std::deque<std::pair<std::string, int>> queue;
    queue.emplace_back(startUrl, 0);

    while (!queue.empty() && !cancel.load()) {
        auto [pageUrl, depth] = queue.front();
        queue.pop_front();

        std::string pageKey = str::ToLowerAscii(pageUrl);
        if (!visitedPages.insert(pageKey).second || visitedPages.size() > 25)
            continue;

        if (progress) progress("Taraniyor (" + std::to_string(visitedPages.size()) + "): " + pageUrl);

        http::HttpRequest req;
        req.method = "GET";
        req.url = pageUrl;
        req.userAgent = settings.customUserAgent;
        req.timeoutSeconds = 20;
        auto resp = http::Execute(req, settings, cancel);
        if (!resp.success) continue;

        std::string ct = str::ToLowerAscii(resp.contentType);
        if (ct.find("html") == std::string::npos && ct.find("xml") == std::string::npos && ct.find("text") == std::string::npos) {
            AddCandidate(pageUrl, "direct", discovered, seenUrls, preset, custom);
            continue;
        }

        auto extracted = ExtractUrlsFromHtml(resp.body, resp.finalUrl.empty() ? pageUrl : resp.finalUrl);
        for (const auto& [url, tag] : extracted) {
            auto tp = str::ParseHttpUrl(url);
            if (!tp.valid) continue;
            if (sameDomainOnly && !str::EqualsIgnoreCase(tp.host, rootParsed.host)) continue;

            AddCandidate(url, tag, discovered, seenUrls, preset, custom);

            if (depth < maxDepth && tag == "a" && LooksLikeHtmlPage(url) &&
                str::EqualsIgnoreCase(tp.host, rootParsed.host)) {
                queue.emplace_back(url, depth + 1);
            }
        }
    }

    if (probeSizes && !discovered.empty() && !cancel.load()) {
        if (progress) progress("Dosya boyutlari sorgulaniyor (" + std::to_string(discovered.size()) + ")...");
        size_t lim = std::min<size_t>(100, discovered.size());
        for (size_t i = 0; i < lim && !cancel.load(); ++i) {
            http::HttpRequest req;
            req.method = "HEAD";
            req.url = discovered[i].url;
            req.userAgent = settings.customUserAgent;
            req.timeoutSeconds = 10;
            auto resp = http::Execute(req, settings, cancel);
            if (resp.success && resp.contentLength >= 0)
                discovered[i].sizeBytes = resp.contentLength;
        }
    }

    return discovered;
}

} // namespace turbodm
