#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace turbodm::str {

std::wstring ToWide(const std::string& utf8);
std::string ToUtf8(const std::wstring& wide);

std::string Trim(const std::string& s);
std::string ToLowerAscii(const std::string& s);
bool EqualsIgnoreCase(const std::string& a, const std::string& b);
bool StartsWithIgnoreCase(const std::string& s, const std::string& prefix);
bool EndsWithIgnoreCase(const std::string& s, const std::string& suffix);
bool ContainsIgnoreCase(const std::string& haystack, const std::string& needle);

std::vector<std::string> Split(const std::string& s, char delim, bool skipEmpty = true);
std::vector<std::string> SplitLines(const std::string& s);

std::string UrlDecode(const std::string& s);
std::string HtmlEntityDecode(const std::string& s);

struct ParsedUrl {
    bool valid = false;
    bool isHttps = false;
    std::string scheme;
    std::string host;
    uint16_t port = 0;
    std::string pathAndQuery;
    std::string pathOnly;
};

ParsedUrl ParseHttpUrl(const std::string& url);
bool IsHttpUrl(const std::string& url);
std::string ResolveRelativeUrl(const std::string& baseUrl, const std::string& relOrAbs);

std::string PathCombineUtf8(const std::string& dir, const std::string& leaf);
std::string GetFileNameFromPath(const std::string& path);
std::string GetDirectoryFromPath(const std::string& path);
std::string GetExtensionLower(const std::string& fileName);
std::string GetFileNameWithoutExtension(const std::string& fileName);

std::string FormatNowIsoLocal();
std::string FormatNowTimeOnly();
std::string FormatNowCompactStamp();

} // namespace turbodm::str
