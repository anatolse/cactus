#pragma once

#include <cstdlib>
#include <string>

namespace cactus_test {

// An environment variable's value, or empty when it is not set.
[[nodiscard]] inline std::string environment_value(const char* name) {
    std::string value;
#ifdef _WIN32
    char* buffer     = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&buffer, &size, name) == 0 && buffer != nullptr) {
        value = buffer;
    }
    std::free(buffer);  // NOLINT(cppcoreguidelines-no-malloc) -- _dupenv_s allocates with malloc
#else
    if (const char* found = std::getenv(name)) {  // NOLINT(concurrency-mt-unsafe) -- read before frames run
        value = found;
    }
#endif
    return value;
}

}  // namespace cactus_test
