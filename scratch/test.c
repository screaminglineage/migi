#include "process.h"

int main() {
    Temp tmp = arena_temp();
    Cmd cmd = {0};
    cmd_push(&cmd, S("cat"));
    cmd_push(&cmd, S("gen/migi_amalgam.h"));
    CmdResult r = cmd_run(&cmd, .arena=tmp.arena, .capture_stdout=true, .capture_stderr=true);

    printf("---------------[STDOUT]-----------------------\n");
    strlist_foreach(&r.cmd_stdout, node) {
        printf("%.*s\n", SArg(node->string));
    }

    printf("---------------[STDERR]-----------------------\n");

    strlist_foreach(&r.cmd_stderr, node) {
        printf("%.*s\n", SArg(node->string));
    }
    printf("----------------------------------------------\n");
    arena_temp_release(tmp);
    return 0;
}
