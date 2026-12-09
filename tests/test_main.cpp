#include "check.h"

int main() {
    int failedTests = 0;
    for (const auto& test : sbtest::Registry()) {
        const int before = sbtest::FailureCount();
        try {
            test.body();
        } catch (const std::exception& e) {
            sbtest::Fail(__FILE__, __LINE__, std::string(test.name) + " threw: " + e.what());
        } catch (...) {
            sbtest::Fail(__FILE__, __LINE__, std::string(test.name) + " threw an unknown exception");
        }
        const bool passed = sbtest::FailureCount() == before;
        if (!passed) ++failedTests;
        std::cout << (passed ? "[ PASS ] " : "[ FAIL ] ") << test.name << "\n";
    }
    std::cout << sbtest::Registry().size() - failedTests << "/" << sbtest::Registry().size() << " tests passed\n";
    return failedTests == 0 && !sbtest::Registry().empty() ? 0 : 1;
}
