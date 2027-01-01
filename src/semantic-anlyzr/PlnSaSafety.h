/// Memory safety checks of palan-sa (SpecAndDesign 3.4, 3.13).
///
/// @file PlnSaSafety.h
/// @copyright 2026 YAMAGUCHI Toshinobu

#pragma once
#include <string>
#include <map>
#include <set>
#include <vector>
#include <optional>
#include <variant>
#include <functional>
#include <nlohmann/json.hpp>
#include "PlnSaMessage.h"

using namespace std;
using json = nlohmann::json;

struct StructDef;
struct ConstVal;

// An expression with its constants folded: the literal it folds to, or the
// expression itself, which it refers to and so must not outlive. Most
// expressions fold to nothing, and copying them at every level of an
// expression made analysis quadratic in its depth.
class FoldedExpr {
	optional<json> lit_;
	const json* expr_ = nullptr;
	FoldedExpr() = default;
public:
	explicit FoldedExpr(const json& expr) : expr_(&expr) {}
	static FoldedExpr literal(json lit) { FoldedExpr f; f.lit_ = move(lit); return f; }
	FoldedExpr(const FoldedExpr&) = delete;
	FoldedExpr& operator=(const FoldedExpr&) = delete;
	FoldedExpr(FoldedExpr&& o) noexcept : lit_(move(o.lit_)), expr_(o.expr_) {}
	const json& operator*() const { return lit_ ? *lit_ : *expr_; }
	const json* operator->() const { return &**this; }
	const json& operator[](const char* key) const { return (**this)[key]; }
	json copy() const { return **this; }
};

// What the checks ask of the analysis.
class PlnSaSafetyQueries {
public:
	virtual const json* findVar(const string& name) const = 0;
	virtual bool isGlobalName(const string& name) const = 0;
	virtual bool isLocalVar(const string& name) const = 0;
	virtual bool isFrameVar(const string& name) const = 0;
	virtual bool isRetParam(const string& name) const = 0;
	// Whether a pointer has been given to the variable's storage.
	virtual bool isEscaped(const string& name) const = 0;
	// A global's type as declared, else as the function sees it; null for no variable.
	virtual const json* globalType(const string& name) const = 0;
	virtual const StructDef* findStructDef(const string& name) const = 0;
	// Changes whenever a struct is defined or redefined.
	virtual size_t structDefsVersion() const = 0;
	// Whether every function a call by the name may mean returns a value marked '&'.
	virtual bool returnsGuaranteed(const string& name) const = 0;
	virtual FoldedExpr foldConstExpr(const json& expr) = 0;
	virtual optional<ConstVal> evalConst(const json& expr) = 0;
	virtual string typeDisplayName(const json& t) const = 0;
	virtual string locPrefix(const json& node, const char* severity = "error") const = 0;
protected:
	~PlnSaSafetyQueries() = default;
};

// A location's place, which the analysis gives with it: a level for the
// location and for each location above it, its root's first. Each holds the
// value type there (`type`, null where it is not known yet) and how it is
// shown; the root, a variable's `name` unless it is no variable, and each
// level below it its `step` in a path. The checks find what they need of a
// location from it and never analyze it, so a location below a part comes
// with its place, or with that of a location above or below it.
class PlnSaSafety {
	PlnSaSafetyQueries& q_;
public:
	explicit PlnSaSafety(PlnSaSafetyQueries& q) : q_(q) {}
	PlnSaSafety(const PlnSaSafety&) = delete;
	PlnSaSafety& operator=(const PlnSaSafety&) = delete;

	// Separates a path's steps; no name or step holds it (a step's JSON escapes it).
	static constexpr char GivenStepSep = '\x1f';
	// The step of an origin path naming an array's values as a whole: what a
	// `for` reads and a `[]T` points to. A change of the array moves them, but no
	// change of an element is one of them.
	static constexpr const char* ValuesStep = "#";
	// The step below a struct whose contents C does not show: what it may hold.
	// It is shown as the struct itself.
	static constexpr const char* UnshownStep = ".";
	// In the types a value reaches: what is not shown, which may be any type.
	static constexpr const char* UnshownReach = "?";
	static string paramStorage(const string& name);
	static string pathVar(const string& path);

