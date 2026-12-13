# TurboDM C++ — Saf C++ Win32 İndirme Yöneticisi (Windows 7 SP1 / 8 / 8.1 / 10 / 11 • x86 & x64)

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![Release](https://img.shields.io/github/v/release/said19605353gemini-cell/TurboDM-Cpp)](https://github.com/said19605353gemini-cell/TurboDM-Cpp/releases/latest)
[![CI](https://github.com/said19605353gemini-cell/TurboDM-Cpp/actions/workflows/ci.yml/badge.svg)](https://github.com/said19605353gemini-cell/TurboDM-Cpp/actions/workflows/ci.yml)

**TurboDM-Cpp**, [TurboDM](https://github.com/said19605353gemini-cell/TurboDM) mimarisi ve özellik mantığını sıfır `.NET` / sıfır dış çalışma zamanı bağımlılığıyla **saf C++20 + yerel Win32 API / GDI+ arayüzüne** taşıyan; **Windows 7 SP1, Windows 8, Windows 8.1, Windows 10 ve Windows 11** işletim sistemlerinin hem **32-bit (x86)** hem **64-bit (x64)** sürümleriyle uyumlu tek `.exe` indirme yöneticisidir.

> Pure native C++20 & Win32/GDI+ GUI download manager featuring full TurboDM parity: 1–32 dynamic multi-connection HTTP segmentation, live mid-download connection scaling (up & down), resumable `.tdm.meta` persistence, BCrypt AES-128 HLS (`.m3u8`), YouTube/`yt-dlp` integration, Site Grabber, Batch wildcards, Queue Scheduler, `127.0.0.1:49271` browser extension bridge, pinpoint diagnostic dumps, static CRT (`/MT`), `/LARGEADDRESSAWARE` (x86), Common Controls v6 + PerMonitorV2 manifest, and native compatibility across **Windows 7 SP1, 8, 8.1, 10 & 11 (x86 & x64)**.

---

## Temel Özellikler & Windows 7 Uyumluluğu

### İndirme Motorları (`src/core/`)
- **1–32 Çoklu Bağlantılı Parçalı İndirme & Dinamik Bölme**: Biten worker'lar aktif en büyük segmenti (≥ 128 KB) ikiye bölerek devralır; parça verileri ve duraklatma durumu `.tdm.meta` ile kalıcı saklanır.
- **İndirme Sırasında Canlı Bağlantı Artırma / Azaltma**: İndirmeyi durdurmadan bağlantı sayısını `1–32` arasında anlık artırıp azaltabilirsiniz; azaltılan bağlantılar kaldıkları segmenti kaybetmeden güvenle sıraya iade eder.
- **Durdurup Devam Etme & Yeniden Dengeleme**: Duraklatılıp daha yüksek bağlantı sayısıyla yeniden başlatılan indirmelerde bekleyen segmentler otomatik bölünüp paralel başlatılır.
- **Dahili HLS (`.m3u8`) İndirici**: Master/Media listeleri, `#EXT-X-MAP` init parçası ve `Windows BCrypt` ile donanımsal `AES-128-CBC` çözümleme.
- **YouTube & Video Siteleri Desteği**: Kalite profilleri (`4K`, `1080p`, `720p`, `480p`, `360p`, `MP3`, `M4A`), `yt-dlp` / `FFmpeg` (dahili saf C++ `DEFLATE`/ZIP açıcı ile kurulum), JS runtime algılama ve çerez güvenliği.
- **Toplu İndirme, Site Yakalayıcı, Kuyruk & Zamanlayıcı**: `[01-25]` / `[a-f]` kalıpları, çoklu derinlikte HTML tarama, haftanın günlerine/saatine göre otomatik kuyruk başlatma-durdurma, anlık hız sınırı (`KB/s`) ve bitiş işlemleri.
- **Tarayıcı Köprüsü (`BrowserExtension/`)**: `127.0.0.1:49271` WinSock2 köprüsü ile Chrome / Edge / Brave eklentisi tam uyumu ve YouTube indirme diyaloglarının tarayıcının arkasında/görev çubuğunda kalmadan doğrudan ekran merkezine ön planda açılması.

### Saf C++ Win32 GUI (`src/gui/`)
- **Bağımsız Tek `.exe` (~1 MB altı, harici DLL / .NET gerektirmez)**: Statik C++ çalışma zamanı (`/MT`) ile derlenir; Visual C++ Redistributable kurulu olmayan Windows 7 SP1 bilgisayarlarda dahi doğrudan çalışır.
- **Gerçek Windows 7 / 8 / 8.1 / 10 / 11 Uyumluluğu (`_WIN32_WINNT=0x0601`, Subsystem `6.01`, `x86` & `x64`)**:
  - Windows 7 SP1 (`TLS 1.2` açık), Windows 8 / 8.1 (`TLS 1.2` + `GetDpiForMonitor` dinamik yükleme) ve Windows 10 / 11 (`TLS 1.3` + `PerMonitorV2` + `WM_DPICHANGED` + Koyu Başlık Çubuğu) için kademeli çalışma zamanı uyarlaması.
  - Hiçbir Windows 8/8.1/10-özel statik DLL importu (`WaitOnAddress`, `api-ms-win-*`, `GetDpiForWindow`, `shcore.dll`, `dwmapi.dll`, `vcruntime*`, `ucrtbase*`) içermez; 32-bit `x86` derlemeleri `/LARGEADDRESSAWARE` ve ortak `<supportedOS>` manifest GUID'leri (`Win7`, `Win8`, `Win8.1`, `Win10/11`) ile derlenir.
- **Koyu / Açık Tema & Özel Çizim Bileşenleri**: GDI+ ikon araç çubuğu, canlı bant genişliği grafiği (*Sparkline*), liste içi parçalı ilerleme çubuğu, 4 sekmeli canlı İlerleme Penceresi (`İndirme Durumu`, `Hız Sınırı`, `Bitiş İşlemi`, `Log / Döküm`), Pano İzleyici, Kayan Bırakma Kutusu ve Sistem Tepsisi.

---

## İndirme ve Kurulum

| Sürüm / Mimari | Desteklenen Sistemler | Paket |
| --- | --- | --- |
| **64-bit (`x64`)** | Windows 7 SP1, Windows 8, Windows 8.1, Windows 10, Windows 11 | `TurboDM-Cpp-win-x64.zip` |
| **32-bit (`x86`)** | Windows 7 SP1, Windows 8, Windows 8.1, Windows 10, Windows 11 | `TurboDM-Cpp-win-x86.zip` |

1. [Releases](https://github.com/said19605353gemini-cell/TurboDM-Cpp/releases/latest) sayfasından sisteminize uygun paketi (`x64` veya `x86`) indirin.
2. Arşivi bir klasöre çıkarıp `TurboDM.exe` dosyasını çalıştırın.
3. Tarayıcı entegrasyonu için `chrome://extensions` üzerinden `TarayiciEklentisi` klasörünü yükleyin.
   - *Windows 7 Notu*: Windows 7 SP1 üzerinde HTTPS siteleri için Microsoft `KB3140245` TLS 1.2 güncellemesinin kurulu olması önerilir. YouTube/video indirmeleri için Python 3 veya Windows 7 uyumlu `yt-dlp.exe` / `ffmpeg.exe` yolunu Ayarlar penceresinden gösterebilirsiniz.

---

## Geliştirici Derlemesi (MSVC 2022 + CMake)

```powershell
# x64 Release derleme ve 18 entegrasyon + PE/Manifest testi (MSVC x64 Native Tools Command Prompt ile)
cmake -S . -B build -A x64
cmake --build build --config Release
.\build\Release\TurboDMTests.exe

# x86 (32-bit) Windows 7/8/8.1/10/11 uyumlu derleme ve test
cmake -S . -B build-x86 -A Win32
cmake --build build-x86 --config Release
.\build-x86\Release\TurboDMTests.exe
```

## Doğrulama & SHA-256

Her sürüm GitHub Actions temiz derleme ortamında üretilir, `actions/attest-build-provenance` ve `SHA256SUMS.txt` ile yayımlanır:
```bash
gh attestation verify TurboDM-Cpp-win-x64.zip --owner said19605353gemini-cell
gh attestation verify TurboDM-Cpp-win-x86.zip --owner said19605353gemini-cell
```
