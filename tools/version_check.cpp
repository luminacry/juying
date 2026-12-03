#include "version.h"

#include <cstdio>

int main() {
    struct Case {
        const char* next;
        const char* current;
        bool newer;
    };
    const Case cases[] = {
        {"v0.2.4", "0.2.3", true},
        {"v0.2.1", "0.2.0", true},
        {"0.2.1", "0.2.1", false},
        {"v0.2.0", "0.2.1", false},
        {"v0.10.0", "0.9.9", true},
        {"0.9.9", "0.10.0", false},
        {"1.0.0", "0.99.99", true},
        {"V2.1.0", "v2.0.9", true},
        {"", "0.2.1", false},
        {"v", "0.2.1", false},
        {"1.2", "0.2.1", false},
        {"1.2.3.4", "0.2.1", false},
        {"2.0.0-beta", "0.2.1", false},
        {"-1.0.0", "0.2.1", false},
        {"1..3", "0.2.1", false},
        {"9999999999999.0.0", "0.2.1", false},
        {"1.0.0", "invalid", false},
    };
    for (const auto& item : cases) {
        if (jy::is_newer_release(item.next, item.current) != item.newer) {
            std::printf("FAIL next=%s installed=%s\n", item.next, item.current);
            return 1;
        }
    }
    std::puts("PASS 17 release version comparisons");
}
