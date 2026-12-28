#include <LanguageServer/JSON.h>
#include <cstdio>

namespace lsp {

static void WriteString(const std::string& str, std::string& out) {
	out += '"';
	for (const char character : str) {
		switch (character) {
		case '"':
			out += "\\\"";
			break;
		case '\\':
			out += "\\\\";
			break;
		case '\n':
			out += "\\n";
			break;
		case '\r':
			out += "\\r";
			break;
		case '\t':
			out += "\\t";
			break;
		default:
			if ((unsigned char)character < 32) {
				char code[8];
				snprintf(code, sizeof code, "\\u%04x", character);
				out += code;
			}
			else {
				out += character;
			}
		}
	}
	out += '"';
}
void WriteJson(const Json& value, std::string& out) {
	bool first = true;
	switch (value.ValueType) {
	case Json::Null:
		out += "null";
		break;
	case Json::Bool:
		out += value.BoolValue ? "true" : "false";
		break;
	case Json::Number:
		out += value.StringValue;
		break;
	case Json::String:
		WriteString(value.StringValue, out);
		break;
	case Json::Array:
		out += '[';
		for (const Json& item : value.ArrayValue) {
			if (!first) {
				out += ',';
			}
			first = false;
			WriteJson(item, out);
		}
		out += ']';
		break;
	case Json::Object:
		out += '{';
		for (auto& [key, entry] : value.ObjectValue) {
			if (!first) {
				out += ',';
			}
			first = false;
			WriteString(key, out);
			out += ':';
			WriteJson(entry, out);
		}
		out += '}';
		break;
	}
}

}
