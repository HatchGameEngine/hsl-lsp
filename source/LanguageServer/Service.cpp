#include <LanguageServer/Service.h>
#include <LanguageServer/JSON.h>
#include <algorithm>
#include <unordered_set>

// For completion, hoverover text, arg help, and definitions

namespace lsp {

bool IsCallable(Kind kind) {
	return kind == Kind::Function || kind == Kind::Method || kind == Kind::Constructor || kind == Kind::Event;
}

static bool IsInstanceKind(Kind kind) {
	return kind == Kind::Method || kind == Kind::Field;
}
static std::string Qualified(const Item& item) {
	return item.Api && !item.Owner.empty() ? item.Owner + '.' + item.Name : item.Name;
}
static void Append(Items& out, const Items& more) {
	out.insert(out.end(), more.begin(), more.end());
}
template <class F>
static Items Filter(const Items& list, F function) {
	Items out;
	for (const Item* item : list) {
		if (function(*item)) {
			out.push_back(item);
		}
	}
	return out;
}
template <class F>
static const Item* FindIn(const Items& list, F function) {
	for (const Item* item : list) {
		if (function(*item)) {
			return item;
		}
	}
	return nullptr;
}

static Items Unique(const Items& items) {
	std::unordered_set<std::string_view> seen;
	return Filter(items, [&](const Item& item) {
		return !item.Undefined && seen.insert(item.Name).second;
	});
}
// The same function can be documented for several classes, and overridden in several scripts
// So the nearest comes first
static Items Dedupe(const Items& items) {
	Items out;
	for (const Item* item : items) {
		const bool seen = FindIn(out, [&](const Item& other) {
			return other.SourceFile == item->SourceFile && other.Start == item->Start && other.ItemKind == item->ItemKind &&
				Qualified(other) == Qualified(*item) && (!item->Api || other.Description == item->Description);
		});
		if (!seen) {
			out.push_back(item);
		}
	}
	return out;
}
static std::string ToLowerCase(std::string str) {
	for (char& character : str) {
		if (character >= 'A' && character <= 'Z') {
			character |= 32;
		}
	}
	return str;
}

static Kind KindOf(const std::string& kind) {
	static const std::unordered_map<std::string, Kind> kinds = {{"function", Kind::Function}, {"method", Kind::Method},
		{"constructor", Kind::Constructor}, {"field", Kind::Field}, {"classfield", Kind::ClassField}, {"constant", Kind::Constant},
		{"global", Kind::Global}, {"class", Kind::Class}, {"namespace", Kind::Namespace}};
	auto found = kinds.find(kind);
	return found == kinds.end() ? Kind::None : found->second;
}

Service::Service(std::string_view apiJson) {
	const Json json = JsonReader(apiJson).Read();
	const Json* constants = json.Get("constants");
	const Json* items = json.Get("items");
	if (!constants || !items) {
		throw std::runtime_error("The API data is incomplete");
	}
	for (auto& [name, type] : constants->ObjectValue) {
		StandardConstants[name] = type.StringValue.empty() ? 'i' : type.StringValue[0];
	}
	auto keep = [&](Item item) {
		item.Api = true;
		EngineItems.push_back(std::make_unique<Item>(std::move(item)));
		return EngineItems.back().get();
	};
	for (const Json& json : items->ArrayValue) {
		Item i;
		i.ItemKind = KindOf(json.GetText("kind"));
		i.Name = json.GetText("name");
		i.Owner = json.GetText("ns");
		i.Type = json.GetText("type");
		i.Value = json.GetText("default"); // Only fields have defaults
		i.Description = json.GetText("desc");
		i.Returns = json.GetText("returns");
		i.Undefined = json.IsTruthy("undefined");
		i.Deprecated = json.IsTruthy("deprecated");
		i.Deprecation = json.GetText("deprecated");
		if (const Json* params = json.Get("params")) {
			for (const Json& param : params->ArrayValue) {
				i.Params.push_back({param.GetText("name"), param.GetText("type"), param.GetText("desc"), param.GetText("default"),
					param.IsTruthy("optional")});
			}
		}
		const Item* item = keep(std::move(i));
		const std::string& owner = item->Owner;
		if (owner.empty()) {
			if (item->ItemKind != Kind::Constructor) {
				GlobalNames[item->Name].push_back(item);
			}
			continue;
		}
		Members[owner].push_back(item);
		if (item->ItemKind != Kind::Function) {
			continue;
		}
		// Some classes only have documentation for their functions
		if (owner.find('.') == std::string::npos && !GlobalNames.Find(owner)) {
			Item cls;
			cls.ItemKind = Kind::Class;
			cls.Name = owner;
			GlobalNames[owner].push_back(keep(std::move(cls)));
		}
        // Weird cases for ClassImpls
		// array.Push(x) is also Array.Push(array, x) for instance
		if ((owner == "Array" || owner == "String") && !item->Params.empty() && item->Params[0].Type == ToLowerCase(owner)) {
			Item method = *item;
			method.ItemKind = Kind::Method;
			method.Params.erase(method.Params.begin());
			Members[owner].push_back(keep(std::move(method)));
		}
	}
	if (!Members.Find("Entity")) {
		throw std::runtime_error("The API data has no Entity class");
	}
	for (const std::string& keyword : Keywords()) {
		Item i;
		i.ItemKind = Kind::Keyword;
		i.Name = keyword;
		KeywordItems.push_back(std::move(i));
	}
}

void Service::Update(std::shared_ptr<const File> file) {
	const std::string uri = file->Uri;
	Files[uri] = std::move(file);
	Names.Clear();
	ByClass.Clear();
	Indexed = false;
}
void Service::Remove(const std::string& uri) {
	if (auto file = Files.Find(uri)) {
		file->reset();
		Names.Clear();
		ByClass.Clear();
		Indexed = false;
	}
}
void Service::Lookup() {
	if (Indexed) {
		return;
	}
	Indexed = true;
	for (auto& [uri, file] : Files) {
		if (file) {
			for (const Item& item : file->Symbols) {
				(item.Owner.empty() ? Names[item.Name] : ByClass[item.Owner]).push_back(&item);
			}
		}
	}
	AddGlobal();
}
// For projects with a Static class since the engine automatically creates an instance of it as "global"
void Service::AddGlobal() {
	const Item* cls = FindIn(GetList(Names, "Static"), [](const Item& item) {
		return item.ItemKind == Kind::Class;
	});
	if (!cls) {
		return;
	}
	if (!Names.Find("global")) {
		GlobalItem = Item();
		GlobalItem.ItemKind = Kind::Global;
		GlobalItem.Name = "global";
		GlobalItem.Type = "Static";
		GlobalItem.Description = "The main instance of the Static class that the engine automatically creates on startup.";
		// Go to Definition shows the class
		GlobalItem.SourceFile = cls->SourceFile;
		GlobalItem.Start = cls->Start;
		GlobalItem.End = cls->End;
		Names["global"].push_back(&GlobalItem);
	}
	std::unordered_set<std::string_view> own;
	for (const Item* item : GetList(ByClass, "Static")) {
		own.insert(item->Name);
	}
	for (auto& [uri, file] : Files) {
		if (file) {
			for (const Item& item : file->GlobalFields) {
				if (!own.count(item.Name)) {
					ByClass["Static"].push_back(&item);
				}
			}
		}
	}
}
const Items& Service::GetList(const Lists& lists, const std::string& key) {
	static const Items none;
	const Items* found = lists.Find(key);
	return found ? *found : none;
}
bool Service::IsEngineClass(const std::string& name) const {
	return FindIn(GetList(GlobalNames, name), [](const Item& item) {
		return item.ItemKind == Kind::Class || item.ItemKind == Kind::Namespace;
	});
}

// What "this." and an instance of the class have, nearest first
Items Service::InstanceMembers(std::string name) {
	Lookup();
	Items out;
	std::unordered_set<std::string> seen;
	while (!name.empty() && seen.insert(name).second) {
		const Items& own = GetList(Names, name);
		if (!FindIn(own, [](const Item& item) {
				return item.ItemKind == Kind::Class;
			})) {
			break;
		}
		Append(out, Filter(GetList(ByClass, name), [](const Item& item) {
			return item.ItemKind != Kind::Constructor;
		}));
		name = BaseOf(name);
	}
	auto instance = [](const Item& item) {
		return IsInstanceKind(item.ItemKind);
	};
	Items native = Filter(GetList(Members, name), instance);
	Append(out, native.empty() ? Filter(GetList(Members, "Entity"), instance) : native);
	return out;
}
std::string Service::BaseOf(const std::string& name) {
	Lookup();
	const Item* found = FindIn(GetList(Names, name), [](const Item& item) {
		return item.ItemKind == Kind::Class && !item.Base.empty();
	});
	return found ? found->Base : "Entity";
}
// What can follow "Name.", where Name is a class, enum, or namespace
Items Service::StaticMembers(const std::string& name) {
	Lookup();
	Items out = Filter(GetList(ByClass, name), [](const Item& item) {
		return item.ItemKind != Kind::Field && item.ItemKind != Kind::Constructor;
	});
	Append(out, Filter(GetList(Members, name), [](const Item& item) {
		return !IsInstanceKind(item.ItemKind) && item.ItemKind != Kind::Constructor;
	}));
	return out;
}

// Context at an offset
static int TokenAt(const File& file, int offset) {
	int low = 0;
	int high = (int)file.Tokens.size() - 1;
	while (low < high) {
		const int mid = (low + high) >> 1;
		if (file.Tokens[mid].End < offset) {
			low = mid + 1;
		}
		else {
			high = mid;
		}
	}
	return low;
}
static bool InComment(const File& file, int offset) {
	for (const Comment& comment : file.Comments) {
		if (offset > comment.Start &&
			(offset < comment.End ||
				(offset == comment.End && !(comment.End >= 2 && file.Source.compare(comment.End - 2, 2, "*/") == 0)))) {
			return true;
		}
	}
	return false;
}
static std::string ClassAt(const File& file, int offset) {
	const FunctionRange* best = nullptr;
	for (const FunctionRange& range : file.Functions) {
		if (!range.ClassName.empty() && offset >= range.Start && offset <= range.End && (!best || range.Start > best->Start)) {
			best = &range;
		}
	}
	return best ? best->ClassName : "";
}
Items Service::LocalsAt(const File& file, int offset) const {
	const FunctionRange* inner = nullptr;
	for (const FunctionRange& range : file.Functions) {
		if (!range.Body && offset >= range.Start && offset <= range.End && (!inner || range.Start > inner->Start)) {
			inner = &range;
		}
	}
	Items out;
	// A function can't see the variables of the code around it
	for (const Item& local : file.Locals) {
		if (local.From <= offset && offset <= local.To && (!inner || local.From >= inner->Start)) {
			out.push_back(&local);
		}
	}
	std::stable_sort(out.begin(), out.end(), [](const Item* left, const Item* right) {
		return left->From > right->From;
	});
	return out;
}
static Items OwnSymbols(const File& file) {
	Items out;
	for (const Item& item : file.Symbols) {
		if (item.FileOnly && item.Owner.empty()) {
			out.push_back(&item);
		}
	}
	return out;
}

// Named things visible at an offset
Items Service::ResolveName(const File& file, const std::string& name, int offset) {
	auto named = [&](const Item& item) {
		return item.Name == name;
	};
	if (const Item* local = FindIn(LocalsAt(file, offset), named)) {
		return {local};
	}
	Items own = Filter(OwnSymbols(file), named);
	if (!own.empty()) {
		return own;
	}
	Lookup();
	Items out = Filter(GetList(Names, name), [](const Item& item) {
		return !item.FileOnly;
	});
	Append(out, GetList(GlobalNames, name));
	return out;
}
bool Service::MembersOfType(const std::string& type, Items& out) {
	Lookup();
	if (FindIn(GetList(Names, type), [](const Item& item) {
			return item.ItemKind == Kind::Class;
		})) {
		out = InstanceMembers(type);
		return true;
	}
	out = Filter(GetList(Members, type), [](const Item& item) {
		return IsInstanceKind(item.ItemKind);
	});
	return !out.empty();
}
// The members of the expression that ends at token i
bool Service::MembersOfExpression(const File& file, int i, Items& out, int depth) {
	out.clear();
	if (i < 0 || depth > 100) {
		return false;
	}
	const Token& token = file.Tokens[i];
	if (token.Type == TokenType::String) {
		return MembersOfType("String", out);
	}
	const std::string cls = ClassAt(file, token.Start);
	if (token.Type == TokenType::KThis || token.Type == TokenType::KSuper) {
		if (cls.empty()) {
			return false;
		}
		if (token.Type == TokenType::KSuper) {
			return MembersOfType(BaseOf(cls), out);
		}
		out = InstanceMembers(cls);
		return true;
	}
	if (!IsName(token.Type)) {
		return false;
	}
	const std::string name = file.GetText(token);
	if (i > 0 && file.Tokens[i - 1].Type == TokenType::Dot) {
		// A namespaced class such as RSDK.Math
		if (i > 1 && IsName(file.Tokens[i - 2].Type)) {
			const std::string full = file.GetText(file.Tokens[i - 2]) + '.' + name;
			if (Members.Find(full)) {
				out = StaticMembers(full);
				return true;
			}
		}
		Items owner;
		if (!MembersOfExpression(file, i - 2, owner, depth + 1)) {
			return false;
		}
		const Item* typed = FindIn(owner, [&](const Item& member) {
			return member.Name == name && !member.Type.empty() && !member.Api;
		});
		return typed && MembersOfType(typed->Type, out);
	}
	const Items found = ResolveName(file, name, token.Start);
	if (const Item* typed = FindIn(found, [](const Item& item) {
			return !item.Type.empty() && !item.Api;
		})) {
		if (MembersOfType(typed->Type, out)) {
			return true;
		}
		if (typed->ItemKind != Kind::Local) {
			return false;
		}
		out = StaticMembers(typed->Type);
		return true;
	}
	if (!FindIn(found, [](const Item& item) {
			return item.ItemKind == Kind::Class || item.ItemKind == Kind::Enum || item.ItemKind == Kind::Namespace;
		})) {
		return false;
	}
	out = StaticMembers(name);
	return true;
}
// Members for an object of unknown type: the engine's, then every script's
Items Service::AnyMembers() {
	Lookup();
	Items out;
	for (auto& [owner, items] : Members) {
		Append(out, Filter(items, [](const Item& item) {
			return IsInstanceKind(item.ItemKind);
		}));
	}
	for (auto& [className, items] : ByClass) {
		Append(out, Filter(items, [](const Item& item) {
			return IsInstanceKind(item.ItemKind) || item.ItemKind == Kind::Static;
		}));
	}
	return out;
}
// What the name at token i refers to
Items Service::ResolveToken(const File& file, int i) {
	const Token& token = file.Tokens[i];
	const TokenType prev = i > 0 ? file.Tokens[i - 1].Type : TokenType::Eof;
	if (token.Type == TokenType::String) {
		// import "ClassName";
		int start = i - 1;
		while (start > 0 && (file.Tokens[start].Type == TokenType::Comma || file.Tokens[start].Type == TokenType::String)) {
			start--;
		}
		if (start < 0 || file.Tokens[start].Type != TokenType::KImport) {
			return {};
		}
		Lookup();
		return Filter(GetList(Names, file.Source.substr(token.Start + 1, token.End - token.Start - 2)), [](const Item& item) {
			return item.ItemKind == Kind::Class;
		});
	}
	if (!IsName(token.Type)) {
		return {};
	}
	const std::string name = file.GetText(token);
	for (const std::vector<Item>* declared : {&file.Symbols, &file.Locals}) {
		for (const Item& item : *declared) {
			if (item.Start == token.Start) {
				return {&item};
			}
		}
	}
	if (prev == TokenType::Dot || prev == TokenType::KHas) {
		auto named = [&](const Item& item) {
			return item.Name == name;
		};
		Items known;
		if (prev == TokenType::Dot && MembersOfExpression(file, i - 2, known)) {
			known = Filter(known, named);
			if (!known.empty()) {
				return Dedupe(known);
			}
		}
		return Dedupe(Filter(AnyMembers(), named));
	}
	return ResolveName(file, name, token.Start);
}

// Features
Service::Found Service::SymbolsAt(const std::string& uri, int offset) {
	const File* file = GetFile(uri);
	if (!file || InComment(*file, offset)) {
		return {};
	}
	int i = TokenAt(*file, offset);
	if (!IsName(file->Tokens[i].Type) && i + 1 < (int)file->Tokens.size() && file->Tokens[i + 1].Start == offset) {
		i++;
	}
	const Token& token = file->Tokens[i];
	if (token.Type == TokenType::Eof || offset < token.Start || offset > token.End) {
		return {};
	}
	return {token.Start, token.End, ResolveToken(*file, i), true};
}
Items Service::Complete(const std::string& uri, int offset) {
	const File* file = GetFile(uri);
	if (!file || offset > (int)file->Source.size() || InComment(*file, offset)) {
		return {};
	}
	int i = TokenAt(*file, offset);
	if (file->Tokens[i].Start >= offset) {
		i--;
	}
	const Token* token = i >= 0 ? &file->Tokens[i] : nullptr;
	if (token &&
		((token->Type == TokenType::String && offset < token->End) || token->Type == TokenType::Number ||
			token->Type == TokenType::Decimal)) {
		return {};
	}
	// An unclosed string isn't a token
	const int from = token ? token->End : 0;
	for (int index = offset - 1, quotes = 0; index >= from && file->Source[index] != '\n'; index--) {
		if (file->Source[index] == '"' && ++quotes) {
			return {};
		}
	}
	const bool typing = token && token->End == offset && (IsName(token->Type) || IsKeyword(token->Type));
	const int beforeIndex = typing ? i - 1 : i;
	const TokenType before = beforeIndex >= 0 ? file->Tokens[beforeIndex].Type : TokenType::Eof;
	if (before == TokenType::Dot) {
		Items found;
		return Unique(MembersOfExpression(*file, beforeIndex - 1, found) ? found : AnyMembers());
	}
	if (before == TokenType::KEvent || before == TokenType::KClass || before == TokenType::KEnum || before == TokenType::KVar ||
		before == TokenType::KConst || before == TokenType::KStatic) {
		return {};
	}
	Lookup();
	Items out;
	std::unordered_set<std::string_view> seen;
	auto offer = [&](const Item* item) {
		if (seen.insert(item->Name).second) {
			out.push_back(item);
		}
	};
	for (const Item* local : LocalsAt(*file, offset)) {
		offer(local);
	}
	for (const Item* item : OwnSymbols(*file)) {
		offer(item);
	}
	for (auto& [name, items] : Names) {
		if (const Item* item = FindIn(items, [](const Item& x) {
				return !x.FileOnly;
			})) {
			offer(item);
		}
	}
	for (auto& [name, items] : GlobalNames) {
		if (!items[0]->Undefined) {
			offer(items[0]);
		}
	}
	for (const Item& keyword : KeywordItems) {
		out.push_back(&keyword);
	}
	return out;
}
Service::Signature Service::GetSignature(const std::string& uri, int offset) {
	const File* file = GetFile(uri);
	if (!file || InComment(*file, offset)) {
		return {};
	}
	int i = TokenAt(*file, offset);
	if (file->Tokens[i].Start >= offset) {
		i--;
	}
	int argument = 0;
	int depth = 0;
	for (; i >= 0; i--) {
		const TokenType type = file->Tokens[i].Type;
		if (type == TokenType::RParen || type == TokenType::RBracket || type == TokenType::RBrace) {
			depth++;
		}
		else if (type == TokenType::LParen || type == TokenType::LBracket || type == TokenType::LBrace) {
			if (depth) {
				depth--;
				continue;
			}
			if (type == TokenType::LBrace) {
				return {};
			}
			if (type == TokenType::LBracket) {
				argument = 0;
				continue;
			}
			if (i == 0 || !IsName(file->Tokens[i - 1].Type) || (i > 1 && file->Tokens[i - 2].Type == TokenType::KEvent)) {
				return {};
			}
			Items items = ResolveToken(*file, i - 1);
			// new ClassName(...) takes the constructor's arguments
			if (FindIn(items, [](const Item& item) {
					return item.ItemKind == Kind::Class;
				})) {
				Lookup();
				Items found;
				for (const Item* item : items) {
					const std::string full = Qualified(*item);
					Append(found, GetList(ByClass, full));
					Append(found, GetList(Members, full));
				}
				items = Filter(found, [](const Item& item) {
					return item.ItemKind == Kind::Constructor;
				});
			}
			items = Filter(items, [](const Item& item) {
				return IsCallable(item.ItemKind);
			});
			const bool any = !items.empty();
			return {std::move(items), argument, any};
		}
		else if (depth) {
			continue;
		}
		else if (type == TokenType::Comma) {
			argument++;
		}
		else if (type == TokenType::Semicolon) {
			return {};
		}
	}
	return {};
}
Items Service::Search(const std::string& query) const {
	const std::string search = ToLowerCase(query);
	Items out;
	for (auto& [uri, file] : Files) {
		if (file) {
			for (const Item& item : file->Symbols) {
				if (item.ItemKind != Kind::Field && ToLowerCase(item.Name).find(search) != std::string::npos) {
					out.push_back(&item);
				}
			}
		}
		if (out.size() > 2000) {
			break;
		}
	}
	return out;
}

Label GetLabel(const Item& item) {
	Label out;
	std::string& text = out.Text;
	switch (item.ItemKind) {
	case Kind::Class:
		text = "class ";
		break;
	case Kind::Enum:
		text = "enum ";
		break;
	case Kind::Namespace:
		text = "namespace ";
		break;
	case Kind::Event:
		text = "event ";
		break;
	case Kind::Constructor:
		text = "new ";
		break;
	case Kind::Static:
		text = "static ";
		break;
	case Kind::Constant:
		text = "const ";
		break;
	case Kind::Variable:
	case Kind::Local:
	case Kind::Global:
		text = "var ";
		break;
	case Kind::Parameter:
		text = "(parameter) ";
		break;
	case Kind::Field:
		text = "(field) ";
		break;
	case Kind::ClassField:
		text = "(class field) ";
		break;
	default:
		break;
	}
	if (!item.Owner.empty() && item.ItemKind != Kind::Constructor) {
		text += item.Owner + '.';
	}
	text += item.Name;
	if (IsCallable(item.ItemKind)) {
		text += '(';
		for (size_t index = 0; index < item.Params.size(); index++) {
			const Param& param = item.Params[index];
			if (index) {
				text += ", ";
			}
			const int start = (int)text.size();
			text += param.Optional && param.DefaultValue.empty() ? '[' + param.Name + ']' : param.Name;
			if (!param.Type.empty()) {
				text += ": ";
				for (char character : param.Type) {
					if (character != '`') {
						text += character;
					}
				}
			}
			if (!param.DefaultValue.empty()) {
				text += " = " + param.DefaultValue;
			}
			out.Spans.push_back({start, (int)text.size()});
		}
		text += ')';
		if (item.Api && !item.Type.empty()) {
			text += ": " + item.Type;
		}
	}
	else if (item.ItemKind == Kind::Class && !item.Base.empty()) {
		text += " < " + item.Base;
	}
	else if (!item.Api && !item.Value.empty()) {
		text += " = " + item.Value;
	}
	else if (!item.Type.empty()) {
		text += ": " + item.Type;
	}
	if (item.Api && item.ItemKind == Kind::Field && !item.Value.empty()) {
		text += " = " + item.Value;
	}
	return out;
}
std::string GetDocumentation(const Item& item) {
	std::string out;
	auto part = [&](const std::string& section) {
		if (!out.empty()) {
			out += "\n\n";
		}
		out += section;
	};
	if (item.Undefined) {
		part("**The engine's documentation lists this constant, but the engine doesn't define it.**");
	}
	if (item.Deprecated) {
		part("**Deprecated.** " + item.Deprecation);
	}
	if (!item.Description.empty()) {
		if (item.Api) {
			part(item.Description);
		}
		else {
			std::string doc;
			for (char character : item.Description) {
				if (character == '\n') {
					doc += "  ";
				}
				doc += character;
			}
			part(doc);
		}
	}
	std::string params;
	for (const Param& param : item.Params) {
		if (!param.Description.empty()) {
			params += (params.empty() ? "- `" : "\n- `") + param.Name + "`: " + param.Description;
		}
	}
	if (!params.empty()) {
		part(params);
	}
	if (!item.Returns.empty()) {
		std::string returns = item.Returns;
		if (ToLowerCase(returns.substr(0, 7)) == "returns") {
			const size_t start = returns.find_first_not_of(" \t\n", 7);
			if (start != std::string::npos && start > 7) {
				returns = returns.substr(start);
				if (returns[0] >= 'a' && returns[0] <= 'z') {
					returns[0] -= 32;
				}
			}
		}
		part("**Returns:** " + returns);
	}
	return out;
}

}
