#include "Editing.h"
#include <algorithm>
#include <map>
#include <utility>
#include <vector>

static LRESULT SendScintilla(HWND view, UINT message, WPARAM wParam = 0, LPARAM lParam = 0) {
	return SendMessageW(view, message, wParam, lParam);
}
static char CharacterAt(HWND view, LRESULT position) {
	return position < 0 ? '\0' : (char)SendScintilla(view, SCI_GETCHARAT, position);
}
static LRESULT LineOf(HWND view, LRESULT position) {
	return SendScintilla(view, SCI_LINEFROMPOSITION, position);
}
static std::string GetTextRange(HWND view, LRESULT start, LRESULT end) {
	std::string out;
	for (; start < end; start++) {
		out += CharacterAt(view, start);
	}

	return out;
}
static std::string LineText(HWND view, LRESULT line) {
	return GetTextRange(view, SendScintilla(view, SCI_POSITIONFROMLINE, line), SendScintilla(view, SCI_GETLINEENDPOSITION, line));
}
static bool Blank(const std::string& str) {
	return str.find_first_not_of(" \t") == std::string::npos;
}
static int IndentUnit(HWND view) {
	int size = (int)SendScintilla(view, SCI_GETINDENT);
	return size ? size : (int)SendScintilla(view, SCI_GETTABWIDTH);
}
static std::string NewLine(HWND view) {
	LRESULT mode = SendScintilla(view, SCI_GETEOLMODE);
	if (mode == 0) {
		return "\r\n";
	}
	else if (mode == 1) {
		return "\r";
	}

	return "\n";
}
static void InsertText(HWND view, LRESULT position, const std::string& text) {
	SendScintilla(view, SCI_INSERTTEXT, position, (LPARAM)text.c_str());
}
static bool InComment(HWND view, LRESULT position) {
	LRESULT style = position < 0 ? 0 : SendScintilla(view, SCI_GETSTYLEAT, position);
	return style == 1 || style == 2;
}

struct SnippetPlace {
	LRESULT Start, Length;
};
static struct {
	HWND View = nullptr;
	LRESULT Document = 0, Length = 0;
	std::vector<std::vector<SnippetPlace>> Stops; // The last one is $0
	size_t Current = 0;
	bool Multiple = false, MultipleTyping = false; // To restore the original settings afterwards
} Filling;

static void Finish() {
	if (!Filling.View) {
		return;
	}

	SendScintilla(Filling.View, SCI_SETMULTIPLESELECTION, Filling.Multiple);
	SendScintilla(Filling.View, SCI_SETADDITIONALSELECTIONTYPING, Filling.MultipleTyping);
	Filling.View = nullptr;
	Filling.Stops.clear();
}
static void SelectPlace(size_t index) {
	HWND view = Filling.View;
	Filling.Current = index;
	std::vector<SnippetPlace> places = Filling.Stops[index];
	SendScintilla(view, SCI_SETSEL, places[0].Start, places[0].Start + places[0].Length);

	// Select every copy so they all change together
	for (size_t other = 1; other < places.size(); other++) {
		SendScintilla(view, SCI_ADDSELECTION, places[other].Start + places[other].Length, places[other].Start);
	}

	if (places.size() > 1) {
		SendScintilla(view, SCI_SETMAINSELECTION, 0);
	}

	if (index + 1 == Filling.Stops.size()) {
		Finish();
	}
}
// Moves the other places over as you type. Returns false if something else was edited
static bool Follow(HWND view) {
	if (Filling.View != view || SendScintilla(view, SCI_GETDOCPOINTER) != Filling.Document) {
		return false;
	}

	std::vector<SnippetPlace>& now = Filling.Stops[Filling.Current];
	LRESULT length = SendScintilla(view, SCI_GETLENGTH);
	LRESULT change = length - Filling.Length;
	LRESULT each = change / (LRESULT)now.size();

	if (each * (LRESULT)now.size() != change || now[0].Length + each < 0) {
		return false;
	}

	std::vector<SnippetPlace> before = now;
	for (auto& stop : Filling.Stops) {
		for (SnippetPlace& place : stop) {
			LRESULT shift = 0;
			for (const SnippetPlace& other : before) {
				if (other.Start < place.Start || (other.Start == place.Start && &stop > &now)) {
					shift += each;
				}
			}

			place.Start += shift;
		}
	}

	for (SnippetPlace& place : now) {
		place.Length += each;
	}

	Filling.Length = length;
	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	return std::any_of(now.begin(), now.end(), [&](const SnippetPlace& place) {
		return caret >= place.Start && caret <= place.Start + place.Length;
	});
}

