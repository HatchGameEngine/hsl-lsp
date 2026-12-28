#include "Project.h"
#include <cstdio>
#include <cstring>
#include <memory>

std::string ToUTF8(const std::wstring& str) {
	std::string out(WideCharToMultiByte(CP_UTF8, 0, str.data(), (int)str.size(), nullptr, 0, nullptr, nullptr), '\0');
	WideCharToMultiByte(CP_UTF8, 0, str.data(), (int)str.size(), out.data(), (int)out.size(), nullptr, nullptr);
	return out;
}
std::wstring ToWide(const std::string& str) {
	std::wstring out(MultiByteToWideChar(CP_UTF8, 0, str.data(), (int)str.size(), nullptr, 0), L'\0');
	MultiByteToWideChar(CP_UTF8, 0, str.data(), (int)str.size(), out.data(), (int)out.size());
	return out;
}
std::string KeyOf(const std::wstring& path) {
	std::wstring lower = path;
	CharLowerBuffW(lower.data(), (DWORD)lower.size());
	return ToUTF8(lower);
}

// Unsaved documents only have a name
std::string UriOf(const std::wstring& path) {
	std::string out = "file:///";
	if (path.find(L'\\') == std::wstring::npos) {
		out = "untitled:";
	}
	else if (path.compare(0, 2, L"\\\\") == 0) {
		out = "file:";
	}

	for (char character : ToUTF8(path)) {
		if (isalnum((unsigned char)character) || (character && strchr("-._~", character))) {
			out += character;
		}
		else if (character == '\\') {
			out += '/';
		}
		else {
			char code[8];
			sprintf_s(code, "%%%02X", (unsigned char)character);
			out += code;
		}
	}

	return out;
}
std::wstring PathOfUri(const std::string& uri) {
	bool file = uri.compare(0, 7, "file://") == 0;
	std::string out;

	for (size_t i = file ? 7 : uri.find(':') + 1; i < uri.size(); i++) {
		if (uri[i] == '%' && i + 2 < uri.size()) {
			out += (char)strtol(uri.substr(i + 1, 2).c_str(), nullptr, 16);
			i += 2;
		}
		else {
			out += file && uri[i] == '/' ? '\\' : uri[i];
		}
	}

	if (file && out.size() > 2 && out[0] == '\\' && out[2] == ':') {
		out.erase(0, 1);
	}
	else if (file && !out.empty() && out[0] != '\\') {
		out.insert(0, "\\\\");
	}

	return ToWide(out);
}

static bool HasFile(const std::wstring& pattern) {
	WIN32_FIND_DATAW data;
	HANDLE handle = FindFirstFileW(pattern.c_str(), &data);

	if (handle == INVALID_HANDLE_VALUE) {
		return false;
	}

	FindClose(handle);
	return true;
}
// Uses the folder with the .hproj, then the outermost Scripts folder, then the script's own folder
Root ProjectRoot(const std::wstring& path) {
	if (path.find(L'\\') == std::wstring::npos) {
		return {};
	}

	std::wstring scripts;
	std::wstring own;

	for (size_t slash = path.rfind(L'\\'); slash != std::wstring::npos && slash > 2; slash = path.rfind(L'\\', slash - 1)) {
		std::wstring folder = path.substr(0, slash);
		if (own.empty()) {
			own = folder;
		}

		if (HasFile(folder + L"\\*.hproj")) {
			return {folder, true};
		}

		size_t name = folder.rfind(L'\\');
		if (name != std::wstring::npos && _wcsicmp(folder.c_str() + name + 1, L"Scripts") == 0) {
			scripts = folder;
		}
	}

	return scripts.empty() ? Root{own, false} : Root{scripts, true};
}
bool ReadTextFile(const std::wstring& path, std::string& out) {
	HANDLE handle =
		CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
	if (handle == INVALID_HANDLE_VALUE) {
		return false;
	}

	DWORD size = GetFileSize(handle, nullptr);
	DWORD got = 0;
	bool success = size != INVALID_FILE_SIZE && size < 64u << 20;

	if (success) {
		out.resize(size);
		success = !size || ReadFile(handle, out.data(), size, &got, nullptr);
		out.resize(got);
	}

	CloseHandle(handle);
	if (success && out.compare(0, 3, "\xEF\xBB\xBF") == 0) {
		out.erase(0, 3); // Skip the BOM
	}

	return success;
}

