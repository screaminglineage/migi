#ifndef PROCESS_H
#define PROCESS_H

#include "migi_core.h"
#include "arena.h"
#include "migi_list.h"
#include "string_builder.h"
#include "file.h"

// TODO: will it be better to store a `Temp` here instead of an `Arena`
// In that case, the temp can simply be reset even if it was passed in
// from the outside. The one exception to this might be the case where
// there are legitimate elements pushed into it in between cmd_push's,
// which are needed after a cmd_run.
typedef struct {
    Arena *arena;
    StrList args;
    bool owns_arena;    // false if the arena was passed from the outside
} Cmd;

typedef struct {
    int code;               // exit code of the program that was ran
    bool error;             // true if there was an error in running the command (TODO: never set for linux)
    StrList cmd_stdout;
    StrList cmd_stderr;
} CmdResult;

// NOTE: These two are separate since `str_span("foo")` is suprisingly valid.
// This is because `(Str[]){"foo"}` gets parsed into `(Str){.data="foo", .length=0}`,
// resulting in no errors in case `cmd_push_many(&cmd, "foo")` is used
//
// On the other hand, `cmd_push_many(&cmd, "foo", "bar")`, is not valid since
// it implies `(Str[]){"foo", "bar"}` which is parsed as `(Str){.data="foo", .length="bar"}`
// so everything will be fine as long as multiple elements are passed to cmd_push_many
#define cmd_push(cmd, arg) \
    cmd__push((cmd), (arg))

#define cmd_push_many(cmd, ...) \
    cmd__push_many((cmd), str_span( __VA_ARGS__ ))


typedef struct {
    // TODO: implement these for linux
    Arena *arena;           // arena to store captured output in (must be set if those options are provided)
    bool capture_stdout;
    bool capture_stderr;

    bool shell;             // run through the shell
    bool background;        // run in background (only possible when running through shell)
    bool no_reset;          // dont reset after running the command, the internal arena is reset only if it wasn't passed from the outside
    bool no_log_cmd;        // dont log the command being executed
} CmdOpt;

static CmdResult cmd_run_opt(Cmd *cmd, CmdOpt opt);

#define cmd_run(cmd, ...) \
    cmd_run_opt((cmd), (CmdOpt){__VA_ARGS__})

// Returns true if there were no errors while trying to
// perform cmd_run and the command exited with 0 exit code
static bool cmd_ok(CmdResult res);

static void cmd_reset(Cmd *cmd);
static void cmd_free(Cmd *cmd);

static void cmd__push(Cmd *cmd, Str arg) {
    if (!cmd->arena) {
        cmd->owns_arena = true;
        cmd->arena = arena_init();
    }
    strlist_push(cmd->arena, &cmd->args, arg);
}

static void cmd__push_many(Cmd *cmd, StrSpan args) {
    if (!cmd->arena) {
        cmd->owns_arena = true;
        cmd->arena = arena_init();
    }
    span_foreach(&args, arg) {
        strlist_push(cmd->arena, &cmd->args, *arg);
    }
}

#if OS_WINDOWS

// Taken and adapted from: https://github.com/tsoding/nob.h/
void win32_push_quoted_cmdline(StrBuilder *quoted, StrList *cmd) {
    size_t i = 0;
    for (StrNode *arg = cmd->head; arg; i++, arg = arg->next) {
        if (i > 0) sb_push_char(quoted, ' ');

        // TODO: does the following need to be ASCII_WHITESPACES instead?
        // Check for more info: https://learn.microsoft.com/en-gb/archive/blogs/twistylittlepassagesallalike/everyone-quotes-command-line-arguments-the-wrong-way
        if (str_find_opt(arg->string, S(" \t\n\v\""), Find_Any) == (int64_t)arg->string.length) {
            // no need to quote
            sb_push(quoted, arg->string);
        } else {
            // we need to escape:
            // 1. double quotes in the original arg
            // 2. consequent backslashes before a double quote
            size_t backslashes = 0;
            sb_push_char(quoted, '"');
            for (size_t j = 0; j < arg->string.length; ++j) {
                char x = arg->string.data[j];

                if (x == '\\') {
                    backslashes += 1;
                } else {
                    if (x == '\"') {
                        // escape backslashes (if any) and the double quote
                        for (size_t k = 0; k < 1+backslashes; ++k) {
                            sb_push(quoted, '\\');
                        }
                    }
                    backslashes = 0;
                }
                sb_push(quoted, x);
            }
            // escape backslashes (if any)
            for (size_t k = 0; k < backslashes; ++k) {
                sb_push_char(quoted, '\\');
            }
            sb_push_char(quoted, '"');
        }
    }
}