	// Which local variables, and which fields and elements under them, have
	// given their value away (`->>`, `>>`, `<<=`), along the statements' flow.
	// A path is a variable's name, then a step per field or index, each after
	// GivenStepSep: ".f", a constant index or key ("[3]", "[\"k\"]"), "[=<index>]"
	// for an index computed from variables not written since, or "[]" for any
	// other, which may be any element, so a record with it is never certain.
	// `since` is the loop entry count when the path was last declared or
	// filled; a use in a loop entered after it reaches that loop's previous
	// iteration. Names are unique among the scopes in effect (declareVar), so a
	// name identifies its variable. `guaranteed`: what was given is marked '&'.
	// Whether a value not given away holds one may not be known: `maybe`, it
	// may be empty; `maybeBelow`, what is below it without '&' may be; and
	// `maybeGuaranteed`, what is below it with '&' may be too, as a writable
	// borrow without the marks was given it. A path without a record takes
	// these from the nearest record above it. `filled`: the flow shows it
	// holds a value (declared, filled, or compared with NULL). `unfilled`: what
	// is given is a field starting null that nothing has filled yet.
	struct GivenState {
		bool given = false; int since = 0; string shown; bool guaranteed = false;
		bool maybe = false, maybeBelow = false, maybeGuaranteed = false, filled = false;
		bool unfilled = false;
	};
	// A storage a borrow may point into: the function's own (a local or an
	// owned parameter, at `path`), the caller's reached through a parameter,
	// a global, a temporary of the statement, one not known, one freed (the
	// function's own at `path`, or a temporary), one changed since (at
	// `path`), which may have moved or freed it, or one a C call gave, which is not Palan's. `maybe`: only a candidate, as
	// a call's result may point into what it was given; `within`: it may point
	// below `path` too.
	// The path of an Own or Param origin is never empty: a variable's, or a parameter's storage.
	struct Origin {
		enum class Kind { Own, Param, Global, Temp, Unknown, Freed, Changed, C } kind; string path; bool maybe = false;
		bool within = false;
		auto operator<=>(const Origin&) const = default;
	};
	// The origins of the borrows a value holds: `whole` for all of them, but for
	// those `below` it, by the path from the value, which it holds instead.
	struct HeldOrigins {
		set<Origin> whole; map<string, set<Origin>> below;
		set<Origin> all() const;
	};
	// What a call's arguments give: by argument, what the borrows it gives may
	// point into; and each argument pointing into storage, with the type
	// pointed to, which a writable one lets the callee store a borrow in.
	struct CallArgOrigins {
		// `paths`: where what it points to is recorded; see pointedPaths.
		struct Pointing { set<Origin> storages; json pointee; bool elements; bool writable; json arg; json borrowType; size_t index;
		                  vector<string> paths; };
		vector<set<Origin>> byArg;
		vector<Pointing> pointing;
		vector<json> places;  // by argument, its place where it is a part
	};
	// An argument pointing into storage, as what a borrow from the call may
	// point into: the types it reaches, and the origins that borrow takes.
	struct BorrowSource { set<string> reach; set<Origin> candidates; };
	// `origins`: by the path of what holds borrows (a borrow, or a struct or
	// array holding them), the origins of those borrows. A record holds for
	// the paths below it in its own storage, but for those below a record of
	// their own, which was stored after it. `originsSince`: the loop entry
	// count when each record was set, as GivenState::since.
	struct GivenFlow {
		map<string, GivenState> paths; bool reachable = true; map<string, set<Origin>> origins;
		map<string, int> originsSince;
	};
	// A use whose check is repeated when its loop ends, with the warnings
	// allowed where it is. `loc` keeps only the use's location, all a message
	// needs: the use may be a whole expression, kept once for each loop.
	// A use reached through a borrow keeps its path as written and what each
	// step of it pointed to then: a later iteration reaches the same place
	// only if they still do.
	struct GivenUse {
		json loc; set<string> allowed;
		string written; vector<set<Origin>> pointees;
		GivenUse(const json& use, set<string> allowed)
			: loc(use.contains("loc") ? json{{"loc", use["loc"]}} : json::object()), allowed(move(allowed)) {} // LCOV_EXCL_BR_LINE
	};
	struct GivenLoop {
		int entry;
		map<string, GivenUse> exposed;  // first use reaching the loop's head, by path
		map<string, GivenUse> exposedWhole;  // the same for a use that lets what is below be seen
		GivenFlow entry_flow, back{{}, false}, exit{{}, false};
		vector<string> steps;       // variables the loop writes before each next iteration
		string forIndex;            // a 'for' index, a different value in each iteration
		// A first use of a borrow reaching the head, with the origins it took from this
		// iteration, which a later one has too.
		// `range`: what a 'for' reads its elements from, at the head of each iteration.
		// `through`: the storage reached through a borrow, as storagePathsOf gives it.
		struct BorrowUse {
			GivenUse use; string shown; set<Origin> fromIteration; bool whole; bool range = false;
			vector<pair<string, bool>> through;
		};
		map<string, BorrowUse> exposedBorrow;
	};
	// A path given away, filled, or lent writable to a call, which may fill
	// what is below it. `maybe`: a fill with a value that may be empty, or a
	// lend after which what is below may be (a write through a borrow to one
	// of several storages).
	struct GivenEvent {
		enum class Kind { Give, Fill, Lend } kind; string path; string shown; bool guaranteed = false;
		bool maybe = false;
	};
	struct GivenPath { string key; string shown; };
	struct GivenTracking {
		GivenFlow flow;
		vector<GivenLoop> loops;
		// Applied when the statement ends: the same statement may be analyzed
		// twice (pending-alias), and the arguments after `x>>` may borrow x.
		vector<GivenEvent> pending;
		// Local variables' types as written and resolved, which alone keep
		// the '&' marks, and what the caller sees when the function returns.
		map<string, json> written;
		vector<string> seenAtExit;
		// What the caller lent, and the globals the function sees: they are
		// taken as filled when the function returns, or the top level ends.
		vector<string> lentAtExit;
		// The globals the function sees, followed as a borrow parameter is.
		set<string> globals;
		// The pointer globals a call may change, which may be empty after it.
		set<string> changedByCalls;
		// Where the caller finds what the function stores: the globals, and
		// what a writable borrow parameter points to, not the parameter itself.
		vector<string> keptAtExit;
		// What declareVar records of a variable about to be declared: whether
		// it, and what is below it, may be empty.
		map<string, pair<bool, bool>> declaredMaybe;
		int seq = 0;
	};

