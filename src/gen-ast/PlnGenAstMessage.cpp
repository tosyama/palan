/// Message management definisions.
///
/// Manage output message descripitons.
///
/// @file PlnGenAstMessage.cpp
/// @copyright 2024-2026 YAMAGUCHI Toshinobu

#include "PlnGenAstMessage.h"
#include "../common/PlnVersion.h"
#include <boost/assert.hpp>

string PlnGenAstMessage::getMessage(PlnMessageCode msg_code, string arg1, string arg2)
{
	switch (msg_code) {
		case M_Help:
			return
				"Usage: palan-gen-ast [options] <path-to-source>...\n"
				"Generate palan AST Json.\n"
				"\n"
				"Options\n"
				" -o, --output=<output-path>   Output AST to file.\n"
				" -i, --indent                 Output AST json with indent.\n"
				" --interface=<output-path>    Also output the module's declarations as an interface.\n"
				" --target=<name>              Specify the target.\n"
				" -v, --version                Display version.\n"
				" -h, --help                   Display help.\n";

		case M_Version:
			return "palan-gen-ast " PALAN_VERSION;

		case E_CouldNotOpenFile:
			BOOST_ASSERT(arg1 != "\x01");
			return "Could not open file '" + arg1 + "'.";

		case E_CouldNotOpenOutputFile:
			BOOST_ASSERT(arg1 != "\x01");
			return "Could not open output file '" + arg1 + "'.";

		case E_InterfaceOnly:
			BOOST_ASSERT(arg1 != "\x01");
			return arg1 + " is accepted only in an interface file (.pai).";

		case E_InterfaceOtherVersion:
			BOOST_ASSERT(arg1 != "\x01");
			return "this interface was built by version " + arg1 + ", not " PALAN_VERSION ".";

		case E_InterfaceNoVersion:
			return "an interface file needs a 'built' statement.";

		case E_InterfaceOtherTarget:
			BOOST_ASSERT(arg1 != "\x01");
			return "this interface is for the target " + arg1 + ", not the one being built for.";

		case E_InterfaceNoTarget:
			return "an interface file needs a 'target' statement.";

		case E_NestedCIncludeExport:
			return "an 'export' clause is accepted only on a top-level cinclude.";

		case E_NestedImportExport:
			return "'export import' is accepted only at the top level.";

		case E_NestedConstExport:
			return "'export const' is accepted only at the top level.";

		case E_ExportImportAlias:
			return "'export import' cannot take an alias: the alias is a name of this file only.";

		case E_UnexpectedString:
			BOOST_ASSERT(arg1 != "\x01");
			return "syntax error, unexpected string after '" + arg1 + "'.";

		case E_MissingSemicolon:
			return "missing ';'.";

		case E_LibpathInInterface:
			return "an interface file cannot hold 'libpath'; the program's libpaths find what it imports.";

		case E_BadLibraryImport:
			BOOST_ASSERT(arg1 != "\x01");
			return "'<" + arg1 + ">' does not name a library module, which is written <package/module>, without '.'.";

		case E_NoInputFile:
			return "palan-gen-ast: no input file";

		case E_UnsupportedTarget:
			BOOST_ASSERT(arg1 != "\x01");
			return "palan-gen-ast: unsupported target '" + arg1 + "'";

		case E_C2AstFailed:
			BOOST_ASSERT(arg1 != "\x01");
			return "Failed to read C header '" + arg1 + "'.";

		case E_ExpectedLinkKeyword:
			BOOST_ASSERT(arg1 != "\x01");
			return "Expected 'link' keyword, but found '" + arg1 + "'.";

		case E_UnexpectedChar:
			BOOST_ASSERT(arg1 != "\x01");
			return "Unexpected character '" + arg1 + "'.";

		case E_InvalidCharLiteral:
			BOOST_ASSERT(arg1 != "\x01");
			return "Invalid character literal " + arg1 + ".";

		case E_InvalidNumberLiteral:
			BOOST_ASSERT(arg1 != "\x01");
			return "Invalid number literal '" + arg1 + "'.";
		case E_HexLiteralTooLarge:
			return "Hexadecimal literal '" + arg1 + "' does not fit in 64 bits.";

		case E_VariadicNotLast:
			return "a variadic parameter ('[...]T') must be the last parameter.";

		case E_UnknownFieldMarker:
			BOOST_ASSERT(arg1 != "\x01");
			return "Expected 'private' or 'readonly' before the field's type, but found '" + arg1 + "'.";

		case E_SyscallNamedReturn:
			return "a syscall must declare its return with '-> type'; named and multiple "
			       "return values are not supported.";

		case E_ForElemNoMode:
			BOOST_ASSERT(arg1 != "\x01");
			return "The loop variable '" + arg1 + "' needs 'copy', '@' or '@!': 'copy " + arg1
			       + "' copies each element, '@" + arg1 + "'/'@!" + arg1 + "' is the element itself.";

		case E_ExpectedCopyKeyword:
			BOOST_ASSERT(arg1 != "\x01");
			return "Expected 'copy', '@' or '@!' before the loop variable, but found '" + arg1 + "'.";

		case E_ExpectedPackKeyword:
			BOOST_ASSERT(arg1 != "\x01");
			return "Expected 'pack' or nothing before 'for', but found '" + arg1 + "'.";

		case E_ForSeveralNotPack:
			return "Only a 'pack for' goes over several arrays at once.";

		case E_ForIndexNotFirst:
			BOOST_ASSERT(arg1 != "\x01");
			return "The index '" + arg1 + "' is written after the first variable, as it is the same for all the arrays: "
			       "'pack for copy a, " + arg1 + " in x, copy b in y'.";

		case E_ForCountNoStart:
			BOOST_ASSERT(arg2 != "\x01");
			return "A loop counting down needs its start: 'for " + arg1 + " = start " + arg2 + " bound'.";

		case E_ForCountNoCompare:
			BOOST_ASSERT(arg1 != "\x01");
			return "Expected a comparison '<', '<=', '>' or '>=' after 'for " + arg1
			       + " = start', as in 'for " + arg1 + " = 1 <= n'.";

		case E_CharLitSeveralCodePoints:
			BOOST_ASSERT(arg1 != "\x01");
			return "Character literal " + arg1 + " holds more than one code point; write it as a string literal.";

		case E_CharLitInvalidUtf8:
			return "Character literal is not valid UTF-8; write bytes in a string literal with '\\xHH'.";

		case E_InvalidCodePointEscape:
			BOOST_ASSERT(arg1 != "\x01");
			return "Invalid code point escape '" + arg1 + "': '\\u{X}' takes 1 to 6 hex digits, "
			       "up to 10FFFF and not a surrogate (D800 to DFFF).";

		case E_DerivedCompareFunc:
			BOOST_ASSERT(arg1 != "\x01");
			BOOST_ASSERT(arg2 != "\x01");
			return "'" + arg1 + "' cannot be defined: it is derived from '" + arg2 + "'.";

		case E_ReceiveFromNonCall:
			return "several values are received only from a call.";

		case E_StepTarget:
			BOOST_ASSERT(arg1 != "\x01");
			return "'" + arg1 + "' takes a variable, an element or a field.";

		case E_ReceiveTarget:
			return "a received value is stored only into a variable, an element or a field.";

		case E_ChainAfterReceive:
			return "values received into several targets cannot be passed on with '->' or '->>'.";

		case E_ConversionAsStoreLoc:
			BOOST_ASSERT(arg1 != "\x01");
			return "'" + arg1 + "(...)' is a conversion, which cannot follow '@', '@!', '->' or '->>'.";

		case E_FrameParamOrRet:
			return "'$' places a local variable in the stack frame; a parameter or return value cannot have it.";

		case E_DictKeyTypeNotEmpty:
			return "a dictionary type is written '[\"\"]T': its key is a C string, which has no type name to write.";

		case E_MisplacedGuaranteed:
			return "'&' marks an owned struct, array or union, or a borrow written '@&T', and cannot be written with '$', before '@' or '@!', or twice.";

		case E_MisplacedStrict:
			return "'#strict' is written once, as the first thing in the file.";

		case E_UntypedExportGlobal:
			BOOST_ASSERT(arg1 != "\x01");
			return "The exported global '" + arg1 + "' needs its type written: other modules read its type from its declaration.";

		case E_ExpectedIsBinding:
			BOOST_ASSERT(arg1 != "\x01");
			BOOST_ASSERT(arg2 != "\x01");
			return "Expected 'copy', '@' or '@!' before '" + arg1 + "', but found '" + arg2 + "'.";

		default:
			BOOST_ASSERT(false);
	}
}

string PlnGenAstMessage::locatedError(const string& file, int line, int column, const string& msg)
{
	return file + ":" + std::to_string(line) + ":" + std::to_string(column) + ": error: " + msg;
}
