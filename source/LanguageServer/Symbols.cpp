#include <LanguageServer/Symbols.h>
#include <algorithm>
#include <unordered_map>
#include <unordered_set>

// Finds the declarations in a script
// Unlike the script checker, it copes with half-written code, since it obviously has to run as you type

namespace lsp {

static TokenType CloserOf(TokenType type) {
	return type == TokenType::LParen  ? TokenType::RParen
		: type == TokenType::LBracket ? TokenType::RBracket
		: type == TokenType::LBrace   ? TokenType::RBrace
									  : TokenType::Eof;
}
static bool IsOpen(TokenType type) {
	return CloserOf(type) != TokenType::Eof;
}

static std::string CleanComment(std::string_view comment) {
	if (comment.substr(0, 2) == "/*") {
		size_t start = 1;
		while (start < comment.size() && comment[start] == '*') {
			start++;
		}
		comment.remove_prefix(start);
	}
	if (!comment.empty() && comment.back() == '/') {
		size_t end = comment.size() - 1;
		while (end > 0 && comment[end - 1] == '*') {
			end--;
		}
		if (end < comment.size() - 1) {
			comment = comment.substr(0, end);
		}
	}
	std::string out;
	for (size_t i = 0; i <= comment.size();) {
		size_t end = comment.find('\n', i);
		if (end == std::string_view::npos) {
			end = comment.size();
		}
		std::string_view line = comment.substr(i, end - i);
		size_t index = 0;
		while (index < line.size() && (line[index] == ' ' || line[index] == '\t')) {
			index++;
		}
		size_t mark = index;
		if (line.substr(index, 2) == "//") {
			while (mark < line.size() && line[mark] == '/') {
				mark++;
			}
		}
		else if (index < line.size() && line[index] == '*' && (index + 1 >= line.size() || line[index + 1] != '*')) {
			mark++;
		}
		if (mark > index) {
			if (mark < line.size() && line[mark] == ' ') {
				mark++;
			}
			line.remove_prefix(mark);
		}
		out.append(line);
		if (end == comment.size()) {
			break;
		}
		out += '\n';
		i = end + 1;
	}
	return out;
}
static std::string Trim(const std::string& str) {
	const size_t start = str.find_first_not_of(" \t\r\n\v\f");
	return start == std::string::npos ? "" : str.substr(start, str.find_last_not_of(" \t\r\n\v\f") - start + 1);
}

class Indexer {
public:
	explicit Indexer(File& file) : SourceFile(file) {
		Lexer lexer(file.Source);
		for (;;) {
			const Token token = lexer.NextToken();
			if (token.Type != TokenType::Error) {
				file.Tokens.push_back(token);
			}
			if (token.Type == TokenType::Eof) {
				break;
			}
		}
		file.Comments = std::move(lexer.Comments);
		Last = (int)file.Tokens.size() - 1;
		// Spare end tokens so looking a few tokens ahead is always safe
		Tokens = file.Tokens;
		Tokens.insert(Tokens.end(), 8, Tokens[Last]);
		Close.assign(Tokens.size(), Last);
		std::vector<int> stack;
		for (int i = 0; i < Last; i++) {
			const TokenType type = Tokens[i].Type;
			if (IsOpen(type)) {
				stack.push_back(i);
			}
			else if (type == TokenType::RParen || type == TokenType::RBracket || type == TokenType::RBrace) {
				for (int depth = (int)stack.size() - 1; depth >= 0; depth--) {
					if (CloserOf(Tokens[stack[depth]].Type) != type) {
						continue;
					}
					Close[stack[depth]] = i;
					stack.resize(depth);
					break;
				}
			}
		}S
		for (const Comment& comment : file.Comments) {
			CommentAt[comment.EndLine] = &comment;
		}
	}
	void Run() {
		Body(0, Last, Last, "", true);
	}

private:
	File& SourceFile;
	std::vector<Token> Tokens;
	std::vector<int> Close; // The index of a closing bracket for every opening one
	std::unordered_map<int, const Comment*> CommentAt;
	std::unordered_set<std::string> MemberNames;
	int Last = 0, Nesting = 0;

	TokenType GetType(int i) const {
		return Tokens[i].Type;
	}
	bool IsNameAt(int i) const {
		return i >= 0 && IsName(Tokens[i].Type);
	}
	std::string GetText(int i) const {
		return SourceFile.GetText(Tokens[i]);
	}

