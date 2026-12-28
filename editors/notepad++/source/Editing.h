#ifndef HSLNPP_EDITING_H
#define HSLNPP_EDITING_H

#include "Npp.h"
#include <string>

constexpr const char* SNIPPET_MARK = " (snippet)";

namespace editing {
void Insert(HWND view, const std::string& snippet, LRESULT start);
void CharacterAdded(HWND view, int character, bool brackets, bool indent);
void Settle(); // Fixes the indentation after Notepad++ has changed it
bool HandleMessage(HWND view, UINT message, WPARAM wParam, bool brackets); // Returns true if Scintilla shouldn't get it
void Reset();
}

#endif /* HSLNPP_EDITING_H */
