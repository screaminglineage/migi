// A single file with all the main headers concatenated to have a single header library
// Inspired by SQLite Amalgamation

#define DEFAULT_OUTPUT_PATH S("gen/migi_amalgam.h")

#include "migi.h"
#include "cli_parse.h"
#include "file.h"
#include "filepath.h"
#include "filesystem.h"

int main(int argc, char **argv) {
    Arena *a = arena_init();

    Str *output_path = cli_add_str(S("out"), S("amalgam output path"),
                                   .value=DEFAULT_OUTPUT_PATH,
                                   .aliases=str_span(S("o")));
    bool *show_headers = cli_add_bool(S("headers"), S("show all the included headers"),
                                   .aliases=str_span(S("H")));

    if (!cli_parse_args(argc, argv, .help=S("Generate a single amalgamated header "
                                           "containing all the main headers in migi"))) return 1;

    struct {
        Str name;
        Str include_macro;
    }files[] = {
        { .name=S("src/migi_core.h"),        },
        { .name=S("src/migi_math.h"),        },
        { .name=S("src/timing.h"),           },
        { .name=S("src/profiler.h"),         },
        { .name=S("src/migi_memory.h"),      },
        { .name=S("src/arena.h"),            },
        { .name=S("src/migi_string.h"),      },
        { .name=S("src/string_builder.h"),   },
        { .name=S("src/migi_list.h"),        },
        { .name=S("src/hashmap.h"),          },
        { .name=S("src/file.h"),             },
        { .name=S("src/cli_parse.h"),        },
        { .name=S("src/random.h"),          .include_macro=S("MIGI_INCLUDE_RANDOM")     },
        { .name=S("src/filepath.h"),        .include_macro=S("MIGI_INCLUDE_FILESYSTEM") },
        { .name=S("src/dynamic_string.h"),  .include_macro=S("MIGI_INCLUDE_FILESYSTEM") },
        { .name=S("src/dir_walker.h"),      .include_macro=S("MIGI_INCLUDE_FILESYSTEM") },
        { .name=S("src/filesystem.h"),      .include_macro=S("MIGI_INCLUDE_FILESYSTEM") },
        { .name=S("src/process.h"),         .include_macro=S("MIGI_INCLUDE_PROCESS") },
    };

    if (*show_headers) {
        printf("Included Headers:\n");
        for (size_t i = 0; i < array_len(files); i++) {
            Str header = str_skip(files[i].name, S("src/").length);
            printf("  %.*s\n", SArg(header));
        }
    }

    StrList amalgam = {0};
    strlist_push(a, &amalgam, S("#ifndef MIGI_AMALGAM_H\n"));
    strlist_push(a, &amalgam, S("#define MIGI_AMALGAM_H\n\n"));

    size_t longest_file_name  = 0;
    array_foreach(files, file) {
        longest_file_name = max(longest_file_name, file->name.length);
    }

    strlist_push(a, &amalgam, S("/*\nSome files are disabled by default. To enable them define the following:\n"));
    array_foreach(files, file) {
        if (file->include_macro.length == 0) continue;

        size_t align = longest_file_name - file->name.length + 1;
        Str file_name = str_skip(file->name, S("src/").length);
        strlist_pushf(a, &amalgam, "  - %.*s%*.s-> #define %.*s\n", SArg(file_name),
                      (int)align, " ", SArg(file->include_macro));
    }
    strlist_push(a, &amalgam, S("*/\n\n"));

    Str no_crt_warnings = S("#if COMPILER_MSVC\n"
        "// Disabling microsoft's \"security\" warnings\n"
        "// https://learn.microsoft.com/en-us/cpp/c-runtime-library/security-features-in-the-crt?view=msvc-170#eliminating-deprecation-warnings\n"
        "    #define _CRT_SECURE_NO_WARNINGS\n"
        "#endif\n\n");
    strlist_push(a, &amalgam, no_crt_warnings);

    for (size_t i = 0; i < array_len(files); i++) {
        Str str = str_from_file(a, files[i].name);

        if (files[i].include_macro.length != 0) {
            strlist_pushf(a, &amalgam, "#ifdef %.*s\n\n", SArg(files[i].include_macro));
        }
        strcut_foreach(str, S("\n"), line) {
            // Skip local includes as all the needed files are simply included
            // TODO: improve the parsing to take multi-line comments into account
            if (str_starts_with(str_trim_left(line.split), S("#include \""))) {
                continue;
            }
            strlist_push(a, &amalgam, line.split);
            strlist_push(a, &amalgam, S("\n"));
        }
        if (files[i].include_macro.length != 0) {
            strlist_pushf(a, &amalgam, "#endif // #ifdef %.*s\n\n", SArg(files[i].include_macro));
        }
    }
    strlist_push(a, &amalgam, S("#endif // #ifndef MIGI_AMALGAM_H\n"));

    Str output_dir = path_dirname(*output_path, S("/"));
    if (!dir_make_if_not_exists(output_dir))                     return 1;
    if (!str_to_file(strlist_to_str(a, &amalgam), *output_path)) return 1;
    migi_log(Log_Info, "Generated '%.*s'", SArg(*output_path));

    return 0;
}
