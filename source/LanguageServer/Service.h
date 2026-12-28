#ifndef LSP_SERVICE_H
#define LSP_SERVICE_H

#include <LanguageServer/Symbols.h>
#include <string>
#include <unordered_map>

namespace lsp {

// The constants that the compiler works out and their type (i(nteger) or d(ecimal))
using Constants = std::unordered_map<std::string, char>;

using Items = std::vector<const Item*>;

template <class V>
class OrderedMap {
public:
	V* Find(const std::string& key) {
		auto found = Places.find(key);
		return found == Places.end() ? nullptr : &Entries[found->second].second;
	}
	const V* Find(const std::string& key) const {
		return const_cast<OrderedMap*>(this)->Find(key);
	}
	V& operator[](const std::string& key) {
		auto [place, isNew] = Places.try_emplace(key, Entries.size());
		if (isNew) {
			Entries.emplace_back(key, V());
		}
		return Entries[place->second].second;
	}
	void Clear() {
		Places.clear();
		Entries.clear();
	}
	auto begin() const {
		return Entries.begin();
	}
	auto end() const {
		return Entries.end();
	}

private:
	std::unordered_map<std::string, size_t> Places;
	std::vector<std::pair<std::string, V>> Entries;
};

class Service {
public:
	explicit Service(std::string_view apiJson); // Throws std::runtime_error if it can't be read

	void Update(std::shared_ptr<const File> file);
	void Remove(const std::string& uri);
	const File* GetFile(const std::string& uri) const {
		auto found = Files.Find(uri);
		return found ? found->get() : nullptr;
	}
	const Constants& GetConstants() const {
		return StandardConstants;
	}

	struct Found {
		int Start = 0, End = 0;
		Items ItemList;
		bool Valid = false;
	};
	struct Signature {
		Items ItemList;
		int Argument = 0;
		bool Valid = false;
	};
	Found SymbolsAt(const std::string& uri, int offset);
	Items Complete(const std::string& uri, int offset);
	Signature GetSignature(const std::string& uri, int offset);
	Items Search(const std::string& query) const;
	const std::vector<std::unique_ptr<Item>>& GetEngineItems() const {
		return EngineItems;
	}
	// True for the engine's own classes and namespaces
	bool IsEngineClass(const std::string& name) const;

private:
	using Lists = OrderedMap<Items>;
	std::vector<std::unique_ptr<Item>> EngineItems;
	std::vector<Item> KeywordItems;
	Item GlobalItem;
	Constants StandardConstants;
	Lists GlobalNames; // Names that can be used on their own
	Lists Members; // Full class name to its members
	OrderedMap<std::shared_ptr<const File>> Files;
	Lists Names, ByClass; // Every file's symbols by name and by class
	bool Indexed = false;

	void Lookup();
	void AddGlobal();
	static const Items& GetList(const Lists& lists, const std::string& key);
	Items InstanceMembers(std::string name);
	std::string BaseOf(const std::string& name);
	Items StaticMembers(const std::string& name);
	Items LocalsAt(const File& file, int offset) const;
	Items ResolveName(const File& file, const std::string& name, int offset);
	// These return false when there's no telling
	bool MembersOfType(const std::string& type, Items& out);
	bool MembersOfExpression(const File& file, int i, Items& out, int depth = 0);
	Items AnyMembers();
	Items ResolveToken(const File& file, int i);
};

struct Label {
	std::string Text;
	std::vector<std::pair<int, int>> Spans;
};
Label GetLabel(const Item& item);
std::string GetDocumentation(const Item& item);
bool IsCallable(Kind kind);

}

#endif /* LSP_SERVICE_H */
