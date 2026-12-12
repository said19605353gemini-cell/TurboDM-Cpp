#pragma once

#include "app_state.hpp"
#include <windows.h>
#include <string>

namespace turbodm::gui {

void OpenOrFocusProgressWindow(UiContext* ctx, const std::string& itemId);
void CloseProgressWindowIfOpen(UiContext* ctx, const std::string& itemId);
void RefreshProgressThemes(UiContext* ctx);

} // namespace turbodm::gui
