#pragma once

#include <memory>

namespace gamemod_tacz {

class Entry {
public:
    static Entry& getInstance();

    bool load();
    bool enable();
    bool disable();
    bool unload();

private:
    Entry();
    ~Entry();

    Entry(Entry const&)            = delete;
    Entry& operator=(Entry const&) = delete;

    struct Impl;
    std::unique_ptr<Impl> mImpl;
};

} // namespace gamemod_tacz
