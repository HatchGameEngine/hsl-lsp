#include <LanguageServer/Files.h>
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <cstdlib>
#include <cstring>
#include <iterator>

namespace fs = std::filesystem;

namespace lsp {

static fs::path ToPath(const std::string& path) {
	return fs::u8path(path);
}
static std::string FromPath(const fs::path& path) {
	return path.generic_u8string();
}
static std::string ToLowerCase(std::string str) {
	for (char& character : str) {
		if (character >= 'A' && character <= 'Z') {
			character |= 32;
		}
	}
	return str;
}

bool ReadTextFile(const std::string& path, std::string& out) {
	std::ifstream file(ToPath(path), std::ios::binary);
	if (!file) {
		return false;
	}
	out.assign(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>());
	if (out.compare(0, 3, "\xEF\xBB\xBF") == 0) {
		out.erase(0, 3); // Editors leave it out as well
	}
	return true;
}
std::vector<std::string> FindFiles(const std::string& folder, const std::string& extension) {
	std::vector<std::string> out;
	std::error_code error;
	fs::recursive_directory_iterator iterator(ToPath(folder), fs::directory_options::skip_permission_denied, error);
	fs::recursive_directory_iterator end;
	while (!error && iterator != end && out.size() < 20000) {
		const std::string path = FromPath(iterator->path());
		std::error_code ignored;
		if (iterator->is_directory(ignored)) {
			if (path[path.rfind('/') + 1] == '.' || iterator.depth() > 20) {
				iterator.disable_recursion_pending();
			}
		}
		else if (path.size() > extension.size() && ToLowerCase(path.substr(path.size() - extension.size())) == extension) {
			out.push_back(path);
		}
		iterator.increment(error);
	}
	// Folder by folder, whatever the case
	std::vector<std::pair<std::string, std::string>> keyed;
	for (std::string& path : out) {
		std::string key = ToLowerCase(path);
		std::replace(key.begin(), key.end(), '/', '\1');
		keyed.emplace_back(std::move(key), std::move(path));
	}
	std::sort(keyed.begin(), keyed.end());
	out.clear();
	for (auto& [key, path] : keyed) {
		out.push_back(std::move(path));
	}
	return out;
}
// The folder with the .hproj file, or else the outermost Scripts folder, or else none
std::string ProjectFolder(const std::string& path) {
	std::string scripts;
	for (size_t slash = path.rfind('/'); slash != std::string::npos && slash > 2; slash = path.rfind('/', slash - 1)) {
		const std::string folder = path.substr(0, slash);
		std::error_code error;
		for (fs::directory_iterator iterator(ToPath(folder), error), end; !error && iterator != end; iterator.increment(error)) {
			if (ToLowerCase(FromPath(iterator->path().extension())) == ".hproj") {
				return folder;
			}
		}
		if (ToLowerCase(folder.substr(folder.rfind('/') + 1)) == "scripts") {
			scripts = folder;
		}
	}
	return scripts;
}

std::string PathOfUri(const std::string& uri) {
	if (uri.compare(0, 7, "file://") != 0) {
		return "";
	}
	std::string out;
	for (size_t i = 7; i < uri.size(); i++) {
		if (uri[i] == '%' && i + 2 < uri.size()) {
			out += (char)strtol(uri.substr(i + 1, 2).c_str(), nullptr, 16);
			i += 2;
		}
		else {
			out += uri[i];
		}
	}
	if (out.size() > 2 && out[0] == '/' && out[2] == ':') {
		out.erase(0, 1); // /C:/...
	}
	else if (!out.empty() && out[0] != '/') {
		out.insert(0, "//"); // A computer on the network
	}
	return out;
}
std::string UriOfPath(const std::string& path) {
	std::string out = path.compare(0, 2, "//") == 0 ? "file:" : path[0] == '/' ? "file://" : "file:///";
	for (const char character : path) {
		if (isalnum((unsigned char)character) || (character && strchr("/-._~", character))) {
			out += character;
		}
		else {
			char code[8];
			snprintf(code, sizeof code, "%%%02X", (unsigned char)character);
			out += code;
		}
	}
	return out;
}
std::string KeyOfUri(const std::string& uri) {
	std::string path = PathOfUri(uri);
	if (path.empty()) {
		return uri;
	}
	std::replace(path.begin(), path.end(), '\\', '/');
#ifdef _WIN32
	path = ToLowerCase(path);
#endif
	return path;
}

}
