#include "flp_repair.h"
#include "flp_utils.h"

#include <iostream>

namespace {

void print_usage() {
    std::cout << "Usage: session_atlas_flp_repair <source.flp> <repaired.flp>\n";
}

}  // namespace

#ifdef _WIN32
int wmain(int argc, wchar_t** argv) {
#else
int main(int argc, char** argv) {
#endif
    if (argc != 3) {
        print_usage();
        return 2;
    }
    try {
        const auto result = session_atlas::flp::repair_file(argv[1], argv[2]);
        std::cout << result.message << "\n";
        for (const auto& change : result.changes) {
            std::cout << "- " << change << "\n";
        }
        if (result.changed) {
            std::cout << "Output: " << session_atlas::flp::narrow_path(result.output_path) << "\n";
            std::cout << "Bytes: " << result.bytes_written << "\n";
        }
        return result.ok ? 0 : 1;
    } catch (const std::exception& error) {
        std::cerr << "error: " << error.what() << "\n";
        return 1;
    }
}
