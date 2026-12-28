#include "Highlight.h"
#include <LanguageServer/Lexer.h>
#include "Lexilla.h"
#include <algorithm>
#include <string_view>
#include <vector>

using namespace lsp;

struct StyleInfo {
	const char* Name;
	const char* Light;
	const char* Dark;
	int Font;
};
const StyleInfo STYLES[S_COUNT] = {
	{"DEFAULT", "000000", "D4D4D4", 0},
	{"COMMENT", "008000", "6A9955", 0},
	{"LINE COMMENT", "008000", "6A9955", 0},
	{"NUMBER", "098658", "B5CEA8", 0},
	{"STRING", "A31515", "CE9178", 0},
	{"STRING ESCAPE", "B06000", "D7BA7D", 0},
	{"INVALID ESCAPE", "FF0000", "F44747", 0},
	{"CONTROL KEYWORD", "AF00DB", "C586C0", 0},
	{"DECLARATION KEYWORD", "0000FF", "569CD6", 0},
	{"THIS, SUPER, AND LITERALS", "0000FF", "569CD6", 0},
	{"CLASS", "267F99", "4EC9B0", 0},
	{"FUNCTION", "795E26", "DCDCAA", 0},
	{"CONSTANT", "0070C1", "4FC1FF", 0},
	{"PROPERTY", "001080", "9CDCFE", 0},
	{"OPERATOR", "000000", "D4D4D4", 0},
};

static Style KeywordStyle(TokenType type) {
	switch (type) {
	case TokenType::KVar:
	case TokenType::KConst:
	case TokenType::KEvent:
	case TokenType::KClass:
	case TokenType::KEnum:
	case TokenType::KLocal:
	case TokenType::KStatic:
	case TokenType::KNew:
	case TokenType::KTypeof:
	case TokenType::KHas:
	case TokenType::KIn:
	case TokenType::KAs:
	case TokenType::KAnd:
	case TokenType::KOr:
		return S_DECLARATION;
	case TokenType::KTrue:
	case TokenType::KFalse:
	case TokenType::KNull:
	case TokenType::KThis:
	case TokenType::KSuper:
		return S_LITERAL;
	case TokenType::KPrint:
		return S_FUNCTION;
	default:
		return S_CONTROL;
	}
}
static bool IsConstantName(std::string_view word) {
	if (word.size() > 1 && word[0] >= 'A' && word[0] <= 'Z' && std::all_of(word.begin(), word.end(), [](char character) {
			return IsDigit(character) || character == '_' || (character >= 'A' && character <= 'Z');
		})) {
		return true;
	}

	for (std::string_view prefix :
		{"Key_", "KeyMod_", "KeyBind_", "Button_", "Axis_", "Controller_", "Platform_", "Math_", "InputDevice_", "SensorDirection_",
			"BlendEquation_", "BlendFactor_", "BlendMode_", "DrawBehavior_", "DrawMode_", "FaceCull_", "FileStream_", "Filter_",
			"FogEquation_", "GeoBooleanOp_", "GeoFillRule_", "InputBind_", "Persistence_", "StencilOp_", "StencilTest_", "TintMode_"}) {
		if (word.size() > prefix.size() && word.substr(0, prefix.size()) == prefix) {
			return true;
		}
	}

	return false;
}

