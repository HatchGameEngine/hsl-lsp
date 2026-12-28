#include <LanguageServer/EngineAPI.h>
#include <LanguageServer/Files.h>
#include <algorithm>
#include <set>
#include <stdexcept>
#include <vector>

// The comments' format is the same one that the engine's tools/docgen reads

namespace lsp {

using Strings = std::vector<std::string>;
constexpr size_t NONE = std::string::npos;

static bool IsSpace(char character) {
	return character == ' ' || (character >= '\t' && character <= '\r');
}
static bool IsWord(char character) {
	return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') || (character >= '0' && character <= '9') ||
		character == '_';
}
static std::string Trim(const std::string& str) {
	size_t start = 0;
	size_t end = str.size();
	while (start < end && IsSpace(str[start])) {
		start++;
	}
	while (end > start && IsSpace(str[end - 1])) {
		end--;
	}
	return str.substr(start, end - start);
}
static bool Starts(const std::string& str, std::string_view with) {
	return str.compare(0, with.size(), with) == 0;
}
static void ReplaceAll(std::string& str, std::string_view from, std::string_view with) {
	for (size_t index = 0; (index = str.find(from, index)) != NONE; index += with.size()) {
		str.replace(index, from.size(), with);
	}
}

// <ref Name> and the HTML that the comments use
static std::string Clean(const std::string& text) {
	std::string out;
	for (size_t i = 0; i < text.size();) {
		const size_t end = text[i] == '<' ? text.find('>', i) : NONE;
		if (end == NONE) {
			out += text[i++];
			continue;
		}
		const std::string tag = text.substr(i + 1, end - i - 1);
		const std::string name = Starts(tag, "/") ? tag.substr(1) : tag;
		if (Starts(tag, "ref ")) {
			std::string reference = tag.substr(4);
			ReplaceAll(reference, "_*", "_\xE2\x80\xA6");
			out += '`' + reference + '`';
		}
		else if (Starts(tag, "param ")) {
			out += '`' + tag.substr(6) + '`';
		}
		else if (Starts(tag, "br") && (Trim(tag.substr(2)).empty() || Trim(tag.substr(2)) == "/")) {
			out += "\n\n";
		}
		else if (name == "code") {
			out += '`';
		}
		else if (name == "b") {
			out += "**";
		}
		else if (Starts(name, "ul") || Starts(name, "li") || Starts(name, "i") || Starts(name, "u") || Starts(name, "p") ||
			Starts(name, "a")) {
			out += ' ';
		}
		else {
			out += text[i++];
			continue;
		}
		i = end + 1;
	}
	return Trim(out);
}
static std::string CleanType(const std::string& text) {
	const std::string type = Clean(text);
	const size_t start = type.find_first_not_of('`');
	return start == NONE ? "" : type.substr(start, type.find_last_not_of('`') + 1 - start);
}

// One entry
struct DocParam {
	std::string Name, Type, Description, Value;
	bool Optional = false;
};
struct Doc {
	std::string Kind, Name, Namespace, Description, Deprecated, Type, Returns, Value;
	bool IsDeprecated = false, Undefined = false;
	std::vector<DocParam> Params;
};

static DocParam ParseParam(const std::string& text, bool optional) {
	DocParam param;
	param.Optional = optional;
	const size_t open = text.find('(');
	const size_t colon = text.find(':');
	param.Name = Trim(text.substr(0, open));
	param.Description = Trim(colon == NONE ? text : text.substr(colon + 1));
	const size_t close = open == NONE ? NONE : text.find(')', open + 2);
	if (close != NONE && close < colon) {
		param.Type = text.substr(open + 1, close - open - 1);
	}
	const size_t start = param.Description.find("(default:");
	const size_t tick = start == NONE ? NONE : param.Description.find('`', start);
	const size_t last = tick == NONE ? NONE : param.Description.find("`)", tick + 1);
	if (last != NONE) {
		param.Value = param.Description.substr(tick + 1, last - tick - 1);
		param.Description.erase(start, last + 2 - start);
	}
	return param;
}

static bool ParseDoc(const Strings& lines, Doc& doc) {
	static const std::pair<const char*, const char*> kinds[] = {{"method", "method"}, {"constructor", "constructor"}, {"field", "field"},
		{"classfield", "classfield"}, {"enum", "constant"}, {"constant", "constant"}, {"global", "global"}, {"class", "class"},
		{"namespace", "namespace"}};
	if (lines.empty()) {
		return false;
	}
	for (auto& [marker, kind] : kinds) {
		const std::string start = std::string("* \\") + marker;
		if (Starts(lines[0], start)) {
			doc.Kind = kind;
			doc.Name = Trim(lines[0].substr(start.size()));
			break;
		}
	}
	size_t index = 0;
	if (doc.Kind.empty()) {
		doc.Kind = "function";
		doc.Name = Trim(lines[0].substr(std::min<size_t>(1, lines[0].size())));
		if (doc.Name.empty()) {
			return false;
		}
		index = 1;
	}
	const bool callable = doc.Kind == "function" || doc.Kind == "method" || doc.Kind == "constructor";
	const bool typed = doc.Kind == "field" || doc.Kind == "classfield" || Starts(lines[0], "* \\constant");
	for (; index < lines.size(); index++) {
		std::string text;
		// A backslash at the end carries on in the next line
		auto matches = [&](std::string_view marker) {
			if (!Starts(lines[index], "* \\") || lines[index].compare(3, marker.size(), marker) != 0) {
				return false;
			}
			text = Trim(lines[index].substr(3 + marker.size()));
			for (size_t next = index + 1; !text.empty() && text.back() == '\\' && next < lines.size(); next++) {
				text.pop_back();
				text += lines[next];
			}
			return true;
		};
		if (matches("desc")) {
			doc.Description = Trim(text);
		}
		else if (matches("deprecated")) {
			doc.Deprecated = Trim(text);
			doc.IsDeprecated = true;
		}
		else if (matches("ns")) {
			doc.Namespace = text;
		}
		else if (callable && matches("paramOpt")) {
			doc.Params.push_back(ParseParam(text, true));
		}
		else if (callable && matches("param")) {
			doc.Params.push_back(ParseParam(text, false));
		}
		else if (callable && matches("return")) {
			const size_t end = Starts(text, "<ref ") ? text.find('>') : NONE;
			size_t space = 0;
			while (space < text.size() && !IsSpace(text[space])) {
				space++;
			}
			doc.Type = end != NONE ? text.substr(5, end - 5) : text.substr(0, space);
			if (end != NONE) {
				ReplaceAll(doc.Type, "_*", "");
			}
			doc.Returns = Trim(text.substr(end != NONE ? end + 1 : space));
		}
		else if (typed && matches("type")) {
			doc.Type = text;
			if (doc.Kind != "constant") {
				ReplaceAll(doc.Type, "_*", "");
			}
		}
		else if (typed && matches("default")) {
			doc.Value = text;
		}
	}
	if (doc.Kind == "constructor") {
		doc.Name = doc.Namespace;
	}
	const size_t dot = doc.Kind == "function" || doc.Kind == "class" || doc.Kind == "namespace" ? doc.Name.rfind('.') : NONE;
	if (dot != NONE) {
		doc.Namespace = doc.Name.substr(0, dot);
		doc.Name.erase(0, dot + 1);
	}
	if (doc.Type == "void" && callable) {
		doc.Type.clear();
	}
	return true;
}

static Strings SplitLines(const std::string& source) {
	Strings out;
	for (size_t start = 0; start < source.size();) {
		const size_t end = std::min(source.find('\n', start), source.size());
		out.push_back(source.substr(start, end - start));
		start = end + 1;
	}
	return out;
}
static void ReadDocs(const std::string& source, std::vector<Doc>& docs) {
	bool inside = false;
	bool standard = false;
	Strings lines;
	for (const std::string& raw : SplitLines(source)) {
		const std::string line = Trim(raw);
		if (Starts(line, "/**") && (line.size() < 2 || line.compare(line.size() - 2, 2, "*/") != 0)) {
			inside = true;
			standard = Starts(line, "/***");
		}
		else if (inside && Starts(line, "*/")) {
			// Some documentation starts with /** instead of /*** for some reason so we go by whatever's actually in it
			const bool isDoc = standard || std::any_of(lines.begin(), lines.end(), [](const std::string& text) {
				return text.find("\\desc") != NONE || text.find("\\return") != NONE;
			});
			Doc doc;
			if (isDoc && ParseDoc(lines, doc)) {
				docs.push_back(std::move(doc));
			}
			inside = false;
			lines.clear();
		}
		else if (inside) {
			lines.push_back(line);
		}
	}
}

struct Call {
	std::string Macro;
	Strings Arguments;
};
static std::vector<Call> ReadCalls(const std::string& code) {
	std::vector<Call> out;
	for (size_t i = 0; i < code.size();) {
		if (!IsWord(code[i])) {
			i++;
			continue;
		}
		const size_t start = i;
		while (i < code.size() && IsWord(code[i])) {
			i++;
		}
		if (i >= code.size() || code[i] != '(') {
			continue;
		}
		Call call{code.substr(start, i - start), {}};
		for (size_t index = i + 1; index < code.size() && call.Arguments.size() < 3;) {
			while (index < code.size() && IsSpace(code[index])) {
				index++;
			}
			const bool quoted = index < code.size() && code[index] == '"';
			if (quoted) {
				index++;
			}
			const size_t start = index;
			while (index < code.size() && IsWord(code[index])) {
				index++;
			}
			if (index == start) {
				break;
			}
			call.Arguments.push_back(code.substr(start, index - start));
			if (quoted && index < code.size() && code[index] == '"') {
				index++;
			}
			if (index >= code.size() || code[index] != ',') {
				break;
			}
			index++;
		}
		if (!call.Arguments.empty()) {
			out.push_back(std::move(call));
		}
	}
	return out;
}
static void ReadWrapper(const std::string& line, std::vector<std::pair<std::string, std::string>>& out) {
	const size_t open = line.find('(');
	const size_t body = line.find("DEF_CONST_INT(\"");
	const size_t close = line.find(')');
	if (!Starts(line, "#define ") || open == NONE || body == NONE || close > body) {
		return;
	}
	const size_t start = body + 15;
	const size_t end = line.find('"', start);
	if (end != NONE && end > start && line.compare(end, 3, "\" #") == 0) {
		out.emplace_back(Trim(line.substr(8, open - 8)), line.substr(start, end - start));
	}
}

static std::string Quote(const std::string& str) {
	std::string out = "\"";
	for (const char character : str) {
		if (character == '"' || character == '\\') {
			out += '\\';
			out += character;
		}
		else if (character == '\n') {
			out += "\\n";
		}
		else if (character == '\t') {
			out += "\\t";
		}
		else if ((unsigned char)character >= 32) {
			out += character;
		}
	}
	return out + '"';
}
static std::string WriteDoc(const Doc& doc) {
	std::string out = "{\"kind\": " + Quote(doc.Kind) + ", \"name\": " + Quote(doc.Name);
    
	auto add = [](std::string& json, const char* key, const std::string& value) {
		if (!value.empty()) {
			json += std::string(", \"") + key + "\": " + Quote(value);
		}
	};
    
	add(out, "ns", doc.Namespace);
	add(out, "desc", Clean(doc.Description));
    
	if (doc.IsDeprecated) {
		const std::string why = Clean(doc.Deprecated);
		out += ", \"deprecated\": " + (why.empty() ? "true" : Quote(why));
	}
    
	if (!doc.Params.empty()) {
		out += ", \"params\": [";
		for (size_t index = 0; index < doc.Params.size(); index++) {
			const DocParam& param = doc.Params[index];
			out += (index ? ", {\"name\": " : "{\"name\": ") + Quote(param.Name);
			add(out, "type", Clean(param.Type));
			add(out, "desc", Clean(param.Description));
			add(out, "default", param.Value);
			out += param.Optional ? ", \"optional\": true}" : "}";
		}
		out += "]";
	}
    
	add(out, "type", CleanType(doc.Type));
	add(out, "returns", Clean(doc.Returns));
	add(out, "default", doc.Value);
	return out + (doc.Undefined ? ", \"undefined\": true}" : "}");
}

EngineAPI ReadEngine(const std::string& folder) {
	std::string library;
	if (!ReadTextFile(folder + "/source/Engine/Bytecode/StandardLibrary.cpp", library)) {
		throw std::runtime_error("That isn't the engine's source. Choose the HatchGameEngine folder, the one with \"source\" in it.");
	}
    
	const std::vector<std::string> paths = FindFiles(folder + "/source", ".cpp");
	std::vector<Doc> docs;
	for (const std::string& path : paths) {
		std::string source;
		if (ReadTextFile(path, source)) {
			ReadDocs(source, docs);
		}
	}

	std::string code;
	std::vector<std::pair<std::string, std::string>> wrappers;
	for (const std::string& line : SplitLines(library)) {
		ReadWrapper(line, wrappers);
	}
    
	for (size_t i = 0; i < library.size();) {
		const size_t start = std::min(library.find("/*", i), library.size());
		const size_t end = library.find("*/", start);
		code.append(library, i, start - i);
		i = end == NONE ? library.size() : end + 2;
	}
    
	std::string kept;
	for (const std::string& line : SplitLines(code)) {
		if (!Starts(Trim(line), "#define")) {
			kept += line + '\n';
		}
	}
    
	const std::vector<Call> calls = ReadCalls(kept);

	// The constants that the compiler works out (i(nteger) or d(ecimal))
	std::vector<std::pair<std::string, char>> constants;
	std::set<std::string> defined;
	auto define = [&](const std::string& name, char type) {
		if (defined.insert(name).second) {
			constants.emplace_back(name, type);
		}
	};
	for (const Call& call : calls) {
		if (call.Macro == "DEF_CONST_INT" || call.Macro == "DEF_CONST_DECIMAL") {
			define(call.Arguments[0], call.Macro == "DEF_CONST_INT" ? 'i' : 'd');
		}
	}
	for (const Call& call : calls) {
		if (call.Macro == "DEF_ENUM") {
			define(call.Arguments[0], 'i');
		}
	}
	for (const Call& call : calls) {
		if (call.Macro == "DEF_ENUM_CLASS" && call.Arguments.size() > 1) {
			define(call.Arguments[0] + '_' + call.Arguments[1], 'i');
		}
	}
	for (const Call& call : calls) {
		if (call.Macro == "DEF_ENUM_NAMED" && call.Arguments.size() > 2) {
			define(call.Arguments[0] + '_' + call.Arguments[2], 'i');
		}
	}
	for (auto& [macro, prefix] : wrappers) {
		for (const Call& call : calls) {
			if (call.Macro == macro) {
				define(prefix + call.Arguments[0], 'i');
			}
		}
	}

	std::set<std::string> documented;
	std::set<std::pair<std::string, std::string>> known;
	for (Doc& doc : docs) {
		if (doc.Kind == "constant" && doc.Namespace.empty()) {
			documented.insert(doc.Name);
			doc.Undefined = !defined.count(doc.Name);
		}
		known.insert({doc.Namespace, doc.Name});
	}
	for (auto& [name, type] : constants) {
		if (!documented.count(name)) {
			Doc doc;
			doc.Kind = "constant";
			doc.Name = name;
			docs.push_back(std::move(doc));
		}
	}
	// Functions that the engine has but doesn't document yet
	std::string owner;
	for (const Call& call : calls) {
		if (call.Macro == "INIT_CLASS" || call.Macro == "GET_CLASS") {
			owner = call.Arguments[0];
		}
		else if (call.Macro == "INIT_NAMESPACED_CLASS" && call.Arguments.size() > 1) {
			owner = call.Arguments[0] + '.' + call.Arguments[1];
		}
		else if ((call.Macro == "DEF_NATIVE" || call.Macro == "DEF_NAMESPACED_NATIVE") && call.Arguments.size() > 1 && !owner.empty() &&
			!known.count({owner, call.Arguments[1]})) {
			Doc doc;
			doc.Kind = "function";
			doc.Name = call.Arguments[1];
			doc.Namespace = owner;
			doc.Description = "*The engine has no documentation for this function.*";
			docs.push_back(std::move(doc));
		}
	}

	EngineAPI out;
	out.ItemCount = (int)docs.size();
	out.ConstantCount = (int)constants.size();
	out.Text = "{\"constants\": {";
	for (size_t index = 0; index < constants.size(); index++) {
		out.Text += (index ? ", " : "") + Quote(constants[index].first) + ": \"" + constants[index].second + '"';
	}
	out.Text += "},\r\n\"items\": [\r\n";
	for (size_t index = 0; index < docs.size(); index++) {
		out.Text += (index ? ",\r\n" : "") + WriteDoc(docs[index]);
	}
	out.Text += "\r\n]}\r\n";
	return out;
}

}
