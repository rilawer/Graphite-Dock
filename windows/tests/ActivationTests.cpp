#include "activation/ActivationRules.h"
#include <iostream>

int main() {
    using namespace activation;
    static_assert(!acceptClick(true, 2000, 0));
    static_assert(!acceptClick(false, 1499, 1500));
    static_assert(acceptClick(false, 1500, 1500));
    static_assert(acceptClick(false, 0, 0));
    static_assert(afterClose(true, true, true, 10, 540) == CloseAction::Wait);
    static_assert(afterClose(false, false, false, 90, 540) == CloseAction::Finish);
    static_assert(afterClose(false, false, true, 90, 540) == CloseAction::Restore);
    static_assert(afterClose(false, true, true, 90, 540) == CloseAction::Focus);
    static_assert(afterClose(true, true, true, 540, 540) == CloseAction::Focus);
    static_assert(afterClose(true, true, false, 600, 540) == CloseAction::Finish);
    for (unsigned mask = 0; mask < 32; ++mask) {
        const Candidate c{bool(mask & 1), bool(mask & 2), bool(mask & 4),
                          bool(mask & 8), bool(mask & 16)};
        const auto rank = priority(c);
        if (!c.exactOwner || !c.mainFrame || !(c.remembered || c.telegramFrame)) {
            if (rank != 0) return 1;
        } else if (rank != (c.visible ? 3 : c.remembered ? 2 : 1)) return 2;
    }
    std::cout << "32 candidate combinations and close/reopen rules OK\n";
}
