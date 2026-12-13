#include "video_site.hpp"
#include "category_classifier.hpp"
#include "crypto_utils.hpp"
#include "diag_logger.hpp"
#include "http_client.hpp"
#include "json_mini.hpp"
#include "str_utils.hpp"
#include "win7_compat.hpp"
#include "zip_utils.hpp"

#include <windows.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <thread>

namespace turbodm {

namespace {

bool FileExistsRegular(const std::string& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(str::ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && !(attr & FILE_ATTRIBUTE_DIRECTORY);
}

bool DirExists(const std::string& path) {
    if (path.empty()) return false;
    DWORD attr = GetFileAttributesW(str::ToWide(path).c_str());
    return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_DIRECTORY);
}

std::string ResolveExecutable(const std::string& customPath, const std::string& exeName, bool verifyPe) {
    auto isValid = [&](const std::string& p) {
        if (!FileExistsRegular(p)) return false;
        if (verifyPe && str::EndsWithIgnoreCase(p, ".exe"))
            return VideoSiteService::IsValidWindowsExe(p);
        return true;
    };

    if (!customPath.empty() && isValid(customPath)) return customPath;

    std::string toolPath = str::PathCombineUtf8(VideoSiteService::GetToolsDirectory(), exeName);
    if (isValid(toolPath)) return toolPath;

    std::string appDir = str::ToUtf8(win7::GetExecutableDir());
    std::string bundled = str::PathCombineUtf8(str::PathCombineUtf8(appDir, "Tools"), exeName);
    if (isValid(bundled)) return bundled;

    std::string local = str::PathCombineUtf8(appDir, exeName);
    if (isValid(local)) return local;

    wchar_t pathEnv[32768]{};
    DWORD n = GetEnvironmentVariableW(L"PATH", pathEnv, 32768);
    if (n > 0 && n < 32768) {
        for (const auto& dir : str::Split(str::ToUtf8(pathEnv), ';', true)) {
            std::string p = str::PathCombineUtf8(str::Trim(dir), exeName);
            if (isValid(p)) return p;
        }
    }
    return "";
}

std::string FindPythonExe() {
    std::string p = ResolveExecutable("", "py.exe", false);
    if (!p.empty()) return p;
    return ResolveExecutable("", "python.exe", false);
}

std::string FindPyYtDlpDir() {
    std::string dir = str::PathCombineUtf8(VideoSiteService::GetToolsDirectory(), "py_ytdlp");
    return DirExists(str::PathCombineUtf8(dir, "yt_dlp")) ? dir : "";
}

std::string BuildCommandLine(const std::string& exe, const std::vector<std::string>& args) {
    auto quoteArg = [](const std::string& a) -> std::string {
        if (a.empty()) return "\"\"";
        bool need = (a.find(' ') != std::string::npos || a.find('\t') != std::string::npos || a.find('"') != std::string::npos);
        if (!need) return a;
        std::string out = "\"";
        size_t numBs = 0;
        for (size_t i = 0; i < a.size(); ++i) {
            if (a[i] == '\\') {
                ++numBs;
            } else if (a[i] == '"') {
                out.append(numBs * 2 + 1, '\\');
                out.push_back('"');
                numBs = 0;
            } else {
                if (numBs > 0) {
                    out.append(numBs, '\\');
                    numBs = 0;
                }
                out.push_back(a[i]);
            }
        }
        if (numBs > 0) out.append(numBs * 2, '\\');
        out.push_back('"');
        return out;
    };
    std::string cmd = quoteArg(exe);
    for (const auto& a : args) {
        cmd.push_back(' ');
        cmd += quoteArg(a);
    }
    return cmd;
}

std::mutex& GetEnvLaunchMutex() {
    static std::mutex m;
    return m;
}

struct ProcessResult {
    int exitCode = -1;
    std::string stdoutText;
    std::string stderrText;
};

ProcessResult RunProcessCapture(
    const std::string& exe,
    const std::vector<std::string>& args,
    const std::string& pythonPathEnv,
    const std::atomic<bool>& cancel,
    const std::function<void(const std::string&)>& onLine = nullptr) {

    ProcessResult res;
    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &sa, 0) || !CreatePipe(&errRead, &errWrite, &sa, 0)) {
        if (outRead) CloseHandle(outRead);
        if (outWrite) CloseHandle(outWrite);
        return res;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);

    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdOutput = outWrite;
    si.hStdError = errWrite;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);

    std::wstring cmdW = str::ToWide(BuildCommandLine(exe, args));
    std::vector<wchar_t> cmdBuf(cmdW.begin(), cmdW.end());
    cmdBuf.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    BOOL ok = FALSE;
    {
        std::lock_guard<std::mutex> envLk(GetEnvLaunchMutex());
        bool hadPrevPyPath = false;
        std::wstring prevPyPath;
        if (!pythonPathEnv.empty()) {
            DWORD prevLen = GetEnvironmentVariableW(L"PYTHONPATH", nullptr, 0);
            if (prevLen > 0) {
                prevPyPath.resize(prevLen, L'\0');
                DWORD got = GetEnvironmentVariableW(L"PYTHONPATH", prevPyPath.data(), prevLen);
                prevPyPath.resize(got);
                hadPrevPyPath = true;
            }
            SetEnvironmentVariableW(L"PYTHONPATH", str::ToWide(pythonPathEnv).c_str());
        }

        ok = CreateProcessW(
            nullptr,
            cmdBuf.data(),
            nullptr,
            nullptr,
            TRUE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
            nullptr,
            nullptr,
            &si,
            &pi);

        if (!pythonPathEnv.empty()) {
            SetEnvironmentVariableW(L"PYTHONPATH", hadPrevPyPath ? prevPyPath.c_str() : nullptr);
        }
    }

    CloseHandle(outWrite);
    CloseHandle(errWrite);

    if (!ok) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        return res;
    }

    std::atomic<bool> pipesDone{ false };
    std::thread outThr([&]() {
        char buf[4096];
        std::string lineAcc;
        DWORD n = 0;
        while (ReadFile(outRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
            res.stdoutText.append(buf, n);
            if (onLine) {
                lineAcc.append(buf, n);
                size_t p = 0;
                while ((p = lineAcc.find_first_of("\r\n")) != std::string::npos) {
                    std::string ln = str::Trim(lineAcc.substr(0, p));
                    lineAcc.erase(0, p + 1);
                    if (!ln.empty()) onLine(ln);
                }
            }
        }
        if (onLine && !str::Trim(lineAcc).empty()) onLine(str::Trim(lineAcc));
    });

    std::thread errThr([&]() {
        char buf[4096];
        DWORD n = 0;
        while (ReadFile(errRead, buf, sizeof(buf), &n, nullptr) && n > 0) {
            res.stderrText.append(buf, n);
        }
    });

    while (WaitForSingleObject(pi.hProcess, 80) == WAIT_TIMEOUT) {
        if (cancel.load()) {
            TerminateProcess(pi.hProcess, 1);
            break;
        }
    }

    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    res.exitCode = static_cast<int>(code);

    if (outThr.joinable()) outThr.join();
    if (errThr.joinable()) errThr.join();
    CloseHandle(outRead);
    CloseHandle(errRead);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    pipesDone.store(true);
    return res;
}

