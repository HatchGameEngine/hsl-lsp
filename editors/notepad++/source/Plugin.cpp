#include "Npp.h"
#include "Client.h"
#include "Editing.h"
#include "Highlight.h"
#include <LanguageServer/Lexer.h>
#include "Project.h"
#include "Resource.h"
#include <commctrl.h>
#include <shobjidl.h>
#include <uxtheme.h>
#include <algorithm>
#include <memory>
#include <set>
#include <unordered_map>
#include <unordered_set>

using namespace lsp;
using lsp::IsIdent;
using lsp::IsIdentStart;

static HINSTANCE ModuleHandle;
static NppData NppInfo;
static Client ServerClient;
static Project CurrentProject;
static HWND MessageWindow; // Hidden window for timers and messages
static std::wstring ConfigFolder, EnginePath;
static bool Ready = false;

constexpr UINT WM_PROJECT = WM_APP + 1, WM_SERVER = WM_APP + 2, WM_SETTLE = WM_APP + 3, WM_NARROW = WM_APP + 4;
constexpr UINT_PTR TIMER_CHECK = 1, TIMER_PANEL = 2, TIMER_DETAILS = 3;

struct Position {
	int Line = 0, Column = 0;
};
struct Range {
	Position Start, End;
};
static Position ReadPosition(const Json* value) {
	return value ? Position{(int)value->GetNumber("line"), (int)value->GetNumber("character")} : Position();
}
static Range ReadRange(const Json* value) {
	return value ? Range{ReadPosition(value->Get("start")), ReadPosition(value->Get("end"))} : Range();
}

// Scripts that have been opened in the editor
struct Document {
	std::wstring Path;
	std::string Text;
	long long Version = 0;
	bool Open = false, Dirty = true;
};
static std::unordered_map<std::string, Document> LiveDocuments;
static std::unordered_map<LRESULT, std::string> Buffers; // By buffer ID
struct Problem {
	Range Span;
	std::string Text;
	int Severity; // 0 is an error, 1 is a warning, 2 is a hint
};
struct Problems {
	std::wstring Path;
	long long Version = -1;
	std::vector<Problem> List;
};
static std::map<std::string, Problems> ProblemLists;

enum Command {
	C_COMPLETE,
	C_ARGUMENTS,
	C_DEFINITION,
	C_BACK,
	C_SYMBOLS,
	C_LINE1,
	C_PROBLEMS,
	C_LINE2,
	C_ERRORS,
	C_WARNINGS,
	C_WORKSPACE,
	C_TYPING,
	C_BRACKETS,
	C_INDENT,
	C_LINE3,
	C_UPDATE,
	C_BUILTIN,
	C_LINE4,
	C_ABOUT,
	C_COUNT
};
static FuncItem Commands[C_COUNT];
static bool ShowErrors = true, ShowWarnings = true, CheckProject = true, CompleteTyping = true, CloseBrackets = true, AutoIndent = true;
static int Indicators[3] = {18, 19, 20};

static LRESULT SendScintilla(HWND view, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
	return SendMessageW(view, message, wParam, lParam);
}
static LRESULT SendNotepad(UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
	return SendMessageW(NppInfo.npp, message, wParam, lParam);
}
static HWND CurrentView() {
	int which = -1;
	SendNotepad(NPPM_GETCURRENTSCINTILLA, 0, (LPARAM)&which);
	return which == 1 ? NppInfo.second : NppInfo.main;
}
static bool IsHsl(HWND view) {
	char name[64] = "";
	if (SendScintilla(view, SCI_GETLEXERLANGUAGE) < 60) {
		SendScintilla(view, SCI_GETLEXERLANGUAGE, 0, (LPARAM)name);
	}

	return strcmp(name, "HSL") == 0;
}
static void SetStatus(const std::wstring& text) {
	SendNotepad(NPPM_SETSTATUSBAR, 0, (LPARAM)text.c_str());
}

static LRESULT BufferIn(HWND view) {
	int which = view == NppInfo.second ? 1 : 0;
	if (view == CurrentView()) {
		return SendNotepad(NPPM_GETCURRENTBUFFERID);
	}

	LRESULT index = SendNotepad(NPPM_GETCURRENTDOCINDEX, 0, which);
	return index < 0 ? 0 : SendNotepad(NPPM_GETBUFFERIDFROMPOS, index, which);
}
static std::wstring PathOf(LRESULT buffer) {
	LRESULT length = buffer ? SendNotepad(NPPM_GETFULLPATHFROMBUFFERID, buffer, 0) : -1;
	if (length <= 0) {
		return {};
	}

	std::wstring path(length + 1, L'\0');
	SendNotepad(NPPM_GETFULLPATHFROMBUFFERID, buffer, (LPARAM)path.data());
	path.resize(length);

	return path;
}
static LRESULT OffsetOf(HWND view, Position position) {
	LRESULT start = SendScintilla(view, SCI_POSITIONFROMLINE, position.Line);
	LRESULT length = SendScintilla(view, SCI_GETLENGTH);
	return start < 0 ? length : std::min(start + position.Column, length);
}
static Position PositionOf(HWND view, LRESULT offset) {
	LRESULT line = SendScintilla(view, SCI_LINEFROMPOSITION, offset);
	return {(int)line, (int)(offset - SendScintilla(view, SCI_POSITIONFROMLINE, line))};
}

struct ProblemsPanel {
	HWND Window = nullptr;
	bool Visible = false;
	struct Row {
		std::wstring Path;
		Range Span;
	};
	std::vector<Row> Rows;
} Panel;
static void PanelChanged() {
	if (Panel.Visible) {
		SetTimer(MessageWindow, TIMER_PANEL, 150, nullptr);
	}
}

static void Mark(HWND view, const std::vector<Problem>& list) {
	LRESULT length = SendScintilla(view, SCI_GETLENGTH);
	for (int indicator : Indicators) {
		SendScintilla(view, SCI_SETINDICATORCURRENT, indicator);
		SendScintilla(view, SCI_INDICATORCLEARRANGE, 0, length);
	}

	const int styles[] = {INDIC_SQUIGGLE, INDIC_SQUIGGLE, INDIC_DOTS};
	const COLORREF colors[] = {RGB(240, 60, 60), RGB(215, 150, 20), RGB(130, 140, 150)};

	for (int index = 0; index < 3; index++) {
		SendScintilla(view, SCI_INDICSETSTYLE, Indicators[index], styles[index]);
		SendScintilla(view, SCI_INDICSETFORE, Indicators[index], colors[index]);
	}

	for (const Problem& problem : list) {
		LRESULT start = OffsetOf(view, problem.Span.Start);
		LRESULT end = OffsetOf(view, problem.Span.End);
		SendScintilla(view, SCI_SETINDICATORCURRENT, Indicators[problem.Severity]);
		SendScintilla(view, SCI_SETINDICATORVALUE, 1);

		if (end > start) {
			SendScintilla(view, SCI_INDICATORFILLRANGE, start, end - start);
		}
	}
}
// Only marks problems that match the current text
static void MarkView(HWND view) {
	auto buffer = Buffers.find(BufferIn(view));
	auto document = buffer == Buffers.end() ? LiveDocuments.end() : LiveDocuments.find(buffer->second);
	auto list = buffer == Buffers.end() ? ProblemLists.end() : ProblemLists.find(buffer->second);

	if (document == LiveDocuments.end() || document->second.Dirty) {
		return;
	}

	if (list == ProblemLists.end()) {
		Mark(view, {});
	}
	else if (list->second.Version == document->second.Version) {
		Mark(view, list->second.List);
	}
}

