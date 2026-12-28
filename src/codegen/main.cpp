/// Palan Code Generator
/// Command line tool main.
///
/// @file main.cpp
/// @copyright 2026 YAMAGUCHI Toshinobu

#include <iostream>
#include <fstream>
#include <filesystem>
#include <functional>
#include <map>
#include <set>
#include <memory>
#include <getopt.h>
#include <nlohmann/json.hpp>
#include "PlnDeserialize.h"
#include "PlnVCodeGen.h"
#include "PlnX86CodeGen.h"
#include "PlnRegAlloc.h"
#include "PlnVTransform.h"
#include "PlnVInline.h"
#include "PlnX86Target.h"
#include "PlnCodegenMessage.h"
#include "../common/PlnDefs.h"
#include "../common/PlnCpu.h"

using namespace std;
namespace fs = std::filesystem;
using json = nlohmann::json;

// The part of sa.json another module needs to expand `candidates`: them, the
// functions they call in the module and the literals any of these name.
static json inlineExtract(const json& sa, const set<string>& candidates)
{
	map<string, const json*> funcs;
	for (auto& f : sa["functions"]) funcs[f["name"].get<string>()] = &f;
	set<string> literals;
	for (auto& l : sa.value("str-literals", json::array())) literals.insert(l["label"].get<string>());

	set<string> needed, used;
	vector<string> todo(candidates.begin(), candidates.end());
	function<void(const json&)> scan = [&](const json& j) {
		if (j.is_string()) {
			string v = j.get<string>();
			if (funcs.count(v) && !needed.count(v)) todo.push_back(v);
			if (literals.count(v)) used.insert(v);
		} else if (j.is_structured()) {
			for (auto& e : j) scan(e);
		}
	};
	while (!todo.empty()) {
		string name = todo.back();
		todo.pop_back();
		if (!needed.insert(name).second) continue;
		scan(*funcs[name]);
	}

	json out = sa;
	out.erase("statements");
	out["functions"] = json::array();
	for (auto& f : sa["functions"])
		if (needed.count(f["name"].get<string>())) out["functions"].push_back(f);
	out["str-literals"] = json::array();
	for (auto& l : sa.value("str-literals", json::array()))
		if (used.count(l["label"].get<string>())) out["str-literals"].push_back(l);
	return out;
}

