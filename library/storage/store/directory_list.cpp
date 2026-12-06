#include "directory_list.h"

namespace fs = std::filesystem;

std::vector<fs::directory_entry> listDirectory(const fs::path& directory, std::error_code& error) {
    std::vector<fs::directory_entry> entries;
    for (fs::directory_iterator entry{directory, error};
         !error && entry != fs::directory_iterator{}; entry.increment(error)) {
        entries.push_back(*entry);
    }
    return entries;
}