static Json TextDocument(const std::string& key) {
	return CreateObject({{"uri", CreateString(UriOf(LiveDocuments[key].Path))}});
}
static Json MakePosition(HWND view, const std::string& key, LRESULT offset) {
	Position position = PositionOf(view, offset);
	return CreateObject({{"textDocument", TextDocument(key)},
		{"position", CreateObject({{"line", CreateNumber(position.Line)}, {"character", CreateNumber(position.Column)}})}});
}
static void ChangedOnDisk(const std::vector<Project::Change>& changes) {
	std::vector<Json> list;
	for (const Project::Change& change : changes) {
		list.push_back(CreateObject({{"uri", CreateString(UriOf(change.Path))}, {"type", CreateNumber(change.ChangeKind)}}));
	}

	if (!list.empty()) {
		ServerClient.SendNotification("workspace/didChangeWatchedFiles", CreateObject({{"changes", CreateArray(std::move(list))}}));
	}
}
static bool InProject(const std::wstring& path) {
	const Root& root = CurrentProject.GetRoot();
	if (root.Folder.empty() || path.size() <= root.Folder.size() + 1 ||
		_wcsnicmp(path.c_str(), root.Folder.c_str(), root.Folder.size()) != 0 || path[root.Folder.size()] != L'\\') {
		return false;
	}

	return root.Deep || path.find(L'\\', root.Folder.size() + 1) == std::wstring::npos;
}
static void Forget(const std::string& key) {
	auto document = LiveDocuments.find(key);
	if (document == LiveDocuments.end()) {
		return;
	}

	std::wstring path = document->second.Path;
	if (document->second.Open) {
		ServerClient.SendNotification("textDocument/didClose", CreateObject({{"textDocument", TextDocument(key)}}));
	}

	LiveDocuments.erase(key);
	if (!InProject(path)) {
		ChangedOnDisk({{path, Project::Deleted}});
		ProblemLists.erase(key);
	}

	PanelChanged();
}
static void Upload(const std::string& key, Document& current) {
	static long long version = 0;
	current.Version = ++version;
	Json document = TextDocument(key);
	document.Set("version", CreateNumber(current.Version));

	if (current.Open) {
		ServerClient.SendNotification("textDocument/didChange",
			CreateObject({{"textDocument", std::move(document)},
				{"contentChanges", CreateArray({CreateObject({{"text", CreateString(current.Text)}})})}}));
		return;
	}

	document.Set("languageId", CreateString("hsl"));
	document.Set("text", CreateString(current.Text));
	ServerClient.SendNotification("textDocument/didOpen", CreateObject({{"textDocument", std::move(document)}}));
	current.Open = true;
}
// Sends any changes to the server and returns the key of the script
static std::string SyncDocument(HWND view) {
	LRESULT buffer = BufferIn(view);
	std::wstring path = PathOf(buffer);

	if (path.empty()) {
		return {};
	}

	std::string key = KeyOf(path);
	std::string known = std::exchange(Buffers[buffer], key);

	if (!known.empty() && known != key) {
		Forget(known); // Saved with a different name
	}

	Document& document = LiveDocuments[key];
	document.Path = path;

	if (document.Dirty || !document.Open) {
		std::string text((const char*)SendScintilla(view, SCI_GETCHARACTERPOINTER), (size_t)SendScintilla(view, SCI_GETLENGTH));
		document.Dirty = false;

		if (!document.Open || text != document.Text) {
			document.Text = std::move(text);
			Upload(key, document);
		}
	}

	return key;
}
static void SyncVisible() {
	for (HWND view : {NppInfo.main, NppInfo.second}) {
		if (IsWindowVisible(view) && IsHsl(view) && !SyncDocument(view).empty()) {
			MarkView(view);
		}
	}
}
static void DocumentChanged(HWND view) {
	auto buffer = Buffers.find(BufferIn(view));
	if (buffer == Buffers.end()) {
		return;
	}

	LiveDocuments[buffer->second].Dirty = true;
	SetTimer(MessageWindow, TIMER_CHECK, 300, nullptr);
}
static std::set<std::wstring> Loose; // Scripts that aren't in a project folder
static void OpenProject(const std::wstring& path) {
	Root root = ProjectRoot(path);
	Root old = CurrentProject.GetRoot();

	if (root.Folder.empty() || _wcsicmp(root.Folder.c_str(), old.Folder.c_str()) == 0) {
		return;
	}

	auto folder = [](const Root& changedRoot) {
		return changedRoot.Deep && !changedRoot.Folder.empty()
			? CreateArray({CreateObject({{"uri", CreateString(UriOf(changedRoot.Folder))}, {"name", CreateString("")}})})
			: CreateArray();
	};
	ServerClient.SendNotification("workspace/didChangeWorkspaceFolders",
		CreateObject({{"event", CreateObject({{"added", folder(root)}, {"removed", folder(old)}})}}));
	std::vector<Project::Change> gone;

	for (const std::wstring& script : std::exchange(Loose, {})) {
		if (!LiveDocuments.count(KeyOf(script))) {
			gone.push_back({script, Project::Deleted});
		}
	}

	ChangedOnDisk(gone);
	CurrentProject.Open(root, MessageWindow, WM_PROJECT);
}
// The Style Configurator can set .hsl to a different language, so we set each script to HSL once when it's opened
static std::unordered_set<LRESULT> Claimed;
static UINT FindMenu(HMENU menu, const wchar_t* name) {
	for (int index = GetMenuItemCount(menu) - 1; index >= 0; index--) {
		HMENU inner = GetSubMenu(menu, index);
		if (inner) {
			UINT id = FindMenu(inner, name);
			if (id) {
				return id;
			}

			continue;
		}

		wchar_t text[64] = L"";
		GetMenuStringW(menu, index, text, 64, MF_BYPOSITION);

		if (wcscmp(text, name) == 0) {
			return GetMenuItemID(menu, index);
		}
	}

	return 0;
}
static void ClaimDocument(HWND view) {
	LRESULT buffer = SendNotepad(NPPM_GETCURRENTBUFFERID);
	std::wstring path = PathOf(buffer);

	if (path.size() < 4 || _wcsicmp(path.c_str() + path.size() - 4, L".hsl") != 0 || !Claimed.insert(buffer).second || IsHsl(view)) {
		return;
	}

	UINT id = FindMenu((HMENU)SendNotepad(NPPM_GETMENUHANDLE, 1), L"HSL");
	if (id) {
		SendNotepad(WM_COMMAND, id);
	}
}
static void DocumentActivated() {
	HWND view = CurrentView();
	ClaimDocument(view);

	if (!IsHsl(view)) {
		return;
	}

	if (SendScintilla(view, SCI_GETMOUSEDWELLTIME) > 100000) {
		SendScintilla(view, SCI_SETMOUSEDWELLTIME, 450);
	}

	LRESULT buffer = BufferIn(view);
	OpenProject(PathOf(buffer));
	auto known = Buffers.find(buffer);

	if (known != Buffers.end() && LiveDocuments.count(known->second)) {
		LiveDocuments[known->second].Dirty = true; // It could have been reloaded from disk
	}

	SyncVisible();
}
static void DocumentClosed(LRESULT buffer) {
	Claimed.erase(buffer);
	auto known = Buffers.find(buffer);

	if (known == Buffers.end()) {
		return;
	}

	std::string key = known->second;
	Buffers.erase(known);
	Forget(key);
}
static void ProjectChanged(std::unique_ptr<Project::Batch> batch) {
	if (batch->GetGeneration != CurrentProject.GetGeneration()) {
		return;
	}

	if (!CurrentProject.GetRoot().Deep) {
		for (const Project::Change& change : batch->Changes) {
			if (change.ChangeKind == Project::Deleted) {
				Loose.erase(change.Path);
			}
			else {
				Loose.insert(change.Path);
			}
		}
	}

	ChangedOnDisk(batch->Changes);
}

static Json ServerSettings() {
	return CreateObject({{"diagnostics",
							 CreateObject({{"enabled", CreateBool(ShowErrors)}, {"warnings", CreateBool(ShowWarnings)},
								 {"checkWorkspace", CreateBool(CheckProject)}})},
		{"enginePath", CreateString(ToUTF8(EnginePath))}});
}
static void SendSettings() {
	ServerClient.SendNotification(
		"workspace/didChangeConfiguration", CreateObject({{"settings", CreateObject({{"hsl", ServerSettings()}})}}));
}
static void HandleServerNotification(const std::string& method, const Json& params) {
	if (method == "window/showMessage") {
		return SetStatus(ToWide(params.GetText("message")));
	}

	if (method != "textDocument/publishDiagnostics") {
		return;
	}

	std::wstring path = PathOfUri(params.GetText("uri"));
	std::string key = KeyOf(path);
	Problems found;
	auto document = LiveDocuments.find(key);
	found.Path = document == LiveDocuments.end() ? path : document->second.Path;
	found.Version = params.GetNumber("version", -1);

	const Json* list = params.Get("diagnostics");
	if (list) {
		for (const Json& entry : list->ArrayValue) {
			long long level = entry.GetNumber("severity");
			int severity = 2;
			if (level == 1) {
				severity = 0;
			}
			else if (level == 2) {
				severity = 1;
			}

			found.List.push_back({ReadRange(entry.Get("range")), entry.GetText("message"), severity});
		}
	}

	if (found.List.empty() && document == LiveDocuments.end()) {
		ProblemLists.erase(key);
	}
	else {
		ProblemLists[key] = std::move(found);
	}

	for (HWND view : {NppInfo.main, NppInfo.second}) {
		if (IsWindowVisible(view) && IsHsl(view)) {
			MarkView(view);
		}
	}

	PanelChanged();
}
static std::wstring ServerFile() {
	std::wstring path(1024, L'\0');
	path.resize(GetModuleFileNameW(ModuleHandle, path.data(), (DWORD)path.size()));
	return path.substr(0, path.rfind(L'\\') + 1) + L"hsl-lsp.exe";
}
static bool StartServer() {
	if (ServerClient.Start(ServerFile(), ServerSettings(), MessageWindow, WM_SERVER)) {
		return true;
	}

	bool missing = GetFileAttributesW(ServerFile().c_str()) == INVALID_FILE_ATTRIBUTES;
	SetStatus(missing ? L"HSL: hsl-lsp.exe is missing from the plugin's folder" : L"HSL: hsl-lsp.exe couldn't be started");
	return false;
}
static void ServerEnded() {
	static ULONGLONG last = 0;
	static int times = 0;

	if (GetTickCount64() - last > 60000) {
		times = 0;
	}

	last = GetTickCount64();
	if (++times > 3 || !StartServer()) {
		if (times > 3) {
			SetStatus(L"HSL: hsl-lsp.exe keeps stopping. Restart Notepad++ to try again.");
		}

		return;
	}

	CurrentProject.Close();
	Loose.clear();
	ProblemLists.clear();

	for (auto& [key, document] : LiveDocuments) {
		document.Open = false;
	}

	DocumentActivated();
	for (auto& [key, document] : LiveDocuments) {
		if (!document.Open) {
			Upload(key, document);
		}
	}

	PanelChanged();
}

