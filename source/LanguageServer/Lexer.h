#ifndef LSP_LEXER_H
#define LSP_LEXER_H

#include <string>
#include <string_view>
#include <vector>

namespace lsp {

// Operators and keywords each have a type of their own
enum class TokenType : unsigned char {
	Eof,
	Error,
	Ident,
	String,
	Number,
	Decimal,
	// Operators (longest first)
	ShlEq,
	ShrEq,
	EqEq,
	NotEq,
	StarEq,
	SlashEq,
	PercentEq,
	PlusEq,
	PlusPlus,
	MinusEq,
	MinusMinus,
	Shl,
	LessEq,
	Shr,
	GreaterEq,
	AndEq,
	AndAnd,
	OrEq,
	OrOr,
	XorEq,
	LParen,
	RParen,
	LBrace,
	RBrace,
	LBracket,
	RBracket,
	Semicolon,
	Comma,
	Dot,
	Colon,
	Question,
	Tilde,
	Not,
	Eq,
	Star,
	Slash,
	Percent,
	Plus,
	Minus,
	Less,
	Greater,
	And,
	Or,
	Xor,
	// Keywords (alphabetical order)
	KAnd,
	KAs,
	KBreak,
	KBreakpoint,
	KCase,
	KClass,
	KConst,
	KContinue,
	KDefault,
	KDo,
	KElse,
	KEnum,
	KEvent,
	KFalse,
	KFor,
	KForeach,
	KFrom,
	KHas,
	KHitbox,
	KIf,
	KImport,
	KIn,
	KLocal,
	KNamespace,
	KNew,
	KNull,
	KOr,
	KPrint,
	KRepeat,
	KReturn,
	KStatic,
	KSuper,
	KSwitch,
	KThis,
	KTrue,
	KTypeof,
	KUsing,
	KVar,
	KWhile,
	KWith,
	Count
};
constexpr bool IsKeyword(TokenType type) {
	return type >= TokenType::KAnd && type < TokenType::Count;
}
constexpr bool IsName(TokenType type) {
	return type == TokenType::Ident || type == TokenType::KHitbox || type == TokenType::KBreakpoint;
}
const std::vector<std::string>& Keywords();
TokenType KeywordType(std::string_view word); // TokenType::Ident if it isn't one

struct Token {
	TokenType Type = TokenType::Eof;
	int Start = 0, End = 0, Line = 1, Pos = 0;
	const char* Message = nullptr;
};
struct Comment {
	int Start, End, Line, EndLine;
};

inline bool IsDigit(char character) {
	return character >= '0' && character <= '9';
}
inline bool IsHex(char character) {
	return IsDigit(character) || (character >= 'a' && character <= 'f') || (character >= 'A' && character <= 'F');
}
inline bool IsIdentStart(char character) {
	return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || character == '_' || character == '$';
}
inline bool IsIdent(char character) {
	return IsIdentStart(character) || IsDigit(character);
}

class Lexer {
public:
	explicit Lexer(std::string_view source);
	Token NextToken();
	struct State {
		int Index, Line, LineStart;
		size_t Comments;
	};
	State Save() const {
		return {Index, Line, LineStart, Comments.size()};
	}
	void Restore(const State& state) {
		Index = state.Index;
		Line = state.Line;
		LineStart = state.LineStart;
		Comments.resize(state.Comments);
	}

	std::string_view Source;
	std::vector<Comment> Comments;

private:
	char CharacterAt(int index) const {
		return index < (int)Source.size() ? Source[index] : '\0';
	}
	void SkipWhitespace();
	Token MakeToken(TokenType type, int start) const {
		return {type, start, Index, Line, start - LineStart + 1, nullptr};
	}
	Token Error(const char* message, int start) const {
		return {TokenType::Error, start, Index, Line, Index - LineStart, message};
	}
	int Index = 0, Line = 1, LineStart = 0;
};

}

#endif /* LSP_LEXER_H */