	// Restores what it replaced when it goes out of scope.
	template <class T> class [[nodiscard]] Restore {
		T& at_; T was_;
	public:
		Restore(T& at, T now) : at_(at), was_(exchange(at, move(now))) {}
		~Restore() { at_ = move(was_); }
		Restore(const Restore&) = delete;
		Restore& operator=(const Restore&) = delete;
	};
	class [[nodiscard]] Allowing {
		vector<set<string>>& stack_;
	public:
		explicit Allowing(vector<set<string>>& stack) : stack_(stack) {}
		~Allowing() { stack_.pop_back(); }
		Allowing(const Allowing&) = delete;
		Allowing& operator=(const Allowing&) = delete;
	};
	// What a function's analysis replaces, given back when it ends.
	struct Saved { GivenTracking given; vector<set<string>> allow; };

	// The warnings the statement's `#allow` silences, and with `#unsafe` every
	// error and warning of the checks, until the result goes out of scope.
	Allowing    allowing(const json& stmt);
	// The location is compared with NULL, which is no use of it.
	Restore<string> comparingWithNull(const json& location) { return {notUsePath_, writtenPath(location)}; }
	// The location is only reached through, to an element of it.
	Restore<string> reachingThrough(const json& location) { return {throughPath_, writtenPath(location)}; }

	// The module is `#strict`.
	void        setStrict(bool strict) { strict_ = strict; }
	Saved       enterFunction(const json& funcDef);
	void        leaveFunction(Saved saved);
	// Before a parameter is declared, and after.
	void        noteParam(const string& name, const json& written, const json& vt);
	void        noteParamDeclared(const string& name, const json& vt);
	// Before a named return value is declared; its initializer, if any, is checked here.
	void        noteNamedRet(const json& ret, const json& locNode);
	// Before a variable is declared: its written type, and whether it, and what is below it, may be empty.
	void        noteDeclaring(const string& name, const json& written, bool maybe, bool maybeBelow);
	void        noteDeclared(const string& name);
	// A field of a struct just made that starts null: `steps` from its variable.
	void        noteStartsNull(const vector<string>& steps);
	// Whether the flow shows a variable may hold no value.
	bool        declaredMaybeEmpty(const string& name) const;
	// A variable's initializer, given where `written` is declared.
	void        noteVarInit(const json& written, const json& init, const json& locNode, const json* place = nullptr);
	void        noteScopeEnd(const map<string, json>& vars);
	// Before a global is declared where it is seen: `maybe`, whether it may be empty there.
	void        followGlobal(const string& name, const json& written, bool maybe, bool maybeBelow = true);
	// A C global where the top level or a function first names it or may write it;
	// it is no variable, so it is taken as declared here.
	void        followCGlobal(const string& name, const json& type);

