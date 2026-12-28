#ifndef HSLNPP_PROJECT_H
#define HSLNPP_PROJECT_H

#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <atomic>
#include <map>
#include <string>
#include <thread>
#include <vector>

std::string ToUTF8(const std::wstring& str);
std::wstring ToWide(const std::string& str);
std::string KeyOf(const std::wstring& path); // Ignores case
std::string UriOf(const std::wstring& path);
std::wstring PathOfUri(const std::string& uri);
bool ReadTextFile(const std::wstring& path, std::string& out);
struct Root {
	std::wstring Folder;
	bool Deep = true; // If subfolders are included
};
Root ProjectRoot(const std::wstring& path);

// Watches the project's folder for scripts that change on disk
class Project {
public:
	enum Kind {
		Created = 1,
		Changed,
		Deleted
	};
	struct Change {
		std::wstring Path;
		Kind ChangeKind;
	};
	struct Batch {
		int GetGeneration;
		std::vector<Change> Changes;
	};

	void Open(const Root& root, HWND window, UINT message);
	void Close();
	const Root& GetRoot() const {
		return RootFolder;
	}
	int GetGeneration() const {
		return CurrentGeneration;
	}
	~Project() {
		Close();
	}

private:
	struct Stamp {
		FILETIME Time;
		DWORD Size;
		bool Seen;
	};
	void Run(HWND window, UINT message);
	void Find(const std::wstring& folder, int depth, std::map<std::wstring, Stamp>& known, std::vector<Change>& changes) const;
	Root RootFolder;
	std::thread Thread;
	std::atomic<bool> Stopping = false;
	HANDLE StopEvent = nullptr;
	int CurrentGeneration = 0;
};

#endif /* HSLNPP_PROJECT_H */
