#include "category_classifier.hpp"
#include "str_utils.hpp"

#include <windows.h>
#include <cstdio>
#include <unordered_map>

namespace turbodm::classify {

DownloadCategory Classify(const std::string& fileName, const std::string& contentType) {
    static const std::unordered_map<std::string, DownloadCategory> extMap = {
        {".zip", DownloadCategory::Compressed}, {".rar", DownloadCategory::Compressed},
        {".7z", DownloadCategory::Compressed},  {".tar", DownloadCategory::Compressed},
        {".gz", DownloadCategory::Compressed},  {".bz2", DownloadCategory::Compressed},
        {".xz", DownloadCategory::Compressed},  {".zst", DownloadCategory::Compressed},
        {".iso", DownloadCategory::Compressed}, {".cab", DownloadCategory::Compressed},

        {".pdf", DownloadCategory::Documents},  {".doc", DownloadCategory::Documents},
        {".docx", DownloadCategory::Documents}, {".xls", DownloadCategory::Documents},
        {".xlsx", DownloadCategory::Documents}, {".ppt", DownloadCategory::Documents},
        {".pptx", DownloadCategory::Documents}, {".txt", DownloadCategory::Documents},
        {".rtf", DownloadCategory::Documents},  {".csv", DownloadCategory::Documents},
        {".epub", DownloadCategory::Documents}, {".md", DownloadCategory::Documents},
        {".odt", DownloadCategory::Documents},

        {".mp3", DownloadCategory::Music},      {".flac", DownloadCategory::Music},
        {".wav", DownloadCategory::Music},      {".aac", DownloadCategory::Music},
        {".ogg", DownloadCategory::Music},      {".m4a", DownloadCategory::Music},
        {".wma", DownloadCategory::Music},      {".opus", DownloadCategory::Music},

        {".exe", DownloadCategory::Programs},   {".msi", DownloadCategory::Programs},
        {".msix", DownloadCategory::Programs},  {".apk", DownloadCategory::Programs},
        {".appx", DownloadCategory::Programs},  {".bat", DownloadCategory::Programs},
        {".ps1", DownloadCategory::Programs},   {".dmg", DownloadCategory::Programs},
        {".deb", DownloadCategory::Programs},   {".rpm", DownloadCategory::Programs},

        {".mp4", DownloadCategory::Video},      {".mkv", DownloadCategory::Video},
        {".avi", DownloadCategory::Video},      {".webm", DownloadCategory::Video},
        {".mov", DownloadCategory::Video},      {".flv", DownloadCategory::Video},
        {".wmv", DownloadCategory::Video},      {".m4v", DownloadCategory::Video},
        {".m3u8", DownloadCategory::Video},     {".ts", DownloadCategory::Video}
    };

    std::string ext = str::GetExtensionLower(fileName);
    if (!ext.empty()) {
        if (auto it = extMap.find(ext); it != extMap.end())
            return it->second;
    }

    if (!contentType.empty()) {
        std::string mime = str::ToLowerAscii(str::Trim(contentType.substr(0, contentType.find(';'))));
        if (str::StartsWithIgnoreCase(mime, "video/") ||
            mime == "application/vnd.apple.mpegurl" ||
            mime == "application/x-mpegurl") {
            return DownloadCategory::Video;
        }
        if (str::StartsWithIgnoreCase(mime, "audio/"))
            return DownloadCategory::Music;
        std::string mappedExt = GetExtensionForMime(mime);
        if (!mappedExt.empty()) {
            if (auto it = extMap.find(mappedExt); it != extMap.end())
                return it->second;
        }
    }

    return DownloadCategory::Other;
}

std::string GetExtensionForMime(const std::string& contentType) {
    static const std::unordered_map<std::string, std::string> mimeMap = {
        {"application/zip", ".zip"},
        {"application/x-zip-compressed", ".zip"},
        {"application/x-rar-compressed", ".rar"},
        {"application/vnd.rar", ".rar"},
        {"application/x-7z-compressed", ".7z"},
        {"application/gzip", ".gz"},
        {"application/x-tar", ".tar"},
        {"application/pdf", ".pdf"},
        {"application/msword", ".doc"},
        {"application/vnd.openxmlformats-officedocument.wordprocessingml.document", ".docx"},
        {"application/vnd.ms-excel", ".xls"},
        {"application/vnd.openxmlformats-officedocument.spreadsheetml.sheet", ".xlsx"},
        {"application/vnd.ms-powerpoint", ".ppt"},
        {"application/vnd.openxmlformats-officedocument.presentationml.presentation", ".pptx"},
        {"application/vnd.android.package-archive", ".apk"},
        {"application/x-msdownload", ".exe"},
        {"application/octet-stream", ".bin"},
        {"video/mp4", ".mp4"},
        {"video/x-matroska", ".mkv"},
        {"video/webm", ".webm"},
        {"video/quicktime", ".mov"},
        {"video/x-msvideo", ".avi"},
        {"application/vnd.apple.mpegurl", ".m3u8"},
        {"application/x-mpegurl", ".m3u8"},
        {"audio/mpeg", ".mp3"},
        {"audio/flac", ".flac"},
        {"audio/wav", ".wav"},
        {"audio/aac", ".aac"},
        {"audio/ogg", ".ogg"},
        {"image/jpeg", ".jpg"},
        {"image/png", ".png"},
        {"image/webp", ".webp"},
        {"image/gif", ".gif"},
        {"text/plain", ".txt"},
        {"text/html", ".html"},
        {"application/json", ".json"}
    };
    if (contentType.empty()) return "";
    std::string mime = str::ToLowerAscii(str::Trim(contentType.substr(0, contentType.find(';'))));
    auto it = mimeMap.find(mime);
    return it == mimeMap.end() ? "" : it->second;
}

std::string SanitizeFileName(const std::string& name) {
    std::string s = str::Trim(name);
    if (s.empty()) return "download.bin";

    std::string cleaned;
    cleaned.reserve(s.size());
    for (unsigned char c : s) {
        if (c < 32 || c == '<' || c == '>' || c == ':' || c == '"' ||
            c == '/' || c == '\\' || c == '|' || c == '?' || c == '*') {
            cleaned.push_back('_');
        } else {
            cleaned.push_back(static_cast<char>(c));
        }
    }

    while (!cleaned.empty() && (cleaned.front() == '.' || cleaned.front() == ' '))
        cleaned.erase(cleaned.begin());
    while (!cleaned.empty() && (cleaned.back() == '.' || cleaned.back() == ' '))
        cleaned.pop_back();

    return cleaned.empty() ? "download.bin" : cleaned;
}

std::string MakeUniqueFilePath(const std::string& directory, const std::string& fileName) {
    std::string cleanName = SanitizeFileName(fileName);
    std::string candidate = str::PathCombineUtf8(directory, cleanName);
    if (GetFileAttributesW(str::ToWide(candidate).c_str()) == INVALID_FILE_ATTRIBUTES)
        return candidate;

    std::string stem = str::GetFileNameWithoutExtension(cleanName);
    std::string ext = str::GetExtensionLower(cleanName);
    if (ext.empty() && cleanName.find('.') != std::string::npos) {
        ext = cleanName.substr(cleanName.rfind('.'));
    }

    for (int i = 1; i < 10000; ++i) {
        std::string next = str::PathCombineUtf8(directory, stem + " (" + std::to_string(i) + ")" + ext);
        if (GetFileAttributesW(str::ToWide(next).c_str()) == INVALID_FILE_ATTRIBUTES)
            return next;
    }
    return candidate;
}

std::string FormatBytes(int64_t bytes) {
    if (bytes < 0) return "--";
    static constexpr const char* kUnits[] = { "B", "KB", "MB", "GB", "TB" };
    double val = static_cast<double>(bytes);
    int idx = 0;
    while (val >= 1024.0 && idx < 4) {
        val /= 1024.0;
        ++idx;
    }
    char buf[64]{};
    if (idx == 0) std::snprintf(buf, sizeof(buf), "%lld B", static_cast<long long>(bytes));
    else if (idx == 1) std::snprintf(buf, sizeof(buf), "%.1f KB", val);
    else std::snprintf(buf, sizeof(buf), "%.2f %s", val, kUnits[idx]);
    return buf;
}

std::string FormatSpeed(double bytesPerSec) {
    if (bytesPerSec < 1.0) return "0 B/s";
    return FormatBytes(static_cast<int64_t>(bytesPerSec)) + "/s";
}

std::string FormatDurationSeconds(int64_t seconds) {
    if (seconds < 0) return "--";
    int64_t h = seconds / 3600;
    int64_t m = (seconds % 3600) / 60;
    int64_t s = seconds % 60;
    char buf[64]{};
    if (h > 0) std::snprintf(buf, sizeof(buf), "%lld sa %02lld dk %02lld sn", h, m, s);
    else if (m > 0) std::snprintf(buf, sizeof(buf), "%lld dk %02lld sn", m, s);
    else std::snprintf(buf, sizeof(buf), "%lld sn", s);
    return buf;
}

std::string StatusName(DownloadStatus s, AppLanguage lang) {
    bool tr = (lang == AppLanguage::Turkish);
    switch (s) {
    case DownloadStatus::Queued:      return tr ? "Kuyrukta" : "Queued";
    case DownloadStatus::Probing:     return tr ? "Bağlanıyor" : "Connecting";
    case DownloadStatus::Downloading: return tr ? "İndiriliyor" : "Downloading";
    case DownloadStatus::Merging:     return tr ? "Birleştiriliyor" : "Merging";
    case DownloadStatus::Paused:      return tr ? "Duraklatıldı" : "Paused";
    case DownloadStatus::Completed:   return tr ? "Tamamlandı" : "Completed";
    case DownloadStatus::Error:       return tr ? "Hata" : "Error";
    }
    return "-";
}

std::string SegmentStatusName(SegmentStatus s, AppLanguage lang) {
    bool tr = (lang == AppLanguage::Turkish);
    switch (s) {
    case SegmentStatus::Pending:     return tr ? "Bekliyor" : "Pending";
    case SegmentStatus::Connecting:  return tr ? "Bağlanıyor" : "Connecting";
    case SegmentStatus::Downloading: return tr ? "Veri Alınıyor" : "Receiving";
    case SegmentStatus::Completed:   return tr ? "Tamamlandı" : "Completed";
    case SegmentStatus::Paused:      return tr ? "Durduruldu" : "Paused";
    case SegmentStatus::Error:       return tr ? "Hata" : "Error";
    }
    return "-";
}

std::string CategoryName(DownloadCategory c, AppLanguage lang) {
    bool tr = (lang == AppLanguage::Turkish);
    switch (c) {
    case DownloadCategory::All:        return tr ? "Tüm İndirmeler" : "All Downloads";
    case DownloadCategory::Compressed: return tr ? "Sıkıştırılmış" : "Compressed";
    case DownloadCategory::Documents:  return tr ? "Belgeler" : "Documents";
    case DownloadCategory::Music:      return tr ? "Müzik" : "Music";
    case DownloadCategory::Programs:   return tr ? "Programlar" : "Programs";
    case DownloadCategory::Video:      return tr ? "Video" : "Video";
    case DownloadCategory::Other:      return tr ? "Diğerleri" : "Other";
    }
    return "-";
}

} // namespace turbodm::classify