// Closing brackets we added on this line that can be typed over
static struct {
	HWND View = nullptr;
	LRESULT Line = -1;
	std::string Closers;
} Added;
static void Remember(HWND view, LRESULT line, char closer) {
	if (Added.View != view || Added.Line != line) {
		Added.View = view;
		Added.Line = line;
		Added.Closers.clear();
	}

	Added.Closers += closer;
}
static bool Forget(HWND view, LRESULT line, char closer) {
	size_t count = Added.View == view && Added.Line == line ? Added.Closers.rfind(closer) : std::string::npos;
	if (count == std::string::npos) {
		return false;
	}

	Added.Closers.erase(count, 1);
	return true;
}
static char CloserOf(int character) {
	switch (character) {
	case '(':
		return ')';
	case '[':
		return ']';
	case '{':
		return '}';
	case '"':
		return '"';
	default:
		return '\0';
	}
}

static void CloseBracket(HWND view, char character) {
	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT line = LineOf(view, caret);
	std::string text = LineText(view, line);
	char next = CharacterAt(view, caret);
	char closer = CloserOf(character);
	int quotes = 0;

	for (size_t i = 0; i < text.size(); i++) {
		if (text[i] == '\\') {
			i++;
		}
		else if (text[i] == '"') {
			quotes++;
		}
	}

	// Type over the one we added
	if (character == ')' || character == ']' || character == '}' || (character == '"' && next == '"' && quotes % 2)) {
		if (next == character && Forget(view, line, character)) {
			SendScintilla(view, SCI_DELETERANGE, caret, 1);
		}

		return;
	}

	if (character == '*') {
		if (caret >= 3 && GetTextRange(view, caret - 3, caret) == "/**" &&
			Blank(GetTextRange(view, caret, SendScintilla(view, SCI_GETLINEENDPOSITION, line)))) {
			InsertText(view, caret, " */");
		}

		return;
	}

	if (!closer || !(next == '\0' || strchr(" \t\r\n)]},;:.=", next))) {
		return;
	}

	if (character == '"') {
		// Only close opening quotes and not in comments
		if (quotes % 2 == 0 || InComment(view, caret - 2)) {
			return;
		}

		char before = CharacterAt(view, caret - 2);
		if (before == '\\' || before == '_' || isalnum((unsigned char)before)) {
			return;
		}
	}
	// Notepad++ may have already closed it
	else if (next == closer && std::count(text.begin(), text.end(), closer) >= std::count(text.begin(), text.end(), character)) {
		return;
	}

	InsertText(view, caret, std::string(1, closer));
	Remember(view, line, closer);
}

// If the next line should be indented
static bool Opens(const std::string& text, char* bracket = nullptr) {
	std::string open;
	std::string code;

	for (size_t i = 0; i < text.size(); i++) {
		char character = text[i];
		if (character == '"') {
			while (++i < text.size() && text[i] != '"') {
				if (text[i] == '\\') {
					i++;
				}
			}

			code += '"';
			continue;
		}

		if (character == '/' && i + 1 < text.size() && text[i + 1] == '/') {
			break;
		}

		if (character == '/' && i + 1 < text.size() && text[i + 1] == '*') {
			size_t end = text.find("*/", i + 2);
			if (end == std::string::npos) {
				break;
			}

			i = end + 1;
			continue;
		}

		if (character == '(' || character == '[' || character == '{') {
			open += character;
		}
		else if ((character == ')' || character == ']' || character == '}') && !open.empty()) {
			open.pop_back();
		}

		code += character;
	}

	if (bracket) {
		*bracket = open.empty() ? '\0' : open.back();
	}

	if (!open.empty()) {
		return true;
	}

	size_t left = code.find_first_not_of(" \t");
	size_t right = code.find_last_not_of(" \t");
	return left != std::string::npos && code[right] == ':' &&
		(code.compare(left, 5, "case ") == 0 || code.compare(left, 7, "default") == 0);
}
static void SetIndent(HWND view, LRESULT line, LRESULT columns) {
	if (SendScintilla(view, SCI_GETLINEINDENTATION, line) != columns) {
		SendScintilla(view, SCI_SETLINEINDENTATION, line, columns);
	}
}

