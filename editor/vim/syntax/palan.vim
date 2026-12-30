" Vim syntax file
" Language: Palan

if exists('b:current_syntax')
    finish
endif

syn keyword palanDeclaration    func type enum opaque union const global syscall
syn keyword palanInclude        library export cexport import cinclude from
syn keyword palanConditional    if else
syn keyword palanRepeat         while for in
" A name anywhere else.
syn match   palanRepeat         "\<pack\ze\s\+for\>"
syn keyword palanStatement      return break continue release
syn keyword palanOperatorWord   as is sizeof
syn match   palanDirective      "#\%(allow\|unsafe\|strict\)\>"

syn keyword palanType           int8 int16 int32 int64 uint8 uint16 uint32 uint64
syn keyword palanType           flo32 flo64 flo80 bool void
syn keyword palanType           simd_mask8 simd_mask32 simd_mask64 simd_uint8 simd_int32 simd_uint32 simd_int64 simd_uint64 simd_flo32 simd_flo64
syn keyword palanBoolean        true false
syn keyword palanConstant       null

" The later match wins: the floats follow the integers so '1.5' is not taken as '1'.
syn match   palanNumber         "\<\d\+u\=\>"
syn match   palanNumber         "\<0[xX]\x\+u\=\>"
syn match   palanFloat          "\<\d\+\.\d\+\%([eE][+-]\=\d\+\)\=\>"
syn match   palanFloat          "\<\d\+[eE][+-]\=\d\+\>"

syn match   palanEscape         contained "\\\%(u{\x\+}\|x\x\x\|.\)"
syn region  palanString         start=+"+ skip=+\\\\\|\\"+ end=+"+ contains=palanEscape
syn match   palanCharacter      "'\%(\\\%(u{\x\+}\|x\x\x\|.\)\|[^\\']\)\+'" contains=palanEscape

syn match   palanOperator       "->>\=\|<<=\|<<<\|>>>\|@!\|[-+*/%<>=!&|^~@$?:.]"
syn match   palanDelimiter      "[{}()[\],;]"

" After the operators, which would take its '<' and '>'.
syn match   palanIncludeFile    "\%(\<\%(cinclude\|import\)\s\+\)\@<=<[^>]*>"

syn keyword palanTodo           contained TODO FIXME XXX
syn region  palanComment        start="//" end="$" contains=palanTodo,@Spell

syn region  palanBlock          start="{" end="}" transparent fold

hi def link palanDeclaration    Keyword
hi def link palanInclude        Include
hi def link palanConditional    Conditional
hi def link palanRepeat         Repeat
hi def link palanStatement      Statement
hi def link palanOperatorWord   Keyword
hi def link palanDirective      PreProc
hi def link palanType           Type
hi def link palanBoolean        Boolean
hi def link palanConstant       Constant
hi def link palanNumber         Number
hi def link palanFloat          Float
hi def link palanEscape         SpecialChar
hi def link palanString         String
hi def link palanCharacter      Character
hi def link palanIncludeFile    String
hi def link palanOperator       Operator
hi def link palanDelimiter      Delimiter
hi def link palanTodo           Todo
hi def link palanComment        Comment

let b:current_syntax = 'palan'
