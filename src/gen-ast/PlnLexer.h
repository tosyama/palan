/// Palan Lexer
/// 
/// @file PlnLexer.h
/// @copyright 2024-2026 YAMAGUCHI Toshinobu

#ifndef FLEX_SCANNER
	#include <FlexLexer.h>
#endif

class PlnLexer : public yyFlexLexer {
	std::ifstream inStream;
public:
	std::string inputFile;
	int tokenCount = 0;
	int semicolonBefore = 0;	// the token number to insert ';' before; 0: none
	palan::position prevEnd;

	PlnLexer(const std::string& input_file);
	int yylex(
		palan::PlnParser::value_type& yylval,
		palan::PlnParser::location_type& location
	);
};