class HslLexer final : public ILexer5 {
public:
	int Version() const override {
		return 3;
	}
	void Release() override {
		delete this;
	}
	const char* PropertyNames() override {
		return "";
	}
	int PropertyType(const char*) override {
		return 0;
	}
	const char* DescribeProperty(const char*) override {
		return "";
	}
	ptrdiff_t PropertySet(const char*, const char*) override {
		return -1;
	}
	const char* DescribeWordListSets() override {
		return "";
	}
	ptrdiff_t WordListSet(int, const char*) override {
		return -1;
	}
	void Lex(size_t start, ptrdiff_t length, int initialStyle, IDocument* doc) override {
		try {
			Lex((ptrdiff_t)start, length, initialStyle, doc);
		}
		catch (...) {
		}
	}
	void Fold(size_t start, ptrdiff_t length, int, IDocument* doc) override {
		try {
			Fold((ptrdiff_t)start, length, doc);
		}
		catch (...) {
		}
	}
	void* PrivateCall(int, void*) override {
		return nullptr;
	}
	int LineEndTypesSupported() override {
		return 0;
	}
	int AllocateSubStyles(int, int) override {
		return -1;
	}
	int SubStylesStart(int) override {
		return -1;
	}
	int SubStylesLength(int) override {
		return 0;
	}
	int StyleFromSubStyle(int style) override {
		return style;
	}
	int PrimaryStyleFromStyle(int style) override {
		return style;
	}
	void FreeSubStyles() override {}
	void SetIdentifiers(int, const char*) override {}
	int DistanceToSecondaryStyles() override {
		return 0;
	}
	const char* GetSubStyleBases() override {
		return "";
	}
	int NamedStyles() override {
		return S_COUNT;
	}
	const char* NameOfStyle(int style) override {
		return style >= 0 && style < S_COUNT ? STYLES[style].Name : "";
	}
	const char* TagsOfStyle(int) override {
		return "";
	}
	const char* DescriptionOfStyle(int style) override {
		return NameOfStyle(style);
	}
	const char* GetName() override {
		return "HSL";
	}
	int GetIdentifier() override {
		return 0x48534C;
	}
	const char* PropertyGet(const char*) override {
		return "";
	}

private:
	void Lex(ptrdiff_t start, ptrdiff_t length, int state, IDocument* doc) {
		// Always start at the beginning of the line
		ptrdiff_t lineStart = doc->LineStart(doc->LineFromPosition(start));
		if (lineStart < start) {
			length += start - lineStart;
			start = lineStart;
			state = start > 0 ? doc->StyleAt(start - 1) : S_DEFAULT;
		}

		// Read a bit further since a name's style depends on what comes after it
		ptrdiff_t end = start + length;
		ptrdiff_t readable = std::min(doc->Length(), end + 256);
		std::string text((size_t)(readable - start), '\0');
		doc->GetCharRange(text.data(), start, readable - start);
		std::string styles((size_t)length, (char)S_DEFAULT);
		ptrdiff_t size = (ptrdiff_t)text.size();
		auto characterAt = [&](ptrdiff_t i) {
			return i < size ? text[i] : '\0';
		};
		auto paint = [&](ptrdiff_t first, ptrdiff_t last, Style style) {
			for (last = std::min(last, length); first < last; first++) {
				styles[first] = (char)style;
			}
		};
		auto after = [&](ptrdiff_t i) {
			while (characterAt(i) == ' ' || characterAt(i) == '\t' || characterAt(i) == '\r' || characterAt(i) == '\n') {
				i++;
			}

			return i;
		};

		ptrdiff_t i = 0;
		auto comment = [&](ptrdiff_t from, ptrdiff_t search) {
			size_t close = text.find("*/", search);
			i = close == std::string::npos ? size : (ptrdiff_t)close + 2;
			paint(from, i, S_COMMENT);
		};
		auto string = [&] {
			while (i < size) {
				char character = text[i];
				if (character == '"') {
					paint(i, i + 1, S_STRING);
					i++;
					return;
				}

				if (character != '\\') {
					paint(i, i + 1, S_STRING);
					i++;
					continue;
				}

				char escape = characterAt(i + 1);
				int digits = 0;
				if (escape == 'x') {
					digits = 2;
				}
				else if (escape == 'u') {
					digits = 4;
				}
				else if (escape == 'U') {
					digits = 8;
				}

				bool good = digits || escape == 'n' || escape == '"' || escape == '\'' || escape == '\\';

				for (int index = 0; index < digits; index++) {
					if (!IsHex(characterAt(i + 2 + index))) {
						good = false;
					}
				}

				ptrdiff_t stop = i + 2 + (good ? digits : 0);
				paint(i, stop, good ? S_ESCAPE : S_BADESCAPE);

				// So the next line knows it's still in a string
				if (escape == '\n') {
					paint(i + 1, i + 2, S_STRING);
				}

				i = stop;
			}
		};
		if (state == S_COMMENT) {
			comment(0, 0);
		}
		else if (state == S_STRING || state == S_ESCAPE || state == S_BADESCAPE) {
			string();
		}

		TokenType last = TokenType::Eof;
		while (i < length) {
			char character = text[i];
			ptrdiff_t from = i;

			if (character == '/' && characterAt(i + 1) == '/') {
				while (i < size && text[i] != '\n' && text[i] != '\r') {
					i++;
				}

				paint(from, i, S_LINECOMMENT);
			}
			else if (character == '/' && characterAt(i + 1) == '*') {
				comment(from, i + 2);
			}
			else if (character == '"') {
				paint(i, i + 1, S_STRING);
				i++;
				string();
				last = TokenType::String;
			}
			else if (IsDigit(character) || (character == '.' && IsDigit(characterAt(i + 1)))) {
				if (character == '0' && (characterAt(i + 1) | 32) == 'x') {
					i += 2;
					while (IsHex(characterAt(i))) {
						i++;
					}
				}
				else {
					while (IsDigit(characterAt(i))) {
						i++;
					}

					if (characterAt(i) == '.') {
						i++;
						while (IsDigit(characterAt(i))) {
							i++;
						}
					}
				}

				paint(from, i, S_NUMBER);
				last = TokenType::Number;
			}
			else if (IsIdentStart(character)) {
				while (IsIdent(characterAt(i))) {
					i++;
				}

				std::string_view word(text.data() + from, (size_t)(i - from));
				TokenType type = KeywordType(word);
				ptrdiff_t next = after(i);
				Style style;

				if (last == TokenType::Dot && IsName(type)) {
					if (characterAt(next) == '(') {
						style = S_FUNCTION;
					}
					else {
						style = IsConstantName(word) ? S_CONSTANT : S_PROPERTY;
					}
				}
				else if (type == TokenType::KHitbox && characterAt(next) == '{') {
					style = S_CLASS;
				}
				else if (!IsName(type)) {
					style = KeywordStyle(type);
				}
				else if (type == TokenType::KBreakpoint) {
					style = S_CONTROL;
				}
				else if (last == TokenType::KClass || last == TokenType::KEnum || last == TokenType::KNew ||
					last == TokenType::KNamespace) {
					style = S_CLASS;
				}
				else if (word == "other" || word == "global") {
					style = S_LITERAL;
				}
				else if (characterAt(next) == '(') {
					style = S_FUNCTION;
				}
				else if (character >= 'A' && character <= 'Z' && characterAt(next) == '.') {
					style = S_CLASS;
				}
				else if (IsConstantName(word)) {
					style = S_CONSTANT;
				}
				else {
					style = S_DEFAULT;
				}

				paint(from, i, style);
				last = type;
			}
			else {
				if (character != ' ' && character != '\t' && character != '\r' && character != '\n') {
					paint(i, i + 1, (unsigned char)character < 128 ? S_OPERATOR : S_DEFAULT);
					last = character == '.' ? TokenType::Dot : TokenType::Semicolon;
				}

				i++;
			}
		}

		doc->StartStyling(start);
		doc->SetStyles(length, styles.data());
	}
	// For brackets and long comments
	void Fold(ptrdiff_t start, ptrdiff_t length, IDocument* doc) {
		constexpr int BASE = 0x400;
		constexpr int WHITE = 0x1000;
		constexpr int HEADER = 0x2000;
		ptrdiff_t line = doc->LineFromPosition(start);
		start = doc->LineStart(line);
		ptrdiff_t end = std::max(start, std::min(doc->Length(), start + length));
		int level = line > 0 ? doc->GetLevel(line - 1) >> 16 : BASE;

		if (level < BASE) {
			level = BASE;
		}

		int next = level;
		int lowest = level;
		bool blank = true;
		int previous = start > 0 ? doc->StyleAt(start - 1) : S_DEFAULT;
		std::string text((size_t)(end - start), '\0');
		doc->GetCharRange(text.data(), start, end - start);
		ptrdiff_t lastLine = doc->LineFromPosition(end);
		auto finish = [&] {
			int value = lowest | next << 16;
			if (blank) {
				value |= WHITE;
			}

			if (lowest < next) {
				value |= HEADER;
			}

			if (value != doc->GetLevel(line)) {
				doc->SetLevel(line, value);
			}
		};
		for (ptrdiff_t i = start; i < end; i++) {
			char character = text[i - start];
			int style = doc->StyleAt(i);

			if (style == S_COMMENT && previous != S_COMMENT) {
				next++;
			}
			else if (style != S_COMMENT && previous == S_COMMENT) {
				next = std::max(BASE, next - 1);
			}

			if (style == S_OPERATOR && character == '{') {
				lowest = std::min(lowest, next);
				next++;
			}
			else if (style == S_OPERATOR && character == '}') {
				next = std::max(BASE, next - 1);
			}

			if (character != ' ' && character != '\t' && character != '\r' && character != '\n') {
				blank = false;
			}

			previous = style;
			if (character == '\n') {
				finish();
				line++;
				lowest = level = next;
				blank = true;
			}
		}

		if (line <= lastLine && end == doc->Length()) {
			finish();
		}
	}
};