struct Place {
	std::wstring Path;
	Range Span;
};
static std::vector<Place> History;
static void GoTo(const std::wstring& path, Range range, bool remember = true) {
	if (remember) {
		Position now = PositionOf(CurrentView(), SendScintilla(CurrentView(), SCI_GETCURRENTPOS));
		History.push_back({PathOf(SendNotepad(NPPM_GETCURRENTBUFFERID)), {now, now}});

		if (History.size() > 100) {
			History.erase(History.begin());
		}
	}

	// Unsaved documents only have a name
	if (_wcsicmp(PathOf(SendNotepad(NPPM_GETCURRENTBUFFERID)).c_str(), path.c_str()) != 0 &&
		!SendNotepad(NPPM_DOOPEN, 0, (LPARAM)path.c_str())) {
		SetStatus(L"HSL: couldn't open " + path);
		return;
	}

	HWND view = CurrentView();
	LRESULT line = range.Start.Line;
	SendScintilla(view, SCI_ENSUREVISIBLEENFORCEPOLICY, line);
	SendScintilla(view, SCI_SETSEL, OffsetOf(view, range.Start), OffsetOf(view, range.End));
	LRESULT shown = SendScintilla(view, SCI_VISIBLEFROMDOCLINE, line) - SendScintilla(view, SCI_LINESONSCREEN) / 3;
	SendScintilla(view, SCI_SETFIRSTVISIBLELINE, std::max<LRESULT>(0, shown));
	SendScintilla(view, SCI_GRABFOCUS);
}
static std::vector<Place> ReadPlaces(const Json& list) {
	std::vector<Place> out;
	for (const Json& entry : list.ArrayValue) {
		std::wstring path = PathOfUri(entry.GetText("uri"));
		auto document = LiveDocuments.find(KeyOf(path));
		out.push_back({document == LiveDocuments.end() ? path : document->second.Path, ReadRange(entry.Get("range"))});
	}

	return out;
}
static std::wstring Describe(const Place& place) {
	return place.Path.substr(place.Path.rfind(L'\\') + 1) + L":" + std::to_wstring(place.Span.Start.Line + 1);
}
static std::wstring LineAt(const Place& place) {
	std::string text;
	auto document = LiveDocuments.find(KeyOf(place.Path));

	if (document != LiveDocuments.end()) {
		text = document->second.Text;
	}
	else {
		ReadTextFile(place.Path, text);
	}

	size_t start = 0;
	for (int line = place.Span.Start.Line; line > 0 && start != std::string::npos; line--) {
		start = text.find('\n', start);
		if (start != std::string::npos) {
			start++;
		}
	}

	if (start == std::string::npos) {
		return {};
	}

	start = text.find_first_not_of(" \t", start);
	return start == std::string::npos ? L"" : ToWide(text.substr(start, text.find_first_of("\r\n", start) - start));
}

enum class Tip {
	None,
	Hover,
	Arguments
} CurrentTip = Tip::None;
static struct {
	bool Wanted = false, Hidden = false;
	int Chosen = -1;
	std::string Shown;
	Json Last;
	long long Request = 0;
} Arguments;
static long long HoverRequest = 0;

// Scintilla's tips can't show Markdown
static std::string ToPlainText(const std::string& markdown) {
	std::string out;
	for (size_t i = 0; i < markdown.size(); i++) {
		char character = markdown[i];
		if (markdown.compare(i, 7, "```hsl\n") == 0) {
			i += 6;
			continue;
		}

		if (markdown.compare(i, 4, "\n```") == 0) {
			i += 3;
			if (markdown.compare(i + 1, 2, "\n\n") == 0) {
				i++;
			}

			continue;
		}

		if (markdown.compare(i, 7, "\n\n---\n\n") == 0) {
			out += "\n\n";
			i += 6;
			continue;
		}

		if (character == '`') {
			continue;
		}

		if (character == '*' && markdown.compare(i, 2, "**") == 0) {
			i++;
			continue;
		}

		if (character == ' ' && markdown.compare(i, 3, "  \n") == 0) {
			i++;
			continue;
		}

		if ((unsigned char)character < 32 && character != '\n' && character != '\t') {
			continue;
		}

		out += character;
	}

	return out;
}
// The length needs to stay the same so the highlighted argument is still in the right place
static std::string Wrap(std::string text, size_t width = 110) {
	for (size_t ellipsis; (ellipsis = text.find("\xE2\x80\xA6")) != std::string::npos;) {
		text.replace(ellipsis, 3, "...");
	}

	size_t line = 0;
	size_t space = std::string::npos;

	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\n') {
			line = i + 1;
			space = std::string::npos;
		}
		else if (text[i] == ' ' && i > line + 4) {
			space = i;
		}

		if (i - line >= width && space != std::string::npos && i >= line) {
			text[space] = '\n';
			line = space + 1;
			space = std::string::npos;
		}
	}

	return text;
}
static std::string Shorten(const std::string& text, int lines) {
	size_t end = 0;
	while (lines-- > 0) {
		end = text.find('\n', end);
		if (end == std::string::npos) {
			return text;
		}

		end++;
	}

	return text.substr(0, end) + "...";
}
static void ShowTip(HWND view, Tip kind, LRESULT position, const std::string& text) {
	LRESULT fore = SendScintilla(view, SCI_STYLEGETFORE, STYLE_DEFAULT);
	LRESULT back = SendScintilla(view, SCI_STYLEGETBACK, STYLE_DEFAULT);
	bool dark = GetRValue(back) + GetGValue(back) + GetBValue(back) < 384;
	// Slightly different from the editor's background
	auto shift = [&](int character) {
		return dark ? std::min(255, character + 22) : std::max(0, character - 14);
	};
	SendScintilla(view, SCI_CALLTIPSETBACK, RGB(shift(GetRValue(back)), shift(GetGValue(back)), shift(GetBValue(back))));
	SendScintilla(view, SCI_CALLTIPSETFORE, fore);
	SendScintilla(view, SCI_CALLTIPSETFOREHLT, dark ? RGB(90, 180, 255) : RGB(0, 80, 200));
	SendScintilla(view, SCI_CALLTIPSHOW, position, (LPARAM)text.c_str());
	CurrentTip = kind;
}
static void HideTip(HWND view) {
	if (CurrentTip != Tip::None && SendScintilla(view, SCI_CALLTIPACTIVE)) {
		SendScintilla(view, SCI_CALLTIPCANCEL);
	}

	CurrentTip = Tip::None;
}
static std::string GetDocumentation(const Json& value) {
	const Json* text = value.Get("documentation");
	return text ? ToPlainText(text->ValueType == Json::Object ? text->GetText("value") : text->StringValue) : "";
}
static std::string GetHoverText(const Json& hover) {
	const Json* contents = hover.Get("contents");
	return contents ? ToPlainText(contents->GetText("value")) : "";
}

