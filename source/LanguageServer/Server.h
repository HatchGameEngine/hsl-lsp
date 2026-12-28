#ifndef LSP_SERVER_H
#define LSP_SERVER_H

#include <LanguageServer/JSON.h>
#include <LanguageServer/ScriptChecker.h>
#include <LanguageServer/Service.h>
#include <deque>
#include <functional>
#include <map>
#include <set>

namespace lsp {

class Server {
public:
	Server(std::string builtInAPI, std::function<void(const std::string&)> send);
	void Receive(const std::string& message);
	bool DoWork(); // Does a little of what's waiting, such as reading scripts. False if there's nothing
	bool HasExited() const {
		return Exiting;
	}
	int GetExitCode() const {
		return ShutDown ? 0 : 1;
	}

private:
	struct Document {
		std::string Uri;
		bool Open = false, Dirty = false;
		long long Version = -1;
	};

	std::string BuiltInAPI;
	std::function<void(const std::string&)> SendFunction;
	std::unique_ptr<Service> ServicePtr;
	std::unique_ptr<ScriptChecker> CheckerPtr;
	std::map<std::string, Document> Documents; // By key. The scripts on disk that aren't open are here too
	std::map<std::string, std::vector<int>> LineStarts;
	std::set<std::string> Folders, Published;
	std::deque<std::string> ToRead, ToCheck;
	bool ShutDown = false, Exiting = false, Initialized = false;
	long long LastID = 0;

	// What the editor can do as well as settings
	bool UseUTF8 = false, UseSnippets = false, UseNestedSymbols = false, CanWatchFiles = false, ShowErrors = true, ShowWarnings = true,
		 CheckWorkspace = true;
	std::string EnginePath;

	Json Handle(const std::string& method, const Json& params);
	void Notify(const std::string& method, Json params);
	void ApplySettings(const Json* settings);
	void LoadAPI();

	void AddFolder(const std::string& path);
	void RemoveFolder(const std::string& path);
	void AddFile(const std::string& path);
	void RemoveFile(const std::string& key);
	void SetText(const std::string& key, std::string text);
	void CheckScript(const std::string& key);
	void Publish(const std::string& key, std::vector<Json> diagnostics);

	const File* GetFile(const Json& params, std::string& key) const;
	const std::vector<int>& GetLines(const File& file);
	int GetOffset(const File& file, const Json* position);
	Json GetPosition(const File& file, int offset);
	Json GetRange(const File& file, int start, int end);
	Json GetLocation(const Item& item);

	Json Initialize(const Json& params);
	Json Completion(const Json& params);
	Json Resolve(const Json& params);
	Json Hover(const Json& params);
	Json SignatureHelp(const Json& params);
	Json Definition(const Json& params);
	Json DocumentSymbols(const Json& params);
	Json WorkspaceSymbols(const Json& params);
};

}

#endif /* LSP_SERVER_H */
