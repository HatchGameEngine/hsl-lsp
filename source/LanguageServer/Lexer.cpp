#include <LanguageServer/Lexer.h>
#include <unordered_map>

namespace lsp {

static const char* const PUNCTUATION[] = {"<<=", ">>=", "==", "!=", "*=", "/=", "%=", "+=", "++", "-=", "--", "<<", "<=", ">>",
	">=", "&=", "&&", "|=", "||", "^=", "(", ")", "{", "}", "[", "]", ";", ",", ".", ":", "?", "~", "!", "=", "*", "/", "%", "+", "-", "<",
	">", "&", "|", "^"};

const std::vector<std::string>& Keywords() {
	static const std::vector<std::string> list = {"and", "as", "break", "breakpoint", "case", "class", "const", "continue", "default", "do",
		"else", "enum", "event", "false", "for", "foreach", "from", "has", "hitbox", "if", "import", "in", "local", "namespace", "new",
		"null", "or", "print", "repeat", "return", "static", "super", "switch", "this", "true", "typeof", "using", "var", "while", "with"};
	static_assert((int)TokenType::Count - (int)TokenType::KAnd == 40);
	return list;
}
TokenType KeywordType(std::string_view word) {
	static const std::unordered_map<std::string_view, TokenType> map = [] {
		std::unordered_map<std::string_view, TokenType> types;
		int type = (int)TokenType::KAnd;
		for (const std::string& keyword : Keywords()) {
			types[keyword] = (TokenType)type++;
		}
		return types;
	}();
	auto found = map.find(word);
	return found == map.end() ? TokenType::Ident : found->second;
}

// Hatch reads scripts as C strings, so they end at the first NUL
Lexer::Lexer(std::string_view source) : Source(source.substr(0, source.find('\0'))) {}

void Lexer::SkipWhitespace() {
	const int size = (int)Source.size();
	for (;;) {
		const char character = CharacterAt(Index);
		if (character == ' ' || character == '\r' || character == '\t') {
			Index++;
		}
		else if (character == '\n') {
			Index++;
			Line++;
			LineStart = Index;
		}
		else if (character == '/' && CharacterAt(Index + 1) == '/') {
			const int start = Index;
			const size_t end = Source.find('\n', start);
			Index = end == std::string_view::npos ? size : (int)end;
			Comments.push_back({start, Index, Line, Line});
		}
		else if (character == '/' && CharacterAt(Index + 1) == '*') {
			const int start = Index;
			const int first = Line;
			const size_t close = Source.find("*/", start + 2);
			Index = close == std::string_view::npos ? size : (int)close + 2; // An unclosed comment runs to the end of the file
			for (int index = start; index < Index; index++) {
				if (Source[index] == '\n') {
					Line++;
					LineStart = index + 1;
				}
			}
			Comments.push_back({start, Index, first, Line});
		}
		else {
			return;
		}
	}
}

Token Lexer::NextToken() {
	SkipWhitespace();
	const int start = Index;
	const int size = (int)Source.size();
	if (start >= size) {
		return MakeToken(TokenType::Eof, start);
	}
	const char character = Source[start];
	if (IsDigit(character) || (character == '.' && IsDigit(CharacterAt(start + 1)))) {
		if (character == '0' && (CharacterAt(start + 1) == 'x' || CharacterAt(start + 1) == 'X')) {
			Index += 2;
			while (IsHex(CharacterAt(Index))) {
				Index++;
			}
			return MakeToken(TokenType::Number, start);
		}
		while (IsDigit(CharacterAt(Index))) {
			Index++;
		}
		if (CharacterAt(Index) != '.') {
			return MakeToken(TokenType::Number, start);
		}
		Index++;
		while (IsDigit(CharacterAt(Index))) {
			Index++;
		}
		return MakeToken(TokenType::Decimal, start);
	}
	if (IsIdentStart(character)) {
		while (IsIdent(CharacterAt(Index))) {
			Index++;
		}
		return MakeToken(KeywordType(Source.substr(start, Index - start)), start);
	}
	if (character == '"') {
		Index++;
		while (Index < size && Source[Index] != '"') {
			// A line break right after a backslash isn't counted as a new line
			const bool newLine = Source[Index] == '\n';
			if (Source[Index] == '\\') {
				Index++;
			}
			Index++;
			if (newLine) {
				Line++;
				LineStart = Index;
			}
		}
		if (Index >= size) {
			Index = size;
			return Error("Unterminated string.", start);
		}
		Index++;
		return MakeToken(TokenType::String, start);
	}
	int type = (int)TokenType::ShlEq;
	for (const char* punctuation : PUNCTUATION) {
		const size_t length = std::char_traits<char>::length(punctuation);
		if (Source.compare(start, length, punctuation) == 0) {
			Index += (int)length;
			return MakeToken((TokenType)type, start);
		}
		type++;
	}
	Index++;
	return Error("Unexpected character.", start);
}

}