static void ShowHover(HWND view, LRESULT position) {
	std::string key = SyncDocument(view);
	if (key.empty()) {
		return;
	}

	std::string text;
	LRESULT start = position;
	auto list = ProblemLists.find(key);

	if (list != ProblemLists.end()) {
		for (const Problem& problem : list->second.List) {
			LRESULT from = OffsetOf(view, problem.Span.Start);
			LRESULT end = OffsetOf(view, problem.Span.End);

			if (from <= position && position <= std::max(end, from + 1)) {
				text += (text.empty() ? "" : "\n") + problem.Text;
				start = from;
			}
		}
	}

	LRESULT buffer = BufferIn(view);
	long long version = LiveDocuments[key].Version;
	HoverRequest = ServerClient.SendRequest(
		"textDocument/hover", MakePosition(view, key, position), [=, id = ServerClient.GetNextID()](const Json& result) mutable {
			if (id != HoverRequest || BufferIn(view) != buffer || LiveDocuments[key].Version != version || LiveDocuments[key].Dirty ||
				CurrentTip == Tip::Arguments || SendScintilla(view, SCI_AUTOCACTIVE)) {
				return;
			}

			HoverRequest = 0;
			std::string doc = GetHoverText(result);

			if (!doc.empty()) {
				text += (text.empty() ? "" : "\n\n") + doc;
				start = OffsetOf(view, ReadRange(result.Get("range")).Start);
			}

			if (!text.empty()) {
				ShowTip(view, Tip::Hover, start, Shorten(Wrap(text), 24));
			}
		});
}
static void StopArguments(HWND view) {
	Arguments = {};
	if (CurrentTip == Tip::Arguments) {
		HideTip(view);
	}
}
static void DrawArguments(HWND view) {
	const Json* list = Arguments.Last.Get("signatures");
	int count = list ? (int)list->ArrayValue.size() : 0;

	if (!count) {
		return StopArguments(view);
	}

	if (Arguments.Chosen >= count) {
		Arguments.Chosen = -1;
	}

	int selected = Arguments.Chosen >= 0 ? Arguments.Chosen : std::clamp((int)Arguments.Last.GetNumber("activeSignature"), 0, count - 1);
	size_t argument = (size_t)Arguments.Last.GetNumber("activeParameter");
	const Json& signature = list->ArrayValue[selected];
	const Json* parameters = signature.Get("parameters");
	const Json* parameter = parameters && argument < parameters->ArrayValue.size() ? &parameters->ArrayValue[argument] : nullptr;
	std::string label = signature.GetText("label");
	std::string before = count > 1 ? "\001" + std::to_string(selected + 1) + " of " + std::to_string(count) + "\002 " : "";
	size_t from = 0;
	size_t end = 0;

	const Json* span = parameter ? parameter->Get("label") : nullptr;
	if (span && span->ArrayValue.size() == 2) {
		from = strtoul(span->ArrayValue[0].StringValue.c_str(), nullptr, 10);
		end = strtoul(span->ArrayValue[1].StringValue.c_str(), nullptr, 10);
	}

	std::string text = before + label;
	std::string about = parameter ? GetDocumentation(*parameter) : "";
	std::string all = GetDocumentation(signature);

	if (!about.empty() && end <= label.size()) {
		std::string name = label.substr(from, end - from);
		text += "\n" + name.substr(0, name.find_first_of(":= ")) + ": " + about;
	}
	else if (!all.empty()) {
		text += "\n" + all;
	}

	text = Shorten(Wrap(text), 12);
	std::string shown = text + std::to_string(argument);

	if (CurrentTip == Tip::Arguments && SendScintilla(view, SCI_CALLTIPACTIVE) && Arguments.Shown == shown) {
		return;
	}

	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT line = SendScintilla(view, SCI_POSITIONFROMLINE, SendScintilla(view, SCI_LINEFROMPOSITION, caret));
	ShowTip(view, Tip::Arguments, std::max(line, caret - 1), text);

	if (end > from) {
		SendScintilla(view, SCI_CALLTIPSETHLT, before.size() + from, before.size() + end);
	}

	Arguments.Shown = shown;
	Arguments.Wanted = true;
	Arguments.Hidden = false;
}
static void ShowArguments(HWND view) {
	std::string key = SyncDocument(view);
	if (key.empty()) {
		return StopArguments(view);
	}

	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT buffer = BufferIn(view);
	Arguments.Request = ServerClient.SendRequest(
		"textDocument/signatureHelp", MakePosition(view, key, caret), [=, id = ServerClient.GetNextID()](const Json& result) {
			if (id != Arguments.Request || BufferIn(view) != buffer) {
				return;
			}

			// The caret has moved since we asked
			if (SendScintilla(view, SCI_GETCURRENTPOS) != caret || SendScintilla(view, SCI_AUTOCACTIVE)) {
				if (result.Get("signatures")) {
					Arguments.Wanted = Arguments.Hidden = true;
				}

				return;
			}

			Arguments.Last = result;
			DrawArguments(view);
		});
}

// The documentation shown next to the completion list
static struct {
	HWND Window = nullptr;
	std::wstring Text;
	std::string Name;
	bool Visible = false;
	long long Request = 0;
} Details;
static std::unordered_map<std::string, Json> Suggestions;
static TTTOOLINFOW DetailsTool() {
	TTTOOLINFOW tool = {};
	tool.cbSize = TTTOOLINFOW_V1_SIZE;
	tool.uFlags = TTF_TRACK | TTF_ABSOLUTE;
	tool.hwnd = NppInfo.npp;
	tool.uId = 1;
	tool.lpszText = Details.Text.data();

	return tool;
}
static void HideDetails() {
	KillTimer(MessageWindow, TIMER_DETAILS);
	if (!Details.Visible) {
		return;
	}

	TTTOOLINFOW tool = DetailsTool();
	SendMessageW(Details.Window, TTM_TRACKACTIVATE, FALSE, (LPARAM)&tool);
	Details.Visible = false;
}
static void DrawDetails(const std::string& text) {
	HWND view = CurrentView();
	HWND list = nullptr;
	EnumThreadWindows(
		GetCurrentThreadId(),
		[](HWND window, LPARAM found) -> BOOL {
			wchar_t name[32] = L"";
			GetClassNameW(window, name, 32);

			if (wcscmp(name, L"ListBoxX") != 0 || !IsWindowVisible(window)) {
				return TRUE;
			}

			*(HWND*)found = window;
			return FALSE;
		},
		(LPARAM)&list);
	if (text.empty() || !list) {
		return HideDetails();
	}

	Details.Text = ToWide(Shorten(Wrap(text, 70), 18));
	if (!Details.Window) {
		Details.Window = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
			WS_POPUP | TTS_NOPREFIX | TTS_ALWAYSTIP, 0, 0, 0, 0, NppInfo.npp, nullptr, ModuleHandle, nullptr);
		SetWindowTheme(Details.Window, L"", L""); // Themed tooltips ignore the colors
		SendMessageW(Details.Window, TTM_SETMAXTIPWIDTH, 0, 2000);
		TTTOOLINFOW tool = DetailsTool();
		SendMessageW(Details.Window, TTM_ADDTOOLW, 0, (LPARAM)&tool);
	}

	LRESULT back = SendScintilla(view, SCI_STYLEGETBACK, STYLE_DEFAULT);
	SendMessageW(Details.Window, TTM_SETTIPBKCOLOR, back, 0);
	SendMessageW(Details.Window, TTM_SETTIPTEXTCOLOR, SendScintilla(view, SCI_STYLEGETFORE, STYLE_DEFAULT), 0);
	TTTOOLINFOW tool = DetailsTool();
	SendMessageW(Details.Window, TTM_UPDATETIPTEXTW, 0, (LPARAM)&tool);
	DWORD size = (DWORD)SendMessageW(Details.Window, TTM_GETBUBBLESIZE, 0, (LPARAM)&tool);
	RECT area;
	GetWindowRect(list, &area);
	MONITORINFO screen = {};
	screen.cbSize = sizeof screen;
	GetMonitorInfoW(MonitorFromRect(&area, MONITOR_DEFAULTTONEAREST), &screen);
	int x = area.right + 2 + LOWORD(size) <= screen.rcWork.right ? area.right + 2 : area.left - 2 - LOWORD(size);
	SendMessageW(Details.Window, TTM_TRACKPOSITION, 0, MAKELPARAM(x, area.top));
	SendMessageW(Details.Window, TTM_TRACKACTIVATE, TRUE, (LPARAM)&tool);
	Details.Visible = true;
}
static void ShowDetails() {
	HWND view = CurrentView();
	auto suggestion = Suggestions.find(Details.Name);

	if (!IsHsl(view) || !SendScintilla(view, SCI_AUTOCACTIVE) || suggestion == Suggestions.end() || !suggestion->second.Get("data")) {
		return HideDetails();
	}

	Details.Request =
		ServerClient.SendRequest("completionItem/resolve", suggestion->second, [id = ServerClient.GetNextID()](const Json& result) {
			HWND view = CurrentView();
			if (id != Details.Request || !IsHsl(view) || !SendScintilla(view, SCI_AUTOCACTIVE)) {
				return;
			}

			std::string doc = GetDocumentation(result);
			DrawDetails(result.GetText("detail") + (doc.empty() ? "" : "\n" + doc));
		});
}
static char ToUpperCase(char character) {
	return character >= 'a' && character <= 'z' ? (char)(character - 32) : character;
}
static bool StartsWith(const std::string& name, const std::string& typed) {
	return name.size() >= typed.size() && std::equal(typed.begin(), typed.end(), name.begin(), [](char x, char y) {
		return ToUpperCase(x) == ToUpperCase(y);
	});
}
static bool EndsWith(const std::string& str, const std::string& end) {
	return str.size() >= end.size() && str.compare(str.size() - end.size(), end.size(), end) == 0;
}
static LRESULT WordStart(HWND view, LRESULT caret) {
	while (caret > 0 && IsIdent((char)SendScintilla(view, SCI_GETCHARAT, caret - 1))) {
		caret--;
	}

	return caret;
}
static struct {
	Json Items;
	std::string Shown;
	LRESULT Start = 0, Buffer = 0;
	bool Asked = false, Open = false;
	bool Typing = false, Reopen = false; // If deleting should bring the list back
} Completion;
static void ListClosed(HWND view, bool reopen) {
	HideDetails();
	Completion.Open = false;
	Completion.Reopen = reopen;
	SendScintilla(view, SCI_AUTOCSETCANCELATSTART, 1);
	SendScintilla(view, SCI_AUTOCSTOPS, 0, (LPARAM) "");
}
// Scintilla doesn't send SCN_AUTOCCANCELLED for this
static void CloseList(HWND view, bool reopen) {
	SendScintilla(view, SCI_AUTOCCANCEL);
	ListClosed(view, reopen);
}
static void ShowList(HWND view) {
	std::string typed;
	for (LRESULT offset = Completion.Start, caret = SendScintilla(view, SCI_GETCURRENTPOS); offset < caret; offset++) {
		typed += (char)SendScintilla(view, SCI_GETCHARAT, offset);
	}

	// The whole word was deleted
	if (typed.empty() && !Completion.Asked && (char)SendScintilla(view, SCI_GETCHARAT, Completion.Start - 1) != '.') {
		CloseList(view, false);
		return;
	}

	std::vector<std::string> names;
	Suggestions.clear();

	for (const Json& i : Completion.Items.ArrayValue) {
		std::string name = i.GetText("label");
		if (!StartsWith(name, typed)) {
			continue;
		}

		if (i.GetNumber("kind") == 15) {
			if (typed.empty()) {
				continue;
			}

			name += SNIPPET_MARK;
		}

		names.push_back(name);
		Suggestions.emplace(std::move(name), i);
	}

	auto less = [](const std::string& left, const std::string& right) {
		auto before = [](const std::string& x, const std::string& y) {
			return std::lexicographical_compare(x.begin(), x.end(), y.begin(), y.end(), [](char first, char second) {
				return ToUpperCase(first) < ToUpperCase(second);
			});
		};
		return before(left, right) || (!before(right, left) && left < right);
	};
	std::sort(names.begin(), names.end(), less);
	names.erase(std::unique(names.begin(), names.end()), names.end());

	// Already typed out
	if (names.empty() || (!Completion.Asked && names.size() == 1 && names[0] == typed)) {
		CloseList(view, true);
		return;
	}

	std::string list;
	for (const std::string& name : names) {
		if (!list.empty()) {
			list += '\n';
		}

		list += name;
	}

	if (Completion.Open && list == Completion.Shown) {
		return;
	}

	if (CurrentTip == Tip::Arguments) {
		Arguments.Hidden = true;
	}

	CurrentTip = Tip::None;
	SendScintilla(view, SCI_AUTOCSETSEPARATOR, '\n');
	SendScintilla(view, SCI_AUTOCSTOPS, 0, (LPARAM) " ("); // Close the list if these are typed
	SendScintilla(view, SCI_AUTOCSETCANCELATSTART, 0); // Keep the list open when deleting
	SendScintilla(view, SCI_AUTOCSETIGNORECASE, 1);
	SendScintilla(view, SCI_AUTOCSETORDER, 0);
	SendScintilla(view, SCI_AUTOCSETMAXHEIGHT, 12);
	SendScintilla(view, SCI_AUTOCSHOW, typed.size(), (LPARAM)list.c_str());
	SendScintilla(view, SCI_AUTOCSETSEPARATOR, ' '); // Notepad++ uses spaces
	Completion.Shown = std::move(list);
	Completion.Open = true;
	Completion.Reopen = false;
}
// Updates the list to match what's been typed
static void NarrowList() {
	HWND view = CurrentView();
	Completion.Typing = false;
	if (!IsHsl(view) || BufferIn(view) != Completion.Buffer || SendScintilla(view, SCI_GETSELECTIONS) != 1) {
		return;
	}

	bool active = SendScintilla(view, SCI_AUTOCACTIVE) != 0;
	if (active != Completion.Open || (!active && !Completion.Reopen)) {
		return;
	}

	if (WordStart(view, SendScintilla(view, SCI_GETCURRENTPOS)) == Completion.Start) {
		ShowList(view);
	}
}
static void ShowCompletion(HWND view, bool asked) {
	std::string key = SyncDocument(view);
	if (key.empty()) {
		return;
	}

	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT start = WordStart(view, caret);
	LRESULT buffer = BufferIn(view);
	static long long latest = 0;
	latest = ServerClient.SendRequest(
		"textDocument/completion", MakePosition(view, key, caret), [=, id = ServerClient.GetNextID()](const Json& result) {
			// More of the word could have been typed by now
			LRESULT now = SendScintilla(view, SCI_GETCURRENTPOS);
			if (id != latest || view != CurrentView() || BufferIn(view) != buffer || now < caret || WordStart(view, now) != start ||
				SendScintilla(view, SCI_AUTOCACTIVE) || SendScintilla(view, SCI_GETSELECTIONS) != 1) {
				return;
			}

			Completion.Items = result;
			Completion.Start = start;
			Completion.Buffer = buffer;
			Completion.Asked = asked;
			Completion.Open = false;
			Completion.Reopen = false;
			ShowList(view);
		});
}
static void CharacterAdded(HWND view, int character) {
	DocumentChanged(view);
	if (SendScintilla(view, SCI_GETSELECTIONS) != 1) {
		return;
	}

	editing::CharacterAdded(view, character, CloseBrackets, AutoIndent);
	if (character == '\n' || character == '\r') {
		PostMessageW(MessageWindow, WM_SETTLE, 0, 0);
	}

	// Scintilla still needs the list until it's done with this character
	if (Completion.Open) {
		Completion.Typing = character < 128 && IsIdent((char)character);
		PostMessageW(MessageWindow, WM_NARROW, 0, 0);
	}

	if (character == '(' || character == ',') {
		Arguments.Chosen = character == '(' ? -1 : Arguments.Chosen;
		ShowArguments(view);
	}
	else if (CompleteTyping &&
		(character == '.' || (character < 128 && IsIdent((char)character) && !SendScintilla(view, SCI_AUTOCACTIVE)))) {
		LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
		// Only at the start of a name so the list doesn't come back after it's closed
		if (character == '.' ||
			(IsIdentStart((char)character) && (caret < 2 || !IsIdent((char)SendScintilla(view, SCI_GETCHARAT, caret - 2))))) {
			ShowCompletion(view, false);
		}
	}
}