	bool        reachable() const { return given_.flow.reachable; }
	GivenFlow   flow() const { return given_.flow; }
	GivenFlow   takeFlow() { return exchange(given_.flow, {}); }
	void        setFlow(GivenFlow flow) { given_.flow = move(flow); }
	// Where the flow joins another, as after a branch.
	void        joinFlow(const GivenFlow& other) { mergeGivenFlow(given_.flow, other); }
	static GivenFlow unreachableFlow() { return {{}, false}; }
	// After a return, or a call that never returns.
	void        noteReturned() { given_.flow.reachable = false; }
	void        noteBreak();
	void        noteContinue();
	// A 'for' reading the elements of each `loc`, through the temporary `held`.
	struct HeldRange { string held; const json& loc; const json* place; };
	void        enterRangeLoop(const vector<HeldRange>& ranges, vector<string> steps, const string& forIndex, const json& locNode);
	void        leaveRangeLoop(const vector<HeldRange>& ranges);

	void        noteVarWritten(const string& name) { noteVarWritten(given_.flow, name); }
	// A variable filled, by `->>` from `src` or (with no `src`) by the analysis.
	void        noteFilled(const string& name, const json* src = nullptr, const json* locNode = nullptr,
	                       const json* srcPlace = nullptr);
	// Lent writable to a call; `through` when it is a borrow passed on, which lends where it points.
	void        noteLent(const json& lent, bool through, const json* place = nullptr);
	// Who is called, which decides what of the call is followed: a builtin's effects exactly, as a
	// store; a system call's none; `d[k]` reads what it is lent only where its value is used.
	struct CallKind {
		bool builtin = false, syscall = false, subscript = false;
		string retParam;
		string cFrees;  // C's `free` or `realloc`, which frees its first argument
		const json* pushArgs = nullptr;  // `push`'s arguments, as written
		json pushElemType;
	};
	void        noteCall(json& call, const json& locNode, const json& params, const CallArgOrigins& args,
	                     const CallKind& kind);
	void        noteGivenAway(const json& location, const json* place = nullptr)
	{ noteGiven(GivenEvent::Kind::Give, location, place); }
	// What a statement gives away from a location, which a store keeps under its target.
	void        noteGivenFrom(const json& location, const json* place = nullptr)
	{ givenSources_.push_back(storageOriginsAt(location, place)); }

