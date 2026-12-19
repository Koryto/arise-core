#include "util/json_file.h"

#include <exception>
#include <fstream>
#include <stdexcept>
#include <system_error>

namespace aoc::util {

void write_json_file(const std::filesystem::path& file, const nlohmann::json& value) {
    const std::filesystem::path temporary = file.string() + ".tmp";
    try {
        std::ofstream output(temporary, std::ios::trunc);
        output.exceptions(std::ios::badbit | std::ios::failbit);
        output << value.dump(2) << '\n';
        output.close();
        std::filesystem::rename(temporary, file);
    } catch (const std::exception& ex) {
        std::error_code ignored;
        std::filesystem::remove(temporary, ignored);
        throw std::runtime_error(file.string() + " could not be written: " + ex.what());
    }
}

}