// Handles keys before Scintilla does
static LRESULT CALLBACK ViewProc(HWND view, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR) {
	if (message == WM_NCDESTROY) {
		RemoveWindowSubclass(view, ViewProc, id);
	}
	else if ((message == WM_KEYDOWN || message == WM_CHAR) && Ready) {
		try {
			if (IsHsl(view) && editing::HandleMessage(view, message, wParam, CloseBrackets)) {
				return 0;
			}

			if (message == WM_KEYDOWN && wParam == VK_BACK && Completion.Reopen) {
				PostMessageW(MessageWindow, WM_NARROW, 0, 0);
			}
		}
		catch (...) {
		}
	}

	return DefSubclassProc(view, message, wParam, lParam);
}

static std::string Prepare(HWND& view) {
	view = CurrentView();
	if (Ready && IsHsl(view)) {
		return SyncDocument(view);
	}

	SetStatus(L"HSL: this isn't an HSL script");
	return {};
}
static void CommandComplete() {
	HWND view;
	if (!Prepare(view).empty()) {
		ShowCompletion(view, true);
	}
}
static void CommandArguments() {
	HWND view;
	if (!Prepare(view).empty()) {
		Arguments.Chosen = -1;
		ShowArguments(view);
	}
}
static void ChoosePlace(HWND view, LRESULT caret, const std::vector<Place>& places) {
	size_t chosen = 0;
	if (places.size() > 1) {
		HMENU menu = CreatePopupMenu();
		for (size_t index = 0; index < places.size() && index < 40; index++) {
			std::wstring text = LineAt(places[index]).substr(0, 90) + L"\t" + Describe(places[index]);
			for (size_t ampersand = 0; (ampersand = text.find(L'&', ampersand)) != std::wstring::npos; ampersand += 2) {
				text.insert(ampersand, 1, L'&');
			}

			AppendMenuW(menu, MF_STRING, index + 1, text.c_str());
		}

		POINT point = {(LONG)SendScintilla(view, SCI_POINTXFROMPOSITION, 0, caret),
			(LONG)(SendScintilla(view, SCI_POINTYFROMPOSITION, 0, caret) + SendScintilla(view, SCI_TEXTHEIGHT))};
		ClientToScreen(view, &point);
		int choice = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY, point.x, point.y, 0, NppInfo.npp, nullptr);
		DestroyMenu(menu);

		if (!choice) {
			return;
		}

		chosen = choice - 1;
	}

	GoTo(places[chosen].Path, places[chosen].Span);
}
static void CommandDefinition() {
	HWND view;
	std::string key = Prepare(view);

	if (key.empty()) {
		return;
	}

	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT buffer = BufferIn(view);
	auto moved = [=] {
		return view != CurrentView() || BufferIn(view) != buffer || SendScintilla(view, SCI_GETCURRENTPOS) != caret;
	};
	ServerClient.SendRequest("textDocument/definition", MakePosition(view, key, caret), [=](const Json& result) {
		if (moved()) {
			return;
		}

		std::vector<Place> places = ReadPlaces(result);
		if (!places.empty()) {
			return ChoosePlace(view, caret, places);
		}

		ServerClient.SendRequest("textDocument/hover", MakePosition(view, key, caret), [=](const Json& found) {
			if (moved()) {
				return;
			}

			std::string text = GetHoverText(found);
			if (text.empty()) {
				return SetStatus(L"HSL: no definition found");
			}

			ShowTip(view, Tip::Hover, OffsetOf(view, ReadRange(found.Get("range")).Start), Shorten(Wrap("Part of the engine:\n" + text), 24));
		});
	});
}
static void CommandBack() {
	if (History.empty()) {
		return SetStatus(L"HSL: nowhere to go back to");
	}

	Place place = History.back();
	History.pop_back();
	GoTo(place.Path, place.Span, false);
}