	void        checkNotGiven(const string& path, const json& locNode) { checkNotGiven(path, locNode, nullptr); }
	void        checkPathNotGiven(const json& location, const json* place = nullptr);
	// A location read: checkPathNotGiven, with `filled` checkHolderFilled, and with
	// `freedType` checkNotFreed, sharing what they find of it.
	void        checkLocation(const json& location, const json* place, bool filled, const json* freedType = nullptr,
	                          bool whole = false);
	bool        valueMayBeEmpty(const json& value, const json* place = nullptr);
	void        checkGuaranteedGiven(const json& written, const json& value, const json& locNode, const json* place = nullptr);
	void        noteBorrowRebound(const json& target, const json& value, const json& locNode,
	                              const json* targetPlace = nullptr, const json* valuePlace = nullptr);
	void        checkHolderFilled(const json& location, const json* place = nullptr);
	void        checkFilledAtExit(const json& locNode, PlnSaMessageCode leftEmpty = W_LeftEmpty);
	json        writtenTypeAt(const json& location, const json* place = nullptr) const;
	optional<GivenPath> givenPath(const json& location, bool asStorage = false, const json* place = nullptr);
	// An index's step in a path, and how it is shown.
	string      givenIndexStep(const json& index, string& shown);
	string      rangeShown(const json& range);
	bool        mayHoldBorrow(const json& vt) const;
	static set<Origin> resultOrigins(const json& sa, bool copied = false);
	set<Origin> argOriginsOf(const json& argAst, const json& saArg, const json* place = nullptr);
	void        checkAliasedArgs(const json& locNode, const vector<json>& argAsts, const json& saArgs,
	                             const vector<set<Origin>>& argOrigins);
	set<Origin> originsOf(const json& ast, const json* sa, bool copied = false, const json* place = nullptr);
	set<Origin> storageOrigins(const json& location);
	set<Origin> storageOriginsAt(const json& location, const json* place);
	vector<string> pointedPaths(const json& argAst, const set<Origin>& storages, const json* place);
	set<Origin> originsAt(const string& path) const;
	vector<pair<string, bool>> storagePathsOf(const json& location, const string& key, const json* place = nullptr);
	void        storeOrigins(const json& target, const string& key, const HeldOrigins& held, const json* place = nullptr);
	void        checkNotFreed(const json& location, const json& vt, bool whole, const json* place = nullptr);
	void        endOrigins(const function<bool(const Origin&)>& ends);
	void        endChangedByStore(const json& stmt, const json& target, const json* targetPlace = nullptr);
	void        endGivenSources();
	set<Origin> containerOrigins(const json& location, const json* place = nullptr);
	set<Origin> variantOrigins(const json& location, const string& variant, const json* place = nullptr);
	void        noteOrigins(const json& target, const json& valueAst, const json* saValue, const json& dstType,
	                        const json* targetPlace = nullptr, const json* valuePlace = nullptr);
	void        setOrigins(const string& path, set<Origin> origins);
	// As originsOf; a value copied from a location keeps its records below it.
	HeldOrigins heldBy(const json& ast, const json* sa, bool copied, const json* place = nullptr);
	void        setHeld(const string& path, const HeldOrigins& held);
	// A value holding a borrow of a temporary is kept past the statement that ends it.
	void        checkTempNotKept(const json& sa, const json& locNode);
	void        checkGivenOwners(const json& locNode, const vector<json>& argAsts, const json& saArgs);
	void        noteStoreTarget(const json& stmt, const json& target, const json* place = nullptr);
	void        noteTransferredValue(const json& stmt, const json& target, const json* targetPlace,
	                                 const json* valuePlace);
	void        noteNonNull(const json& cond, bool whenTrue);
	void        applyPendingGiven();
	static void mergeGivenFlow(GivenFlow& into, const GivenFlow& from);
	void        enterLoop(vector<string> steps = {}, string forIndex = "");
	// `endless`: it is left only by a 'break'.
	void        leaveLoop(bool endless = false);
	void        noteLitOrigins(const string& path, const json& lit, const json& vt);
	// A literal's item as analyzed: its place, null where it reads no part. What the
	// literal's borrows point into is found from it until the statement ends.
	void        noteLitItem(const json& item, json place) { litItemPlaces_[&item] = move(place); }
	static json writtenLeafOf(json written);
	void        checkReturnedOrigins(const json& stmt, const json& valueAst, const json* saValue, const json& retType);
	// Where the function returns, or the top level ends: what the caller sees, and named return values.
	void        noteExit(const json& locNode, const json& rets);
	void        noteTakenOver(const json& init, const string& name, const json* place = nullptr);

private:
	GivenTracking given_;
	// The warning kinds `#allow` silences in the statements being analyzed,
	// and the warnings given, each once.
	vector<set<string>> allowStack_;
	set<string> warned_;
	bool strict_ = false;
	string notUsePath_;  // the path being analyzed is compared with NULL, which is no use of it
	string throughPath_;  // the path being analyzed is only reached through, to an element of it
	// A location and what its checks share: its path as written, its path, and
	// the storage it is in when it is a part.
	struct Located {
		const json& location;
		const json* place;
		optional<GivenPath> written, path;
		set<Origin> storages;
	};
	Located     locate(const json& location, const json* place);
	void        checkNotGiven(const string& path, const json& locNode, const Located* at);
	void        checkPathNotGiven(const Located& at);
	void        checkHolderFilled(const Located& at);
	void        checkNotFreed(const Located& at, const json& vt, bool whole);
	vector<pair<string, bool>> storagePathsIn(const set<Origin>& storages, const string& key);
	// By struct: whether it may hold a borrow, and the types it reaches, while
	// no struct is defined again (structDefsVersion).
	mutable map<string, bool> structHolds_;
	mutable map<string, set<string>> structReach_;
	mutable size_t structCacheVersion_ = 0;
	void        syncStructCache() const;
	// What the statement gives away from locations, by their storages, which
	// a store keeps under its target.
	vector<set<Origin>> givenSources_;
	// By the item, as noteLitItem was told: a literal is in its statement's AST,
	// which stays where it is until the statement ends.
	map<const json*, json> litItemPlaces_;
	const json* litItemPlace(const json& item) const;