// Notepad++ also indents the new line after we do so this is used to fix it in Settle
static struct {
	HWND View = nullptr;
	LRESULT Line = 0, Columns = 0;
} Wanted;
static void IndentNewLine(HWND view) {
	Wanted.View = nullptr;
	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	LRESULT line = LineOf(view, caret);

	if (line == 0) {
		return;
	}

	std::string rest = GetTextRange(view, caret, SendScintilla(view, SCI_GETLINEENDPOSITION, line));
	LRESULT above = line - 1;

	// Don't change a line that's just being pushed down
	if (Blank(LineText(view, above)) && !Blank(rest)) {
		return;
	}

	while (above > 0 && Blank(LineText(view, above))) {
		above--;
	}

	if (InComment(view, SendScintilla(view, SCI_GETLINEENDPOSITION, above) - 1) && !Opens(LineText(view, above))) {
		return;
	}

	LRESULT base = SendScintilla(view, SCI_GETLINEINDENTATION, above);
	char bracket = '\0';
	bool inwards = Opens(LineText(view, above), &bracket);
	size_t first = rest.find_first_not_of(" \t");
	bool closes = first != std::string::npos && bracket && rest[first] == CloserOf(bracket);
	SendScintilla(view, SCI_BEGINUNDOACTION);

	if (closes) {
		InsertText(view, caret, NewLine(view));
		SetIndent(view, line + 1, base);
	}

	Wanted = {view, line, base + (inwards ? IndentUnit(view) : 0)};
	SetIndent(view, line, Wanted.Columns);
	SendScintilla(view, SCI_GOTOPOS, SendScintilla(view, SCI_GETLINEINDENTPOSITION, line));
	SendScintilla(view, SCI_ENDUNDOACTION);
}
// Lines up a closing bracket with the line that opened it
static void IndentCloser(HWND view) {
	LRESULT at = SendScintilla(view, SCI_GETCURRENTPOS) - 1;
	LRESULT line = LineOf(view, at);
	LRESULT start = SendScintilla(view, SCI_POSITIONFROMLINE, line);

	if (!Blank(GetTextRange(view, start, at))) {
		return;
	}

	SendScintilla(view, SCI_COLOURISE, start, at + 1); // Brackets need the same style to match
	LRESULT match = SendScintilla(view, SCI_BRACEMATCH, at);

	if (match >= 0 && LineOf(view, match) != line) {
		SetIndent(view, line, SendScintilla(view, SCI_GETLINEINDENTATION, LineOf(view, match)));
	}
}