	// The comment right above a declaration
	std::string GetComment(int i) const {
		std::vector<std::string> parts;
		auto codeOn = [&](int line) {
			int index = i - 1;
			while (index >= 0 && Tokens[index].Line > line) {
				index--;
			}
			return index >= 0 && Tokens[index].Line == line;
		};
		for (int line = Tokens[i].Line - 1;;) {
			auto found = CommentAt.find(line);
			if (found == CommentAt.end() || codeOn(found->second->Line)) {
				break;
			}
			const Comment& comment = *found->second;
			parts.push_back(CleanComment(std::string_view(SourceFile.Source).substr(comment.Start, comment.End - comment.Start)));
			line = comment.Line - 1;
			if (SourceFile.Source.compare(comment.Start, 2, "/*") == 0) {
				break;
			}
		}
		std::string out;
		for (auto part = parts.rbegin(); part != parts.rend(); ++part) {
			if (part != parts.rbegin()) {
				out += '\n';
			}
			out += *part;
		}
		return Trim(out);
	}
	Item& Add(Kind kind, int nameIndex, int declIndex, int endIndex, const std::string& owner = "") {
		Item item;
		item.ItemKind   = kind;
		item.Name       = GetText(nameIndex);
		item.Owner      = owner;
		item.Start      = Tokens[nameIndex].Start;
		item.End        = Tokens[nameIndex].End;
		item.From       = Tokens[declIndex].Start;
		item.To         = Tokens[std::min(endIndex, Last)].End;
		item.Description = GetComment(declIndex);
		if (!owner.empty()) {
			MemberNames.insert(owner + '.' + item.Name);
		}
		SourceFile.Symbols.push_back(std::move(item));
		return SourceFile.Symbols.back();
	}
	Item& AddLocal(int nameIndex, int scopeEnd, Kind kind = Kind::Local) {
		Item item;
		item.ItemKind = kind;
		item.Name = GetText(nameIndex);
		item.Start = item.From = Tokens[nameIndex].Start;
		item.End = Tokens[nameIndex].End;
		item.To = Tokens[scopeEnd].End;
		SourceFile.Locals.push_back(std::move(item));
		return SourceFile.Locals.back();
	}

	int SkipValue(int i) const {
		while (i < Last) {
			const TokenType type = GetType(i);
			if (type == TokenType::Comma || type == TokenType::Semicolon || type == TokenType::RBrace || type == TokenType::RParen) {
				return i;
			}
			i = IsOpen(type) ? Close[i] + 1 : i + 1;
		}
		return i;
	}
	// The type of a simple initializer: new ClassName, [], {}, or a string
	std::string ValueType(int i) const {
		if (i < 0) {
			return "";
		}
		const TokenType type = GetType(i);
		if (type == TokenType::KNew && IsNameAt(i + 1)) {
			std::string out = GetText(i + 1);
			for (i += 2; GetType(i) == TokenType::Dot && IsNameAt(i + 1); i += 2) {
				out += '.' + GetText(i + 1);
			}
			return out;
		}
		const int end = IsOpen(type) ? Close[i] + 1 : i + 1;
		if (GetType(end) != TokenType::Semicolon && GetType(end) != TokenType::Comma) {
			return "";
		}
		return type == TokenType::LBracket ? "Array" : type == TokenType::LBrace ? "Map" : type == TokenType::String ? "String" : "";
	}
	std::string ValueText(int i) const {
		if (i < 0) {
			return "";
		}
		const int start = Tokens[i].Start;
		const int end = Tokens[std::max(i, SkipValue(i) - 1)].End;
		return end > start ? SourceFile.Source.substr(start, std::min(end - start, 120)) : "";
	}
	// name [= value] {, name [= value]} ;
	template <class Each>
	int List(int i, Each each) const {
		while (IsNameAt(i)) {
			const int index = i++;
			int value = -1;
			if (GetType(i) == TokenType::Eq) {
				value = i + 1;
				i = SkipValue(i + 1);
			}
			each(index, value);
			if (GetType(i) != TokenType::Comma) {
				break;
			}
			i++;
		}
		return i;
	}
	std::vector<Param> Params(int open) const {
		const int end = Close[open];
		std::vector<Param> out;
		bool optional = false;
		for (int i = open + 1; i < end;) {
			if (GetType(i) == TokenType::LBracket) {
				optional = true;
				i++;
				continue;
			}
			if (!IsNameAt(i)) {
				i++;
				continue;
			}
			Param param;
			param.Name = GetText(i);
			param.Start = Tokens[i].Start;
			param.End = Tokens[i].End;
			param.Optional = optional;
			i++;
			if (GetType(i) == TokenType::Eq) {
				param.Optional = true;
				param.DefaultValue = ValueText(i + 1);
				i = SkipValue(i + 1);
			}
			out.push_back(std::move(param));
			while (i < end && GetType(i) != TokenType::Comma) {
				i++;
			}
		}
		return out;
	}