static void SetCell(HWND list, int row, int column, const std::wstring& text) {
	LVITEMW item = {};
	item.mask = LVIF_TEXT;
	item.iItem = row;
	item.iSubItem = column;
	item.pszText = const_cast<wchar_t*>(text.c_str());
	SendMessageW(list, column ? LVM_SETITEMW : LVM_INSERTITEMW, 0, (LPARAM)&item);
}
static void AddColumns(HWND list, std::initializer_list<std::pair<const wchar_t*, int>> columns) {
	int index = 0;
	UINT dpi = GetDpiForWindow(list);

	for (auto& [name, width] : columns) {
		LVCOLUMNW column = {};
		column.mask = LVCF_TEXT | LVCF_WIDTH;
		column.pszText = const_cast<wchar_t*>(name);
		column.cx = MulDiv(width, dpi, 96);
		SendMessageW(list, LVM_INSERTCOLUMNW, index++, (LPARAM)&column);
	}

	ListView_SetExtendedListViewStyle(list, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
}
static void FillPanel() {
	HWND list = GetDlgItem(Panel.Window, IDC_LIST);
	SendMessageW(list, WM_SETREDRAW, FALSE, 0);
	ListView_DeleteAllItems(list);
	Panel.Rows.clear();

	const wchar_t* severities[] = {L"Error", L"Warning", L"Hint"};

	for (int severity = 0; severity < 3; severity++) {
		for (auto& [uri, found] : ProblemLists) {
			if (!CheckProject && !LiveDocuments.count(uri)) {
				continue;
			}

			for (const Problem& problem : found.List) {
				if (problem.Severity != severity || Panel.Rows.size() >= 1000) {
					continue;
				}

				int row = (int)Panel.Rows.size();
				SetCell(list, row, 0, severities[severity]);
				SetCell(list, row, 1, ToWide(problem.Text));
				SetCell(list, row, 2, InProject(found.Path) ? found.Path.substr(CurrentProject.GetRoot().Folder.size() + 1) : found.Path);
				SetCell(list, row, 3, std::to_wstring(problem.Span.Start.Line + 1) + L":" + std::to_wstring(problem.Span.Start.Column + 1));
				Panel.Rows.push_back({found.Path, problem.Span});
			}
		}
	}

	SendMessageW(list, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(list, nullptr, TRUE);
}
static INT_PTR CALLBACK PanelProc(HWND window, UINT message, WPARAM, LPARAM lParam) {
	switch (message) {
	case WM_INITDIALOG:
		AddColumns(GetDlgItem(window, IDC_LIST), {{L"", 70}, {L"Problem", 480}, {L"Script", 340}, {L"Line", 70}});
		return TRUE;
	case WM_SIZE:
		MoveWindow(GetDlgItem(window, IDC_LIST), 0, 0, LOWORD(lParam), HIWORD(lParam), TRUE);
		return TRUE;
	case WM_NOTIFY: {
		const NMHDR* header = (const NMHDR*)lParam;
		if (header->hwndFrom == NppInfo.npp && LOWORD(header->code) == DMN_CLOSE) {
			Panel.Visible = false;
			SendNotepad(NPPM_SETMENUITEMCHECK, Commands[C_PROBLEMS].id, FALSE);
		}
		else if (header->idFrom == IDC_LIST && (header->code == NM_DBLCLK || header->code == NM_RETURN)) {
			int row = ListView_GetNextItem(header->hwndFrom, -1, LVNI_SELECTED);
			if (row >= 0 && row < (int)Panel.Rows.size()) {
				ProblemsPanel::Row selected = Panel.Rows[row];
				GoTo(selected.Path, selected.Span);
			}
		}

		return FALSE;
	}
	}

	return FALSE;
}
static void CommandProblems() {
	if (!Panel.Window) {
		Panel.Window = CreateDialogParamW(ModuleHandle, MAKEINTRESOURCEW(IDD_PROBLEMS), NppInfo.npp, PanelProc, 0);
		if (!Panel.Window) {
			return;
		}

		static DockData dock;
		dock = {Panel.Window, L"HSL problems", C_PROBLEMS, DOCK_BOTTOM, nullptr, nullptr, {}, 0, L"hsl-npp.dll"};
		SendNotepad(NPPM_DMMREGASDCKDLG, 0, (LPARAM)&dock);
		SendNotepad(NPPM_DARKMODESUBCLASSANDTHEME, DARK_INIT, (LPARAM)Panel.Window);
		Panel.Visible = true;
	}
	else {
		Panel.Visible = !Panel.Visible;
	}

	SendNotepad(Panel.Visible ? NPPM_DMMSHOW : NPPM_DMMHIDE, 0, (LPARAM)Panel.Window);
	SendNotepad(NPPM_SETMENUITEMCHECK, Commands[C_PROBLEMS].id, Panel.Visible);

	if (Panel.Visible) {
		FillPanel();
	}
}

struct Symbol {
	std::string Name;
	std::wstring Text;
	Place Location;
};
static struct {
	HWND Window;
	std::string Key;
	std::vector<Place> Rows;
	int Chosen;
	long long Request;
} SymbolSearch;
static void ListSymbols(const std::vector<Symbol>& found) {
	HWND list = GetDlgItem(SymbolSearch.Window, IDC_LIST);
	SendMessageW(list, WM_SETREDRAW, FALSE, 0);
	ListView_DeleteAllItems(list);
	SymbolSearch.Rows.clear();

	for (const Symbol& symbol : found) {
		int row = (int)SymbolSearch.Rows.size();
		if (row >= 300) {
			break;
		}

		SetCell(list, row, 0, symbol.Text);
		SetCell(list, row, 1, Describe(symbol.Location));
		SymbolSearch.Rows.push_back(symbol.Location);
	}

	ListView_SetItemState(list, 0, LVIS_SELECTED | LVIS_FOCUSED, LVIS_SELECTED | LVIS_FOCUSED);
	SendMessageW(list, WM_SETREDRAW, TRUE, 0);
	InvalidateRect(list, nullptr, TRUE);
}
static void AddOutline(const Json& list, const std::wstring& path, const std::wstring& indent, std::vector<Symbol>& out) {
	for (const Json& entry : list.ArrayValue) {
		std::string detail = entry.GetText("detail");
		if (detail.compare(0, 8, "(field) ") != 0) {
			out.push_back({entry.GetText("name"), indent + ToWide(detail), {path, ReadRange(entry.Get("selectionRange"))}});
		}

		const Json* inside = entry.Get("children");
		if (inside) {
			AddOutline(*inside, path, indent + L"    ", out);
		}
	}
}
static const wchar_t* KindName(long long kind) {
	switch (kind) {
	case 5:
		return L"class ";
	case 6:
	case 12:
		return L"event ";
	case 10:
		return L"enum ";
	case 14:
		return L"const ";
	default:
		return L"";
	}
}
static void FillSymbols() {
	wchar_t text[200];
	GetDlgItemTextW(SymbolSearch.Window, IDC_QUERY, text, 200);
	std::string query = ToUTF8(text);
	auto latest = [id = ServerClient.GetNextID()] {
		return SymbolSearch.Window && id == SymbolSearch.Request;
	};
	if (query.empty()) {
		if (SymbolSearch.Key.empty()) {
			SymbolSearch.Request = 0;
			return ListSymbols({});
		}

		SymbolSearch.Request = ServerClient.SendRequest(
			"textDocument/documentSymbol", CreateObject({{"textDocument", TextDocument(SymbolSearch.Key)}}), [=](const Json& result) {
				std::vector<Symbol> found;
				if (!latest()) {
					return;
				}

				AddOutline(result, LiveDocuments[SymbolSearch.Key].Path, L"", found);
				ListSymbols(found);
			});
		return;
	}

	SymbolSearch.Request =
		ServerClient.SendRequest("workspace/symbol", CreateObject({{"query", CreateString(query)}}), [=](const Json& result) {
			if (!latest()) {
				return;
			}

			std::vector<Symbol> found;
			for (const Json& entry : result.ArrayValue) {
				std::string owner = entry.GetText("containerName");
				std::string name = entry.GetText("name");
				const Json* location = entry.Get("location");

				if (location) {
					found.push_back({name, KindName(entry.GetNumber("kind")) + ToWide(owner.empty() ? name : owner + "." + name),
						ReadPlaces(CreateArray({*location}))[0]});
				}
			}

			std::stable_sort(found.begin(), found.end(), [&](const Symbol& left, const Symbol& right) {
				auto rank = [&](const Symbol& symbol) {
					return (_strnicmp(symbol.Name.c_str(), query.c_str(), query.size()) != 0) * 1000 +
						(int)std::min<size_t>(symbol.Name.size(), 999);
				};
				return rank(left) < rank(right);
			});

			ListSymbols(found);
		});
}
static LRESULT CALLBACK QueryProc(HWND edit, UINT message, WPARAM wParam, LPARAM lParam, UINT_PTR, DWORD_PTR) {
	// Let the arrow keys move through the list while typing
	if (message == WM_KEYDOWN && (wParam == VK_UP || wParam == VK_DOWN || wParam == VK_PRIOR || wParam == VK_NEXT)) {
		return SendMessageW(GetDlgItem(GetParent(edit), IDC_LIST), message, wParam, lParam);
	}

	return DefSubclassProc(edit, message, wParam, lParam);
}
static INT_PTR CALLBACK SymbolsProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
	auto choose = [&] {
		SymbolSearch.Chosen = ListView_GetNextItem(GetDlgItem(window, IDC_LIST), -1, LVNI_SELECTED);
		EndDialog(window, IDOK);
	};
	switch (message) {
	case WM_INITDIALOG:
		SymbolSearch.Window = window;
		SymbolSearch.Chosen = -1;
		AddColumns(GetDlgItem(window, IDC_LIST), {{L"", 375}, {L"", 165}});
		SetWindowSubclass(GetDlgItem(window, IDC_QUERY), QueryProc, 1, 0);
		SendNotepad(NPPM_DARKMODESUBCLASSANDTHEME, DARK_INIT, (LPARAM)window);
		FillSymbols();
		SetFocus(GetDlgItem(window, IDC_QUERY));
		return FALSE;
	case WM_COMMAND:
		if (LOWORD(wParam) == IDC_QUERY && HIWORD(wParam) == EN_CHANGE && SymbolSearch.Window == window) {
			FillSymbols();
		}
		else if (LOWORD(wParam) == IDOK) {
			choose();
		}
		else if (LOWORD(wParam) == IDCANCEL) {
			EndDialog(window, IDCANCEL);
		}

		return TRUE;
	case WM_NOTIFY:
		if (((const NMHDR*)lParam)->idFrom == IDC_LIST && ((const NMHDR*)lParam)->code == NM_DBLCLK) {
			choose();
		}

		return FALSE;
	}

	return FALSE;
}
static void CommandSymbols() {
	if (!Ready) {
		return;
	}

	HWND view = CurrentView();
	SymbolSearch.Key = IsHsl(view) ? SyncDocument(view) : "";
	INT_PTR result = DialogBoxParamW(ModuleHandle, MAKEINTRESOURCEW(IDD_SYMBOLS), NppInfo.npp, SymbolsProc, 0);
	SymbolSearch.Window = nullptr;

	if (result != IDOK || SymbolSearch.Chosen < 0 || SymbolSearch.Chosen >= (int)SymbolSearch.Rows.size()) {
		return;
	}

	Place place = SymbolSearch.Rows[SymbolSearch.Chosen];
	GoTo(place.Path, place.Span);
}

struct Setting {
	Command CommandID;
	const wchar_t* Key;
	bool& Value;
};
static Setting Settings[] = {{C_ERRORS, L"ShowErrors", ShowErrors}, {C_WARNINGS, L"ShowWarnings", ShowWarnings},
	{C_WORKSPACE, L"CheckProject", CheckProject}, {C_TYPING, L"CompleteWhileTyping", CompleteTyping},
	{C_BRACKETS, L"CloseBrackets", CloseBrackets}, {C_INDENT, L"AutoIndent", AutoIndent}};
static std::wstring SettingsFile() {
	return ConfigFolder + L"\\hsl-npp.ini";
}
static void Toggle(int index) {
	Setting& setting = Settings[index];
	setting.Value = !setting.Value;
	SendNotepad(NPPM_SETMENUITEMCHECK, Commands[setting.CommandID].id, setting.Value);
	WritePrivateProfileStringW(L"HSL", setting.Key, setting.Value ? L"1" : L"0", SettingsFile().c_str());

	if (Ready) {
		SendSettings();
		PanelChanged();
	}
}

static std::wstring ChooseFolder(const wchar_t* title) {
	std::wstring out;
	bool started = SUCCEEDED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED));
	IFileOpenDialog* dialog = nullptr;

	if (SUCCEEDED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) {
		IShellItem* item = nullptr;
		wchar_t* path = nullptr;
		dialog->SetOptions(FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
		dialog->SetTitle(title);

		if (SUCCEEDED(dialog->Show(NppInfo.npp)) && SUCCEEDED(dialog->GetResult(&item))) {
			if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
				out = path;
				CoTaskMemFree(path);
			}

			item->Release();
		}

		dialog->Release();
	}

	if (started) {
		CoUninitialize();
	}

	return out;
}
static bool Save(const std::wstring& path, const std::string& text) {
	HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
	if (file == INVALID_HANDLE_VALUE) {
		return false;
	}

	DWORD done = 0;
	bool success = WriteFile(file, text.data(), (DWORD)text.size(), &done, nullptr) && done == text.size();
	CloseHandle(file);

	return success;
}
static void UseEngine(const std::wstring& folder) {
	EnginePath = folder;
	WritePrivateProfileStringW(L"HSL", L"EnginePath", folder.empty() ? nullptr : folder.c_str(), SettingsFile().c_str());
	SendSettings();
}
static void CommandUpdate() {
	if (!Ready) {
		return;
	}

	std::wstring folder = ChooseFolder(L"Choose the HatchGameEngine folder");
	if (folder.empty()) {
		return;
	}

	if (GetFileAttributesW((folder + L"\\source\\Engine\\Bytecode\\StandardLibrary.cpp").c_str()) == INVALID_FILE_ATTRIBUTES) {
		MessageBoxW(
			NppInfo.npp, L"That isn't the engine's folder. Choose the one with the source folder in it.", L"HSL", MB_OK | MB_ICONWARNING);
		return;
	}

	UseEngine(folder);
	SetStatus(L"HSL: using the engine data from " + folder);
}
static void CommandBuiltIn() {
	if (EnginePath.empty()) {
		return SetStatus(L"HSL: it's using the built-in engine data already");
	}

	UseEngine({});
	SetStatus(L"HSL: using the built-in engine data");
}
static void CommandAbout() {
	MessageBoxW(NppInfo.npp,
		L"HSL 1.0.0\n\nErrors as you type, completion, documentation, and Go to Definition for Hatch Game Engine scripts.\n"
		L"It runs entirely on your computer.\n\nThe API documentation is from Hatch Game Engine, which is in the public domain.",
		L"HSL", MB_OK);
}

