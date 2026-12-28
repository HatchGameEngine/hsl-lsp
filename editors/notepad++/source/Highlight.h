#ifndef HSLNPP_HIGHLIGHT_H
#define HSLNPP_HIGHLIGHT_H

#include <string>

enum Style {
	S_DEFAULT,
	S_COMMENT,
	S_LINECOMMENT,
	S_NUMBER,
	S_STRING,
	S_ESCAPE,
	S_BADESCAPE,
	S_CONTROL,
	S_DECLARATION,
	S_LITERAL,
	S_CLASS,
	S_FUNCTION,
	S_CONSTANT,
	S_PROPERTY,
	S_OPERATOR,
	S_COUNT
};

class ILexer5;
ILexer5* CreateLexer();
std::string StyleConfiguration(bool dark); // The XML data Notepad++ reads the colors from

#endif /* HSLNPP_HIGHLIGHT_H */