	// nameIndex is a function's name, and its '(' follows
    // Returns the index after its body
	int Function(Kind kind, int nameIndex, int declIndex, const std::string& cls) {
		const int open = nameIndex + 1;
		std::vector<Param> list = Params(open);
		const int start = Close[open] + 1;
		if (GetType(start) != TokenType::LBrace) {
			Add(kind, nameIndex, declIndex, open, cls).Params = std::move(list);
			return open + 1;
		}
		const int end = Close[start];
		Add(kind, nameIndex, declIndex, end, cls).Params = list;
		SourceFile.Functions.push_back({Tokens[open].Start, Tokens[end].End, cls, false});
		for (const Param& param : list) {
			Item item;
			item.ItemKind = Kind::Parameter;
			item.Name = param.Name;
			item.Start = item.From = param.Start;
			item.End = param.End;
			item.To = Tokens[end].End;
			SourceFile.Locals.push_back(std::move(item));
		}
		Body(start + 1, end, end, cls, false);
		return end + 1;
	}
	int Enumeration(int i, bool isLocal, int scopeEnd, bool top) {
		const int decl = i - 1;
		const int named = IsNameAt(i) ? i : -1;
		const int open = named < 0 ? i : i + 1;
		if (GetType(open) != TokenType::LBrace) {
			return i + 1;
		}
		const int end = Close[open];
		const std::string enumName = named < 0 ? "" : GetText(named);
		if (named >= 0) {
			if (top) {
				Add(Kind::Enum, named, decl, end).FileOnly = isLocal;
			}
			else {
				AddLocal(named, scopeEnd).Type = enumName;
			}
		}
		List(open + 1, [&](int index, int value) {
			if (top || named >= 0) {
				Item& item = Add(Kind::EnumMember, index, index, index, enumName);
				item.FileOnly = isLocal || !top;
				item.Value = ValueText(value);
			}
			else {
				AddLocal(index, scopeEnd).Value = ValueText(value);
			}
		});
		return end + 1;
	}
	int ClassDeclaration(int i) {
		const int decl = i - 1;
		const int nameIndex = i;
		if (!IsNameAt(i)) {
			return i + 1;
		}
		const std::string cls = GetText(i++);
		bool partial = false;
		std::string base;
		if (GetType(i) == TokenType::Plus) {
			partial = true;
			i++;
		}
		if (GetType(i) == TokenType::Less) {
			i++;
			if (IsNameAt(i)) {
				base = GetText(i++);
			}
		}
		const bool hasBody = GetType(i) == TokenType::LBrace;
		const int end = hasBody ? Close[i] : i - 1;
		Item& item = Add(Kind::Class, nameIndex, decl, end);
		item.Base = base;
		item.Partial = partial;
		if (!hasBody) {
			return i;
		}
		SourceFile.Functions.push_back({Tokens[i].Start, Tokens[end].End, cls, true});
		for (i++; i < end;) {
			const int start = i;
			if (GetType(i) == TokenType::KStatic) {
				i = List(i + 1, [&](int index, int value) {
					Item& item = Add(Kind::Static, index, start, index, cls);
					item.Value = ValueText(value);
					item.Type = ValueType(value);
				});
				if (i == start) {
					i++;
				}
				continue;
			}
			if (GetType(i) == TokenType::KEvent) {
				i++;
			}
			if (IsNameAt(i) && GetType(i + 1) == TokenType::LParen) {
				i = Function(GetText(i) == cls ? Kind::Constructor : Kind::Method, i, start, cls);
			}
			else {
				i = std::max(i, start) + 1;
			}
		}
		return end + 1;
	}
	// The code between i and end
    // scopeEnd is where its variables stop being visible
	void Body(int i, int end, int scopeEnd, const std::string& cls, bool top) {
		if (Nesting > 200) {
			return; // Not worth overflowing the editor's stack for
		}
		Nesting++;
		while (i < end) {
			switch (GetType(i)) {
			case TokenType::LBrace: {
				const int inner = std::min(Close[i], end);
				Body(i + 1, Close[i], inner, cls, false);
				i = inner + 1;
				continue;
			}
			case TokenType::KClass:
				i = ClassDeclaration(i + 1);
				continue;
			case TokenType::KEvent:
				if (IsNameAt(i + 1) && GetType(i + 2) == TokenType::LParen) {
					i = Function(Kind::Event, i + 1, i, "");
					continue;
				}
				break;
			case TokenType::KEnum:
				i = Enumeration(i + 1, false, scopeEnd, top);
				continue;
			case TokenType::KLocal:
				if (GetType(i + 1) == TokenType::KEnum) {
					i = Enumeration(i + 2, true, scopeEnd, top);
					continue;
				}
				break;
			case TokenType::KVar:
			case TokenType::KConst: {
				const bool isLocal = i > 0 && GetType(i - 1) == TokenType::KLocal;
				const Kind kind = GetType(i) == TokenType::KConst ? Kind::Constant : Kind::Variable;
				const int decl = isLocal ? i - 1 : i;
				List(i + 1, [&](int index, int value) {
					Item& item = top ? Add(kind, index, decl, index) : AddLocal(index, scopeEnd);
					item.FileOnly = top && isLocal;
					item.Value = ValueText(value);
					item.Type = ValueType(value);
				});
				break;
			}
			case TokenType::KFor:
			case TokenType::KForeach:
				if (GetType(i + 1) == TokenType::LParen && IsNameAt(i + 2) && GetType(i + 3) == TokenType::KIn) {
					AddLocal(i + 2, scopeEnd);
				}
				break;
			case TokenType::KRepeat:
				if (GetType(i + 1) == TokenType::LParen) {
					const int stop = Close[i + 1];
					for (int index = SkipValue(i + 2); index < stop && GetType(index) == TokenType::Comma && IsNameAt(index + 1);
						index += 2) {
						AddLocal(index + 1, scopeEnd);
					}
				}
				break;
			case TokenType::KAs:
				if (IsNameAt(i + 1)) {
					AddLocal(i + 1, scopeEnd).Type = IsNameAt(i - 1) ? GetText(i - 1) : "";
				}
				break;
			case TokenType::KThis:
				// Fields don't get declared: the first assignment to them makes them
				if (!cls.empty() && GetType(i + 1) == TokenType::Dot && IsNameAt(i + 2) && GetType(i + 3) == TokenType::Eq &&
					!MemberNames.count(cls + '.' + GetText(i + 2))) {
					Item& item = Add(Kind::Field, i + 2, i, i + 2, cls);
					item.Value = ValueText(i + 4);
					item.Type = ValueType(i + 4);
				}
				break;
			case TokenType::Ident:
				// The same goes for "global" since that's going to be in pretty much every Hatch game
				if (GetText(i) == "global" && (i == 0 || GetType(i - 1) != TokenType::Dot) && GetType(i + 1) == TokenType::Dot &&
					IsNameAt(i + 2) && GetType(i + 3) == TokenType::Eq && !MemberNames.count("Static." + GetText(i + 2))) {
					Item& item = Add(Kind::Field, i + 2, i, i + 2, "Static");
					item.Value = ValueText(i + 4);
					item.Type = ValueType(i + 4);
					if (cls != "Static") {
						SourceFile.GlobalFields.push_back(std::move(item));
						SourceFile.Symbols.pop_back();
					}
				}
				break;
			default:
				break;
			}
			i++;
		}
		Nesting--;
	}
};

std::shared_ptr<const File> IndexFile(std::string uri, std::string source) {
	auto file = std::make_shared<File>();
	file->Uri = std::move(uri);
	file->Source = std::move(source);
	const size_t nul = file->Source.find('\0');
	if (nul != std::string::npos) {
		file->Source.resize(nul);
	}
	Indexer(*file).Run();
	for (Item& item : file->Symbols) {
		item.SourceFile = file.get();
	}
	for (Item& item : file->Locals) {
		item.SourceFile = file.get();
	}
	for (Item& item : file->GlobalFields) {
		item.SourceFile = file.get();
	}
	return file;
}

}