// An exception here would crash Notepad++
template <void (*F)()>
static void Safely() {
	try {
		F();
	}
	catch (...) {
		SetStatus(L"HSL: something went wrong");
	}
}
template <int N>
static void ToggleSafely() {
	try {
		Toggle(N);
	}
	catch (...) {
	}
}

static LRESULT CALLBACK MessageWindowProc(HWND window, UINT message, WPARAM wParam, LPARAM lParam) {
	try {
		if (message == WM_PROJECT) {
			ProjectChanged(std::unique_ptr<Project::Batch>((Project::Batch*)lParam));
			return 0;
		}

		if (message == WM_SETTLE) {
			editing::Settle();
			return 0;
		}

		if (message == WM_NARROW) {
			NarrowList();
			return 0;
		}

		if (message == WM_SERVER) {
			ServerClient.Receive((Client::Message*)lParam);
			return 0;
		}

		if (message == WM_TIMER) {
			KillTimer(window, wParam);
			if (wParam == TIMER_CHECK) {
				SyncVisible();
			}
			else if (wParam == TIMER_PANEL && Panel.Visible) {
				FillPanel();
			}
			else if (wParam == TIMER_DETAILS) {
				ShowDetails();
			}

			return 0;
		}
	}
	catch (...) {
		return 0;
	}

	return DefWindowProcW(window, message, wParam, lParam);
}

