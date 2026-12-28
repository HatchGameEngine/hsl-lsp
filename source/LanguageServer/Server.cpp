#include <LanguageServer/Server.h>
#include <LanguageServer/EngineAPI.h>
#include <LanguageServer/Files.h>
#include <algorithm>
#include <cctype>

namespace lsp {

struct MethodNotFound {};

struct Snippet {
	const char* Word;
	const char* Body;
};
const Snippet SNIPPETS[] = {
	{"class", "class ${1:Name} < ${2:Entity} {\n\tevent Create() {\n\t\t$0\n\t}\n\n\tevent Update() {\n\t}\n}"},
	{"event", "event ${1:Name}($2) {\n\t$0\n}"},
	{"if", "if (${1:condition}) {\n\t$0\n}"},
	{"for", "for (var ${1:i} = 0; $1 < ${2:count}; $1++) {\n\t$0\n}"},
	{"foreach", "foreach (${1:item} in ${2:list}) {\n\t$0\n}"},
	{"repeat", "repeat (${1:count}, ${2:i}) {\n\t$0\n}"},
	{"while", "while (${1:condition}) {\n\t$0\n}"},
	{"with", "with (${1:Class} as ${2:entity}) {\n\t$0\n}"},
	{"switch", "switch (${1:value}) {\n\tcase ${2:1}:\n\t\t$0\n\t\tbreak;\n\tdefault:\n\t\tbreak;\n}"},
	{"hitbox", "hitbox{${1:-10}, ${2:-10}, ${3:10}, ${4:10}}"},
};

static int CompletionKind(Kind kind) {
	switch (kind) {
	case Kind::Function:
		return 3;
	case Kind::Method:
		return 2;
	case Kind::Constructor:
		return 4;
	case Kind::Event:
		return 3;
	case Kind::Field:
	case Kind::ClassField:
	case Kind::Static:
		return 5;
	case Kind::Constant:
		return 21;
	case Kind::EnumMember:
		return 20;
	case Kind::Enum:
		return 13;
	case Kind::Class:
		return 7;
	case Kind::Namespace:
		return 9;
	case Kind::Keyword:
		return 14;
	default:
		return 6;
	}
}
static int SymbolKind(Kind kind) {
	switch (kind) {
	case Kind::Function:
	case Kind::Event:
		return 12;
	case Kind::Method:
		return 6;
	case Kind::Constructor:
		return 9;
	case Kind::Field:
	case Kind::ClassField:
	case Kind::Static:
		return 8;
	case Kind::Constant:
		return 14;
	case Kind::EnumMember:
		return 22;
	case Kind::Enum:
		return 10;
	case Kind::Class:
		return 5;
	case Kind::Namespace:
		return 3;
	default:
		return 13;
	}
}
static bool Wants(const Json& params, std::initializer_list<std::string_view> keys) {
	const Json* value = params.GetPath(keys);
	return value && value->BoolValue;
}
static bool Contains(const Json* list, std::string_view value) {
	return list && std::any_of(list->ArrayValue.begin(), list->ArrayValue.end(), [&](const Json& entry) {
		return entry.StringValue == value;
	});
}
static Json Markdown(std::string text) {
	return CreateObject({{"kind", CreateString("markdown")}, {"value", CreateString(std::move(text))}});
}
static std::string Describe(const Item& item) {
	const std::string doc = GetDocumentation(item);
	return "```hsl\n" + GetLabel(item).Text + "\n```" + (doc.empty() ? "" : "\n\n" + doc);
}

Server::Server(std::string builtInAPI, std::function<void(const std::string&)> send) :
	BuiltInAPI(std::move(builtInAPI)), SendFunction(std::move(send)) {}

// Messages
void Server::Notify(const std::string& method, Json params) {
	std::string out;
	WriteJson(CreateObject({{"jsonrpc", CreateString("2.0")}, {"method", CreateString(method)}, {"params", std::move(params)}}), out);
	SendFunction(out);
}
void Server::Receive(const std::string& text) {
	Json reply = CreateObject({{"jsonrpc", CreateString("2.0")}});
	auto fail = [&](int code, const std::string& message) {
		reply.Set("error", CreateObject({{"code", CreateNumber(code)}, {"message", CreateString(message)}}));
	};
	bool answer = true;
	try {
		const Json message = JsonReader(text).Read();
		const Json* id = message.Get("id");
		const Json* params = message.Get("params");
		const std::string method = message.GetText("method");
		if (method.empty()) {
			return;
		}
		answer = id != nullptr;
		reply.Set("id", id ? *id : Json());
		if (!ServicePtr && method != "initialize" && method != "exit") {
			if (answer) {
				fail(-32002, "The server hasn't been initialized");
			}
		}
		else if (ShutDown && method != "exit") {
			if (answer) {
				fail(-32600, "The server is shutting down");
			}
		}
		else {
			static const Json none = CreateObject();
			try {
				reply.Set("result", Handle(method, params ? *params : none));
			}
			catch (const MethodNotFound&) {
				fail(-32601, "Unknown method: " + method);
			}
			catch (const std::exception& error) {
				fail(-32603, error.what());
			}
		}
	}
	catch (const std::exception& error) {
		if (!reply.Get("id")) {
			reply.Set("id", Json());
		}
		fail(-32700, error.what());
	}
	if (!answer) {
		return;
	}
	std::string out;
	WriteJson(reply, out);
	SendFunction(out);
}
Json Server::Handle(const std::string& method, const Json& params) {
	const Json* document = params.Get("textDocument");
	const std::string uri = document ? document->GetText("uri") : "";
	const std::string key = KeyOfUri(uri);
	if (method == "initialize") {
		return Initialize(params);
	}
	if (method == "initialized") {
		Initialized = true;
		if (CanWatchFiles) {
			std::string out;
			const Json options = CreateObject({{"watchers", CreateArray({CreateObject({{"globPattern", CreateString("**/*.hsl")}})})}});
			const Json registration = CreateObject({{"id", CreateString("scripts")},
				{"method", CreateString("workspace/didChangeWatchedFiles")}, {"registerOptions", options}});
			WriteJson(CreateObject({{"jsonrpc", CreateString("2.0")}, {"id", CreateNumber(++LastID)},
						  {"method", CreateString("client/registerCapability")},
						  {"params", CreateObject({{"registrations", CreateArray({registration})}})}}),
				out);
			SendFunction(out);
		}
	}
	else if (method == "shutdown") {
		ShutDown = true;
	}
	else if (method == "exit") {
		Exiting = true;
	}
	else if (method == "textDocument/didOpen") {
		Document& opened = Documents[key];
		opened.Uri = uri;
		opened.Open = true;
		opened.Version = document->GetNumber("version", -1);
		SetText(key, document->GetText("text"));
		// It can be from a project that isn't open in the editor
		const std::string path = PathOfUri(uri);
		if (!path.empty()) {
			const bool known = std::any_of(Folders.begin(), Folders.end(), [&](const std::string& folder) {
				return key.compare(0, folder.size() + 1, folder + '/') == 0;
			});
			const std::string folder = known ? "" : ProjectFolder(path);
			if (!folder.empty()) {
				AddFolder(folder);
			}
		}
	}
	else if (method == "textDocument/didChange") {
		auto known = Documents.find(key);
		const Json* changes = params.Get("contentChanges");
		if (known == Documents.end() || !changes || changes->ArrayValue.empty()) {
			return {};
		}
		known->second.Version = document->GetNumber("version", -1);
		const File* file = ServicePtr->GetFile(key);
		std::string text = file ? file->Source : "";
		for (const Json& change : changes->ArrayValue) {
			const Json* range = change.Get("range");
			if (!range) {
				text = change.GetText("text");
				continue;
			}
			File now;
			now.Uri = key;
			now.Source = text;
			LineStarts.erase(key);
			const int start = GetOffset(now, range->Get("start"));
			const int end = std::max(start, GetOffset(now, range->Get("end")));
			text.replace(start, end - start, change.GetText("text"));
		}
		SetText(key, std::move(text));
	}
	else if (method == "textDocument/didClose") {
		Documents[key].Open = false;
		const std::string path = PathOfUri(uri);
		std::string text;
		// Unsaved changes are gone now, so go back to what's on disk
		if (!path.empty() && ReadTextFile(path, text)) {
			SetText(key, std::move(text));
		}
		else {
			RemoveFile(key);
		}
	}
	else if (method == "workspace/didChangeWatchedFiles") {
		if (const Json* changes = params.Get("changes")) {
			for (const Json& change : changes->ArrayValue) {
				const std::string changedKey = KeyOfUri(change.GetText("uri"));
				auto document = Documents.find(changedKey);
				if (document != Documents.end() && document->second.Open) {
					continue;
				}
				if (change.GetNumber("type") == 3) {
					RemoveFile(changedKey);
				}
				else {
					ToRead.push_back(PathOfUri(change.GetText("uri")));
				}
			}
		}
	}
	else if (method == "workspace/didChangeWorkspaceFolders") {
		if (const Json* removed = params.GetPath({"event", "removed"})) {
			for (const Json& folder : removed->ArrayValue) {
				RemoveFolder(PathOfUri(folder.GetText("uri")));
			}
		}
		if (const Json* added = params.GetPath({"event", "added"})) {
			for (const Json& folder : added->ArrayValue) {
				AddFolder(PathOfUri(folder.GetText("uri")));
			}
		}
	}
	else if (method == "workspace/didChangeConfiguration") {
		const Json* all = params.Get("settings");
		const std::string before = EnginePath;
		ApplySettings(all && all->Get("hsl") ? all->Get("hsl") : all);
		if (EnginePath != before) {
			LoadAPI();
		}
		ToCheck.clear();
		for (auto& [known, entry] : Documents) {
			ToCheck.push_back(known);
		}
	}
	else if (method == "textDocument/completion") {
		return Completion(params);
	}
	else if (method == "completionItem/resolve") {
		return Resolve(params);
	}
	else if (method == "textDocument/hover") {
		return Hover(params);
	}
	else if (method == "textDocument/signatureHelp") {
		return SignatureHelp(params);
	}
	else if (method == "textDocument/definition") {
		return Definition(params);
	}
	else if (method == "textDocument/documentSymbol") {
		return DocumentSymbols(params);
	}
	else if (method == "workspace/symbol") {
		return WorkspaceSymbols(params);
	}
	else {
		throw MethodNotFound();
	}
	return {};
}
Json Server::Initialize(const Json& params) {
	auto capability = [&](std::initializer_list<std::string_view> keys) {
		const Json* capabilities = params.Get("capabilities");
		return capabilities && Wants(*capabilities, keys);
	};
	const Json* encodings = params.GetPath({"capabilities", "general", "positionEncodings"});
	UseUTF8 = Contains(encodings, "utf-8");
	UseSnippets = capability({"textDocument", "completion", "completionItem", "snippetSupport"});
	UseNestedSymbols = capability({"textDocument", "documentSymbol", "hierarchicalDocumentSymbolSupport"});
	CanWatchFiles = capability({"workspace", "didChangeWatchedFiles", "dynamicRegistration"});
	ApplySettings(params.Get("initializationOptions"));
	LoadAPI();
	const Json* open = params.Get("workspaceFolders");
	if (open && !open->ArrayValue.empty()) {
		for (const Json& folder : open->ArrayValue) {
			AddFolder(PathOfUri(folder.GetText("uri")));
		}
	}
	else if (!params.GetText("rootUri").empty()) {
		AddFolder(PathOfUri(params.GetText("rootUri")));
	}

	const Json sync = CreateObject({{"openClose", CreateBool(true)}, {"change", CreateNumber(2)}});
	const Json completions = CreateObject({{"triggerCharacters", CreateArray({CreateString(".")})}, {"resolveProvider", CreateBool(true)}});
	const Json signatures = CreateObject({{"triggerCharacters", CreateArray({CreateString("("), CreateString(",")})}});
	const Json workspace =
		CreateObject({{"workspaceFolders", CreateObject({{"supported", CreateBool(true)}, {"changeNotifications", CreateBool(true)}})}});
	Json capabilities = CreateObject(
		{{"positionEncoding", CreateString(UseUTF8 ? "utf-8" : "utf-16")}, {"textDocumentSync", sync}, {"completionProvider", completions},
			{"signatureHelpProvider", signatures}, {"hoverProvider", CreateBool(true)}, {"definitionProvider", CreateBool(true)},
			{"documentSymbolProvider", CreateBool(true)}, {"workspaceSymbolProvider", CreateBool(true)}, {"workspace", workspace}});
	return CreateObject({{"capabilities", std::move(capabilities)},
		{"serverInfo", CreateObject({{"name", CreateString("hsl-lsp")}, {"version", CreateString("0.1.0")}})}});
}
void Server::ApplySettings(const Json* settings) {
	if (!settings) {
		return;
	}
	auto flag = [&](std::initializer_list<std::string_view> keys, bool& value) {
		const Json* setting = settings->GetPath(keys);
		if (setting && setting->ValueType == Json::Bool) {
			value = setting->BoolValue;
		}
	};
	flag({"diagnostics", "enabled"}, ShowErrors);
	flag({"diagnostics", "warnings"}, ShowWarnings);
	flag({"diagnostics", "checkWorkspace"}, CheckWorkspace);
	const Json* path = settings->Get("enginePath");
	if (path && path->ValueType == Json::String) {
		EnginePath = path->StringValue;
	}
	std::replace(EnginePath.begin(), EnginePath.end(), '\\', '/');
}
// The API comes from the engine's source if there's a path to it
void Server::LoadAPI() {
	std::unique_ptr<Service> fresh;
	if (!EnginePath.empty()) {
		try {
			fresh = std::make_unique<Service>(ReadEngine(EnginePath).Text);
		}
		catch (const std::exception& error) {
			Notify("window/showMessage",
				CreateObject({{"type", CreateNumber(2)},
					{"message",
						CreateString(std::string("HSL: couldn't read hsl.enginePath, so using the built-in API. ") + error.what())}}));
		}
	}
	if (!fresh) {
		fresh = std::make_unique<Service>(BuiltInAPI);
	}
	if (ServicePtr) {
		for (auto& [key, document] : Documents) {
			if (const File* file = ServicePtr->GetFile(key)) {
				fresh->Update(IndexFile(key, file->Source));
			}
		}
	}
	ServicePtr = std::move(fresh);
	CheckerPtr = std::make_unique<ScriptChecker>(ServicePtr->GetConstants());
}

// Scripts
void Server::AddFolder(const std::string& path) {
	std::string folder = path;
	while (folder.size() > 1 && folder.back() == '/') {
		folder.pop_back();
	}
	if (folder.empty() || !Folders.insert(KeyOfUri(UriOfPath(folder))).second) {
		return;
	}
	for (std::string& file : FindFiles(folder, ".hsl")) {
		ToRead.push_back(std::move(file));
	}
}
void Server::RemoveFolder(const std::string& path) {
	std::string folder = path;
	while (folder.size() > 1 && folder.back() == '/') {
		folder.pop_back();
	}
	const std::string key = KeyOfUri(UriOfPath(folder));
	if (folder.empty() || !Folders.erase(key)) {
		return;
	}
	// What's open stays and so does what's in another folder
	auto gone = [&](const std::string& file) {
		auto isIn = [&](const std::string& folder) {
			return file.compare(0, folder.size() + 1, folder + '/') == 0;
		};
		return isIn(key) && std::none_of(Folders.begin(), Folders.end(), isIn);
	};
	ToRead.erase(std::remove_if(ToRead.begin(), ToRead.end(),
					 [&](const std::string& path) {
						 return gone(KeyOfUri(UriOfPath(path)));
					 }),
		ToRead.end());
	std::vector<std::string> old;
	for (auto& [known, entry] : Documents) {
		if (!entry.Open && gone(known)) {
			old.push_back(known);
		}
	}
	for (const std::string& oldKey : old) {
		RemoveFile(oldKey);
	}
}
void Server::AddFile(const std::string& path) {
	const std::string uri = UriOfPath(path);
	const std::string key = KeyOfUri(uri);
	Document& document = Documents[key];
	if (document.Open) {
		return;
	}
	std::string text;
	if (!ReadTextFile(path, text)) {
		return RemoveFile(key);
	}
	if (document.Uri.empty()) {
		document.Uri = uri;
	}
	SetText(key, std::move(text));
}
void Server::RemoveFile(const std::string& key) {
	Publish(key, {});
	ServicePtr->Remove(key);
	LineStarts.erase(key);
	Documents.erase(key);
}
void Server::SetText(const std::string& key, std::string text) {
	LineStarts.erase(key);
	ServicePtr->Update(IndexFile(key, std::move(text)));
	Document& document = Documents[key];
	if (document.Dirty) {
		return;
	}
	document.Dirty = true;
	if (document.Open) {
		ToCheck.push_front(key);
	}
	else {
		ToCheck.push_back(key);
	}
}
bool Server::DoWork() {
	if (!Initialized) {
		return false;
	}
	// Whatever's open first, then every script's names, then the errors in the rest
	const bool urgent = !ToCheck.empty() && Documents.count(ToCheck.front()) && Documents[ToCheck.front()].Open;
	if (!ToRead.empty() && !urgent) {
		const std::string path = std::move(ToRead.front());
		ToRead.pop_front();
		AddFile(path);
		return true;
	}
	if (ToCheck.empty()) {
		return false;
	}
	const std::string key = std::move(ToCheck.front());
	ToCheck.pop_front();
	CheckScript(key);
	return true;
}
void Server::CheckScript(const std::string& key) {
	auto document = Documents.find(key);
	const File* file = ServicePtr->GetFile(key);
	if (document == Documents.end() || !file) {
		return;
	}
	document->second.Dirty = false;
	const bool open = document->second.Open;
	std::vector<Json> out;
	if (ShowErrors && (open || CheckWorkspace)) {
		// Warnings are only for the files being worked on
		for (const hsl::CompilerDiagnostic& problem : CheckerPtr->Check(file->Source, open && ShowWarnings)) {
			const int size = (int)file->Source.size();
			int start = std::min((int)problem.Offset, size);
			int end = std::min(start + (int)problem.Length, size);
			// An error at the end of the file has nothing to underline, so we take what's before it
			if (start == end) {
				while (start > 0 && isspace((unsigned char)file->Source[start - 1])) {
					start--;
				}
				end = start;
				if (start > 0) {
					start--;
				}
			}
			const bool hint = problem.Message.size() > 13 && problem.Message.compare(problem.Message.size() - 13, 13, "can be const.") == 0;
			const bool unused = !problem.IsError && problem.Message.find("is unused.") != std::string::npos;
			Json diagnostic = CreateObject({{"range", GetRange(*file, start, end)},
				{"severity",
					CreateNumber(problem.IsError ? 1
							: hint               ? 4
												 : 2)},
				{"source", CreateString("hsl")}, {"message", CreateString(problem.Message)}});
			if (unused) {
				diagnostic.Set("tags", CreateArray({CreateNumber(1)}));
			}
			out.push_back(std::move(diagnostic));
		}
	}
	Publish(key, std::move(out));
}
void Server::Publish(const std::string& key, std::vector<Json> diagnostics) {
	auto document = Documents.find(key);
	if (document == Documents.end() || (diagnostics.empty() && !Published.count(key) && !document->second.Open)) {
		return;
	}
	if (diagnostics.empty()) {
		Published.erase(key);
	}
	else {
		Published.insert(key);
	}
	Json params = CreateObject({{"uri", CreateString(document->second.Uri)}, {"diagnostics", CreateArray(std::move(diagnostics))}});
	if (document->second.Open && document->second.Version >= 0) {
		params.Set("version", CreateNumber(document->second.Version));
	}
	Notify("textDocument/publishDiagnostics", std::move(params));
}

// Positions are lines and columns for the editor but bytes here
const std::vector<int>& Server::GetLines(const File& file) {
	std::vector<int>& lines = LineStarts[file.Uri];
	if (lines.empty()) {
		lines.push_back(0);
		for (int i = 0; i < (int)file.Source.size(); i++) {
			if (file.Source[i] == '\n' || (file.Source[i] == '\r' && (i + 1 >= (int)file.Source.size() || file.Source[i + 1] != '\n'))) {
				lines.push_back(i + 1);
			}
		}
	}
	return lines;
}
int Server::GetOffset(const File& file, const Json* position) {
	const std::vector<int>& lines = GetLines(file);
	const long long line = position ? std::max(0LL, position->GetNumber("line")) : 0;
	const long long column = position ? std::max(0LL, position->GetNumber("character")) : 0;
	if (line >= (long long)lines.size()) {
		return (int)file.Source.size();
	}
	int i = lines[(size_t)line];
	int end = line + 1 < (long long)lines.size() ? lines[(size_t)line + 1] : (int)file.Source.size();
	while (end > i && (file.Source[end - 1] == '\n' || file.Source[end - 1] == '\r')) {
		end--;
	}
	if (UseUTF8) {
		return (int)std::min<long long>(i + column, end);
	}
	for (long long units = 0; i < end && units < column;) {
		const unsigned char character = file.Source[i];
		units += character >= 0xF0 ? 2 : 1;
		i++;
		while (i < end && ((unsigned char)file.Source[i] & 0xC0) == 0x80) {
			i++;
		}
	}
	return i;
}
Json Server::GetPosition(const File& file, int offset) {
	const std::vector<int>& lines = GetLines(file);
	offset = std::max(0, std::min(offset, (int)file.Source.size()));
	const size_t line = std::upper_bound(lines.begin(), lines.end(), offset) - lines.begin() - 1;
	int column = offset - lines[line];
	if (!UseUTF8) {
		column = 0;
		for (int i = lines[line]; i < offset; i++) {
			const unsigned char character = file.Source[i];
			if ((character & 0xC0) != 0x80) {
				column += character >= 0xF0 ? 2 : 1;
			}
		}
	}
	return CreateObject({{"line", CreateNumber((long long)line)}, {"character", CreateNumber(column)}});
}
Json Server::GetRange(const File& file, int start, int end) {
	return CreateObject({{"start", GetPosition(file, start)}, {"end", GetPosition(file, end)}});
}
Json Server::GetLocation(const Item& item) {
	auto document = Documents.find(item.SourceFile->Uri);
	return CreateObject({{"uri", CreateString(document == Documents.end() ? item.SourceFile->Uri : document->second.Uri)},
		{"range", GetRange(*item.SourceFile, item.Start, item.End)}});
}
const File* Server::GetFile(const Json& params, std::string& key) const {
	const Json* uri = params.GetPath({"textDocument", "uri"});
	key = uri ? KeyOfUri(uri->StringValue) : "";
	return ServicePtr->GetFile(key);
}

Json Server::Completion(const Json& params) {
	std::string key;
	const File* file = GetFile(params, key);
	if (!file) {
		return {};
	}
	const int offset = GetOffset(*file, params.Get("position"));
	int start = offset;
	while (start > 0 && IsIdent(file->Source[start - 1])) {
		start--;
	}
	const Json data = CreateObject({{"key", CreateString(key)}, {"offset", CreateNumber(offset)}});
	std::vector<Json> out;
	bool keywords = false;
	for (const Item* i : ServicePtr->Complete(key, offset)) {
		// The word that's being typed is in the script now, but it isn't a suggestion
		if (i->SourceFile == file && i->Start == start && i->End == offset) {
			continue;
		}
		Json item = CreateObject({{"label", CreateString(i->Name)}, {"kind", CreateNumber(CompletionKind(i->ItemKind))}});
		if (i->ItemKind == Kind::Keyword) {
			keywords = true;
		}
		else {
			item.Set("data", data);
		}
		if (i->Deprecated) {
			item.Set("tags", CreateArray({CreateNumber(1)}));
		}
		out.push_back(std::move(item));
	}
	if (keywords && UseSnippets) {
		for (const Snippet& snippet : SNIPPETS) {
			out.push_back(CreateObject({{"label", CreateString(snippet.Word)}, {"kind", CreateNumber(15)},
				{"detail", CreateString("snippet")}, {"insertText", CreateString(snippet.Body)}, {"insertTextFormat", CreateNumber(2)}}));
		}
	}
	return CreateArray(std::move(out));
}
Json Server::Resolve(const Json& params) {
	Json out = params;
	const Json* data = params.Get("data");
	if (!data) {
		return out;
	}
	for (const Item* i : ServicePtr->Complete(data->GetText("key"), (int)data->GetNumber("offset"))) {
		if (i->Name != params.GetText("label") || i->ItemKind == Kind::Keyword) {
			continue;
		}
		out.Set("detail", CreateString(GetLabel(*i).Text));
		const std::string doc = GetDocumentation(*i);
		if (!doc.empty()) {
			out.Set("documentation", Markdown(doc));
		}
		break;
	}
	return out;
}
Json Server::Hover(const Json& params) {
	std::string key;
	const File* file = GetFile(params, key);
	if (!file) {
		return {};
	}
	const Service::Found found = ServicePtr->SymbolsAt(key, GetOffset(*file, params.Get("position")));
	if (!found.Valid || found.ItemList.empty()) {
		return {};
	}
	std::string text;
	for (size_t index = 0; index < found.ItemList.size() && index < 4; index++) {
		text += (index ? "\n\n---\n\n" : "") + Describe(*found.ItemList[index]);
	}
	if (found.ItemList.size() > 4) {
		text += "\n\n---\n\nand " + std::to_string(found.ItemList.size() - 4) + " more with this name";
	}
	return CreateObject({{"contents", Markdown(std::move(text))}, {"range", GetRange(*file, found.Start, found.End)}});
}
Json Server::SignatureHelp(const Json& params) {
	std::string key;
	const File* file = GetFile(params, key);
	if (!file) {
		return {};
	}
	const Service::Signature signature = ServicePtr->GetSignature(key, GetOffset(*file, params.Get("position")));
	if (!signature.Valid) {
		return {};
	}
	std::vector<Json> signatures;
	int active = -1; // The first one with enough parameters
	for (const Item* i : signature.ItemList) {
		const Label label = GetLabel(*i);
		std::vector<Json> parameters;
		for (size_t param = 0; param < i->Params.size(); param++) {
			Json parameter =
				CreateObject({{"label", CreateArray({CreateNumber(label.Spans[param].first), CreateNumber(label.Spans[param].second)})}});
			if (!i->Params[param].Description.empty()) {
				parameter.Set("documentation", Markdown(i->Params[param].Description));
			}
			parameters.push_back(std::move(parameter));
		}
		if (active < 0 && (int)i->Params.size() > signature.Argument) {
			active = (int)signatures.size();
		}
		Json signatureJson = CreateObject({{"label", CreateString(label.Text)}, {"parameters", CreateArray(std::move(parameters))}});
		if (!i->Description.empty()) {
			signatureJson.Set("documentation", Markdown(i->Description));
		}
		signatures.push_back(std::move(signatureJson));
	}
	return CreateObject({{"signatures", CreateArray(std::move(signatures))}, {"activeSignature", CreateNumber(std::max(0, active))},
		{"activeParameter", CreateNumber(signature.Argument)}});
}
Json Server::Definition(const Json& params) {
	std::string key;
	const File* file = GetFile(params, key);
	if (!file) {
		return {};
	}
	std::vector<Json> out;
	for (const Item* i : ServicePtr->SymbolsAt(key, GetOffset(*file, params.Get("position"))).ItemList) {
		if (i->SourceFile) {
			out.push_back(GetLocation(*i));
		}
	}
	return CreateArray(std::move(out));
}
Json Server::DocumentSymbols(const Json& params) {
	std::string key;
	const File* file = GetFile(params, key);
	if (!file) {
		return {};
	}
	std::vector<Json> out;
	std::vector<std::vector<Json>> inside;
	std::vector<const Item*> outer;
	for (const Item& symbol : file->Symbols) {
		if (!UseNestedSymbols) {
			Json json = CreateObject({{"name", CreateString(symbol.Name)}, {"kind", CreateNumber(SymbolKind(symbol.ItemKind))},
				{"location", GetLocation(symbol)}});
			if (!symbol.Owner.empty()) {
				json.Set("containerName", CreateString(symbol.Owner));
			}
			out.push_back(std::move(json));
			continue;
		}
		const int from = std::min(symbol.From, symbol.Start);
		const int end = std::max(symbol.To, symbol.End);
		Json json = CreateObject({{"name", CreateString(symbol.Name)}, {"detail", CreateString(GetLabel(symbol).Text)},
			{"kind", CreateNumber(SymbolKind(symbol.ItemKind))}, {"range", GetRange(*file, from, end)},
			{"selectionRange", GetRange(*file, symbol.Start, symbol.End)}});
		// In the class or enum around it if there is one
		size_t depth = outer.size();
		while (depth > 0 &&
			!(!symbol.Owner.empty() && (outer[depth - 1]->ItemKind == Kind::Class || outer[depth - 1]->ItemKind == Kind::Enum) &&
				outer[depth - 1]->From <= from && outer[depth - 1]->To >= end)) {
			depth--;
		}
		if (depth) {
			inside[depth - 1].push_back(std::move(json));
			continue;
		}
		out.push_back(std::move(json));
		inside.emplace_back();
		outer.push_back(&symbol);
	}
	for (size_t index = 0; index < inside.size(); index++) {
		if (!inside[index].empty()) {
			out[index].Set("children", CreateArray(std::move(inside[index])));
		}
	}
	return CreateArray(std::move(out));
}
Json Server::WorkspaceSymbols(const Json& params) {
	std::vector<Json> out;
	for (const Item* item : ServicePtr->Search(params.GetText("query"))) {
		if (!item->SourceFile) {
			continue;
		}
		Json json = CreateObject(
			{{"name", CreateString(item->Name)}, {"kind", CreateNumber(SymbolKind(item->ItemKind))}, {"location", GetLocation(*item)}});
		if (!item->Owner.empty()) {
			json.Set("containerName", CreateString(item->Owner));
		}
		out.push_back(std::move(json));
	}
	return CreateArray(std::move(out));
}

}
