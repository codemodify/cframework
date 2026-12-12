#include "brick.h"

// A project's files are found by one walk of its folder tree and sorted by what they are for: the program's own
// files, unit tests (`*_test.c`), program tests (the files in `program-tests/` folders, each a program of its own)
// and must-not-compile tests (in `must-not-compile/` folders). Hidden folders, `output/` and folders with a project
// of their own are left out.
//
// The blocks a set of files uses are named by its `#include <cframework/…>` lines, read as text: a block is that
// header, cframework/concurrency/threads for instance, and its implementation is the folder with the same path under
// impl/<family>, impl/zebra/concurrency/threads. Each block's header and implementation files are read the same way
// in turn, so a block that uses another brings it in. A block whose brick.block says `replaces <spec>` stands in for
// that spec's implementation, as the testing block does for the runtime's.

typedef struct {
	BuildRef build;
	stringList blocks;			 // every block seen, so each is taken once
	stringList replaced;		 // specs whose implementation another block stands in for
	stringList implementations;	 // the implementation folder of every spec taken, in the same order as `specs`
	stringList specs;
} Search;

static error searchFile(Search* search, string path);

static bool contains(stringList list, string text) {
	for (usize i = 0; i < list.Length; i++) {
		if (strings.Equal(list.Data[i], text)) {
			return true;
		}
	}
	return false;
}

static error addOnce(stringListRef list, string text) { return contains(*list, text) ? nil : append(list, text); }

static string setting(SettingList settings, char const* key, stringRef value, usizeRef from) {
	for (usize i = *from; i < settings.Length; i++) {
		if (strings.Equal(settings.Data[i].Key, (string){key, strlen(key)})) {
			*value = settings.Data[i].Value;
			*from = i + 1;
			return *value;
		}
	}
	*from = settings.Length;
	*value = (string){nil, 0};
	return *value;
}

// "link <system> <library>": for the target's OS, or `unix` for all of them
static error takeLinks(BuildRef build, SettingList settings) {
	string library;
	for (usize from = 0; setting(settings, "link", &library, &from).Length > 0;) {
		string system = NextWord(&library);
		bool applies = strings.Equal(system, build->target->Os) || (strings.Equal(system, NewStringOf("unix")) && TargetIsUnix(build->target));
		if (applies && library.Length > 0) {
			StringBuilder flag = strings.NewBuilder(build->memory, (StringBuilderOptions){});
			strings.AppendFormat(&flag, "-l{}", FormatString(library));
			error err = addOnce(&build->libraries, strings.Text(&flag));
			if (err != nil) {
				return err;
			}
		}
	}
	return nil;
}

// the implementation family the project asks for, or zebra
static string familyOf(BuildRefMC build, string spec) {
	string choice;
	for (usize from = 0; setting(build->settings, "implementation", &choice, &from).Length > 0;) {
		if (strings.Equal(NextWord(&choice), spec) && choice.Length > 0) {
			return choice;
		}
	}
	return NewStringOf("zebra");
}

static error addSource(Search* search, string path) {
	error err = addOnce(&search->build->sources, path);
	return err != nil ? err : searchFile(search, path);
}

static error addBlock(Search* search, string block) {
	BuildRef build = search->build;
	if (contains(search->blocks, block)) {
		return nil;
	}
	error err = append(&search->blocks, block);
	if (err != nil) {
		return err;
	}
	FileInfo info;
	string header = filepath.Join(build->memory, build->cframework, block);
	if (os.Stat(header, &info) != nil || info.Kind != os.KindFile) {
		StringBuilder message = strings.NewBuilder(build->memory, (StringBuilderOptions){});
		strings.AppendFormat(&message, "brick: cframework has no block {} in {}\n", FormatString(block), FormatString(build->cframework));
		Complain(strings.Text(&message));
		return errNoCframework;
	}
	err = searchFile(search, header);
	if (err != nil) {
		return err;
	}

	// cframework/concurrency/threads is implemented in impl/<family>/concurrency/threads, when it has an implementation
	string path = part(block, NewStringOf("cframework/").Length, block.Length);
	StringBuilder name = strings.NewBuilder(build->memory, (StringBuilderOptions){});
	strings.AppendFormat(&name, "impl/{}/{}", FormatString(familyOf(build, block)), FormatString(path));
	string implementation = filepath.Join(build->memory, build->cframework, strings.Text(&name));
	DirListing listing;
	err = os.ReadDir(build->memory, implementation, &listing);
	if (err == errors.NotFound) {
		return nil;	 // a spec without an implementation, such as cframework/types: all in its headers
	}
	if (err == nil) {
		err = append(&search->specs, block);
	}
	if (err == nil) {
		err = append(&search->implementations, implementation);
	}
	for (usize i = 0; err == nil && i < listing.Entries.Length; i++) {
		string file = listing.Entries.Data[i].Name;
		if (strings.HasSuffix(file, NewStringOf(".c")) && FileIsForTarget(file, build->target)) {
			err = addSource(search, filepath.Join(build->memory, implementation, file));
		}
	}
	SettingList needs;
	if (err == nil) {
		err = ReadSettings(build->memory, filepath.Join(build->memory, implementation, NewStringOf("brick.block")), NewStringOf("link replaces"), &needs);
	}
	string spec;
	for (usize from = 0; err == nil && setting(needs, "replaces", &spec, &from).Length > 0;) {
		err = addOnce(&search->replaced, spec);
	}
	return err != nil ? err : takeLinks(build, needs);
}

