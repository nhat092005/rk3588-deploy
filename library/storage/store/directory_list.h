#ifndef DIRECTORY_LIST_H
#define DIRECTORY_LIST_H

#include <filesystem>
#include <system_error>
#include <vector>

/**
 * @brief The entries of a directory, read without exceptions. The build has none
 *        (-fno-exceptions), so the throwing operator++ of directory_iterator, the one a range-for
 *        uses, would end the program when a read fails (EIO on a bad device).
 * @param directory The directory to list.
 * @param error Set when the directory cannot be opened or a read fails, cleared otherwise.
 * @return The entries read before any failure.
 */
std::vector<std::filesystem::directory_entry> listDirectory(const std::filesystem::path& directory,
                                                            std::error_code& error);

#endif // DIRECTORY_LIST_H
