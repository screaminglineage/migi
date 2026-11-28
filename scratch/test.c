#include "process.h"

int main() {
    Temp tmp = arena_temp();
    Cmd cmd = {0};
    cmd_push(&cmd, S("hello"));
    // cmd_push(&cmd, S("gen/migi_amalgam.h"));

    StrBuilder stdout_sb = {0}, stderr_sb = {0};
    CmdResult r = cmd_run(&cmd, .stdout_sb=&stdout_sb, .stderr_sb=&stderr_sb);

    printf("Exit Code: %d\n", r.code);
    printf("---------------[STDOUT]-----------------------\n");
    Str str = sb_to_str(&stdout_sb);
    printf("%.*s\n", SArg(str));

    printf("---------------[STDERR]-----------------------\n");
    str = sb_to_str(&stderr_sb);
    printf("%.*s\n", SArg(str));
    printf("----------------------------------------------\n");
    arena_temp_release(tmp);
    return 0;
}