// every `#include <cframework/…>` in the file
static error searchFile(Search* search, string path) {
	byteArray contents;
	error err = os.ReadFile(search->build->memory, path, &contents);
	if (err != nil) {
		return err;
	}
	string rest = StringOfBytes(contents);
	string line;
	bool more = true;
	while (err == nil && more) {
		more = strings.Cut(rest, '\n', &line, &rest);
		line = strings.TrimSpace(line);
		if (!strings.HasPrefix(line, NewStringOf("#"))) {
			continue;
		}
		line = strings.TrimSpace(part(line, 1, line.Length));
		if (!strings.HasPrefix(line, NewStringOf("include"))) {
			continue;
		}
		line = strings.TrimSpace(part(line, 7, line.Length));
		string block;
		string after;
		if (strings.HasPrefix(line, NewStringOf("<cframework/")) && strings.Cut(part(line, 1, line.Length), '>', &block, &after)) {
			err = addBlock(search, block);
		}
	}
	return err;
}

// ~~~~ the project's files

typedef enum { FilesOfProgram, FilesOfProgramTests, FilesOfNegativeTests } FilesOf;

static error walk(BuildRefMC build, ProjectFilesRef found, string folder, bool top, FilesOf kind) {
	DirListing listing;
	error err = os.ReadDir(build->memory, folder, &listing);
	if (err != nil) {
		return err;
	}
	for (usize i = 0; !top && i < listing.Entries.Length; i++) {
		if (strings.Equal(listing.Entries.Data[i].Name, NewStringOf("brick.project"))) {
			return nil;	 // a project of its own
		}
	}
	for (usize i = 0; err == nil && i < listing.Entries.Length; i++) {
		DirEntry entry = listing.Entries.Data[i];
		if (strings.HasPrefix(entry.Name, NewStringOf("."))) {
			continue;
		}
		string path = filepath.Join(build->memory, folder, entry.Name);
		if (entry.Kind == os.KindDir) {
			FilesOf inside = strings.Equal(entry.Name, NewStringOf("program-tests"))	  ? FilesOfProgramTests
							 : strings.Equal(entry.Name, NewStringOf("must-not-compile")) ? FilesOfNegativeTests
																					   : kind;
			if (!strings.Equal(entry.Name, NewStringOf("output"))) {
				err = walk(build, found, path, false, inside);
			}
		} else if (entry.Kind == os.KindFile && strings.HasSuffix(entry.Name, NewStringOf(".h"))) {
			err = append(&found->headers, path);
		} else if (entry.Kind == os.KindFile && strings.HasSuffix(entry.Name, NewStringOf(".c")) && FileIsForTarget(entry.Name, build->target)) {
			stringListRef into = kind == FilesOfProgramTests	? &found->programTests
								 : kind == FilesOfNegativeTests ? &found->negativeTests
								 : strings.HasSuffix(entry.Name, NewStringOf("_test.c")) ? &found->unitTests
																					 : &found->program;
			err = append(into, path);
		}
	}
	return err;
}

error FindProjectFiles(BuildRefMC build, ProjectFilesRef found) {
	*found = (ProjectFiles){
		stringListNew(build->memory, (ListOptions){}), stringListNew(build->memory, (ListOptions){}),
		stringListNew(build->memory, (ListOptions){}), stringListNew(build->memory, (ListOptions){}),
		stringListNew(build->memory, (ListOptions){}),
	};
	return walk(build, found, build->project, true, FilesOfProgram);
}

error UseFiles(BuildRef build, stringList found, stringList headers) {
	build->sources = stringListNew(build->memory, (ListOptions){});
	build->libraries = stringListNew(build->memory, (ListOptions){});
	Search search = {build, stringListNew(build->memory, (ListOptions){}), stringListNew(build->memory, (ListOptions){}),
					 stringListNew(build->memory, (ListOptions){}), stringListNew(build->memory, (ListOptions){})};
	error err = nil;
	for (usize i = 0; err == nil && i < headers.Length; i++) {
		err = searchFile(&search, headers.Data[i]);	 // the project's own headers name blocks too
	}
	for (usize i = 0; err == nil && i < found.Length; i++) {
		err = addSource(&search, found.Data[i]);
	}
	if (err == nil) {
		err = takeLinks(build, build->settings);
	}
	if (err != nil || search.replaced.Length == 0) {
		return err;
	}
	stringList kept = stringListNew(build->memory, (ListOptions){});
	for (usize i = 0; err == nil && i < build->sources.Length; i++) {
		string source = build->sources.Data[i];
		bool drop = false;
		for (usize s = 0; s < search.specs.Length && !drop; s++) {
			drop = contains(search.replaced, search.specs.Data[s]) && strings.HasPrefix(source, search.implementations.Data[s]) &&
				   source.Length > search.implementations.Data[s].Length && source.Data[search.implementations.Data[s].Length] == '/';
		}
		if (!drop) {
			err = append(&kept, source);
		}
	}
	build->sources = kept;
	return err;
}
