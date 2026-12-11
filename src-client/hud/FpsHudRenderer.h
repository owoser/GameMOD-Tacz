#pragma once

#include "net/ClientNetSession.h"

#include <string_view>

namespace gamemod_tacz::client {
namespace ui {
class UiRenderer;
}
struct HudPreferences {
    bool overlayWithModal = false;
    bool showPing = true;
    bool pingRight = false;
};
class FpsHudRenderer {
  public:
    void reset();
    void draw(ui::UiRenderer&, ClientSnapshot const&, HudPreferences const&, bool modal, bool scoreboardHeld);
    void drawInspect(ui::UiRenderer&, std::string_view gunName, bool allowModify) const;

  private:
    ClientClock::time_point mLastFrame{};
    float mFps = 0;
};
} // namespace gamemod_tacz::client