bool read_pipe(Arena *arena, HANDLE pipe, char *buffer, size_t buffer_size, StrList *list, bool *over) {
    // PeekNamedPipe is required since ReadFile is a blocking operation
    // If ReadFile is called while the child process is writing to a different
    // pipe, it may deadlock since the other pipe will never be read from until
    // this blocking read is complete, but it cannot start until the child's write
    // ends.
    DWORD available;
    if (!PeekNamedPipe(pipe, NULL, 0, NULL, &available, NULL)) {
        if (GetLastError() != ERROR_BROKEN_PIPE) return false;

        *over = true;
        return true;
    }

    if (available == 0) return true;

    DWORD bytes_read;
    if (!ReadFile(pipe, buffer, (DWORD)buffer_size, &bytes_read, NULL)) {
        if (GetLastError() != ERROR_BROKEN_PIPE) return false;

        *over = true;
        return true;
    }

    if (bytes_read > 0) {
        char *data = arena_copy(arena, char, buffer, bytes_read);
        strlist_push(arena, list, str_from(data, bytes_read));
    }
    return true;
}


static CmdResult cmd_run_opt(Cmd *cmd, CmdOpt opt) {
    CmdResult result = {0};
    if (cmd->args.length == 0) return result;

    LogLevel prev_log_level = MIGI_GLOBAL_LOG_LEVEL;
    if (opt.no_log_cmd) {
        migi_log_set_level(Log_Error);
    }

    Temp tmp = arena_save(cmd->arena);

    StrBuilder command_line = {.arena=tmp.arena};
    if (opt.shell) {
        sb_push(&command_line, S("cmd /c "));
        if (opt.background) sb_push(&command_line, S("start /B "));
    }

    win32_push_quoted_cmdline(&command_line, &cmd->args);

    bool capture_output = opt.capture_stderr || opt.capture_stdout;
    HANDLE stdout_read  = NULL;
    HANDLE stdout_write = NULL;

    HANDLE stderr_read  = NULL;
    HANDLE stderr_write = NULL;

    HANDLE input = INVALID_HANDLE_VALUE;
    PROCESS_INFORMATION process_info = {0};

    STARTUPINFO info = {0};
    info.cb = sizeof(info);

    if (capture_output) {
        SECURITY_ATTRIBUTES security_attrs = {
            .nLength              = sizeof(security_attrs),
            .bInheritHandle       = TRUE,
            .lpSecurityDescriptor = NULL
        };

        if (opt.capture_stdout) {
            if (!CreatePipe(&stdout_read, &stdout_write, &security_attrs, 0)) goto end;
            if (!SetHandleInformation(stdout_read, HANDLE_FLAG_INHERIT, 0)) goto end;
        }

        if (opt.capture_stderr) {
            if (!CreatePipe(&stderr_read, &stderr_write, &security_attrs, 0)) goto end;
            if (!SetHandleInformation(stderr_read, HANDLE_FLAG_INHERIT, 0)) goto end;
        }

        // Redirect stdin to NUL
        input = CreateFileA("NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            &security_attrs, OPEN_EXISTING, 0, NULL);

        if (input == INVALID_HANDLE_VALUE) goto end;

        info.dwFlags    = STARTF_USESTDHANDLES;
        info.hStdInput  = input;
        info.hStdOutput = stdout_write;
        info.hStdError  = stderr_write;
    }

    char *command_line_cstr = (char *)sb_to_cstr(&command_line);
    migi_log(Log_Info, "Running: '%s'", command_line_cstr);
    if (!CreateProcessA(NULL, command_line_cstr, NULL, NULL, true, 0, NULL, NULL, &info, &process_info)) {
        migi_log(Log_Error, "Failed to run `%.*s`: %.*s",
                SArg(cmd->args.head->string), SArg(str_last_error(tmp.arena)));
        result.error = true;
        goto end;
    }

    if (capture_output) {
        CloseHandle(stdout_write);
        stdout_write = NULL;
        CloseHandle(stderr_write);
        stderr_write = NULL;
        CloseHandle(input);
        input = INVALID_HANDLE_VALUE;

        char buffer[4096];
        avow(opt.arena, "an arena should be passed in to capture process output");

        bool stdout_over = !opt.capture_stdout;
        bool stderr_over = !opt.capture_stderr;
        while (!(stdout_over && stderr_over)) {
            if (!stdout_over) {
                if (!read_pipe(opt.arena, stdout_read, buffer, sizeof(buffer), &result.cmd_stdout, &stdout_over)) goto end;
            }

            if (!stderr_over) {
                if (!read_pipe(opt.arena, stderr_read, buffer, sizeof(buffer), &result.cmd_stderr, &stderr_over)) goto end;
            }
        }
    }

    if (WaitForSingleObject(process_info.hProcess, INFINITE) == WAIT_FAILED) {
        migi_log(Log_Error, "Failed to wait for child process: %.*s", SArg(str_last_error(tmp.arena)));
        result.error = true;
        goto end;
    }

    DWORD exit_code;
    if (!GetExitCodeProcess(process_info.hProcess, &exit_code)) {
        migi_log(Log_Error, "Failed to get process exit code: %.*s", SArg(str_last_error(tmp.arena)));
        result.error = true;
        goto end;
    }
    result.code = exit_code;


end:
    if (stdout_read)              CloseHandle(stdout_read);
    if (stdout_write)                   CloseHandle(stdout_write);
    if (stderr_read)              CloseHandle(stderr_read);
    if (stderr_write)                   CloseHandle(stderr_write);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (process_info.hProcess)         CloseHandle(process_info.hProcess);
    if (process_info.hThread)          CloseHandle(process_info.hThread);

    arena_rewind(tmp);

    if (!opt.no_reset) {
        cmd_reset(cmd);
    }

    MIGI_GLOBAL_LOG_LEVEL = prev_log_level;
    return result;
}

#else

#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>


// Converts cmd to args to pass to exec functions
char **cmd__to_args(Arena *arena, Cmd *cmd) {
    char **args = arena_push(arena, char *, cmd->args.length + 1);
    args[cmd->args.length] = NULL;

    size_t i = 0;
    strlist_foreach(&cmd->args, arg) {
        args[i++] = str_to_cstr(arena, arg->string);
    }

    return args;
}

static CmdResult cmd_run_opt(Cmd *cmd, CmdOpt opt) {
    CmdResult result = {0};
    if (cmd->args.length == 0) return result;

    LogLevel prev_log_level = MIGI_GLOBAL_LOG_LEVEL;
    if (opt.no_log_cmd) {
        migi_log_set_level(Log_Error);
    }

    Temp tmp = arena_save(cmd->arena);
    migi_log(Log_Info, "Running: %.*s", SArg(strlist_join(tmp.arena, &cmd->args, S(" "))));

    pid_t child_exit_code = -1;
    pid_t ret = fork();
    switch (ret) {
        case -1: {
            migi_log(Log_Error, "Failed to create child process: %s", strerror(errno));
        } break;

        case 0: {
            char **command_args = NULL;
            if (opt.shell) {
                strlist_push(tmp.arena, &cmd->args, S("\0"));  // will convert to a cstring when joined
                command_args = arena_push(tmp.arena, char *, 4 + opt.background);
                int i = 0;
                command_args[i++] = "sh";
                command_args[i++] = "-c";
                command_args[i++] = strlist_join(tmp.arena, &cmd->args, S(" ")).data;
                if (opt.background) {
                    command_args[i++] = "&";
                }
                command_args[i++] = NULL;
            } else {
                command_args = cmd__to_args(tmp.arena, cmd);
            }

            int ret = execvp(command_args[0], command_args);
            if (ret == -1) {
                migi_log(Log_Error, "Failed to run `%s`: %s", command_args[0], strerror(errno));
                exit(1);
            }
            migi_unreachable();
        } break;

        default: {
            int wstatus;
            pid_t child_pid = waitpid(ret, &wstatus, 0);
            if (child_pid == -1) {
                migi_log(Log_Error, "Failed to wait on child process: %s", strerror(errno));
            } else {
                if (WIFEXITED(wstatus)) {
                    child_exit_code = WEXITSTATUS(wstatus);
                } else if (WIFSIGNALED(wstatus)) {
                    migi_log(Log_Error, "Child process killed by: %s", strsignal(WTERMSIG(wstatus)));
                }
            }
        } break;
    }

    arena_rewind(tmp);
    result.code = child_exit_code;

    if (!opt.no_reset) {
        cmd_reset(cmd);
    }
    MIGI_GLOBAL_LOG_LEVEL = prev_log_level;
    return result;
}


#endif

static bool cmd_ok(CmdResult res) {
    return !res.error && res.code == 0;
}

static void cmd_reset(Cmd *cmd) {
    if (cmd->owns_arena) arena_reset(cmd->arena);
    strlist_reset(&cmd->args);
}

static void cmd_free(Cmd *cmd) {
    if (cmd->owns_arena) arena_free(cmd->arena);
    mem_clear(cmd);
}

#endif // ifndef PROCESS_H

