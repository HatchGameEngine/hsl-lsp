#include <LanguageServer/ScriptChecker.h>
#include <HSL/ScriptManager.h>
#include <HSL/Exceptions/CompilerErrorException.h>

namespace lsp {

ScriptChecker::ScriptChecker(const Constants& constants) : StandardConstants(constants) {
	Start();
}
ScriptChecker::~ScriptChecker() = default;

void ScriptChecker::Start() {
	ManagerPtr = std::make_unique<hsl::ScriptManager>();
	// The real values aren't known via the API, so we make up a different one for each constant
	// If any *were* 0 here, the compiler would wrongly warn about dividing by zero
	int value = 1000;
	for (auto& [name, type] : StandardConstants) {
		value += 7;
		hsl::VMValue constant{};
		if (type == 'd') {
			constant.Type = hsl::VAL_DECIMAL;
			constant.as.Value.Decimal = value + 0.5f;
		}
		else {
			constant.Type = hsl::VAL_INTEGER;
			constant.as.Value.Integer = value;
		}
		ManagerPtr->Constants->Put(name.c_str(), constant);
	}
	hsl::Compiler::GetStandardConstants(ManagerPtr.get());
}
std::vector<hsl::CompilerDiagnostic> ScriptChecker::Check(const std::string& source, bool warnings) {
	// The compiler's objects are only freed along with its manager
	if (++Checks % 100 == 0) {
		Start();
	}
	std::vector<hsl::CompilerDiagnostic> found;
	hsl::Compiler::Diagnostics = &found;
	hsl::Compiler::PrepareCompiling();
	{
		hsl::Compiler compiler(ManagerPtr.get());
		compiler.CurrentSettings = hsl::Compiler::Settings;
		compiler.CurrentSettings.ShowWarnings = warnings;
		compiler.Type = hsl::FUNCTIONTYPE_TOPLEVEL;
		compiler.Initialize();
		compiler.SetupLocals();
		try {
			compiler.Compile(nullptr, source.c_str(), nullptr);
		}
		catch (const hsl::CompilerErrorException&) {
		} // It's in the list
	}
	hsl::Compiler::FinishCompiling();
	hsl::Compiler::Diagnostics = nullptr;
	return found;
}

}
