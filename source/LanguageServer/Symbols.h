#ifndef LSP_SYMBOLS_H
#define LSP_SYMBOLS_H

#include <LanguageServer/Lexer.h>
#include <memory>

namespace lsp {

enum class Kind : unsigned char {
	None,
	Function,
	Method,
	Constructor,
	Event,
	Field,
	ClassField,
	Static,
	Constant,
	EnumMember,
	Enum,
	Class,
	Namespace,
	Global,
	Variable,
	Local,
	Parameter,
	Keyword
};

struct Param {
	std::string Name, Type, Description, DefaultValue;
	bool Optional = false;
	int Start = 0, End = 0;
};
// A declaration in a script or an entry of the engine API
struct Item {
	Kind ItemKind = Kind::None;
	bool Api = false, Undefined = false, Deprecated = false, FileOnly = false, Partial = false;
	std::string Name, Owner, Type, Value, Base; // owner is the class, enum, or namespace that it's in
	std::string Description, Returns, Deprecation; // desc is also the comment above a script's declaration
	std::vector<Param> Params;
	int Start = 0, End = 0; // The name
	int From = 0, To = 0; // The whole declaration or where a local can be seen
	const struct File* SourceFile = nullptr;
};
struct FunctionRange {
	int Start, End;
	std::string ClassName;
	bool Body;
};

struct File {
	std::string Uri, Source;
	std::vector<Item> Symbols, Locals;
	std::vector<Item> GlobalFields; // Set with "global.Name = value" *outside* of the Static class
	std::vector<FunctionRange> Functions;
	std::vector<Token> Tokens;
	std::vector<Comment> Comments;
	std::string GetText(const Token& token) const {
		return Source.substr(token.Start, token.End - token.Start);
	}
};
std::shared_ptr<const File> IndexFile(std::string uri, std::string source);

}

#endif /* LSP_SYMBOLS_H */
