#pragma once

#include "hud/FpsHudRenderer.h"

#include <filesystem>
#include <memory>
#include <string>

namespace gamemod_tacz::client {
class ClientUiHost {
  public:
    ClientUiHost(ClientNetSession&, FpsHudRenderer&);
    ~ClientUiHost();
    bool enable(std::filesystem::path const& modDir);
    void disable();
    void reset();

    // Bridge for UIScene::$handleTextChar; takes only native text and identity.
    bool handleText(void const* scene, std::string const& utf8);

  private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
} // namespace gamemod_tacz::client