static void StartPlugin() {
	WNDCLASSW windowClass = {};
	windowClass.lpfnWndProc = MessageWindowProc;
	windowClass.hInstance = ModuleHandle;
	windowClass.lpszClassName = L"HSLMessages";
	RegisterClassW(&windowClass);
	MessageWindow = CreateWindowW(windowClass.lpszClassName, L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, ModuleHandle, nullptr);

	if (!MessageWindow) {
		return;
	}

	int first = 0;
	if (SendNotepad(NPPM_ALLOCATEINDICATOR, 3, (LPARAM)&first) && first > 0) {
		for (int index = 0; index < 3; index++) {
			Indicators[index] = first + index;
		}
	}

	for (HWND view : {NppInfo.main, NppInfo.second}) {
		SetWindowSubclass(view, ViewProc, 1, 0);
	}

	Ready = true;
	ServerClient.OnNotification = HandleServerNotification;
	ServerClient.OnEnded = ServerEnded;
	StartServer();
	DocumentActivated();
}
static void StopPlugin() {
	Ready = false;
	for (HWND view : {NppInfo.main, NppInfo.second}) {
		RemoveWindowSubclass(view, ViewProc, 1);
	}

	CurrentProject.Close();
	ServerClient.Stop();

	if (Details.Window) {
		DestroyWindow(Details.Window);
		Details.Window = nullptr;
	}

	if (MessageWindow) {
		// Delete any messages we haven't gotten to
		MSG message;
		while (PeekMessageW(&message, MessageWindow, WM_PROJECT, WM_SERVER, PM_REMOVE)) {
			if (message.message == WM_PROJECT) {
				delete (Project::Batch*)message.lParam;
			}
			else if (message.message == WM_SERVER) {
				delete (Client::Message*)message.lParam;
			}
		}

		DestroyWindow(MessageWindow);
		MessageWindow = nullptr;
	}
}
static void HandleNotification(const SciNotification& notification) {
	if (notification.header.from == NppInfo.npp) {
		switch (notification.header.code) {
		case NPPN_READY:
			StartPlugin();
			break;
		case NPPN_SHUTDOWN:
			StopPlugin();
			break;
		case NPPN_BUFFERACTIVATED:
		case NPPN_LANGCHANGED:
		case NPPN_FILESAVED:
			if (Ready) {
				CurrentTip = Tip::None;
				Arguments = {};
				HideDetails();

				if (notification.header.code != NPPN_FILESAVED) {
					editing::Reset();
				}

				DocumentActivated();
			}
			break;
		case NPPN_WORDSTYLESUPDATED:
		case NPPN_DARKMODECHANGED:
			if (Ready) {
				SyncVisible();
			}
			break;
		case NPPN_FILECLOSED:
			if (Ready) {
				DocumentClosed((LRESULT)notification.header.id);
			}
			break;
		}

		return;
	}

	HWND view = notification.header.from;
	if (!Ready || (view != NppInfo.main && view != NppInfo.second)) {
		return;
	}

	UINT code = notification.header.code;
	if (code != SCN_CHARADDED && code != SCN_UPDATEUI && code != SCN_DWELLSTART && code != SCN_DWELLEND && code != SCN_CALLTIPCLICK &&
		code != SCN_AUTOCSELECTION && code != SCN_AUTOCSELECTIONCHANGE && code != SCN_AUTOCCANCELLED && code != SCN_AUTOCCOMPLETED &&
		code != SCN_AUTOCCHARDELETED) {
		return;
	}

	if (!IsHsl(view)) {
		return;
	}

	switch (code) {
	case SCN_CHARADDED:
		CharacterAdded(view, notification.ch);
		break;
	case SCN_AUTOCSELECTIONCHANGE:
		Details.Name = notification.text ? notification.text : "";
		SetTimer(MessageWindow, TIMER_DETAILS, 120, nullptr);
		break;
	case SCN_AUTOCSELECTION: {
		HideDetails();
		std::string chosen = notification.text ? notification.text : "";

		if (EndsWith(chosen, SNIPPET_MARK) && Suggestions.count(chosen)) {
			LRESULT start = notification.position;
			CloseList(view, false); // Otherwise it inserts the name
			editing::Insert(view, Suggestions[chosen].GetText("insertText"), start);
		}
		break;
	}
	case SCN_AUTOCCHARDELETED:
		PostMessageW(MessageWindow, WM_NARROW, 0, 0);
		break;
	case SCN_AUTOCCANCELLED:
	case SCN_AUTOCCOMPLETED:
		ListClosed(view, code == SCN_AUTOCCANCELLED && Completion.Typing);
		break;
	case SCN_UPDATEUI:
		// The caret moved to a different word
		if (Completion.Reopen && WordStart(view, SendScintilla(view, SCI_GETCURRENTPOS)) != Completion.Start) {
			Completion.Reopen = false;
		}

		if (notification.updated & 1) {
			DocumentChanged(view);
		}

		if ((notification.updated & 3) && Arguments.Wanted && !SendScintilla(view, SCI_AUTOCACTIVE)) {
			// Escape was pressed
			if (!Arguments.Hidden && !SendScintilla(view, SCI_CALLTIPACTIVE)) {
				StopArguments(view);
			}
			else {
				ShowArguments(view);
			}
		}
		break;
	case SCN_DWELLSTART:
		if (notification.position >= 0 && CurrentTip != Tip::Arguments && !SendScintilla(view, SCI_AUTOCACTIVE) &&
			!SendScintilla(view, SCI_CALLTIPACTIVE)) {
			ShowHover(view, notification.position);
		}
		break;
	case SCN_DWELLEND:
		HoverRequest = 0;
		if (CurrentTip == Tip::Hover) {
			HideTip(view);
		}
		break;
	case SCN_CALLTIPCLICK:
		if (CurrentTip == Tip::Arguments && notification.position) {
			const Json* list = Arguments.Last.Get("signatures");
			int count = list ? (int)list->ArrayValue.size() : 0;

			if (!count) {
				break;
			}

			int now = std::max(0, Arguments.Chosen);
			Arguments.Chosen = (now + (notification.position == 1 ? count - 1 : 1)) % count;
			DrawArguments(view);
		}
		break;
	}
}

static void AddCommand(Command id, const wchar_t* name, PluginCommand command, ShortcutKey* key = nullptr, bool checked = false) {
	wcsncpy_s(Commands[id].name, name, _TRUNCATE);
	Commands[id].command = command;
	Commands[id].checked = checked;
	Commands[id].shortcut = key;
}

#define EXPORT extern "C" __declspec(dllexport)

EXPORT void setInfo(NppData data) {
	NppInfo = data;
	wchar_t folder[MAX_PATH] = L"";
	SendNotepad(NPPM_GETPLUGINSCONFIGDIR, MAX_PATH, (LPARAM)folder);
	ConfigFolder = folder;
	CreateDirectoryW(ConfigFolder.c_str(), nullptr);

	for (Setting& setting : Settings) {
		setting.Value = GetPrivateProfileIntW(L"HSL", setting.Key, 1, SettingsFile().c_str()) != 0;
	}

	wchar_t engine[1024] = L"";
	GetPrivateProfileStringW(L"HSL", L"EnginePath", L"", engine, 1024, SettingsFile().c_str());
	EnginePath = engine;
	// Notepad++ won't load the language without this file
	std::wstring styles = ConfigFolder + L"\\hsl-npp.xml";

	if (GetFileAttributesW(styles.c_str()) == INVALID_FILE_ATTRIBUTES) {
		COLORREF back = (COLORREF)SendNotepad(NPPM_GETEDITORDEFAULTBACKGROUNDCOLOR);
		std::string xml = StyleConfiguration(GetRValue(back) + GetGValue(back) + GetBValue(back) < 384);
		Save(styles, xml);
	}

	static ShortcutKey completeKey = {true, true, false, VK_SPACE};
	static ShortcutKey definitionKey = {true, false, false, VK_F12};
	static ShortcutKey backKey = {true, false, true, VK_F12};
	static ShortcutKey symbolsKey = {false, true, false, VK_F12};
	AddCommand(C_COMPLETE, L"Complete", Safely<CommandComplete>, &completeKey);
	AddCommand(C_ARGUMENTS, L"Show arguments", Safely<CommandArguments>);
	AddCommand(C_DEFINITION, L"Go to definition", Safely<CommandDefinition>, &definitionKey);
	AddCommand(C_BACK, L"Go back", Safely<CommandBack>, &backKey);
	AddCommand(C_SYMBOLS, L"Go to symbol...", Safely<CommandSymbols>, &symbolsKey);
	AddCommand(C_LINE1, L"-", nullptr);
	AddCommand(C_PROBLEMS, L"Problems", Safely<CommandProblems>);
	AddCommand(C_LINE2, L"-", nullptr);
	AddCommand(C_ERRORS, L"Show errors", ToggleSafely<0>, nullptr, ShowErrors);
	AddCommand(C_WARNINGS, L"Show warnings", ToggleSafely<1>, nullptr, ShowWarnings);
	AddCommand(C_WORKSPACE, L"List errors from the whole project", ToggleSafely<2>, nullptr, CheckProject);
	AddCommand(C_TYPING, L"Complete while typing", ToggleSafely<3>, nullptr, CompleteTyping);
	AddCommand(C_BRACKETS, L"Close brackets and quotes", ToggleSafely<4>, nullptr, CloseBrackets);
	AddCommand(C_INDENT, L"Indent automatically", ToggleSafely<5>, nullptr, AutoIndent);
	AddCommand(C_LINE3, L"-", nullptr);
	AddCommand(C_UPDATE, L"Update the engine data...", Safely<CommandUpdate>);
	AddCommand(C_BUILTIN, L"Use the built-in engine data", Safely<CommandBuiltIn>);
	AddCommand(C_LINE4, L"-", nullptr);
	AddCommand(C_ABOUT, L"About", Safely<CommandAbout>);
}
EXPORT const wchar_t* getName() {
	return L"HSL";
}
EXPORT FuncItem* getFuncsArray(int* count) {
	*count = C_COUNT;
	return Commands;
}
EXPORT void beNotified(const SciNotification* notification) {
	try {
		if (notification) {
			HandleNotification(*notification);
		}
	}
	catch (...) {
	}
}
EXPORT LRESULT messageProc(UINT, WPARAM, LPARAM) {
	return TRUE;
}
EXPORT BOOL isUnicode() {
	return TRUE;
}

// For Scintilla
EXPORT int GetLexerCount() {
	return 1;
}
EXPORT void GetLexerName(unsigned index, char* name, int length) {
	if (index == 0) {
		strncpy_s(name, length, "HSL", _TRUNCATE);
	}
}
EXPORT ILexer5* CreateLexer(const char* name) {
	return strcmp(name, "HSL") == 0 ? CreateLexer() : nullptr;
}

BOOL APIENTRY DllMain(HINSTANCE instance, DWORD reason, LPVOID) {
	if (reason == DLL_PROCESS_ATTACH) {
		ModuleHandle = instance;
		DisableThreadLibraryCalls(instance);
	}

	return TRUE;
}
