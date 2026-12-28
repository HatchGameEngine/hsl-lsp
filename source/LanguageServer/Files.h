#ifndef LSP_FILES_H
#define LSP_FILES_H

#include <string>
#include <vector>

namespace lsp {

bool ReadTextFile(const std::string& path, std::string& out);
std::vector<std::string> FindFiles(const std::string& folder, const std::string& extension); // Works for subfolders too
std::string ProjectFolder(const std::string& path); // The folder of the project that a script belongs to
std::string PathOfUri(const std::string& uri); // Empty if it isn't a file
std::string UriOfPath(const std::string& path);
std::string KeyOfUri(const std::string& uri); // The same for every way of writing the same file's URI

}

#endif /* LSP_FILES_H */
