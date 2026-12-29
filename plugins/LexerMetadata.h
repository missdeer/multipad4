#pragma once
struct MultiPadLexerMetadata
{
    int iLexer;
    unsigned lexerAttr;
    unsigned commentStyleMarker, escapeCharacterStyle, operatorStyle, operatorStyle2;
    unsigned stringStyleFirst, stringStyleLast;
};
