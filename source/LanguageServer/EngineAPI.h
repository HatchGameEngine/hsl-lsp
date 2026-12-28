#ifndef LSP_ENGINEAPI_H
#define LSP_ENGINEAPI_H

#include <string>

// Makes the API data from documentation comments in the engine's source

namespace lsp {

struct EngineAPI {
	std::string Text;
	int ItemCount = 0, ConstantCount = 0;
};
EngineAPI ReadEngine(const std::string& folder);

}

#endif /* LSP_ENGINEAPI_H */