int main(int argc, char* argv[])
{
	struct option long_options[] = {
		{ "help",     no_argument,       NULL, 'h' },
		{ "version",  no_argument,       NULL, 'v' },
		{ "output",   required_argument, NULL, 'o' },
		{ "entry",    required_argument, NULL, 'e' },
		{ "target",   required_argument, NULL, 't' },
		{ "cpu",      required_argument, NULL, 'c' },
		{ "inline",   no_argument,       NULL, 'i' },
		{ "inline-from", required_argument, NULL, 'f' },
		{ "inline-out", required_argument, NULL, 'x' },
		{ 0 }
	};

	int opt, option_index = 0;
	char *output_file = NULL;
	vector<string> entry_symbols;
	string entry_target = PALAN_TARGET;
	string cpu = PALAN_CPU_BASE;
	bool inline_calls = false;
	map<string, string> inline_from;  // module -> its sa.json
	char* inline_out = NULL;

	while (0 < (opt = getopt_long(argc, argv, "hvo:e:", long_options, NULL))) {
		switch (opt) {
			case 'h':
				cout << PlnCodegenMessage::getMessage(M_Help) << endl;
				return 0;
			case 'v':
				cout << PlnCodegenMessage::getMessage(M_Version) << endl;
				return 0;
			case 'o':
				output_file = optarg;
				break;
			case 'e':
				entry_symbols.push_back(optarg);
				break;
			case 't':
				entry_target = optarg;
				break;
			case 'c':
				cpu = optarg;
				break;
			case 'i':
				inline_calls = true;
				break;
			case 'x':
				inline_out = optarg;
				break;
			case 'f': {
				string arg = optarg;
				size_t eq = arg.find('=');
				if (eq == string::npos) {
					cerr << "Usage: palan-codegen --inline-from <module>=<SA file>" << endl;
					return 1;
				}
				inline_from[arg.substr(0, eq)] = arg.substr(eq + 1);
				break;
			}
			default:
				break;
		}
	}

	if (!isCpuLevel(cpu)) {
		cerr << PlnCodegenMessage::getMessage(E_UnsupportedCpu, cpu) << endl;
		return 1;
	}

	if (!entry_symbols.empty()) {
		if (argc != optind || !output_file) {
			cerr << "Usage: palan-codegen -e <symbol> -o <file>" << endl;
			return 1;
		}
		if (!isSupportedTarget(entry_target)) {
			cerr << PlnCodegenMessage::getMessage(E_UnsupportedTarget, entry_target) << endl;
			return 1;
		}
		ofstream asmfile(output_file);
		if (!asmfile) {
			cerr << "palan-codegen: Could not open output file '" << output_file << "'." << endl;
			return 1;
		}
		PlnX86CodeGen(asmfile).emitEntry(entry_symbols);
		return 0;
	}

	if ((argc - optind) != 1) {
		cerr << "Usage: palan-codegen [options] <SA file>" << endl;
		return 1;
	}

	fs::path sa_path = argv[optind];

	ifstream safile(sa_path.string());
	if (!safile) {
		cerr << "palan-codegen: Could not open file '" << sa_path.string() << "'." << endl;
		return 1;
	}
	json sa = json::parse(safile);

	string sa_target = sa.value("target", "");
	if (!isSupportedTarget(sa_target)) {
		cerr << PlnCodegenMessage::getMessage(E_UnsupportedTarget, sa_target) << endl;
		return 1;
	}

	// Determine output path
	string sa_filename = sa_path.filename().string();
	string suffix = ".sa.json";
	if (sa_filename.size() >= suffix.size() &&
		sa_filename.compare(sa_filename.size() - suffix.size(), suffix.size(), suffix) == 0) {
		sa_filename.erase(sa_filename.size() - suffix.size());
	}

	string asm_path = output_file
		? output_file
		: sa_path.parent_path().string() + "/" + sa_filename + ".s"; // LCOV_EXCL_BR_LINE

	ofstream asmfile(asm_path);
	if (!asmfile) {
		cerr << "palan-codegen: Could not open output file '" << asm_path << "'." << endl;
		return 1;
	}

	// Deserialize -> VProg -> assembly
	Module module = deserialize(sa);

	PlnVCodeGen vgen;
	VProg vprog = vgen.generate(module);
	if (inline_calls) {
		// Another module's VProg is made only when a call reaches it, and expanded
		// as its own compilation expands it. One being made is not at hand, so
		// modules importing each other end.
		map<string, unique_ptr<VProg>> others;
		InlineSource source = [&](const string& id) -> const VProg* {
			if (auto it = others.find(id); it != others.end()) return it->second.get();
			auto path = inline_from.find(id);
			if (path == inline_from.end()) return nullptr;
			others[id] = nullptr;
			ifstream f(path->second);
			if (!f) {
				cerr << "palan-codegen: Could not open file '" << path->second << "'." << endl;
				exit(1);
			}
			Module other = deserialize(json::parse(f));
			auto p = make_unique<VProg>(PlnVCodeGen().generate(other));
			inlineCalls(*p, source);
			return (others[id] = move(p)).get();
		};
		inlineCalls(vprog, source);
		if (inline_out) {
			ofstream out(inline_out);
			if (!out) {
				cerr << "palan-codegen: Could not open output file '" << inline_out << "'." << endl;
				return 1;
			}
			out << inlineExtract(sa, inlineCandidates(vprog));
		}
	}

	const PlnTarget& target = x86TargetFor(cpu);
	vector<RegAllocResult> allocs;
	allocs.reserve(vprog.funcs.size());
	for (auto& func : vprog.funcs) {
		transformFunc(func, target, inline_calls, vprog.floatData);
		allocs.push_back(allocateRegisters(func, target, inline_calls));
	}

	PlnX86CodeGen codegen(asmfile, inline_calls ? target.cacheLine : 16, inline_calls, target.rangeSearch);
	codegen.emit(vprog, allocs);

	return 0;
}
