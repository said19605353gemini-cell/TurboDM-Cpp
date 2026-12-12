#pragma once

#include "app_state.hpp"
#include <windows.h>

namespace turbodm::gui {

// Shows AddDownloadDialog modally. If owner is behind another window or minimized,
// pass owner = nullptr so it centers cleanly in the foreground above Chrome/YouTube.
void ShowAddDownloadDialog(
    UiContext* ctx,
    HWND owner,
    const ExternalDownloadRequest& req);

} // namespace turbodm::gui
