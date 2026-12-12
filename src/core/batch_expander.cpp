#include "batch_expander.hpp"
#include "str_utils.hpp"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <unordered_set>

namespace turbodm::batch {

namespace {

constexpr size_t kMaxExpandedUrls = 5000;

struct WildcardMatch {
    size_t startPos = 0;
    size_t endPos = 0; // exclusive
    std::vector<std::string> values;
};

bool TryParseTokenAt(const std::string& s, size_t pos, WildcardMatch& out) {
    if (pos >= s.size() || s[pos] != '[') return false;
    size_t close = s.find(']', pos + 1);
    if (close == std::string::npos || close <= pos + 3) return false;
    std::string inner = s.substr(pos + 1, close - pos - 1);

    size_t dash = inner.find('-');
    if (dash == std::string::npos || dash == 0 || dash + 1 >= inner.size()) return false;

    std::string left = inner.substr(0, dash);
    std::string right = inner.substr(dash + 1);
    std::string stepStr;
    size_t colon = right.find(':');
    if (colon != std::string::npos) {
        stepStr = right.substr(colon + 1);
        right = right.substr(0, colon);
        if (stepStr.empty()) return false;
    }

    auto allDigits = [](const std::string& x) {
        return !x.empty() && std::all_of(x.begin(), x.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
    };

    if (allDigits(left) && allDigits(right) && (stepStr.empty() || allDigits(stepStr))) {
        int start = std::atoi(left.c_str());
        int end = std::atoi(right.c_str());
        int step = stepStr.empty() ? 1 : std::max(1, std::atoi(stepStr.c_str()));

        size_t padWidth = ((left.size() > 1 && left[0] == '0') || (right.size() > 1 && right[0] == '0'))
            ? std::max(left.size(), right.size())
            : 0;

        out.startPos = pos;
        out.endPos = close + 1;
        out.values.clear();

        auto fmtNum = [padWidth](int v) {
            std::string str = std::to_string(v);
            if (padWidth > str.size())
                str.insert(str.begin(), padWidth - str.size(), '0');
            return str;
        };

        if (start <= end) {
            for (int v = start; v <= end && out.values.size() < kMaxExpandedUrls; v += step)
                out.values.push_back(fmtNum(v));
        } else {
            for (int v = start; v >= end && out.values.size() < kMaxExpandedUrls; v -= step)
                out.values.push_back(fmtNum(v));
        }
        return !out.values.empty();
    }

    if (stepStr.empty() && left.size() == 1 && right.size() == 1 &&
        std::isalpha(static_cast<unsigned char>(left[0])) &&
        std::isalpha(static_cast<unsigned char>(right[0])) &&
        (std::isupper(static_cast<unsigned char>(left[0])) != 0) == (std::isupper(static_cast<unsigned char>(right[0])) != 0)) {
        char cs = left[0];
        char ce = right[0];
        out.startPos = pos;
        out.endPos = close + 1;
        out.values.clear();
        if (cs <= ce) {
            for (char c = cs; c <= ce; ++c) out.values.emplace_back(1, c);
        } else {
            for (char c = cs; c >= ce; --c) out.values.emplace_back(1, c);
        }
        return !out.values.empty();
    }

    return false;
}

bool ContainsWildcard(const std::string& s) {
    WildcardMatch m;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '[' && TryParseTokenAt(s, i, m)) return true;
    }
    return false;
}

} // namespace

std::vector<std::string> ExpandPattern(const std::string& rawPattern) {
    std::string pattern = str::Trim(rawPattern);
    if (pattern.empty()) return {};

    std::vector<std::string> results = { pattern };

    while (true) {
        WildcardMatch first;
        bool found = false;
        for (size_t i = 0; i < results[0].size(); ++i) {
            if (results[0][i] == '[' && TryParseTokenAt(results[0], i, first)) {
                found = true;
                break;
            }
        }
        if (!found) break;

        std::string token = results[0].substr(first.startPos, first.endPos - first.startPos);
        std::vector<std::string> next;
        next.reserve(std::min(kMaxExpandedUrls, results.size() * first.values.size()));

        for (const auto& cur : results) {
            size_t idx = cur.find(token);
            if (idx == std::string::npos) {
                next.push_back(cur);
                continue;
            }
            for (const auto& val : first.values) {
                next.push_back(cur.substr(0, idx) + val + cur.substr(idx + token.size()));
                if (next.size() >= kMaxExpandedUrls) break;
            }
            if (next.size() >= kMaxExpandedUrls) break;
        }
        results = std::move(next);
        if (results.size() >= kMaxExpandedUrls) break;
    }

    std::vector<std::string> dedup;
    dedup.reserve(results.size());
    std::unordered_set<std::string> seen;
    for (auto& r : results) {
        if (seen.insert(r).second) dedup.push_back(std::move(r));
    }
    return dedup;
}

std::vector<std::string> ParseUrlList(const std::string& rawText) {
    std::vector<std::string> out;
    std::unordered_set<std::string> seen;

    for (const auto& line : str::SplitLines(rawText)) {
        if (line.empty() || line[0] == '#') continue;
        if (ContainsWildcard(line)) {
            for (const auto& expanded : ExpandPattern(line)) {
                if (str::IsHttpUrl(expanded) && seen.insert(expanded).second)
                    out.push_back(expanded);
            }
        } else if (str::IsHttpUrl(line) && seen.insert(line).second) {
            out.push_back(line);
        }
    }
    return out;
}

} // namespace turbodm::batch
