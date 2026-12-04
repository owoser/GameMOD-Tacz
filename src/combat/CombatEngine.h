#pragma once

#include <memory>

namespace gamemod_tacz {

class CombatEngine {
public:
    static CombatEngine& getInstance();

    CombatEngine(CombatEngine const&)            = delete;
    CombatEngine& operator=(CombatEngine const&) = delete;

    void enable();
    void disable();

private:
    CombatEngine();
    ~CombatEngine();

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
