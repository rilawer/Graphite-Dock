#pragma once
#include "MusicRules.h"
#include <memory>
#include <cstdint>

namespace music {
enum class Command { None, Previous, Toggle, Next };
struct Cover {
    static constexpr int side=144;
    std::vector<unsigned char> pixels;
};
struct Snapshot {
    std::vector<Source> sources;
    std::wstring title,artist,source,error;
    std::shared_ptr<const Cover> cover;
    bool playing{},previous{},toggle{},next{};
    long long position{}, duration{};
    std::uint64_t sampledAt{};
};

// One foreground popup at a time. Only immutable snapshots cross threads.
void connect(Target target);
void disconnect();
void send(Command action);
std::shared_ptr<const Snapshot> latest();
}