	void        noteVarWritten(GivenFlow& flow, const string& name);
	void        warn(const string& kind, const json& locNode, const string& message,
	                 const set<string>* allowed = nullptr);
	// An error of the checks, which ends the analysis unless `#unsafe` silences
	// it; the check then goes on as if it had passed.
	void        fail(const json& locNode, const string& message, const set<string>* allowed = nullptr);
	bool        holdsTempBorrow(const json& sa);
	set<string> allowedWarnings() const;
	void        pushAllow(const json& stmt);
	bool        mayBeEmpty(const json& location, const json* place = nullptr);
	bool        weakensGuarantee(const json& from, const json& to) const;
	void        checkSeenFilled(const string& path, const json& locNode);
	void        noteCallOnGlobals(const json& locNode);
	void        checkFreedByC(const string& func, const json& locNode, const CallArgOrigins& args);
	void        noteCallStoresBorrows(const vector<CallArgOrigins::Pointing>& pointing);
	void        notePushedOrigins(const json& args, const json& saArgs, const json& elemType, const vector<json>& places);
	vector<BorrowSource> borrowSources(const vector<CallArgOrigins::Pointing>& pointing) const;
	static bool reachesPointee(const BorrowSource& source, const json& pointee);
	static vector<string> storagePaths(const set<Origin>& storages);
	void        borrowSlots(const json& vt, const string& at, vector<pair<string, json>>& out, set<string>& open) const;
	void        reachableTypes(const json& vt, set<string>& out, set<string>& seen) const;
	void        structReachable(const string& name, set<string>& out, set<string>& seen) const;
	bool        mayHoldBorrowIn(const json& t, set<string>& seen) const;
	bool        structMayHoldBorrow(const string& name, set<string>& seen) const;
	void        addOrigins(const string& path, const set<Origin>& origins);
	const GivenState* givenAtOrBelow(const string& path) const;
	int         givenSince(const string& path) const;
	static optional<string> exactStorage(const set<Origin>& origins);
	void        noteGivenThrough(GivenEvent::Kind kind, const set<Origin>& origins, const string& shown);
	static set<Origin> keptOrigins(const json& call);
	bool        storageMayMove(const json& vt) const;
	void        keepResultOrigins(json& call, const json& params, const string& retParam,
	                              const CallArgOrigins& argOrigins) const;
	set<Origin> valueOrigins(const json& location, bool copied = false);
	// `place`: the place of the location, of its owner or of a location below it;
	// only what is above the location is read.
	set<Origin> valueOrigins(const json& location, bool copied, const json& place);
	// Where what a location's value points into is recorded, or what it is known to be without a record.
	variant<string, set<Origin>> recordOf(const json& location, bool copied, const json& place);
	set<Origin> storageOrigins(const json& location, const json& place);
	set<Origin> containerOrigins(const json& location, const json& vt, const json& place);
	json        placeOf(const json& location);
	// A variable's type, or that of a global the checks follow, which a C global is
	// without being a variable.
	string      writtenPath(const json& location, const json* place = nullptr);
	// The path as written of the location a place's first `levels` levels name.
	optional<GivenPath> placePath(const json& place, size_t levels);
	static set<Origin> originsIn(const GivenFlow& flow, const string& path, bool below);
	static vector<set<Origin>> stepOrigins(const GivenFlow& flow, const string& path);
	static set<Origin> originsThrough(const GivenFlow& flow, const string& path, const vector<pair<string, bool>>& through,
	                                  bool below);
	static int  originsSetAt(const GivenFlow& flow, const string& path, bool below);
	void        checkLentHolds(const CallArgOrigins::Pointing& p);
	bool        judgeOutlived(const set<Origin>& origins, const string& shown, const json& locNode,
	                          const function<string(const string&)>& ownMessage, bool maybeChanged = true);
	void        checkKeptOrigins(const json& locNode);
	void        judgeFreed(const set<Origin>& origins, const string& shown, const json& locNode,
	                       const set<string>& allowed, bool range = false);
	void        endScopeOrigins(const map<string, json>& vars);
	void        endChanged(const set<Origin>& changed, bool exact, bool itself = false);
	static set<Origin> originsBelow(const set<Origin>& origins, const string& step);
	bool        holdsMovable(const json& vt) const;
	void        endChangedByCall(const json& params, const vector<set<Origin>>& argOrigins, bool exact);
	void        moveOrigins(const Origin& from, const Origin& to);
	void        noteGiven(GivenEvent::Kind kind, const json& location, const json* place = nullptr);
	void        forgetGivenPaths(const string& name);
};
