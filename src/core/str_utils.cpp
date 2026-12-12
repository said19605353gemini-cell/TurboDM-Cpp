#include "str_utils.hpp"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <ctime>

namespace turbodm::str {

std::wstring ToWide(const std::string& utf8) {
    if (utf8.empty()) return {};
    int needed = MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (needed <= 0) return {};
    std::wstring out(needed, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), needed);
    return out;
}

std::string ToUtf8(const std::wstring& wide) {
    if (wide.empty()) return {};
    int needed = WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), nullptr, 0, nullptr, nullptr);
    if (needed <= 0) return {};
    std::string out(needed, '\0');
    WideCharToMultiByte(CP_UTF8, 0, wide.data(), static_cast<int>(wide.size()), out.data(), needed, nullptr, nullptr);
    return out;
}

std::string Trim(const std::string& s) {
    size_t i = 0;
    while (i < s.size() && static_cast<unsigned char>(s[i]) <= ' ') ++i;
    size_t j = s.size();
    while (j > i && static_cast<unsigned char>(s[j - 1]) <= ' ') --j;
    return s.substr(i, j - i);
}

std::string ToLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }
    return out;
}

bool EqualsIgnoreCase(const std::string& a, const std::string& b) {
    if (a.size() != b.size()) return false;
    for (size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i])))
            return false;
    }
    return true;
}

bool StartsWithIgnoreCase(const std::string& s, const std::string& prefix) {
    if (s.size() < prefix.size()) return false;
    return EqualsIgnoreCase(s.substr(0, prefix.size()), prefix);
}

bool EndsWithIgnoreCase(const std::string& s, const std::string& suffix) {
    if (s.size() < suffix.size()) return false;
    return EqualsIgnoreCase(s.substr(s.size() - suffix.size()), suffix);
}

bool ContainsIgnoreCase(const std::string& haystack, const std::string& needle) {
    if (needle.empty()) return true;
    return ToLowerAscii(haystack).find(ToLowerAscii(needle)) != std::string::npos;
}

std::vector<std::string> Split(const std::string& s, char delim, bool skipEmpty) {
    std::vector<std::string> out;
    size_t start = 0;
    while (start <= s.size()) {
        size_t pos = s.find(delim, start);
        std::string part = (pos == std::string::npos) ? s.substr(start) : s.substr(start, pos - start);
        if (!skipEmpty || !part.empty()) out.push_back(std::move(part));
        if (pos == std::string::npos) break;
        start = pos + 1;
    }
    return out;
}

std::vector<std::string> SplitLines(const std::string& s) {
    std::vector<std::string> out;
    size_t i = 0;
    while (i < s.size()) {
        size_t j = s.find_first_of("\r\n", i);
        std::string line = (j == std::string::npos) ? s.substr(i) : s.substr(i, j - i);
        line = Trim(line);
        if (!line.empty()) out.push_back(std::move(line));
        if (j == std::string::npos) break;
        i = j + 1;
    }
    return out;
}

std::string UrlDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size() &&
            std::isxdigit(static_cast<unsigned char>(s[i + 1])) &&
            std::isxdigit(static_cast<unsigned char>(s[i + 2]))) {
            unsigned int val = 0;
            std::sscanf(s.substr(i + 1, 2).c_str(), "%2x", &val);
            out.push_back(static_cast<char>(val));
            i += 2;
        } else {
            out.push_back(s[i]);
        }
    }
    return out;
}

std::string HtmlEntityDecode(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '&') {
            auto semi = s.find(';', i + 1);
            if (semi != std::string::npos && semi - i <= 10) {
                std::string ent = s.substr(i + 1, semi - i - 1);
                if (ent == "amp") { out.push_back('&'); i = semi; continue; }
                if (ent == "lt") { out.push_back('<'); i = semi; continue; }
                if (ent == "gt") { out.push_back('>'); i = semi; continue; }
                if (ent == "quot") { out.push_back('"'); i = semi; continue; }
                if (ent == "apos" || ent == "#39") { out.push_back('\''); i = semi; continue; }
                if (ent == "nbsp") { out.push_back(' '); i = semi; continue; }
                if (!ent.empty() && ent[0] == '#') {
                    int cp = 0;
                    if (ent.size() > 1 && (ent[1] == 'x' || ent[1] == 'X'))
                        cp = std::strtol(ent.c_str() + 2, nullptr, 16);
                    else
                        cp = std::strtol(ent.c_str() + 1, nullptr, 10);
                    if (cp > 0 && cp < 128) {
                        out.push_back(static_cast<char>(cp));
                        i = semi;
                        continue;
                    }
                }
            }
        }
        out.push_back(s[i]);
    }
    return out;
}

