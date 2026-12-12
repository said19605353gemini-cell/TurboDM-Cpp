#pragma once

#include "app_state.hpp"
#include "models.hpp"
#include <windows.h>
#include <string>

namespace turbodm::gui {

// Returns true if settings changed and UI theme/bridge/lang may need refresh
bool ShowSettingsDialog(UiContext* ctx, HWND owner);

void ShowBatchDownloadDialog(UiContext* ctx, HWND owner);

void ShowSiteGrabberDialog(UiContext* ctx, HWND owner, const ExternalGrabRequest* prefilled = nullptr);

void ShowSchedulerQueuesDialog(UiContext* ctx, HWND owner);

void ShowPropertiesDialog(UiContext* ctx, HWND owner, const std::string& itemId);

void ShowBrowserExtensionDialog(UiContext* ctx, HWND owner);

void ToggleDropBasketWindow(UiContext* ctx, bool show);
void RefreshDropBasketWindow(UiContext* ctx);

} // namespace turbodm::gui