double ParseSizeUnitMultiplier(const std::string& unit) {
    std::string u = str::ToLowerAscii(unit);
    if (u == "b") return 1.0;
    if (u == "kb") return 1000.0;
    if (u == "mb") return 1000.0 * 1000.0;
    if (u == "gb") return 1000.0 * 1000.0 * 1000.0;
    if (u == "kib") return 1024.0;
    if (u == "mib") return 1024.0 * 1024.0;
    if (u == "gib") return 1024.0 * 1024.0 * 1024.0;
    return 1.0;
}

} // namespace

std::string VideoSiteService::GetToolsDirectory() {
    return str::PathCombineUtf8(str::ToUtf8(win7::GetLocalAppDataTurboDir()), "Tools");
}

bool VideoSiteService::IsYouTubeUrl(const std::string& url) {
    auto p = str::ParseHttpUrl(url);
    if (!p.valid) return false;
    std::string h = p.host;
    if (str::StartsWithIgnoreCase(h, "www.")) h = h.substr(4);
    if (str::StartsWithIgnoreCase(h, "m.")) h = h.substr(2);
    return h == "youtube.com" || h == "youtu.be" || h == "music.youtube.com" || h == "youtube-nocookie.com";
}

bool VideoSiteService::IsKnownVideoSiteUrl(const std::string& url) {
    auto p = str::ParseHttpUrl(url);
    if (!p.valid) return false;
    std::string h = p.host;
    if (str::StartsWithIgnoreCase(h, "www.")) h = h.substr(4);
    if (str::StartsWithIgnoreCase(h, "m.")) h = h.substr(2);
    static const char* kHosts[] = {
        "youtube.com", "youtu.be", "music.youtube.com", "youtube-nocookie.com",
        "vimeo.com", "player.vimeo.com", "dailymotion.com", "dai.ly",
        "tiktok.com", "instagram.com", "twitter.com", "x.com",
        "twitch.tv", "clips.twitch.tv", "kick.com",
        "facebook.com", "fb.watch", "reddit.com", "v.redd.it",
        "soundcloud.com", "vk.com", "bilibili.com", "rumble.com",
        "odysee.com", "streamable.com"
    };
    for (const char* k : kHosts) {
        if (h == k) return true;
    }
    return false;
}