void Project::Open(const Root& root, HWND window, UINT message) {
	Close();
	RootFolder = root;
	CurrentGeneration++;

	if (RootFolder.Folder.empty()) {
		return;
	}

	Stopping = false;
	StopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
	Thread = std::thread([this, window, message] {
		try {
			Run(window, message);
		}
		catch (...) {
		}
	});
}
void Project::Close() {
	Stopping = true;
	if (StopEvent) {
		SetEvent(StopEvent);
	}

	if (Thread.joinable()) {
		Thread.join();
	}

	if (StopEvent) {
		CloseHandle(StopEvent);
	}

	StopEvent = nullptr;
	RootFolder = {};
}
void Project::Find(const std::wstring& dir, int depth, std::map<std::wstring, Stamp>& known, std::vector<Change>& changes) const {
	WIN32_FIND_DATAW data;
	HANDLE handle =
		FindFirstFileExW((dir + L"\\*").c_str(), FindExInfoBasic, &data, FindExSearchNameMatch, nullptr, FIND_FIRST_EX_LARGE_FETCH);
	if (handle == INVALID_HANDLE_VALUE) {
		return;
	}

	do {
		if (Stopping || known.size() > 20000) {
			break;
		}

		std::wstring name = data.cFileName;
		if (data.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
			// Skip links since they could loop forever
			if (RootFolder.Deep && name[0] != L'.' && !(data.dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) && depth < 20) {
				Find(dir + L'\\' + name, depth + 1, known, changes);
			}

			continue;
		}

		if (name.size() < 4 || _wcsicmp(name.c_str() + name.size() - 4, L".hsl") != 0) {
			continue;
		}

		std::wstring path = dir + L'\\' + name;
		auto [file, isNew] = known.try_emplace(path, Stamp{data.ftLastWriteTime, data.nFileSizeLow, true});

		if (isNew || CompareFileTime(&file->second.Time, &data.ftLastWriteTime) || file->second.Size != data.nFileSizeLow) {
			changes.push_back({path, isNew ? Created : Changed});
		}

		file->second = {data.ftLastWriteTime, data.nFileSizeLow, true};
	} while (FindNextFileW(handle, &data));
	FindClose(handle);
}
void Project::Run(HWND window, UINT message) {
	HANDLE watch = FindFirstChangeNotificationW(RootFolder.Folder.c_str(), RootFolder.Deep,
		FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_DIR_NAME | FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
	std::map<std::wstring, Stamp> known;

	for (bool first = true; !Stopping; first = false) {
		for (auto& [path, stamp] : known) {
			stamp.Seen = false;
		}

		auto batch = std::make_unique<Batch>();
		batch->GetGeneration = CurrentGeneration;
		Find(RootFolder.Folder, 0, known, batch->Changes);

		for (auto entry = known.begin(); entry != known.end() && !Stopping;) {
			if (entry->second.Seen) {
				++entry;
				continue;
			}

			batch->Changes.push_back({entry->first, Deleted});
			entry = known.erase(entry);
		}

		// The server already reads the whole project by itself
		if (first && RootFolder.Deep) {
			batch->Changes.clear();
		}

		if (!Stopping && !batch->Changes.empty() && PostMessageW(window, message, 0, (LPARAM)batch.get())) {
			batch.release();
		}

		if (watch == INVALID_HANDLE_VALUE) {
			break;
		}

		const HANDLE events[] = {StopEvent, watch};
		if (WaitForMultipleObjects(2, events, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) {
			break;
		}

		if (WaitForSingleObject(StopEvent, 300) == WAIT_OBJECT_0) {
			break;
		}

		if (!FindNextChangeNotification(watch)) {
			break;
		}
	}

	if (watch != INVALID_HANDLE_VALUE) {
		FindCloseChangeNotification(watch);
	}
}
