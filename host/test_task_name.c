/* test_task_name.c — the task name in the hang record (hal/task_name.h) */
#include <stdio.h>
#include <string.h>
#include "task_name.h"

static int fails;
static void check(const char *name, const char *want)
{
    char out[5];
    task_name_unpack(task_name_pack(name), out);
    if (strcmp(out, want)) { printf("FAIL: \"%s\" -> \"%s\", want \"%s\"\n", name, out, want); fails++; }
    /* the record's text goes on after the name: a NUL inside would cut it (the "task ui" bug) */
    char line[64];
    snprintf(line, sizeof line, "task %s no check-in", out);
    if (!strstr(line, "no check-in")) { printf("FAIL: \"%s\" cut the line\n", name); fails++; }
}

int main(void)
{
    check("ui", "ui");
    check("strm", "strm");
    check("deco", "deco");
    check("usb", "usb");
    check("pan", "pan");
    check("wdog", "wdog");
    check("longname", "long");
    check("", "?");
    char out[5];
    task_name_unpack(0x01u, out);                  /* a damaged register: no control characters */
    if (strcmp(out, "?")) { printf("FAIL: control char -> \"%s\"\n", out); fails++; }
    if (fails) return 1;
    printf("task_name: all passed\n");
    return 0;
}