bool VideoSiteService::IsValidWindowsExe(const std::string& path) {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (!GetFileAttributesExW(str::ToWide(path).c_str(), GetFileExInfoStandard, &data)) return false;
    if (data.nFileSizeHigh == 0 && data.nFileSizeLow < 64) return false;

    HANDLE h = CreateFileW(str::ToWide(path).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    uint8_t hdr[64]{};
    DWORD n = 0;
    ReadFile(h, hdr, sizeof(hdr), &n, nullptr);
    if (n < 64 || hdr[0] != 'M' || hdr[1] != 'Z') {
        CloseHandle(h);
        return false;
    }
    uint32_t peOff = static_cast<uint32_t>(hdr[60]) |
                     (static_cast<uint32_t>(hdr[61]) << 8) |
                     (static_cast<uint32_t>(hdr[62]) << 16) |
                     (static_cast<uint32_t>(hdr[63]) << 24);
    LARGE_INTEGER li{};
    li.QuadPart = peOff;
    uint8_t pe[4]{};
    bool ok = false;
    if (SetFilePointerEx(h, li, nullptr, FILE_BEGIN) && ReadFile(h, pe, 4, &n, nullptr) && n == 4) {
        ok = (pe[0] == 'P' && pe[1] == 'E' && pe[2] == 0 && pe[3] == 0);
    }
    CloseHandle(h);
    return ok;
}

std::string VideoSiteService::FindJsRuntimeSpec() {
    struct Rt { const char* name; const char* exe; };
    static const Rt kRuntimes[] = {
        { "deno", "deno.exe" }, { "node", "node.exe" }, { "bun", "bun.exe" }, { "quickjs", "qjs.exe" }
    };
    for (const auto& rt : kRuntimes) {
        std::string found = ResolveExecutable("", rt.exe, false);
        if (!found.empty()) return std::string(rt.name) + ":" + found;
    }
    return "";
}

std::string VideoSiteService::FindYtDlpExecutable(const AppSettings& settings) {
    return ResolveExecutable(settings.customYtDlpPath, "yt-dlp.exe", true);
}

std::string VideoSiteService::FindFfmpegExecutable(const AppSettings& settings) {
    return ResolveExecutable(settings.customFfmpegPath, "ffmpeg.exe", true);
}

bool VideoSiteService::ShouldSendCookiesFirst(const std::string& url, const std::string& cookieHeader, const std::string& jsRuntimeSpec) {
    if (str::Trim(cookieHeader).empty()) return false;
    if (IsYouTubeUrl(url) && str::Trim(jsRuntimeSpec).empty()) return false;
    return true;
}

bool VideoSiteService::IsGenericVideoFileName(const std::string& fileName) {
    std::string stem = str::ToLowerAscii(str::Trim(str::GetFileNameWithoutExtension(fileName)));
    return stem.empty() || stem == "watch" || stem == "video" || stem == "download" || stem == "stream" || stem == "media";
}

std::string VideoSiteService::AdaptFormatSelector(const std::string& selector, bool audioOnly, bool hasFfmpeg) {
    if (selector.empty()) {
        if (audioOnly) return hasFfmpeg ? "bestaudio[ext=m4a]/bestaudio/best" : "bestaudio/best";
        return hasFfmpeg
            ? "bestvideo[vcodec^=avc1][ext=mp4]+bestaudio[ext=m4a]/bestvideo[ext=mp4]+bestaudio[ext=m4a]/best[ext=mp4]/best"
            : "best[ext=mp4]/best";
    }
    if (selector == "__AUDIO_MP3__") return hasFfmpeg ? "bestaudio/best" : "bestaudio[ext=m4a]/bestaudio/best";
    if (hasFfmpeg || audioOnly) return selector;

    // Strip composite '+audio' variants when FFmpeg is absent
    auto parts = str::Split(selector, '/', true);
    for (const auto& p : parts) {
        if (p.find('+') == std::string::npos) return p;
    }
    return "best[ext=mp4]/best";
}

std::vector<VideoFormatInfo> VideoSiteService::CreateStandardPresets() {
    auto mk = [](std::string sel, std::string ext, std::string res, int h, bool audio, bool ff, std::string disp) {
        VideoFormatInfo v;
        v.formatSelector = std::move(sel);
        v.extension = std::move(ext);
        v.resolution = std::move(res);
        v.height = h;
        v.isAudioOnly = audio;
        v.requiresFfmpeg = ff;
        v.displayName = std::move(disp);
        return v;
    };
    return {
        mk("bestvideo[vcodec^=avc1][ext=mp4]+bestaudio[ext=m4a]/bestvideo[ext=mp4]+bestaudio[ext=m4a]/best[ext=mp4]/best",
           "mp4", "En iyi", 0, false, true, "En Iyi Kalite (Video + Ses MP4)"),
        mk("bestvideo[height<=2160][ext=mp4]+bestaudio[ext=m4a]/bestvideo[height<=2160]+bestaudio/best[height<=2160]",
           "mp4", "2160p", 2160, false, true, "4K Ultra HD (2160p MP4)"),
        mk("bestvideo[height<=1080][vcodec^=avc1]+bestaudio[ext=m4a]/bestvideo[height<=1080]+bestaudio/best[height<=1080]",
           "mp4", "1080p", 1080, false, true, "Full HD 1080p (MP4)"),
        mk("bestvideo[height<=720][vcodec^=avc1]+bestaudio[ext=m4a]/bestvideo[height<=720]+bestaudio/best[height<=720]",
           "mp4", "720p", 720, false, true, "HD 720p (MP4)"),
        mk("bestvideo[height<=480][vcodec^=avc1]+bestaudio[ext=m4a]/bestvideo[height<=480]+bestaudio/best[height<=480]",
           "mp4", "480p", 480, false, true, "SD 480p (MP4)"),
        mk("bestvideo[height<=360][vcodec^=avc1]+bestaudio[ext=m4a]/bestvideo[height<=360]+bestaudio/best[height<=360]",
           "mp4", "360p", 360, false, true, "360p Hizli (MP4)"),
        mk("__AUDIO_MP3__", "mp3", "Ses", 0, true, true, "Sadece Ses (MP3)"),
        mk("bestaudio[ext=m4a]/bestaudio/best", "m4a", "Ses", 0, true, false, "Sadece Ses (M4A / AAC)")
    };
}

VideoSiteService::ToolLaunch VideoSiteService::CreateYtDlpLaunch(const AppSettings& settings) {
    ToolLaunch out;
    std::string exe = FindYtDlpExecutable(settings);
    if (!exe.empty()) {
        out.found = true;
        out.exePath = exe;
        out.isBatchShim = str::EndsWithIgnoreCase(exe, ".cmd") || str::EndsWithIgnoreCase(exe, ".bat");
        return out;
    }
    std::string pyDir = FindPyYtDlpDir();
    std::string pyExe = FindPythonExe();
    if (!pyDir.empty() && !pyExe.empty()) {
        out.found = true;
        out.exePath = pyExe;
        if (str::EndsWithIgnoreCase(pyExe, "py.exe"))
            out.baseArgs.push_back("-3");
        out.baseArgs.push_back("-m");
        out.baseArgs.push_back("yt_dlp");
        return out;
    }
    return out;
}

VideoSiteService::ParsedProgress VideoSiteService::ParseYtDlpProgressLine(const std::string& line) {
    ParsedProgress p;
    if (!str::ContainsIgnoreCase(line, "[download]")) return p;
    auto pctSign = line.find('%');
    if (pctSign == std::string::npos) return p;

    size_t numStart = pctSign;
    while (numStart > 0 && (std::isdigit(static_cast<unsigned char>(line[numStart - 1])) || line[numStart - 1] == '.'))
        --numStart;
    if (numStart >= pctSign) return p;
    p.percent = std::clamp(std::strtod(line.substr(numStart, pctSign - numStart).c_str(), nullptr), 0.0, 100.0);
    p.valid = true;

    std::string lower = str::ToLowerAscii(line);
    if (auto atPos = lower.find(" at "); atPos != std::string::npos) {
        size_t s = atPos + 4;
        while (s < lower.size() && lower[s] == ' ') ++s;
        size_t e = s;
        while (e < lower.size() && (std::isdigit(static_cast<unsigned char>(lower[e])) || lower[e] == '.')) ++e;
        double spdVal = std::strtod(lower.substr(s, e - s).c_str(), nullptr);
        size_t uEnd = e;
        while (uEnd < lower.size() && std::isalpha(static_cast<unsigned char>(lower[uEnd]))) ++uEnd;
        std::string unit = lower.substr(e, uEnd - e);
        p.speedBps = spdVal * ParseSizeUnitMultiplier(unit);
    }

    if (auto ofPos = lower.find(" of "); ofPos != std::string::npos) {
        size_t s = ofPos + 4;
        while (s < lower.size() && (lower[s] == ' ' || lower[s] == '~')) ++s;
        size_t e = s;
        while (e < lower.size() && (std::isdigit(static_cast<unsigned char>(lower[e])) || lower[e] == '.')) ++e;
        double totVal = std::strtod(lower.substr(s, e - s).c_str(), nullptr);
        size_t uEnd = e;
        while (uEnd < lower.size() && std::isalpha(static_cast<unsigned char>(lower[uEnd]))) ++uEnd;
        std::string unit = lower.substr(e, uEnd - e);
        if (totVal > 0.0) p.totalBytes = static_cast<int64_t>(totVal * ParseSizeUnitMultiplier(unit));
    }
    return p;
}

std::string VideoSiteService::InstallYtDlp(
    const AppSettings& settings,
    const std::function<void(double)>& onProgress,
    const std::atomic<bool>* cancelPtr,
    std::string* errOut) {

    std::atomic<bool> dummy{ false };
    const auto& cancel = cancelPtr ? *cancelPtr : dummy;
    std::string toolsDir = GetToolsDirectory();
    win7::EnsureDirectoryRecursive(str::ToWide(toolsDir));

    // Note: official yt-dlp.exe (PyInstaller 6+) dropped Win7; on Win7 fallback via python pip is tried automatically too
    std::string target = str::PathCombineUtf8(toolsDir, "yt-dlp.exe");
    std::string tmp = target + ".tmp";

    if (win7::IsWindows10OrGreaterReal()) {
        std::wstring tmpW = str::ToWide(tmp);
        HANDLE hOut = CreateFileW(tmpW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hOut != INVALID_HANDLE_VALUE) {
            http::HttpRequest req;
            req.method = "GET";
            req.url = "https://github.com/yt-dlp/yt-dlp/releases/latest/download/yt-dlp.exe";
            req.userAgent = settings.customUserAgent;
            req.timeoutSeconds = 60;

            int64_t received = 0;
            auto resp = http::Execute(req, settings, cancel, [&](const uint8_t* d, size_t len) {
                DWORD w = 0;
                WriteFile(hOut, d, static_cast<DWORD>(len), &w, nullptr);
                received += static_cast<int64_t>(len);
                if (onProgress) onProgress(std::min(95.0, static_cast<double>(received) / (15.0 * 1024 * 1024) * 100.0));
                return w == len;
            });
            CloseHandle(hOut);

            if (resp.success && IsValidWindowsExe(tmp)) {
                MoveFileExW(tmpW.c_str(), str::ToWide(target).c_str(), MOVEFILE_REPLACE_EXISTING);
                if (onProgress) onProgress(100.0);
                return target;
            }
            DeleteFileW(tmpW.c_str());
            if (errOut && !resp.errorMessage.empty()) *errOut = resp.errorMessage;
        }
    }

    // Fallback (great for Windows 7 SP1 with Python 3.8): pip install yt-dlp to Tools\py_ytdlp
    std::string py = FindPythonExe();
    if (!py.empty()) {
        std::string pyTarget = str::PathCombineUtf8(toolsDir, "py_ytdlp");
        win7::EnsureDirectoryRecursive(str::ToWide(pyTarget));
        std::vector<std::string> args;
        if (str::EndsWithIgnoreCase(py, "py.exe")) args.push_back("-3");
        args.insert(args.end(), { "-m", "pip", "install", "--upgrade", "--target", pyTarget, "yt-dlp" });
        auto pr = RunProcessCapture(py, args, "", cancel);
        if (pr.exitCode == 0 && !FindPyYtDlpDir().empty()) {
            if (onProgress) onProgress(100.0);
            return pyTarget;
        }
    }

    if (errOut && errOut->empty())
        *errOut = win7::IsWindows10OrGreaterReal()
            ? "yt-dlp indirilemedi."
            : "Windows 7 uzerinde Python 3 veya uyumlu yt-dlp.exe yolunu Ayarlardan secin.";
    return "";
}

std::string VideoSiteService::InstallFfmpeg(
    const AppSettings& settings,
    const std::function<void(double)>& onProgress,
    const std::atomic<bool>* cancelPtr,
    std::string* errOut) {

    std::atomic<bool> dummy{ false };
    const auto& cancel = cancelPtr ? *cancelPtr : dummy;
    std::string toolsDir = GetToolsDirectory();
    win7::EnsureDirectoryRecursive(str::ToWide(toolsDir));

    std::string zipPath = str::PathCombineUtf8(toolsDir, "ffmpeg_" + crypto::NewUuidHex().substr(0, 8) + ".zip.tmp");
    std::wstring zipW = str::ToWide(zipPath);

    static const char* kUrls[] = {
        "https://www.gyan.dev/ffmpeg/builds/ffmpeg-release-essentials.zip",
        "https://github.com/BtbN/FFmpeg-Builds/releases/download/latest/ffmpeg-master-latest-win64-gpl.zip"
    };

    bool downloaded = false;
    for (const char* url : kUrls) {
        HANDLE hOut = CreateFileW(zipW.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hOut == INVALID_HANDLE_VALUE) continue;
        int64_t gotBytes = 0;
        http::HttpRequest req;
        req.method = "GET";
        req.url = url;
        req.userAgent = settings.customUserAgent;
        req.timeoutSeconds = 120;
        auto resp = http::Execute(req, settings, cancel, [&](const uint8_t* d, size_t len) {
            DWORD w = 0;
            WriteFile(hOut, d, static_cast<DWORD>(len), &w, nullptr);
            gotBytes += static_cast<int64_t>(len);
            if (onProgress) onProgress(std::min(90.0, static_cast<double>(gotBytes) / (30.0 * 1024 * 1024) * 90.0));
            return w == len;
        });
        CloseHandle(hOut);
        if (resp.success && gotBytes > 1024 * 1024) {
            downloaded = true;
            break;
        }
        DeleteFileW(zipW.c_str());
        if (errOut) *errOut = resp.errorMessage;
        if (cancel.load()) break;
    }

    if (!downloaded) return "";

    std::string zipErr;
    bool ok = zip::ExtractMatchingBasenamesFromZip(zipW, { "ffmpeg.exe", "ffprobe.exe" }, str::ToWide(toolsDir), &zipErr);
    DeleteFileW(zipW.c_str());
    if (!ok) {
        if (errOut) *errOut = zipErr;
        return "";
    }
    if (onProgress) onProgress(100.0);
    return FindFfmpegExecutable(settings);
}

UrlProbeResult VideoSiteService::ProbeVideoPage(
    const std::string& url,
    const AppSettings& settings,
    const DownloadItem* tpl,
    const std::atomic<bool>& cancel) {

    UrlProbeResult res;
    res.requestedUrl = url;
    res.finalUrl = url;
    res.isVideoPage = true;
    res.videoFormats = CreateStandardPresets();

    auto launch = CreateYtDlpLaunch(settings);
    if (!launch.found) {
        res.videoToolsMissing = true;
        res.errorMessage = "yt-dlp bulunamadi.";
        return res;
    }

    std::string jsRt = FindJsRuntimeSpec();
    std::string cookie = tpl ? tpl->cookieHeader : "";
    bool tryAuth = ShouldSendCookiesFirst(url, cookie, jsRt);

    auto runOnce = [&](bool withAuth) -> ProcessResult {
        std::vector<std::string> args = launch.baseArgs;
        args.insert(args.end(), { "--dump-single-json", "--no-warnings", "--no-playlist" });
        if (!jsRt.empty()) { args.push_back("--js-runtimes"); args.push_back(jsRt); }
        std::string ua = (tpl && !tpl->userAgent.empty()) ? tpl->userAgent : settings.customUserAgent;
        if (!ua.empty()) { args.push_back("--user-agent"); args.push_back(ua); }
        if (withAuth && !cookie.empty()) {
            args.push_back("--add-header");
            args.push_back("Cookie:" + cookie);
        }
        if (tpl && !tpl->referer.empty()) {
            args.push_back("--add-header");
            args.push_back("Referer:" + tpl->referer);
        }
        args.push_back(url);
        return RunProcessCapture(launch.exePath, args, FindPyYtDlpDir(), cancel);
    };

    auto pr = runOnce(tryAuth);
    if (pr.exitCode != 0 && !tryAuth && !cookie.empty() && !cancel.load()) {
        pr = runOnce(true);
    }
    if (pr.exitCode != 0 || pr.stdoutText.empty()) {
        res.errorMessage = str::Trim(pr.stderrText.empty() ? "Video bilgisi alinamadi." : pr.stderrText);
        return res;
    }

    json::Value root;
    if (!json::Parse(pr.stdoutText, root) || !root.IsObject()) {
        res.errorMessage = "Video JSON yaniti cozumlenemedi.";
        return res;
    }

    res.success = true;
    res.videoTitle = root.GetString("title", "video");
    res.fileName = classify::SanitizeFileName(res.videoTitle) + ".mp4";
    return res;
}

void VideoSiteDownloadEngine::Download(
    DownloadItem& item,
    const AppSettings& settings,
    SpeedThrottler& globalThrottler,
    SpeedThrottler& itemThrottler,
    const std::function<void(const DownloadItem&)>& onProgress,
    const std::shared_ptr<LiveDownloadControl>& control,
    std::mutex& itemStateMtx) {

    const auto& cancel = control->cancelRequested;
    DownloadItem initSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.errorMessage.clear();
        item.transientStatusDetail = "Video hazirlaniyor...";
        item.status = DownloadStatus::Probing;
        itemThrottler.SetBytesPerSecond(item.speedLimitBytesPerSec);
        initSnap = item;
    }
    onProgress(initSnap);

    auto launch = VideoSiteService::CreateYtDlpLaunch(settings);
    if (!launch.found && settings.customYtDlpPath.empty()) {
        DownloadItem prepSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.transientStatusDetail = "Video motoru (yt-dlp) indiriliyor...";
            prepSnap = item;
        }
        onProgress(prepSnap);
        std::string err;
        VideoSiteService::InstallYtDlp(settings, [&](double pct) {
            DownloadItem progSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.transientStatusDetail = "Video motoru kuruluyor: %" + std::to_string(static_cast<int>(pct));
                progSnap = item;
            }
            onProgress(progSnap);
        }, &cancel, &err);
        launch = VideoSiteService::CreateYtDlpLaunch(settings);
        if (!launch.found) {
            DownloadItem errSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.transientStatusDetail.clear();
                item.status = cancel.load() ? DownloadStatus::Paused : DownloadStatus::Error;
                if (!cancel.load()) item.errorMessage = err.empty() ? "yt-dlp bulunamadi." : err;
                errSnap = item;
            }
            onProgress(errSnap);
            return;
        }
    }

    if (!launch.found) {
        DownloadItem errSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.transientStatusDetail.clear();
            item.status = DownloadStatus::Error;
            item.errorMessage = "Video motoru (yt-dlp) bulunamadi.";
            errSnap = item;
        }
        onProgress(errSnap);
        return;
    }

    std::string ffmpeg = VideoSiteService::FindFfmpegExecutable(settings);
    bool isMp3 = (item.selectedFormatSelector == "__AUDIO_MP3__") ||
                 (item.audioOnly && str::EndsWithIgnoreCase(item.fileName, ".mp3"));
    bool needsFf = isMp3 || item.selectedFormatSelector.find('+') != std::string::npos || item.selectedFormatSelector.empty();
    if (ffmpeg.empty() && needsFf && !launch.isBatchShim) {
        DownloadItem ffPrepSnap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.transientStatusDetail = "Video donusturucu (FFmpeg) indiriliyor...";
            ffPrepSnap = item;
        }
        onProgress(ffPrepSnap);
        ffmpeg = VideoSiteService::InstallFfmpeg(settings, [&](double pct) {
            DownloadItem ffSnap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.transientStatusDetail = "FFmpeg kuruluyor: %" + std::to_string(static_cast<int>(pct));
                ffSnap = item;
            }
            onProgress(ffSnap);
        }, &cancel);
    }

    std::string workDir = str::PathCombineUtf8(settings.tempDirectory, "yt_" + item.id);
    win7::EnsureDirectoryRecursive(str::ToWide(workDir));
    win7::EnsureDirectoryRecursive(str::ToWide(item.saveDirectory));

    bool genericName = VideoSiteService::IsGenericVideoFileName(item.fileName);
    std::string outTemplate = (genericName && !launch.isBatchShim)
        ? str::PathCombineUtf8(workDir, "%(title).120B.%(ext)s")
        : str::PathCombineUtf8(workDir, classify::SanitizeFileName(str::GetFileNameWithoutExtension(item.fileName)) + ".%(ext)s");

    std::string jsRt = VideoSiteService::FindJsRuntimeSpec();
    bool tryAuthFirst = VideoSiteService::ShouldSendCookiesFirst(item.EffectiveUrl(), item.cookieHeader, jsRt);

    DownloadItem dlStartSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.transientStatusDetail.clear();
        item.isResumable = true;
        item.status = DownloadStatus::Downloading;
        if (item.segments.empty()) {
            SegmentInfo s;
            s.index = 0; s.startByte = 0; s.endByte = 999; s.status = SegmentStatus::Downloading;
            item.segments.push_back(s);
        }
        dlStartSnap = item;
    }
    onProgress(dlStartSnap);

    auto runDownload = [&](bool withAuth) -> ProcessResult {
        std::vector<std::string> args = launch.baseArgs;
        args.insert(args.end(), { "--newline", "--no-playlist", "--no-part", "-o", outTemplate });
        if (!ffmpeg.empty()) { args.push_back("--ffmpeg-location"); args.push_back(ffmpeg); }
        if (!jsRt.empty()) { args.push_back("--js-runtimes"); args.push_back(jsRt); }

        std::string fmt = VideoSiteService::AdaptFormatSelector(item.selectedFormatSelector, item.audioOnly, !ffmpeg.empty());
        if (isMp3 && !ffmpeg.empty()) {
            args.insert(args.end(), { "-x", "--audio-format", "mp3", "--audio-quality", "0" });
        } else {
            args.push_back("-f");
            args.push_back(fmt);
            if (!item.audioOnly && !ffmpeg.empty()) {
                args.push_back("--merge-output-format");
                args.push_back("mp4");
            }
        }

        int64_t gLim = globalThrottler.GetBytesPerSecond();
        int64_t iLim = itemThrottler.GetBytesPerSecond();
        int64_t effLim = (gLim > 0 && iLim > 0) ? std::min(gLim, iLim) : std::max(gLim, iLim);
        if (effLim > 0) {
            args.push_back("-r");
            args.push_back(std::to_string(effLim));
        }

        std::string ua = !item.userAgent.empty() ? item.userAgent : settings.customUserAgent;
        if (!ua.empty()) { args.push_back("--user-agent"); args.push_back(ua); }
        if (withAuth && !item.cookieHeader.empty()) {
            args.push_back("--add-header");
            args.push_back("Cookie:" + item.cookieHeader);
        }
        if (!item.referer.empty()) {
            args.push_back("--add-header");
            args.push_back("Referer:" + item.referer);
        }
        args.push_back(item.EffectiveUrl());

        diag::LogItem(&item, "VideoEngine", "Calistiriliyor: " + diag::SanitizeCommandArgs(args));

        return RunProcessCapture(launch.exePath, args, FindPyYtDlpDir(), cancel, [&](const std::string& line) {
            auto parsed = VideoSiteService::ParseYtDlpProgressLine(line);
            if (parsed.valid) {
                DownloadItem progSnap;
                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    if (parsed.totalBytes > 0) item.totalBytes = parsed.totalBytes;
                    if (item.totalBytes > 0)
                        item.downloadedBytes = static_cast<int64_t>(parsed.percent / 100.0 * static_cast<double>(item.totalBytes));
                    item.speedBytesPerSec = parsed.speedBps;
                    if (!item.segments.empty()) {
                        item.segments[0].downloadedBytes = static_cast<int64_t>(parsed.percent * 10.0);
                        item.segments[0].speedBytesPerSec = parsed.speedBps;
                    }
                    progSnap = item;
                }
                onProgress(progSnap);
            } else if (str::StartsWithIgnoreCase(line, "[Merger]") || str::ContainsIgnoreCase(line, "Merging formats")) {
                DownloadItem mergeSnap;
                {
                    std::lock_guard<std::mutex> lk(itemStateMtx);
                    item.status = DownloadStatus::Merging;
                    item.transientStatusDetail = "Ses ve video birlestiriliyor...";
                    mergeSnap = item;
                }
                onProgress(mergeSnap);
            }
        });
    };

    auto pr = runDownload(tryAuthFirst);
    if (!cancel.load() && pr.exitCode != 0 && !tryAuthFirst && (!item.cookieHeader.empty() || !item.referer.empty())) {
        pr = runDownload(true);
    }

    if (cancel.load()) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Paused;
            item.speedBytesPerSec = 0.0;
            item.transientStatusDetail.clear();
            snap = item;
        }
        onProgress(snap);
        return;
    }

    if (pr.exitCode != 0) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.speedBytesPerSec = 0.0;
            item.transientStatusDetail.clear();
            auto errLines = str::SplitLines(pr.stderrText);
            item.errorMessage = errLines.empty() ? ("yt-dlp hata kodu: " + std::to_string(pr.exitCode)) : errLines.back();
            snap = item;
        }
        onProgress(snap);
        return;
    }

    // Locate largest non-.part file in workDir
    std::string produced;
    int64_t bestSz = -1;
    WIN32_FIND_DATAW fd{};
    HANDLE hFind = FindFirstFileW(str::ToWide(str::PathCombineUtf8(workDir, "*")).c_str(), &fd);
    if (hFind != INVALID_HANDLE_VALUE) {
        do {
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
            std::string fn = str::ToUtf8(fd.cFileName);
            if (str::EndsWithIgnoreCase(fn, ".part") || str::EndsWithIgnoreCase(fn, ".ytdl")) continue;
            LARGE_INTEGER lsz{};
            lsz.HighPart = static_cast<LONG>(fd.nFileSizeHigh);
            lsz.LowPart = fd.nFileSizeLow;
            if (lsz.QuadPart > bestSz) {
                bestSz = lsz.QuadPart;
                produced = str::PathCombineUtf8(workDir, fn);
            }
        } while (FindNextFileW(hFind, &fd));
        FindClose(hFind);
    }

    if (produced.empty()) {
        DownloadItem snap;
        {
            std::lock_guard<std::mutex> lk(itemStateMtx);
            item.status = DownloadStatus::Error;
            item.errorMessage = "Indirilen video dosyasi bulunamadi.";
            snap = item;
        }
        onProgress(snap);
        return;
    }

    std::string finalName = genericName
        ? classify::SanitizeFileName(str::GetFileNameFromPath(produced))
        : (classify::SanitizeFileName(str::GetFileNameWithoutExtension(item.fileName)) + str::GetExtensionLower(produced));

    std::string destPath = str::PathCombineUtf8(item.saveDirectory, finalName);
    if (GetFileAttributesW(str::ToWide(destPath).c_str()) != INVALID_FILE_ATTRIBUTES &&
        settings.duplicateRule == DuplicateFileRule::AutoRename) {
        destPath = classify::MakeUniqueFilePath(item.saveDirectory, finalName);
        finalName = str::GetFileNameFromPath(destPath);
    }

    if (!MoveFileExW(str::ToWide(produced).c_str(), str::ToWide(destPath).c_str(), MOVEFILE_REPLACE_EXISTING)) {
        if (CopyFileW(str::ToWide(produced).c_str(), str::ToWide(destPath).c_str(), FALSE)) {
            DeleteFileW(str::ToWide(produced).c_str());
        } else {
            DownloadItem snap;
            {
                std::lock_guard<std::mutex> lk(itemStateMtx);
                item.status = DownloadStatus::Error;
                item.errorMessage = "Indirilen video hedef klasore tasinamadi.";
                snap = item;
            }
            onProgress(snap);
            return;
        }
    }
    RemoveDirectoryW(str::ToWide(workDir).c_str());

    auto sums = crypto::ComputeFileChecksums(str::ToWide(destPath));
    DownloadItem doneSnap;
    {
        std::lock_guard<std::mutex> lk(itemStateMtx);
        item.fileName = finalName;
        item.category = classify::Classify(finalName);
        item.totalBytes = bestSz;
        item.downloadedBytes = bestSz;
        item.speedBytesPerSec = 0.0;
        item.transientStatusDetail.clear();
        if (!item.segments.empty()) {
            item.segments[0].downloadedBytes = 999;
            item.segments[0].status = SegmentStatus::Completed;
            item.segments[0].speedBytesPerSec = 0.0;
        }
        item.sha256 = sums.sha256;
        item.md5 = sums.md5;
        item.completedAt = str::FormatNowIsoLocal();
        item.status = DownloadStatus::Completed;
        doneSnap = item;
    }
    onProgress(doneSnap);
}

} // namespace turbodm
