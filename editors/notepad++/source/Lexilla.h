#pragma once
#include <cstddef>

// Scintilla's lexer interface (ILexer5)
// These need to stay in this order

class IDocument {
public:
	virtual int Version() const = 0;
	virtual void SetErrorStatus(int status) = 0;
	virtual ptrdiff_t Length() const = 0;
	virtual void GetCharRange(char* buffer, ptrdiff_t position, ptrdiff_t length) const = 0;
	virtual char StyleAt(ptrdiff_t position) const = 0;
	virtual ptrdiff_t LineFromPosition(ptrdiff_t position) const = 0;
	virtual ptrdiff_t LineStart(ptrdiff_t line) const = 0;
	virtual int GetLevel(ptrdiff_t line) const = 0;
	virtual int SetLevel(ptrdiff_t line, int level) = 0;
	virtual int GetLineState(ptrdiff_t line) const = 0;
	virtual int SetLineState(ptrdiff_t line, int state) = 0;
	virtual void StartStyling(ptrdiff_t position) = 0;
	virtual bool SetStyleFor(ptrdiff_t length, char style) = 0;
	virtual bool SetStyles(ptrdiff_t length, const char* styles) = 0;
	virtual void DecorationSetCurrentIndicator(int indicator) = 0;
	virtual void DecorationFillRange(ptrdiff_t position, int value, ptrdiff_t length) = 0;
	virtual void ChangeLexerState(ptrdiff_t start, ptrdiff_t end) = 0;
	virtual int CodePage() const = 0;
	virtual bool IsDBCSLeadByte(char ch) const = 0;
	virtual const char* BufferPointer() = 0;
	virtual int GetLineIndentation(ptrdiff_t line) = 0;
	virtual ptrdiff_t LineEnd(ptrdiff_t line) const = 0;
	virtual ptrdiff_t GetRelativePosition(ptrdiff_t start, ptrdiff_t offset) const = 0;
	virtual int GetCharacterAndWidth(ptrdiff_t position, ptrdiff_t* width) const = 0;
};

class ILexer5 {
public:
	virtual int Version() const = 0;
	virtual void Release() = 0;
	virtual const char* PropertyNames() = 0;
	virtual int PropertyType(const char* name) = 0;
	virtual const char* DescribeProperty(const char* name) = 0;
	virtual ptrdiff_t PropertySet(const char* key, const char* value) = 0;
	virtual const char* DescribeWordListSets() = 0;
	virtual ptrdiff_t WordListSet(int n, const char* words) = 0;
	virtual void Lex(size_t start, ptrdiff_t length, int initialStyle, IDocument* document) = 0;
	virtual void Fold(size_t start, ptrdiff_t length, int initialStyle, IDocument* document) = 0;
	virtual void* PrivateCall(int operation, void* pointer) = 0;
	virtual int LineEndTypesSupported() = 0;
	virtual int AllocateSubStyles(int base, int count) = 0;
	virtual int SubStylesStart(int base) = 0;
	virtual int SubStylesLength(int base) = 0;
	virtual int StyleFromSubStyle(int subStyle) = 0;
	virtual int PrimaryStyleFromStyle(int style) = 0;
	virtual void FreeSubStyles() = 0;
	virtual void SetIdentifiers(int style, const char* identifiers) = 0;
	virtual int DistanceToSecondaryStyles() = 0;
	virtual const char* GetSubStyleBases() = 0;
	virtual int NamedStyles() = 0;
	virtual const char* NameOfStyle(int style) = 0;
	virtual const char* TagsOfStyle(int style) = 0;
	virtual const char* DescriptionOfStyle(int style) = 0;
	virtual const char* GetName() = 0;
	virtual int GetIdentifier() = 0;
	virtual const char* PropertyGet(const char* key) = 0;
};