namespace editing {

void Reset() {
	Finish();
	Added.View = nullptr;
}

void Settle() {
	HWND view = std::exchange(Wanted.View, nullptr);
	if (!view) {
		return;
	}

	LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
	if (LineOf(view, caret) != Wanted.Line || SendScintilla(view, SCI_GETLINEINDENTATION, Wanted.Line) == Wanted.Columns ||
		caret > SendScintilla(view, SCI_GETLINEINDENTPOSITION, Wanted.Line)) {
		return;
	}

	SetIndent(view, Wanted.Line, Wanted.Columns);
	SendScintilla(view, SCI_GOTOPOS, SendScintilla(view, SCI_GETLINEINDENTPOSITION, Wanted.Line));
}
void Insert(HWND view, const std::string& snippet, LRESULT start) {
	Reset();
	std::string line = GetTextRange(view, SendScintilla(view, SCI_POSITIONFROMLINE, LineOf(view, start)), start);
	std::string indent = line.substr(0, std::min(line.find_first_not_of(" \t"), line.size()));
	std::string unit = SendScintilla(view, SCI_GETUSETABS) ? "\t" : std::string(IndentUnit(view), ' ');
	std::string eol = NewLine(view);
	std::string text;
	std::map<int, std::vector<SnippetPlace>> places;
	std::map<int, std::string> values;

	for (const char* character = snippet.c_str(); *character; character++) {
		if (*character == '\n') {
			text += eol;
			if (character[1] != '\n') {
				text += indent;
			}
		}
		else if (*character == '\t') {
			text += unit;
		}
		else if (*character == '$') {
			bool named = character[1] == '{';
			character += named ? 2 : 1;
			int index = *character - '0';

			if (named) {
				const char* end = strchr(character, '}');
				values[index] = std::string(character + 2, end);
				character = end;
			}

			places[index].push_back({start + (LRESULT)text.size(), (LRESULT)values[index].size()});
			text += values[index];
		}
		else {
			text += *character;
		}
	}

	if (!places.count(0)) {
		places[0].push_back({start + (LRESULT)text.size(), 0});
	}

	SendScintilla(view, SCI_BEGINUNDOACTION);
	SendScintilla(view, SCI_SETTARGETRANGE, start, SendScintilla(view, SCI_GETCURRENTPOS));
	SendScintilla(view, SCI_REPLACETARGET, text.size(), (LPARAM)text.c_str());
	SendScintilla(view, SCI_ENDUNDOACTION);
	Filling.View = view;
	Filling.Document = SendScintilla(view, SCI_GETDOCPOINTER);
	Filling.Length = SendScintilla(view, SCI_GETLENGTH);

	for (auto& [number, list] : places) {
		if (number) {
			Filling.Stops.push_back(list);
		}
	}

	Filling.Stops.push_back(places[0]);
	Filling.Multiple = SendScintilla(view, SCI_GETMULTIPLESELECTION) != 0;
	Filling.MultipleTyping = SendScintilla(view, SCI_GETADDITIONALSELECTIONTYPING) != 0;
	SendScintilla(view, SCI_SETMULTIPLESELECTION, 1);
	SendScintilla(view, SCI_SETADDITIONALSELECTIONTYPING, 1);
	SelectPlace(0);
}

void CharacterAdded(HWND view, int character, bool brackets, bool indent) {
	if (SendScintilla(view, SCI_GETSELECTIONS) != 1) {
		return;
	}

	if (indent && (character == '\n' || (character == '\r' && SendScintilla(view, SCI_GETEOLMODE) == 1))) {
		IndentNewLine(view);
	}

	if (indent && (character == '}' || character == ')' || character == ']')) {
		IndentCloser(view);
	}

	if (brackets && character > 0 && character < 128 && strchr("()[]{}\"*", character)) {
		CloseBracket(view, (char)character);
	}
}

bool HandleMessage(HWND view, UINT message, WPARAM wParam, bool brackets) {
	static bool swallowTab = false;
	bool held = GetKeyState(VK_CONTROL) < 0 || GetKeyState(VK_MENU) < 0;

	if (message == WM_KEYDOWN) {
		swallowTab = false;
		if (wParam == VK_ESCAPE) {
			Finish();
		}
		else if (wParam == VK_TAB && !held && Filling.View && !SendScintilla(view, SCI_AUTOCACTIVE)) {
			if (!Follow(view)) {
				Finish();
				return false;
			}

			bool back = GetKeyState(VK_SHIFT) < 0;
			if (!back) {
				SelectPlace(Filling.Current + 1);
			}
			else if (Filling.Current) {
				SelectPlace(Filling.Current - 1);
			}

			return swallowTab = true;
		}
		else if (wParam == VK_BACK && !held && brackets && SendScintilla(view, SCI_GETSELECTIONS) == 1 &&
			SendScintilla(view, SCI_GETSELECTIONSTART) == SendScintilla(view, SCI_GETSELECTIONEND)) {
			// Delete both brackets if there's nothing in between
			LRESULT caret = SendScintilla(view, SCI_GETCURRENTPOS);
			char closer = CloserOf(CharacterAt(view, caret - 1));

			if (closer && CharacterAt(view, caret) == closer && Forget(view, LineOf(view, caret), closer)) {
				SendScintilla(view, SCI_DELETERANGE, caret, 1);
			}
		}
	}
	else if (message == WM_CHAR) {
		if (wParam == '\t' && swallowTab) {
			swallowTab = false;
			return true;
		}

		char closer = wParam < 128 ? CloserOf((int)wParam) : '\0';
		// Put brackets around the selection
		if (closer && brackets && !Filling.View && SendScintilla(view, SCI_GETSELECTIONS) == 1 &&
			!SendScintilla(view, SCI_SELECTIONISRECTANGLE) && !SendScintilla(view, SCI_GETREADONLY)) {
			LRESULT start = SendScintilla(view, SCI_GETSELECTIONSTART);
			LRESULT end = SendScintilla(view, SCI_GETSELECTIONEND);

			if (start == end) {
				return false;
			}

			SendScintilla(view, SCI_BEGINUNDOACTION);
			InsertText(view, end, std::string(1, closer));
			InsertText(view, start, std::string(1, (char)wParam));
			SendScintilla(view, SCI_ENDUNDOACTION);
			SendScintilla(view, SCI_SETSEL, start + 1, end + 1);

			return true;
		}
	}

	return false;
}

}
