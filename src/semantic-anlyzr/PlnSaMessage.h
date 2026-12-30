/// SA Message Management.
///
/// Manage output message descriptions class.
///
/// @file PlnSaMessage.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
using std::string;

enum PlnSaMessageCode {
	M_Help,
	M_Version,
	E_DuplicateVarDecl,		// arg1: variable name
	E_DuplicateFuncDef,		// arg1: function name
	E_IncompatibleTypeCast,	// arg1: from type, arg2: to type
	E_UndefinedFunction,	// arg1: function name
	E_InvalidNarrowingConv,	// arg1: source type name, arg2: target type name
	E_NarrowArithConv,	// arg1: the type the expression is computed in, arg2: target type name
	E_ExportInBlock,		// arg1: function name
	E_ExportInFunction,		// arg1: function name
	E_UndefinedVariable,	// arg1: variable name
	E_ReturnOutsideFunction,
	E_NamedRetBareReturn,
	E_SingleRetOneExpr,
	E_VoidBareReturn,
	E_MissingReturn,	// arg1: function name
	E_VoidCallUsedAsValue,
	E_TupleUndefinedFunction,	// arg1: function name
	E_TupleNeedsMultiRet,		// arg1: function name
	E_TupleVarCountMismatch,	// arg1: function name
	E_ImportFileNotFound,		// arg1: file path
	E_NoInputFile,
	E_InternalError,			// arg1: error code
	E_BreakOutsideLoop,
	E_ContinueOutsideLoop,
	E_FloatModulo,
	E_ArraySizeNotInteger,
	E_ArrayIndexNotInteger,
	E_NotArrayType,
	E_UnsizedArrVarDecl,
	E_LogicalOpNotInteger,
	E_EmbeddedArrUnsizedInner,		// []$[]T: no row length to locate the rows by
	E_EmbeddedArrInnerSizeMismatch,	// arg1: expected inner-size, arg2: actual
	E_AmbiguousCall,			// arg1: function name
	E_UnknownAlias,				// arg1: alias name
	E_UnqualifiedAliasCall,			// arg1: function name
	E_UnknownType,				// arg1: type name
	E_UnknownField,				// arg1: struct name, arg2: field name
	E_UnsupportedStructFieldType,
	E_RecursiveStruct,			// arg1: struct name, arg2: "struct" or "union"
	E_FieldAccessOnNonStruct,
	E_WriteToImmutablePtrField,
	E_EmbedOwningType,			// arg1: type display name
	E_WriteToReadOnlyArrElem,
	E_ArrFieldSizeNotConstant,	// arg1 (optional): the name that is not a const
	E_ConflictingTypedef,			// arg1: typedef name
	E_ConstNotCompileTimeValue,		// arg1: const name
	E_AddrOfNotLocalVar,			// arg1: variable name
	E_AddrOfNotPrimitive,			// arg1: variable or field name
	E_WriteThroughReadOnlyPtr,
	E_PtrMutabilityUpgrade,
	E_AssignToWholeStructElem,
	E_AddrOfNotAddressable,
	E_ReadOnlyPtrToNonConstCParam,		// arg1: C function name, arg2: parameter name
	E_AddrOfNotPrimitiveElem,
	E_BitwiseOpNotInteger,
	E_IncompleteStructType,		// arg1: struct name, arg2: incomplete reason ("unsupported-field" or "forward-declared")
	E_UnsupportedCFuncSignature,	// arg1: C function name, arg2: unsupported type display name
	E_GlobalNotWritable,		// arg1: variable name
	E_GlobalNotReplaceable,		// arg1: variable name
	E_UnsupportedCGlobalType,		// arg1: C global variable name, arg2: unsupported type display name
	E_ArithOpNotNumeric,
	E_StructInitNotSupported,	// arg1: struct type name
	E_IncompatibleTypes,		// arg1: from type display name, arg2: to type display name
	E_FuncNotValue,		// arg1: function name, arg2: the reason
	E_FuncPtrMutable,
	E_FuncPtrSigType,	// arg1: type display name
	E_KeepOutsideCast,
	E_CallNonFuncPtr,	// arg1: type display name
	E_AmbiguousFuncPtrCall,	// arg1: the name called
	E_DerefVoidPointer,		// no args
	E_InvalidLinkLibName,		// arg1: the library name as written
	E_LinkObjNotFound,			// arg1: the object file's absolute path
	E_SyscallNumberNotConstant,	// arg1: syscall name
	E_SyscallNumberOutOfRange,	// arg1: syscall name, arg2: the number as written
	E_SyscallTooManyParams,		// arg1: syscall name, arg2: parameter count
	E_SyscallUnsupportedParamType,	// arg1: syscall name, arg2: unsupported type display name
	E_VarTypeInferenceNotImpl,	// arg1: variable name
	E_UntypedVarNoInit,	// arg1: variable name
	E_VarTypeNotInferred,	// arg1: variable name
	E_UntypedVarRedeclared,	// arg1: variable name
	E_StmtNotImplemented,
	E_ExprNotImplemented,
	E_ParamNotImplemented,
	E_RetNotImplemented,
	E_IntLiteralOutOfRange,	// arg1: the literal as written, arg2: adopted type display name
	E_WideCharLitNarrowType,	// arg1: code point (U+XXXX), arg2: type display name
	E_ArrLitContext,
	E_ArrLitCountMismatch,	// arg1: variable name, arg2: declared size, arg3: literal element count
	E_ArrLitSizeNotConst,	// arg1: variable name
	E_StrLitTooLong,	// arg1: array name, arg2: array size, arg3: string's byte count
	E_ArrLitDimMismatch,	// arg1: variable name
	E_ArrFillNoLength,	// arg1: variable or field name
	E_UseUnfilled,		// arg1: the field's path
	E_DictArrLit,		// arg1: dictionary name
	E_ArrLitElemType,	// arg1: variable name
	E_ArrLitRowSizeMismatch,	// arg1: variable name, arg2: row size, arg3: the row's element count
	E_ArrBorrowSizeNotConst,
	E_ArrBorrowUnsupportedElem,
	E_EmbedUnderPointer,
	E_ArrBorrowNeedsAddrOf,
	E_ArrBorrowShapeMismatch,	// arg1: expected shape, arg2: actual shape
	E_StructBorrowNeedsAddrOf,
	E_StructLitFieldCount,	// arg1: struct name, arg2: field count, arg3: value count
	E_StructLitDupField,	// arg1: field name
	E_StructLitMissingField,	// arg1: struct name, arg2: field name
	E_StructLitExpected,	// arg1: struct name
	E_DictLitContext,
	E_ArrLitArgType,	// arg1: parameter name, arg2: parameter type
	E_DictLitArgType,	// arg1: parameter name, arg2: parameter type
	E_LitArgCFunc,	// arg1: C function name
	E_CopyShapeMismatch,	// arg1: destination shape, arg2: source shape
	E_AddrOfBorrowed,	// arg1: variable name
	E_EmbedElemNotStruct,	// arg1: element type
	E_NamedRetInitOnStruct,	// arg1: return name
	E_TransferToNonOwnedField,	// arg1: field name
	E_ExpiringStructToBorrow,
	E_ConvertedLiteralToBorrow,	// arg1: type
	E_TransferFromNonOwner,	// arg1: operator
	E_TransferNotArg,
	E_TransferToParam,	// arg1: parameter, arg2: function
	E_TransferCast,
	E_MoveFromReadOnlyView,	// arg1: operator
	E_TakeIntoFrameVar,	// arg1: variable name
	E_TransferToBorrowSlot,
	E_TransferShapeMismatch,	// arg1: destination shape, arg2: source shape
	E_TransferToNonOwnedVar,	// arg1: variable name, arg2: operator
	E_TransferToSelf,	// arg1: variable name
	E_GivenChangedByLaterArg,	// arg1: variable name
	E_UnsizedArrRowSizeNotConst,
	E_ArrElemShapeMismatch,	// arg1: expected shape, arg2: actual shape
	E_ArgCountMismatch,	// arg1: function name, arg2: expected count, arg3: actual count
	E_UnknownEnumerator,	// arg1: enumerator name, arg2: enum type name
	E_UnqualifiedEnumerator,	// arg1: enumerator name, arg2: quoted `Name.X` candidates
	E_DuplicateEnumerator,	// arg1: enumerator name, arg2: enum type name
	E_EnumValueNotConst,	// arg1: enumerator name
	E_EnumValueOutOfRange,	// arg1: enumerator name, arg2: value
	E_DuplicateTypeName,	// arg1: type name
	E_DuplicateConstDecl,	// arg1: const name
	E_CastArgCount,	// arg1: target type name
	E_SizeofArrSizeNotConst,
	E_MethodNeedsMutableFirstParam,	// arg1: function name
	E_UnqualifiedAliasType,	// arg1: type name, arg2: module alias
	E_CircularTypeDecl,	// arg1: type name, arg2: dependency path
	E_InvalidCastTarget,	// arg1: target type name
	E_OwnerViewNeedsPtr,	// arg1: target type name
	E_OwnerViewTargetNeedsPtr,	// arg1: target type name
	E_KeepWithoutSource,	// arg1: source type name
	E_KeepParamCount,	// arg1: cast's parameter count, arg2: source type name, arg3: its parameter count
	E_FuncCastOwnership,	// arg1: source type name, arg2: target type name
	E_StructLitTarget,
	E_ArrLitTarget,	// arg1: variable name
	E_BorrowOfTempEscapes,
	E_UnownedCallResult,
	E_AssignInExpr,
	E_UnsupportedCFieldType,	// arg1: struct name, arg2: field name, arg3: unsupported type display name
	E_PtrInnerPermissionNarrowing,	// arg1: from type display name, arg2: to type display name
	E_ConstExprOverflow,
	E_ConstExprDivByZero,
	E_CMacroFuncLike,	// arg1: macro name, arg2: form Palan cannot translate (optional)
	E_CMacroUnresolvedName,	// arg1: macro name, arg2: name its body uses
	E_CMacroNotConstant,	// arg1: macro name
	E_FrameVarType,	// arg1: type display name
	E_FrameArrSizeNotConst,	// arg1: variable name
	E_ReturnFrameArr,	// arg1: variable name
	E_ReturnOwnBorrow,	// arg1: variable name
	E_KeptOwnBorrow,	// arg1: where it is kept, arg2: variable name
	E_NoMatchingFunc,	// arg1: function name, arg2: argument types, arg3: candidates
	E_FuncNameNeedsType,	// arg1: function name, arg2: candidates
	E_VarrBorrowNeedsAddrOf,
	E_ArrLenNotConst,
	E_ArrLenNeedsAddrOf,
	E_LenNotArray,	// arg1: the value's type display name
	E_VarrBorrowSized,
	E_ArrowBindsTighter,	// arg1: operator
	E_VarrElemSized,
	E_UnsizedVarrElemArr,
	E_ArrLitEmptySize,	// arg1: variable name
	E_SigArrSizeNotConst,
	E_ForRangeNotArray,
	E_AssignToForIndex,	// arg1: variable name
	E_ChangeForRange,	// arg1: the array iterated over
	E_ForIndexNotInteger,	// arg1: type display name
	E_ForIndexTooNarrow,	// arg1: type display name, arg2: the array's length
	E_ForCountNotInteger,	// arg1: type display name
	E_RotateNotInteger,	// arg1: function name, arg2: type display name
	E_ConstUsedBeforeKnown,	// arg1: const name, arg2: the name its value waits for
	E_GlobalNotTopLevel,
	E_GlobalPermitUnknownVar,	// arg1: variable name
	E_GlobalPermitNotFunc,	// arg1: function name
	E_GlobalPermitDuplicate,	// arg1: variable name, arg2: function name
	E_GlobalInitUsesTopVar,	// arg1: variable name, arg2: global name
	E_ExportedGlobalSizeNotConst,	// arg1: variable name
	E_StepNotNumber,	// arg1: operator, arg2: type name
	E_ExportedConstNotKnown,	// arg1: const name, arg2: the name its value waits for
	E_InterfaceAsProgram,	// arg1: file path
	E_OperatorFuncArity,	// arg1: operator, arg2: parameter counts it takes
	E_OperatorFuncNoStruct,	// arg1: operator
	E_OperatorFuncWritableParam,	// arg1: operator, arg2: parameter name
	E_NoOperatorFunc,	// arg1: operator, arg2: operand types
	E_CompareFuncRet,	// arg1: operator
	E_FieldInitNotConst,	// arg1: field name
	E_FieldInitPtrNotNull,	// arg1: field name
	E_ParamDefaultNotConst,	// arg1: parameter name
	E_ParamDefaultNotLast,	// arg1: parameter name
	E_OperatorFuncDefault,	// arg1: operator, arg2: parameter name
	E_VariadicElemType,
	E_VariadicWithDefault,	// arg1: function name
	E_OperatorFuncVariadic,	// arg1: operator
	E_SyscallVariadic,	// arg1: syscall name
	E_AppendFuncFirstParam,
	E_AppendFuncRet,	// arg1: type of the first parameter
	E_AppendNotStruct,	// arg1: left operand type
	E_AppendReadOnly,
	E_AppendLeftOperand,
	E_CopyFuncSig,
	E_CopyFuncPlace,
	E_CopyFuncExported,
	E_ForIterShape,		// arg1: struct type display name
	E_ForIterAmbiguous,	// arg1: struct type display name
	E_ForNextShape,		// arg1: iterator type display name
	E_ForElemForm,		// arg1: the loop variable as written ('@c' or '@!c'), arg2: next's element type
	E_FieldAccessNotExported,	// arg1: "private" or "readonly", arg2: field name
	E_PrivateField,		// arg1: struct type display name, arg2: field name
	E_ReadonlyField,	// arg1: struct type display name, arg2: field name
	E_StructLitHiddenField,	// arg1: struct type display name, arg2: field name, arg3: "private" or "readonly"
	E_StructLitPositionalHidden,	// arg1: struct type display name
	E_StructLitHiddenNoInit,	// arg1: struct type display name, arg2: field name, arg3: "private" or "readonly"
	E_OpaqueContents,	// arg1: contents type display name
	E_OpaqueNeedsLayout,	// arg1: opaque type display name, arg2: what needs the layout
	E_OpaqueField,		// arg1: opaque type display name
	E_OpaqueConvert,	// arg1: opaque type display name
	E_OpaqueConvertMove,
	E_OpaqueHeldCopy,	// arg1: the copied type's display name
	E_ReleaseFuncSig,
	E_ReleaseFuncPlace,
	E_ReleaseFuncDup,	// arg1: opaque type display name
	E_MoveRunSize,		// arg1: destination shape, arg2: source shape
	E_ResizeNotMoved,	// arg1: target type name
	E_UseAfterGiven,	// arg1: variable name
	E_CExportFunc,		// arg1: function name, arg2: what it has
	E_SpreadPlace,
	E_SpreadNotVariadic,	// arg1: function name
	E_SpreadPosition,	// arg1: parameter name, arg2: function name
	E_SpreadNotArray,	// arg1: what the value is, a quoted type name or a phrase
	E_SpreadBorrow,
	E_SpreadUnsized,	// arg1: value type name
	E_SpreadElemMismatch,	// arg1: parameter type, arg2: value type
	E_AddrOfBitField,	// arg1: field name
	E_BitFieldLiteralOutOfRange,	// arg1: the literal as written, arg2: field name, arg3: width
	E_DictBorrowNeedsAddrOf,
	E_StructLitStringKey,	// arg1: struct name
	E_ForDictKeyTyped,
	E_ExprStmtNotCall,
	E_DictLitKeyNotConst,	// arg1: name
	E_DictLitDupKey,	// arg1: the key as written in sa.json
	E_DuplicateVariant,	// arg1: variant name, arg2: union type name
	E_VariantWithoutContents,	// arg1: variant name, arg2: union type name
	E_UnknownVariant,	// arg1: variant name, arg2: union type name
	E_VariantNeedsValue,	// arg1: the variant as written (U.v)
	E_VariantTakesNoValue,	// arg1: the variant as written (U.v)
	E_IsNotUnion,	// arg1: type display name
	E_IsBindingPlace,	// arg1: the variable bound
	E_ChangeTestedUnion,	// arg1: the union tested
	E_IsArmRepeated,	// arg1: variant name
	E_IsArmMissing,	// arg1: the variants not handled, quoted and comma-separated, arg2: union type name
	E_IsElseUnreachable,	// arg1: union type name
	E_UnionLitNoConversion,	// arg1: "[..]" or "{..}", arg2: union type name
	E_SubscriptFuncSig,
	E_PutFuncSig,
	E_GuaranteedNotOwned,	// arg1: type display name
	E_GuaranteedCastTarget,	// arg1: type display name
	E_GuaranteedLeftEmpty,	// arg1: path given away
	E_GuaranteedMaybeGiven,	// arg1: path given away
	E_UnknownWarningKind,	// arg1: kind written in '#allow'
	E_RetParamVariadic,	// arg1: parameter name
	E_RetParamBareReturn,	// arg1: parameter name
	E_RetParamGiven,	// arg1: parameter name
	E_RetParamRebound,	// arg1: parameter name
	E_UseAfterFreed,	// arg1: the borrow used, arg2: the variable freed, or "" for a temporary
	E_UseAfterChanged,	// arg1: the borrow used, arg2: the variable changed
	E_ForRangeChanged,	// arg1: the range, arg2: the variable changed
	W_MaybeGivenElem,	// arg1: path given away
	W_MaybeEmptyGuarantee,	// arg1: '&' type display name
	W_MaybeEmptyLent,	// arg1: path lent
	W_AliasedArg,	// arg1: the argument lent '@!', arg2: the argument from inside it
	W_MaybeFreed,	// arg1: the borrow used, arg2: the variable freed, or "" for a temporary
	W_MaybeChanged,	// arg1: the borrow used, arg2: the variable changed
	W_MaybeForRangeChanged,	// arg1: the range, arg2: the variable changed
	E_ForKeysNotDict,	// arg1: the range's type display name
	W_LeftEmptyAtCall,	// arg1: path given away at or below a global
	W_LeftEmpty,	// arg1: path given away below a borrow parameter
	W_LeftEmptyAtEnd,	// arg1: path given away at or below a global
	E_NullToGuaranteedBorrow,	// arg1: '@&' type display name
	E_GuaranteedBorrowNoInit,	// arg1: variable name, arg2: the '@&' type it holds
	E_ResizeGuaranteedBorrow,	// arg1: the array's name, arg2: the '@&' type its elements hold
	E_CFreesOwner,	// arg1: C function name, arg2: the owner given, quoted
	E_CFreesPalanStorage,	// arg1: C function name, arg2: the argument, quoted or described, arg3: the variable, or "" for a temporary
	W_MaybeNotC,	// arg1: C function name, arg2: the argument, quoted or described
	E_UnionLitOneVariant,	// arg1: union name
	E_SliceOfUnsized,	// the part's end left out of a '@[]T', which has no length
	E_SliceNeedsLength,	// arg1: the argument's type display name
	E_SliceNotOuter,
	E_PackForReadBorrow,	// arg1: loop variable name
	E_PackForRange,	// arg1: the range's type display name
	E_PackForNested,
	E_PackForWidths,	// arg1, arg2: the bytes of the first array's elements, and of this one's
	E_PackForLengths,	// arg1, arg2: the length of the first array, and of this one
	E_SelectNoPack,
	E_AllPosNotMask,
	E_AllPosPlace,
	E_PackUse,	// arg1: the pack's name, arg2: its type
	E_PackValueUse,		// arg1: the pack's type
	E_PackElemDiffers,	// arg1: what takes it, arg2: the type taken, arg3: the type given
	E_PackVarNoInit,	// arg1: name, arg2: type
	E_PackOpType,		// arg1: the operator or the built-in function, arg2: the pack's type
	E_MaskUse,	// arg1: the mask's type
	E_MaskWithOther,	// arg1: '&&', '||' or '!', arg2: the mask's type
	E_MaskWidthDiffers,	// arg1: what takes it, arg2: the type taken, arg3: the type given
	E_MaskOfWhole,
	E_MaskVarNoInit,	// arg1: variable name, arg2: its type
	E_MaskVarNotMask,	// arg1: variable name, arg2: its type
	E_SimdTypePlace,	// arg1: type name
	E_PackRangesNotConst,	// arg1: built-in function name
	E_PackRangesCount,	// arg1: built-in function name, arg2: the constant's bytes
	E_PackRangeOrder,	// arg1: built-in function name, arg2: the pair, from 1, arg3: its two bytes
};

class PlnSaMessage
{
public:
	// A default argument is built at each call, and its exception path is counted here.
	static string getMessage(PlnSaMessageCode msg_code, // LCOV_EXCL_BR_LINE
	                         string arg1="\x01", string arg2="\x01", // LCOV_EXCL_BR_LINE
	                         string arg3="\x01"); // LCOV_EXCL_BR_LINE
	// The program-wide name of a Palan struct/enum; seq is a block's order, 0
	// at the top level. A message shows it as written.
	static string typeIdentity(const string& moduleId, int seq, const string& name);
	static string writtenTypeName(const string& typeName);
private:
	static string format(PlnSaMessageCode msg_code, string arg1, string arg2, string arg3);
};
