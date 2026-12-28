#ifndef LSP_SCRIPTCHECKER_H
#define LSP_SCRIPTCHECKER_H

#include <HSL/Compiler.h>
#include <LanguageServer/Service.h>
#include <memory>

namespace lsp {

class ScriptChecker {
public:
	explicit ScriptChecker(const Constants& constants);
	~ScriptChecker();
	std::vector<hsl::CompilerDiagnostic> Check(const std::string& source, bool warnings);

private:
	std::unique_ptr<hsl::ScriptManager> ManagerPtr;
	Constants StandardConstants;
	int Checks = 0;
	void Start();
};

}

#endif /* LSP_SCRIPTCHECKER_H */
