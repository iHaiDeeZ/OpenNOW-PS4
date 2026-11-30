// SPDX-License-Identifier: GPL-3.0-or-later
// Home-screen game tiles are PS5-only (standard PS5 forwarder titles installed through elfldr), so
// on the PS4 the feature reports itself unavailable and the UI leaves it out.
#include "../../forwarder/forwarder.hpp"

namespace opennow::forwarder {
namespace {
Result unavailableResult() noexcept {
    Result value;
    value.code = Code::unavailable;
    return value;
}
}

bool available() noexcept { return false; }
const char* message(Code) noexcept { return "Home-screen tiles are not available on PS4"; }
Result create(const Game&, const Options&, const Job&) noexcept { return unavailableResult(); }
Result list(Visit, void*, const Paths&) noexcept { return unavailableResult(); }
Result remove(const char*, const Paths&) noexcept { return unavailableResult(); }
bool validTileId(const char*) noexcept { return false; }
bool paramJson(const Game&, const char*, char*, std::size_t) noexcept { return false; }
bool forwarderJson(const Game&, char*, std::size_t) noexcept { return false; }
}