ILexer5* CreateLexer() {
	return new HslLexer();
}

std::string StyleConfiguration(bool dark) {
	std::string xml = "<?xml version=\"1.0\" encoding=\"UTF-8\" ?>\r\n<NotepadPlus>\r\n    <Languages>\r\n"
					  "        <Language name=\"HSL\" ext=\"hsl\" commentLine=\"//\" commentStart=\"/*\" commentEnd=\"*/\">\r\n        "
					  "</Language>\r\n    </Languages>\r\n"
					  "    <LexerStyles>\r\n        <LexerType name=\"HSL\" desc=\"HSL\" ext=\"\" excluded=\"no\">\r\n";
	// colorStyle="1" only colors the text so the background stays the same as the theme
	for (int style = 0; style < S_COUNT; style++) {
		xml += "            <WordsStyle name=\"" + std::string(STYLES[style].Name) + "\" styleID=\"" + std::to_string(style) +
			"\" fgColor=\"" + (dark ? STYLES[style].Dark : STYLES[style].Light) + "\" bgColor=\"" + (dark ? "1E1E1E" : "FFFFFF") +
			"\" colorStyle=\"1\" fontName=\"\" fontStyle=\"0\" fontSize=\"\" />\r\n";
	}

	return xml + "        </LexerType>\r\n    </LexerStyles>\r\n</NotepadPlus>\r\n";
}