ParsedUrl ParseHttpUrl(const std::string& rawUrl) {
    ParsedUrl p;
    std::string u = Trim(rawUrl);
    auto schemeEnd = u.find("://");
    if (schemeEnd == std::string::npos) return p;

    p.scheme = ToLowerAscii(u.substr(0, schemeEnd));
    if (p.scheme != "http" && p.scheme != "https") return p;
    p.isHttps = (p.scheme == "https");

    size_t authStart = schemeEnd + 3;
    auto slashPos = u.find_first_of("/?#", authStart);
    std::string authority = (slashPos == std::string::npos) ? u.substr(authStart) : u.substr(authStart, slashPos - authStart);
    p.pathAndQuery = (slashPos == std::string::npos) ? "/" : u.substr(slashPos);
    if (p.pathAndQuery.empty()) p.pathAndQuery = "/";
    if (p.pathAndQuery[0] != '/') p.pathAndQuery = "/" + p.pathAndQuery;

    // Drop fragment (#...)
    auto hashPos = p.pathAndQuery.find('#');
    if (hashPos != std::string::npos)
        p.pathAndQuery.resize(hashPos);

    auto qPos = p.pathAndQuery.find('?');
    p.pathOnly = (qPos == std::string::npos) ? p.pathAndQuery : p.pathAndQuery.substr(0, qPos);

    // Strip userinfo if present
    auto atPos = authority.rfind('@');
    if (atPos != std::string::npos)
        authority = authority.substr(atPos + 1);

    if (authority.empty()) return p;

    if (authority.front() == '[') {
        auto closeBracket = authority.find(']');
        if (closeBracket == std::string::npos) return p;
        p.host = authority.substr(1, closeBracket - 1);
        if (closeBracket + 1 < authority.size() && authority[closeBracket + 1] == ':') {
            int portVal = std::atoi(authority.c_str() + closeBracket + 2);
            if (portVal <= 0 || portVal > 65535) return p;
            p.port = static_cast<uint16_t>(portVal);
        } else {
            p.port = p.isHttps ? 443 : 80;
        }
    } else {
        auto colon = authority.rfind(':');
        if (colon != std::string::npos) {
            p.host = authority.substr(0, colon);
            int portVal = std::atoi(authority.c_str() + colon + 1);
            if (portVal <= 0 || portVal > 65535) return p;
            p.port = static_cast<uint16_t>(portVal);
        } else {
            p.host = authority;
            p.port = p.isHttps ? 443 : 80;
        }
    }

    p.host = ToLowerAscii(p.host);
    p.valid = !p.host.empty();
    return p;
}

bool IsHttpUrl(const std::string& url) {
    return ParseHttpUrl(url).valid;
}

static std::string FormatOrigin(const ParsedUrl& base) {
    bool defPort = (base.isHttps && base.port == 443) || (!base.isHttps && base.port == 80);
    std::string hostStr = (base.host.find(':') != std::string::npos) ? ("[" + base.host + "]") : base.host;
    if (defPort)
        return base.scheme + "://" + hostStr;
    return base.scheme + "://" + hostStr + ":" + std::to_string(base.port);
}

std::string ResolveRelativeUrl(const std::string& baseUrl, const std::string& relOrAbs) {
    std::string r = Trim(relOrAbs);
    if (r.empty()) return baseUrl;
    if (StartsWithIgnoreCase(r, "http://") || StartsWithIgnoreCase(r, "https://"))
        return r;

    auto base = ParseHttpUrl(baseUrl);
    if (!base.valid) return r;

    if (r.size() >= 2 && r[0] == '/' && r[1] == '/') {
        return base.scheme + ":" + r;
    }

    std::string origin = FormatOrigin(base);
    if (r[0] == '/') {
        return origin + r;
    }
    if (r[0] == '?') {
        return origin + base.pathOnly + r;
    }

    std::string dir = base.pathOnly;
    auto lastSlash = dir.rfind('/');
    if (lastSlash == std::string::npos) dir = "/";
    else dir = dir.substr(0, lastSlash + 1);

    std::string combined = dir + r;
    // Strip query temporarily for dot-segment normalization
    std::string query;
    auto qPos = combined.find('?');
    if (qPos != std::string::npos) {
        query = combined.substr(qPos);
        combined.resize(qPos);
    }

    std::vector<std::string> stack;
    for (const auto& seg : Split(combined, '/', true)) {
        if (seg == ".") continue;
        if (seg == "..") {
            if (!stack.empty()) stack.pop_back();
        } else {
            stack.push_back(seg);
        }
    }

    std::string norm = "/";
    for (size_t i = 0; i < stack.size(); ++i) {
        if (i > 0) norm.push_back('/');
        norm += stack[i];
    }
    if (!combined.empty() && combined.back() == '/' && norm.back() != '/')
        norm.push_back('/');

    return origin + norm + query;
}

std::string PathCombineUtf8(const std::string& dir, const std::string& leaf) {
    if (dir.empty()) return leaf;
    if (leaf.empty()) return dir;
    std::string d = dir;
    while (!d.empty() && (d.back() == '\\' || d.back() == '/'))
        d.pop_back();
    std::string l = leaf;
    while (!l.empty() && (l.front() == '\\' || l.front() == '/'))
        l.erase(l.begin());
    return d + "\\" + l;
}

std::string GetFileNameFromPath(const std::string& path) {
    auto pos = path.find_last_of("\\/");
    return pos == std::string::npos ? path : path.substr(pos + 1);
}

std::string GetDirectoryFromPath(const std::string& path) {
    auto pos = path.find_last_of("\\/");
    return pos == std::string::npos ? "" : path.substr(0, pos);
}

std::string GetExtensionLower(const std::string& fileName) {
    std::string fn = GetFileNameFromPath(fileName);
    auto dot = fn.rfind('.');
    if (dot == std::string::npos || dot == 0) return {};
    return ToLowerAscii(fn.substr(dot));
}

std::string GetFileNameWithoutExtension(const std::string& fileName) {
    std::string fn = GetFileNameFromPath(fileName);
    auto dot = fn.rfind('.');
    return dot == std::string::npos ? fn : fn.substr(0, dot);
}

std::string FormatNowIsoLocal() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[64]{};
    std::snprintf(buf, sizeof(buf), "%04u-%02u-%02u %02u:%02u:%02u.%03u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::string FormatNowTimeOnly() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u.%03u",
        st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
    return buf;
}

std::string FormatNowCompactStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    char buf[32]{};
    std::snprintf(buf, sizeof(buf), "%04u%02u%02u_%02u%02u%02u",
        st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond);
    return buf;
}

} // namespace turbodm::str
