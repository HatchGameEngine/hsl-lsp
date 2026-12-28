#ifndef LSP_JSON_H
#define LSP_JSON_H

#include <cstdlib>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lsp {

struct Json {
	enum Type {
		Null,
		Bool,
		Number,
		String,
		Array,
		Object
	} ValueType = Null;
	bool BoolValue = false;
	std::string StringValue; // Also a number's text
	std::vector<Json> ArrayValue;
	std::vector<std::pair<std::string, Json>> ObjectValue;

	const Json* Get(std::string_view key) const {
		for (auto& [name, value] : ObjectValue) {
			if (name == key) {
				return &value;
			}
		}
		return nullptr;
	}
	void Set(std::string key, Json value) {
		ObjectValue.emplace_back(std::move(key), std::move(value));
	}
	// An entry further in, or null
	const Json* GetPath(std::initializer_list<std::string_view> keys) const {
		const Json* current = this;
		for (auto key : keys) {
			if (!current || !(current = current->Get(key))) {
				return nullptr;
			}
		}
		return current;
	}
	long long GetNumber(std::string_view key, long long otherwise = 0) const {
		const Json* value = Get(key);
		return value && value->ValueType == Number ? strtoll(value->StringValue.c_str(), nullptr, 10) : otherwise;
	}
	std::string GetText(std::string_view key) const {
		const Json* value = Get(key);
		return value && (value->ValueType == String || value->ValueType == Number) ? value->StringValue : "";
	}
	bool IsTruthy(std::string_view key) const {
		const Json* value = Get(key);
		return value &&
			(value->ValueType == Bool            ? value->BoolValue
					: value->ValueType == String ? !value->StringValue.empty()
												 : value->ValueType != Null);
	}
};

inline Json CreateString(std::string text) {
	Json value;
	value.ValueType = Json::String;
	value.StringValue = std::move(text);
	return value;
}
inline Json CreateNumber(long long number) {
	Json value;
	value.ValueType = Json::Number;
	value.StringValue = std::to_string(number);
	return value;
}
inline Json CreateBool(bool boolean) {
	Json value;
	value.ValueType = Json::Bool;
	value.BoolValue = boolean;
	return value;
}
inline Json CreateArray(std::vector<Json> items = {}) {
	Json value;
	value.ValueType = Json::Array;
	value.ArrayValue = std::move(items);
	return value;
}
inline Json CreateObject(std::vector<std::pair<std::string, Json>> entries = {}) {
	Json value;
	value.ValueType = Json::Object;
	value.ObjectValue = std::move(entries);
	return value;
}
void WriteJson(const Json& value, std::string& out);

class JsonReader {
public:
	explicit JsonReader(std::string_view source) : Source(source) {}
	Json Read() {
		Json value = ReadValue(0);
		SkipSpaces();
		if (Index != Source.size()) {
			Fail();
		}
		return value;
	}

private:
	std::string_view Source;
	size_t Index = 0;
	[[noreturn]] void Fail() const {
		throw std::runtime_error("Invalid JSON at byte " + std::to_string(Index));
	}
	void SkipSpaces() {
		while (Index < Source.size() && (Source[Index] == ' ' || Source[Index] == '\n' || Source[Index] == '\r' || Source[Index] == '\t')) {
			Index++;
		}
	}
	bool TakeCharacter(char character) {
		SkipSpaces();
		if (Index < Source.size() && Source[Index] == character) {
			Index++;
			return true;
		}
		return false;
	}
	void NeedCharacter(char character) {
		if (!TakeCharacter(character)) {
			Fail();
		}
	}
	bool TakeWord(std::string_view word) {
		if (Source.substr(Index, word.size()) != word) {
			return false;
		}
		Index += word.size();
		return true;
	}
	unsigned ReadHex() {
		unsigned code = 0;
		for (int index = 0; index < 4; index++, Index++) {
			if (Index >= Source.size()) {
				Fail();
			}
			const char character = Source[Index];
			if (character >= '0' && character <= '9') {
				code = code * 16 + (character - '0');
			}
			else if ((character | 32) >= 'a' && (character | 32) <= 'f') {
				code = code * 16 + ((character | 32) - 'a' + 10);
			}
			else {
				Fail();
			}
		}
		return code;
	}
	std::string ReadString() {
		NeedCharacter('"');
		std::string out;
		for (;;) {
			if (Index >= Source.size()) {
				Fail();
			}
			char character = Source[Index++];
			if (character == '"') {
				return out;
			}
			if (character != '\\') {
				out += character;
				continue;
			}
			if (Index >= Source.size()) {
				Fail();
			}
			character = Source[Index++];
			switch (character) {
			case 'n':
				out += '\n';
				break;
			case 't':
				out += '\t';
				break;
			case 'r':
				out += '\r';
				break;
			case 'b':
				out += '\b';
				break;
			case 'f':
				out += '\f';
				break;
			case 'u': {
				unsigned code = ReadHex();
				if (code >= 0xD800 && code < 0xDC00 && TakeWord("\\u")) {
					code = 0x10000 + ((code - 0xD800) << 10) + (ReadHex() - 0xDC00);
				}
				if (code < 0x80) {
					out += (char)code;
				}
				else if (code < 0x800) {
					out += (char)(0xC0 | code >> 6);
					out += (char)(0x80 | (code & 63));
				}
				else if (code < 0x10000) {
					out += (char)(0xE0 | code >> 12);
					out += (char)(0x80 | (code >> 6 & 63));
					out += (char)(0x80 | (code & 63));
				}
				else {
					out += (char)(0xF0 | code >> 18);
					out += (char)(0x80 | (code >> 12 & 63));
					out += (char)(0x80 | (code >> 6 & 63));
					out += (char)(0x80 | (code & 63));
				}
				break;
			}
			default:
				out += character;
			}
		}
	}
	Json ReadValue(int depth) {
		if (depth > 50) {
			Fail();
		}
		SkipSpaces();
		Json value;
		if (Index >= Source.size()) {
			Fail();
		}
		const char character = Source[Index];
		if (character == '{') {
			Index++;
			value.ValueType = Json::Object;
			if (TakeCharacter('}')) {
				return value;
			}
			do {
				SkipSpaces();
				std::string key = ReadString();
				NeedCharacter(':');
				value.ObjectValue.emplace_back(std::move(key), ReadValue(depth + 1));
			} while (TakeCharacter(','));
			NeedCharacter('}');
		}
		else if (character == '[') {
			Index++;
			value.ValueType = Json::Array;
			if (TakeCharacter(']')) {
				return value;
			}
			do {
				value.ArrayValue.push_back(ReadValue(depth + 1));
			} while (TakeCharacter(','));
			NeedCharacter(']');
		}
		else if (character == '"') {
			value.ValueType = Json::String;
			value.StringValue = ReadString();
		}
		else if (TakeWord("true")) {
			value.ValueType = Json::Bool;
			value.BoolValue = true;
		}
		else if (TakeWord("false")) {
			value.ValueType = Json::Bool;
		}
		else if (TakeWord("null")) {
		}
		else {
			const size_t start = Index;
			while (Index < Source.size() && std::string_view("+-.0123456789eE").find(Source[Index]) != std::string_view::npos) {
				Index++;
			}
			if (Index == start) {
				Fail();
			}
			value.ValueType = Json::Number;
			value.StringValue = Source.substr(start, Index - start);
		}
		return value;
	}
};

}

#endif /* LSP_JSON_H */
