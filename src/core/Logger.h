#pragma once

#include "ll/api/io/Logger.h"
#include "ll/api/mod/NativeMod.h"

namespace gamemod_tacz {

inline ll::io::Logger& logger() {
    static ll::io::Logger& cached = ll::mod::NativeMod::current()->getLogger();
    return cached;
}

} // namespace gamemod_tacz
