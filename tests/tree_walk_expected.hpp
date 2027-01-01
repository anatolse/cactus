#pragma once

// What tests/fixtures/tree_walks_runtime.cactus gives after each frame, worked out by hand.

#include <array>
#include <map>
#include <ostream>

namespace tree_walk_test {

struct Entry {
    int depth  = -1;
    int path   = -1;
    int total  = -1;
    int height = -1;
    int share  = -1;

    friend bool operator==(const Entry&, const Entry&) = default;
    friend std::ostream& operator<<(std::ostream& out, const Entry& entry) {
        return out << "{" << entry.depth << ", " << entry.path << ", " << entry.total << ", " << entry.height << ", "
                   << entry.share << "}";
    }
};

using Entries = std::map<int, Entry>;  // by Node.bit

inline const std::array<Entries, 6>& expected_frames() {
    // Below a folder, which is no node, nothing comes from above.
    static const Entry lost{.total = 1536, .height = 2};
    static const Entry lost_child{.total = 1024, .height = 1};
    static const Entries start{{1, {0, 0, 63, 4, 1}},
                               {2, {1, 2, 2, 1, 3}},
                               {4, {1, 2, 28, 3, 29}},
                               {8, {2, 21, 24, 2, 53}},
                               {16, {3, 212, 16, 1, 69}},
                               {32, {1, 2, 32, 1, 33}},
                               {64, {0, 0, 192, 2, 64}},
                               {128, {1, -1, 128, 1, 192}},
                               {512, lost},
                               {1024, lost_child}};
    static const Entries last{{1, {0, 0, 295, 4, 1}},
                              {2, {1, 2, 2, 1, 3}},
                              {4, {3, 221, 4, 1, 557}},
                              {32, {1, 2, 292, 3, 293}},
                              {256, {2, 22, 260, 2, 553}},
                              {512, lost},
                              {1024, lost_child}};
    static const std::array<Entries, 6> frames{
        start,
        [] {  // a new root
            auto entries = start;
            entries[256] = {0, 0, 256, 1, 256};
            return entries;
        }(),
        // 4 moved below the younger 256.
        Entries{{1, {0, 0, 35, 2, 1}},
                {2, {1, 2, 2, 1, 3}},
                {4, {1, 1, 28, 3, 284}},
                {8, {2, 11, 24, 2, 308}},
                {16, {3, 112, 16, 1, 324}},
                {32, {1, 2, 32, 1, 33}},
                {64, {0, 0, 192, 2, 64}},
                {128, {1, -1, 128, 1, 192}},
                {256, {0, 0, 284, 4, 256}},
                {512, lost},
                {1024, lost_child}},
        // 8 and 64 are gone with their children.
        Entries{{1, {0, 0, 35, 2, 1}},
                {2, {1, 2, 2, 1, 3}},
                {4, {1, 1, 4, 1, 260}},
                {32, {1, 2, 32, 1, 33}},
                {256, {0, 0, 260, 2, 256}},
                {512, lost},
                {1024, lost_child}},
        last,
        last};
    return frames;
}

}  // namespace tree_walk_test
