#pragma once
#include "storage/postgres/connection.h"
#include <cstdint>
#include <string>
#include <vector>

namespace aoc::tutorials {
class TutorialStore {
public:
    explicit TutorialStore(aoc::storage::pg::Database& database);
    std::vector<int64_t> load(const std::string& character);
    std::vector<int64_t> complete(const std::string& character, const std::vector<int64_t>& ids);
private:
    aoc::storage::pg::Database& database_;
};
}
