#pragma once

#include "ui/ClientUiHost.h"
#include "ll/api/event/ListenerBase.h"
#include "ll/api/mod/NativeMod.h"

namespace gamemod_tacz::client {

class ClientEntry {
  public:
    static ClientEntry& getInstance();

    ClientEntry();

    [[nodiscard]] ll::mod::NativeMod& getSelf() const { return mSelf; }

    bool load();
    bool enable();
    bool disable();
    bool unload();

  private:
    ll::mod::NativeMod& mSelf;
    ClientNetSession mSession;
    FpsHudRenderer mHud;
    ClientUiHost mUi;
    ll::event::ListenerPtr mJoinListener, mExitListener, mTickListener;
    bool mEnabled = false;
};

} // namespace gamemod_tacz::client
